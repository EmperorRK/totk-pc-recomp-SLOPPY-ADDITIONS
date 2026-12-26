// Sound effects: delay, two reverbs, compressor, limiter, filter, buffer mix, and the two effects that hand samples to
// the game's own code.
//
// Both reverbs are one network here (Reverb): the input goes into a history line, a set of taps on that line gives the
// early reflections, and one later tap feeds four loops that feed each other. The effect types differ only in the tables
// and in how their parameters become the network's numbers. What the numbers have to be is given by the console's sound
// processor, because the game's sounds were made for it.
//
// Every effect works in slices no longer than its shortest feedback delay. Inside a slice nothing depends on a sample of
// the same slice, so each step is a loop over a block.
#include "snd_fx.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "ipc.h"
#include "snd_line.h"

#define LANES 6                 // channels at most
#define PI_F 3.14159265358979323846f

static float q14(int32_t v) { return (float)v / 16384.0f; }
static float at_least(float v, float low) { return v > low ? v : low; }
static void *fresh(size_t bytes) {
    void *p = calloc(1, bytes);
    if (!p) rt_fatal("sound effect: out of memory");
    return p;
}

// ---- history lines
void snd_line_init(SndLine *l, unsigned keep) {
    l->keep = keep;
    l->room = 2 * keep + 4 * SND_LINE_BLOCK;
    l->mem = fresh(l->room * sizeof(float));
    l->end = keep;
}

void snd_line_free(SndLine *l) {
    free(l->mem);
    l->mem = NULL;
}

void snd_line_compact(SndLine *l) {
    memmove(l->mem, l->mem + l->end - l->keep, l->keep * sizeof(float));
    l->end = l->keep;
}

// ---- numbers shared by the effects
static unsigned samples_in(unsigned khz, float ms) { return (unsigned)nearbyintf((float)khz * ms); }
static unsigned lower(unsigned a, unsigned b) { return a < b ? a : b; }

// 10^x for an attenuation: never above 1, and silence below the range of 16-bit sound.
static float attenuation(float x) { return x >= 0 ? 1.0f : x <= -5.3f ? 0.0f : powf(10.0f, x); }

// The pole of the one-pole low-pass that lets `gain` through at the frequency with cosine `c` and everything at 0 Hz.
static float pole_for(float gain, float c) {
    float rest = 1.0f - gain, half = 2.0f - 2.0f * gain * c;
    return (half - sqrtf(half * half - 4.0f * rest * rest)) / (2.0f * rest);
}

void snd_filter(const float b[3], const float a[2], float z[2], const float *in, float *out, int n) {
    const float b0 = b[0], b1 = b[1], b2 = b[2], a1 = a[0], a2 = a[1];
    float z0 = z[0], z1 = z[1];
    for (int i = 0; i < n; i++) {
        float x = in[i], y = b0 * x + z0;
        z0 = b1 * x + a1 * y + z1;
        z1 = b2 * x + a2 * y;
        out[i] = y;
    }
    z[0] = z0;
    z[1] = z1;
}

// ---- reverb network
#define LOOPS 4
#define TAPS_MAX 20

// How a layout of 1, 2, 4 or 6 channels hears the network.
typedef struct {
    uint8_t tap_to[TAPS_MAX];             // the channel of each early tap
    uint8_t loops[LANES];                 // the loops a channel adds up, one bit each
} Seats;
enum { CENTRE = 4, BASS = 5 };            // of 6 channels: the centre has its own late tail, the bass channel hears every tap

typedef struct {
    int channels, taps, allpasses;
    const Seats *seats;
    float bass_share;                     // of the early taps in the bass channel
    SndLine history, loop[LOOPS], pass[2][LOOPS], centre;
    unsigned loop_delay[LOOPS], pass_delay[2][LOOPS], centre_delay, slice;
    unsigned tap_age[TAPS_MAX], late_age;
    float tap_gain[TAPS_MAX], late_gain, pass_gain[2];
    float in_gain, in_pole, in_last;      // one-pole low-pass in front of the network
    float now[LOOPS], before[LOOPS], pole[LOOPS];   // damping of a loop: y = now x + before x' + pole y'
    float loop_x[LOOPS], loop_y[LOOPS];
    float wet, dry;
} Reverb;

static const Seats *seats_for(const Seats table[4], int channels) { return &table[channels == 1 ? 0 : channels == 2 ? 1 : channels == 4 ? 2 : 3]; }
static int reverb_layout_ok(int channels) { return channels == 1 || channels == 2 || channels == 4 || channels == 6; }

static void reverb_free(Reverb *r) {
    snd_line_free(&r->history);
    snd_line_free(&r->centre);
    for (int i = 0; i < LOOPS; i++) {
        snd_line_free(&r->loop[i]);
        snd_line_free(&r->pass[0][i]);
        snd_line_free(&r->pass[1][i]);
    }
}

// After the delays are set: the longest block that still reads only finished samples from every loop.
static void reverb_set_slice(Reverb *r) {
    unsigned s = lower(SND_LINE_BLOCK, r->centre_delay);
    for (int i = 0; i < LOOPS; i++) {
        s = lower(s, r->loop_delay[i]);
        for (int k = 0; k < r->allpasses; k++) s = lower(s, r->pass_delay[k][i]);
    }
    if (!s) rt_fatal("sound effect: a reverb loop without delay");
    r->slice = s;
}

static void add_scaled(float *restrict out, const float *restrict in, float gain, int n) {
    for (int i = 0; i < n; i++) out[i] += in[i] * gain;
}

static void allpass(SndLine *l, unsigned delay, float gain, float *restrict x, int n) {
    float *restrict in = snd_line_room(l, (unsigned)n);
    const float *restrict old = snd_line_ago(l, delay);
    for (int i = 0; i < n; i++) {
        float v = x[i] - gain * old[i];
        in[i] = v;
        x[i] = old[i] + gain * v;
    }
    snd_line_wrote(l, (unsigned)n);
}

static void reverb_slice(Reverb *r, float *const in[LANES], float *const out[LANES], int n) {
    const int channels = r->channels;
    float dry[LANES][SND_LINE_BLOCK], wet[LANES][SND_LINE_BLOCK], y[LOOPS][SND_LINE_BLOCK], x[LOOPS][SND_LINE_BLOCK];
    // the inputs first: an output buffer may be another channel's input
    float *head = snd_line_room(&r->history, (unsigned)n);
    memset(head, 0, (size_t)n * sizeof *head);
    for (int c = 0; c < channels; c++) {
        memcpy(dry[c], in[c], (size_t)n * sizeof(float));
        add_scaled(head, dry[c], r->in_gain, n);
    }
    if (r->in_pole != 0) {
        float last = r->in_last;
        for (int i = 0; i < n; i++) head[i] = last = head[i] + last * r->in_pole;
        r->in_last = last;
    }

    const float *newest = snd_line_ago(&r->history, 0);   // of the slice's first sample; the slice itself is in place too
    memset(wet, 0, sizeof wet[0] * (size_t)channels);
    for (int t = 0; t < r->taps; t++) add_scaled(wet[r->seats->tap_to[t]], newest - r->tap_age[t], r->tap_gain[t], n);
    if (channels == 6) {
        for (int c = 0; c < BASS; c++) add_scaled(wet[BASS], wet[c], r->bass_share, n);
    }

    for (int l = 0; l < LOOPS; l++) {
        const float *old = snd_line_ago(&r->loop[l], r->loop_delay[l]);
        const float now = r->now[l], before = r->before[l], pole = r->pole[l];
        float lx = r->loop_x[l], ly = r->loop_y[l];
        for (int i = 0; i < n; i++) {
            ly = old[i] * now + (lx * before + ly * pole);
            lx = old[i];
            y[l][i] = ly;
        }
        r->loop_x[l] = lx;
        r->loop_y[l] = ly;
    }
    const float *late = newest - r->late_age;
    for (int i = 0; i < n; i++) {
        float feed = late[i] * r->late_gain, a = y[0][i], b = y[1][i], c = y[2][i], d = y[3][i];
        x[0][i] = feed + (c + b);
        x[1][i] = feed - (a + d);
        x[2][i] = feed + (a - d);
        x[3][i] = feed + (b - c);
    }
    snd_line_wrote(&r->history, (unsigned)n);

    for (int l = 0; l < LOOPS; l++) {
        for (int k = 0; k < r->allpasses; k++) allpass(&r->pass[k][l], r->pass_delay[k][l], r->pass_gain[k], x[l], n);
        memcpy(snd_line_room(&r->loop[l], (unsigned)n), x[l], (size_t)n * sizeof(float));
        snd_line_wrote(&r->loop[l], (unsigned)n);
        for (int c = 0; c < channels; c++)
            if (r->seats->loops[c] >> l & 1) add_scaled(wet[c], x[l], 1.0f, n);
    }
    if (channels == 6) {
        float *tail = snd_line_room(&r->centre, (unsigned)n);
        for (int i = 0; i < n; i++) tail[i] = (x[2][i] - x[3][i]) * 0.5f;
        add_scaled(wet[CENTRE], snd_line_ago(&r->centre, r->centre_delay), 1.0f, n);
        snd_line_wrote(&r->centre, (unsigned)n);
    }
    for (int c = 0; c < channels; c++)
        for (int i = 0; i < n; i++) out[c][i] = wet[c][i] * r->wet + dry[c][i] * r->dry;
}

static void reverb_run(Reverb *r, float *in[LANES], float *out[LANES], int frames) {
    for (int at = 0, n; at < frames; at += n) {
        n = (int)lower(r->slice, (unsigned)(frames - at));
        reverb_slice(r, in, out, n);
        for (int c = 0; c < r->channels; c++) in[c] += n, out[c] += n;
    }
}

// ---- reverb (type 4)
static const Seats reverb_seats[4] = {
    {{0}, {0xf}},
    {{0, 0, 1, 1, 0, 1, 0, 0, 1, 1}, {0x5, 0xa}},
    {{0, 0, 1, 1, 0, 1, 2, 2, 3, 3}, {1, 2, 4, 8}},
    {{0, 0, 1, 1, CENTRE, CENTRE, 2, 2, 3, 3}, {1, 2, 4, 8, 0, 8}},
};
// ms and gains of the early taps for each early mode, and when the late part starts. Mode 4 has no early taps.
static const struct { float at[10], gain[10], late; } reverb_early[5] = {
    {{0, 3.5f, 2.8f, 3.9f, 2.7f, 13.4f, 7.9f, 8.4f, 9.9f, 12}, {.7f, .68f, .7f, .68f, .7f, .68f, .7f, .68f, .68f, .68f}, 12.5f},
    {{0, 11.8f, 5.5f, 11.2f, 10.4f, 38.1f, 22.2f, 29.6f, 21.2f, 24.8f}, {.7f, .68f, .7f, .68f, .7f, .68f, .68f, .68f, .68f, .68f}, 40},
    {{0, 41.5f, 20.5f, 41.3f, 0, 29.5f, 33.8f, 45.2f, 46.8f, 0}, {.5f, .7f, .7f, .68f, .5f, .68f, .68f, .7f, .68f, 0}, 50},
    {{33.1f, 43.3f, 22.8f, 37.9f, 14.9f, 35.3f, 17.9f, 34.2f, 0, 43.3f}, {.93f, .92f, .87f, .86f, .94f, .81f, .8f, .77f, .76f, .65f}, 50},
    {{0}, {0}, 0},
};
// ms of the four loops and of their all-passes for each late mode; mode 1 has the longest of every one.
static const struct { float loop[LOOPS], pass[LOOPS]; } reverb_late[4] = {
    {{53.953247f, 79.192566f, 116.238770f, 130.615295f}, {7, 9, 13, 17}},
    {{53.953247f, 79.192566f, 116.238770f, 170.615295f}, {7, 9, 13, 17}},
    {{5, 10, 5, 10}, {1, 1, 1, 1}},
    {{47.03f, 71, 103, 170}, {7, 7, 13, 9}},
};

static void reverb_check(const void *param) {
    const SndFxReverb *p = param;
    if (!reverb_layout_ok(p->p.channels) || p->p.channels_max < p->p.channels || p->khz < 16384 || p->khz > 192 * 16384 ||
        p->early_mode < 0 || p->early_mode > 4 || p->late_mode < 0 || p->late_mode > 3 || p->decay <= 0 || p->hf_decay <= 0 ||
        p->pre_delay < 0)
        rt_fatal("sound effect: reverb parameters");
}

static void *reverb_new(const void *param, int rev) {
    const SndFxReverb *p = param;
    const unsigned khz = (unsigned)p->khz >> 14;
    Reverb *r = fresh(sizeof *r);
    r->channels = p->p.channels;
    r->taps = 10;
    r->allpasses = 1;
    r->seats = seats_for(reverb_seats, r->channels);
    r->bass_share = 0.2f;
    snd_line_init(&r->history, samples_in(khz, rev >= 3 ? 350 : 150) + 1);
    for (int i = 0; i < LOOPS; i++) {
        snd_line_init(&r->loop[i], samples_in(khz, reverb_late[1].loop[i]));
        snd_line_init(&r->pass[0][i], samples_in(khz, reverb_late[1].pass[i]));
    }
    r->centre_delay = samples_in(khz, 5);
    snd_line_init(&r->centre, r->centre_delay);
    return r;
}

static void reverb_take(void *state, const void *param) {
    Reverb *r = state;
    const SndFxReverb *p = param;
    const unsigned khz = (unsigned)p->khz >> 14;
    const float pre = q14(p->pre_delay), decay = q14(p->decay), hf = q14(p->hf_decay);
    for (int i = 0; i < r->taps; i++) {
        r->tap_age[i] = lower(samples_in(khz, reverb_early[p->early_mode].at[i] + pre) + 1, r->history.keep);
        r->tap_gain[i] = reverb_early[p->early_mode].gain[i] * q14(p->early_gain);
    }
    if (r->channels == 2) r->tap_gain[4] *= 0.5f, r->tap_gain[5] *= 0.5f;   // the centre's two taps, one on each side
    // The late part leaves the line two samples early: the loops' own delays make up for them.
    unsigned late = lower(samples_in(khz, reverb_early[p->early_mode].late + pre), r->history.keep - 2);
    r->late_age = late > 2 ? late - 2 : 0;
    r->late_gain = q14(p->late_gain);
    r->pass_gain[0] = 0.6f * (1.0f - q14(p->coloration));
    r->in_gain = q14(p->in_gain);
    r->wet = q14(p->wet);
    r->dry = q14(p->dry);
    const float hf_cos = cosf(1280.0f / (float)khz * (PI_F / 180.0f));
    for (int i = 0; i < LOOPS; i++) {
        r->loop_delay[i] = samples_in(khz, reverb_late[p->late_mode].loop[i]);
        r->pass_delay[0][i] = samples_in(khz, reverb_late[p->late_mode].pass[i]);
        // what one trip round the loop costs, as an exponent of ten times 1000
        float trip = -3.0f * (float)(r->loop_delay[i] + r->pass_delay[0][i]) / (decay * (float)khz);
        r->pole[i] = hf < 0.995f ? pole_for(attenuation((1.0f / hf - 1.0f) * 2.0f / 100.0f * (trip / 10.0f)), hf_cos) : 0;
        r->now[i] = attenuation(trip / 1000.0f) * (1.0f - r->pole[i]) * 0.7071f;
    }
    reverb_set_slice(r);
}

// ---- 3D reverb (type 5)
static const Seats reverb3d_seats[4] = {
    {{0}, {0x3}},
    {{0, 0, 0, 1, 1, 1, 1, 0, 0, 0, 1, 1, 1, 0, 0, 0, 0, 1, 1, 1}, {1, 2}},
    {{0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 1, 1, 1, 0, 0, 0, 0, 3, 3, 3}, {1, 2, 4, 8}},
    {{CENTRE, 0, 0, 1, 1, 1, 1, 2, 2, 2, 1, 1, 1, 0, 0, 0, 0, 3, 3, 3}, {1, 2, 4, 8, 0, 8}},
};
static const struct { float at, gain; } reverb3d_early[20] = {   // `at`: a share of the late delay
    {.017136f, .67096f}, {.059154f, .61027f}, {.16173f, 1}, {.39019f, .3568f}, {.42526f, .68361f},
    {.45541f, .65978f}, {.68974f, .51939f}, {.74591f, .24712f}, {.83384f, .45945f}, {.8595f, .45021f},
    {0, .64196f}, {.075024f, .54879f}, {.16879f, .92925f}, {.2999f, .3827f}, {.33744f, .72867f},
    {.3719f, .69794f}, {.59901f, .5464f}, {.71674f, .24563f}, {.81786f, .45214f}, {.85166f, .44042f},
};
static const struct { float shortest, longest, pass[2]; } reverb3d_loop[LOOPS] = {   // ms; density picks between the two
    {5, 45.704f, {17, 19}}, {6, 82.782f, {13, 11}}, {13, 149.94f, {9, 10}}, {14, 271.58f, {7, 6}},
};
#define REVERB3D_HISTORY_MS 400

static void reverb3d_check(const void *param) {
    const SndFxReverb3d *p = param;
    if (!reverb_layout_ok(p->p.channels) || p->rate < 1000 || p->rate > 192000 || !(p->decay > 0) || !(p->hf_decay > 0) ||
        !(p->density >= 0 && p->density <= 100) ||
        !(p->early_delay >= 0 && p->late_delay >= 0 && p->early_delay + p->late_delay <= 0.4f))
        rt_fatal("sound effect: 3D reverb parameters");
}

static void *reverb3d_new(const void *param, int rev) {
    (void)rev;
    const SndFxReverb3d *p = param;
    const unsigned khz = p->rate / 1000;
    Reverb *r = fresh(sizeof *r);
    r->taps = 20;
    r->allpasses = 2;
    r->bass_share = 1.0f;
    r->wet = 1.0f;
    snd_line_init(&r->history, samples_in(khz, REVERB3D_HISTORY_MS) + 1);
    for (int i = 0; i < LOOPS; i++) {
        snd_line_init(&r->loop[i], samples_in(khz, reverb3d_loop[i].longest));
        for (int k = 0; k < 2; k++) {
            r->pass_delay[k][i] = samples_in(khz, reverb3d_loop[i].pass[k]);
            snd_line_init(&r->pass[k][i], r->pass_delay[k][i]);
        }
    }
    r->centre_delay = samples_in(khz, 5);
    snd_line_init(&r->centre, r->centre_delay);
    return r;
}

static float hundredths_db(float v) { return attenuation((v < 5000.0f ? v : 5000.0f) / 2000.0f); }

static void reverb3d_take(void *state, const void *param) {
    Reverb *r = state;
    const SndFxReverb3d *p = param;
    const unsigned khz = p->rate / 1000;
    const float rate = (float)p->rate;
    r->channels = p->p.channels;
    r->seats = seats_for(reverb3d_seats, r->channels);
    const float hf = attenuation(p->room_hf / 2000.0f);
    r->in_pole = hf < 1.0f ? pole_for(hf, cosf(256.0f * p->hf_reference / rate * PI_F / 180.0f)) : 0;
    r->in_gain = 1.0f - r->in_pole;
    const float early = hundredths_db(p->room + p->early);
    for (int i = 0; i < r->taps; i++) {
        float ms = p->early_delay * 1000.0f + reverb3d_early[i].at * 1000.0f * (p->late_delay * 0.9998f + 0.02f);
        r->tap_age[i] = lower(samples_in(khz, ms) + 1, r->history.keep);
        r->tap_gain[i] = reverb3d_early[i].gain * early;
    }
    r->late_age = lower(samples_in(khz, 1000.0f * (p->early_delay + p->late_delay)) + 1, r->history.keep);
    r->late_gain = hundredths_db(p->room + p->late);
    r->pass_gain[0] = 0.6f * p->diffusion * 0.01f;
    r->pass_gain[1] = -0.9f * r->pass_gain[0];
    r->dry = p->dry;
    const float angle = 64.0f * p->hf_reference / rate * PI_F / 180.0f, cot = cosf(angle) / sinf(angle);
    for (int i = 0; i < LOOPS; i++) {
        float ms = reverb3d_loop[i].shortest + p->density / 100.0f * (reverb3d_loop[i].longest - reverb3d_loop[i].shortest);
        r->loop_delay[i] = samples_in(khz, ms);
        // One trip loses `low` dB at the bottom and `high` dB at the top: a shelf between the two, level in the middle.
        float trip = (float)(r->loop_delay[i] + r->pass_delay[0][i] + r->pass_delay[1][i]);
        float low = -60.0f * trip / (p->decay * rate), high = low / p->hf_decay;
        float tilt = attenuation((high - low) / 40.0f), level = attenuation((high + low) / 40.0f) * 0.7071f;
        r->now[i] = level * (tilt * cot + 1.0f) / (cot + tilt);
        r->before[i] = level * (1.0f - tilt * cot) / (cot + tilt);
        r->pole[i] = (cot - tilt) / (cot + tilt);
    }
    reverb_set_slice(r);
}

static void reverb_drop(void *state) { reverb_free(state); }
static void reverb_state_run(void *state, const void *param, float *in[LANES], float *out[LANES], int channels, int frames) {
    (void)param, (void)channels;
    reverb_run(state, in, out, frames);
}

// ---- delay (type 3)
typedef struct { SndLine line[LANES]; unsigned delay; float low[LANES]; } Delay;

// The two channels that leak into each channel, for 4 and 6 channels; two channels leak into each other.
static const uint8_t delay_leak4[4][2] = {{1, 2}, {0, 3}, {0, 3}, {1, 2}};
static const uint8_t delay_leak6[6][2] = {{2, 4}, {2, 5}, {0, 1}, {3, 3}, {0, 5}, {1, 4}};

static void delay_check(const void *param) {
    const SndFxDelay *p = param;
    const unsigned khz = (p->rate >> 14) / 1000;
    if (!reverb_layout_ok(p->p.channels) || p->p.channels_max < p->p.channels || khz < 1 || khz > 192 || p->delay_max > 20000 ||
        p->delay > p->delay_max)
        rt_fatal("sound effect: delay parameters");
}

static void *delay_new(const void *param, int rev) {
    (void)rev;
    const SndFxDelay *p = param;
    Delay *d = fresh(sizeof *d);
    d->delay = samples_in((p->rate >> 14) / 1000, (float)p->delay);   // fixed from here on, as on the console
    if (!d->delay) d->delay = 1;
    for (int c = 0; c < p->p.channels; c++) snd_line_init(&d->line[c], d->delay);
    return d;
}

static void delay_drop(void *state) {
    Delay *d = state;
    for (int c = 0; c < LANES; c++) snd_line_free(&d->line[c]);
}

static void delay_run(void *state, const void *param, float *in[LANES], float *out[LANES], int channels, int frames) {
    Delay *d = state;
    const SndFxDelay *p = param;
    const float all = q14((int32_t)p->feedback), spread = q14((int32_t)p->spread), low = 0.95f * q14((int32_t)p->lowpass);
    const float own = (1.0f - spread) * all * 0.98f, leak = spread * all * 0.98f / (channels >= 4 ? 2.0f : 1.0f);
    const float in_gain = q14((int32_t)p->in_gain), dry = q14((int32_t)p->dry), wet = q14((int32_t)p->wet);
    float x[LANES][SND_LINE_BLOCK];
    for (int at = 0, n; at < frames; at += n) {
        n = (int)lower(lower(d->delay, SND_LINE_BLOCK), (unsigned)(frames - at));
        float *head[LANES];
        const float *old[LANES];
        for (int c = 0; c < channels; c++) {
            memcpy(x[c], in[c] + at, (size_t)n * sizeof(float));
            head[c] = snd_line_room(&d->line[c], (unsigned)n);
            old[c] = snd_line_ago(&d->line[c], d->delay);
        }
        for (int c = 0; c < channels; c++) {
            const int alone = channels == 1 || (channels == 6 && c == 3);
            const float mine = alone ? all : own;
            const uint8_t *from = channels == 4 ? delay_leak4[c] : delay_leak6[c];
            float *restrict h = head[c], *restrict o = out[c] + at;
            const float *restrict was = old[c];
            for (int i = 0; i < n; i++) h[i] = x[c][i] * in_gain + was[i] * mine;
            if (channels == 2) add_scaled(h, old[1 - c], leak, n);
            else if (!alone)
                for (int i = 0; i < n; i++) h[i] += (old[from[0]][i] + old[from[1]][i]) * leak;
            float z = d->low[c];
            for (int i = 0; i < n; i++) h[i] = z = low * z + h[i] * (1.0f - low);
            d->low[c] = z;
            for (int i = 0; i < n; i++) o[i] = x[c][i] * dry + was[i] * wet;
        }
        for (int c = 0; c < channels; c++) snd_line_wrote(&d->line[c], (unsigned)n);
    }
}

// ---- compressor (type 9)
typedef struct {
    float power, gain;                    // smoothed input power; smoothed gain
    float target, rate;                   // the gain it moves to and how fast, as of the last change
    float knee_power, slope, bend, out_gain;
    float power_max, gain_min, last[LANES];   // the meters
} Compressor;

static void compressor_check(const void *param) {
    const SndFxCompressor *p = param;
    if (!reverb_layout_ok(p->p.channels) || p->p.channels_max < p->p.channels || !isfinite(p->threshold) || !(p->ratio > 0) ||
        !isfinite(p->ratio) || !(p->detector >= 0 && p->detector <= 1) || !(p->attack >= 0 && p->attack <= 1) ||
        !(p->release >= 0 && p->release <= 1) || !isfinite(p->out_gain))
        rt_fatal("sound effect: compressor parameters");
}

static void *compressor_new(const void *param, int rev) {
    (void)param, (void)rev;
    Compressor *s = fresh(sizeof *s);
    s->gain = s->target = s->gain_min = 1;
    return s;
}

#define KNEE_DB 1.5f                      // half the width of the bend around the threshold
static void compressor_take(void *state, const void *param) {
    Compressor *s = state;
    const SndFxCompressor *p = param;
    s->slope = 1.0f / p->ratio - 1.0f;
    s->bend = s->slope / (4.0f * KNEE_DB);
    // Below this power the gain is 1 without asking for its decibels; a little lower than the knee, whose own test decides.
    s->knee_power = powf(10.0f, (p->threshold - KNEE_DB) / 10.0f) * 0.999f;
    s->out_gain = powf(10.0f, (p->out_gain + (p->makeup ? p->threshold * 0.5f * s->slope - 3.0f : 0)) / 20.0f);
    s->rate = p->attack;
}

static float compressor_gain(const Compressor *s, float threshold) {
    float power = at_least(s->power, 1e-10f);
    if (power < s->knee_power) return 1;
    float over = 10.0f * log10f(power) - threshold;
    if (over < -KNEE_DB) return 1;
    float db = over >= KNEE_DB ? s->slope * over : s->bend * (over + KNEE_DB) * (over + KNEE_DB);
    return powf(10.0f, db / 20.0f);
}

static void compressor_run(void *state, const void *param, float *in[LANES], float *out[LANES], int channels, int frames) {
    Compressor *s = state;
    const SndFxCompressor *p = param;
    if (p->reset_statistics) {
        s->gain_min = 1;
        s->power_max = 0;
        memset(s->last, 0, sizeof s->last);
    }
    float x[LANES] = {0};
    for (int i = 0; i < frames; i++) {
        float power = 0;
        for (int c = 0; c < channels; c++) {
            x[c] = in[c][i];
            power += x[c] * x[c];
        }
        power /= (float)channels;
        s->power += p->detector * (power - s->power);
        // The speed changes only when the gain has to move by more than 0.08; smaller moves go on as they were.
        float want = compressor_gain(s, p->threshold), step = s->target - want;
        if (step > 0.08f) s->rate = p->attack, s->target = want;
        else if (step < -0.08f) s->rate = p->release, s->target = want;
        else if (fabsf(s->gain - want) < 0.001f) s->target = want;
        s->gain += s->rate * (want - s->gain);
        float gain = s->gain * s->out_gain;
        for (int c = 0; c < channels; c++) out[c][i] = x[c] * s->gain * s->out_gain;
        if (gain < s->gain_min) s->gain_min = gain;
        if (power > s->power_max) s->power_max = power;
    }
    if (frames)
        for (int c = 0; c < channels; c++) s->last[c] = fabsf(x[c]);
}

static void compressor_answer(const void *state, uint8_t *out, unsigned size) {
    const Compressor *s = state;
    if (size < 8 + sizeof s->last) return;
    memcpy(out, &s->power_max, 4);
    memcpy(out + 4, &s->gain_min, 4);
    memcpy(out + 8, s->last, sizeof s->last);
}

// ---- limiter (type 7): each channel on its own, looking ahead by `delay` samples
typedef struct { SndLine line[LANES]; float level[LANES], gain[LANES], peak[LANES], gain_min[LANES]; } Limiter;

static void limiter_forget_meters(Limiter *s) {
    for (int c = 0; c < LANES; c++) s->peak[c] = 0, s->gain_min[c] = 1;
}

static void limiter_check(const void *param) {
    const SndFxLimiter *p = param;
    if (p->p.channels < 1 || p->p.channels > LANES || p->delay_max < 1 || p->delay_max > 192000 || p->delay < 1 ||
        p->delay > p->delay_max || !(p->attack >= 0 && p->attack <= 1) || !(p->release >= 0 && p->release <= 1))
        rt_fatal("sound effect: limiter parameters");
}

static void *limiter_new(const void *param, int rev) {
    (void)rev;
    const SndFxLimiter *p = param;
    Limiter *s = fresh(sizeof *s);
    for (int c = 0; c < p->p.channels; c++) snd_line_init(&s->line[c], (unsigned)p->delay_max);
    for (int c = 0; c < LANES; c++) s->gain[c] = 1;
    limiter_forget_meters(s);
    return s;
}

static void limiter_drop(void *state) {
    Limiter *s = state;
    for (int c = 0; c < LANES; c++) snd_line_free(&s->line[c]);
}

static void limiter_run(void *state, const void *param, float *in[LANES], float *out[LANES], int channels, int frames) {
    Limiter *s = state;
    const SndFxLimiter *p = param;
    const float to_full = 32768.0f / 32767.0f, from_full = 32767.0f / 32768.0f;   // full scale is the largest 16-bit sample
    for (int at = 0, n; at < frames; at += n) {
        n = (int)lower(lower((unsigned)p->delay, SND_LINE_BLOCK), (unsigned)(frames - at));
        for (int c = 0; c < channels; c++) {
            float *head = snd_line_room(&s->line[c], (unsigned)n), *o = out[c] + at;
            const float *old = snd_line_ago(&s->line[c], (unsigned)p->delay), *x = in[c] + at;
            float level = s->level[c], gain = s->gain[c], peak = s->peak[c], least = s->gain_min[c];
            for (int i = 0; i < n; i++) head[i] = x[i] * to_full * p->in_gain;
            for (int i = 0; i < n; i++) {
                float now = fabsf(head[i]);
                level += (now > level ? p->attack : p->release) * (now - level);
                float want = level > p->threshold ? p->threshold / level : 1.0f;
                gain += (gain > want ? p->attack : p->release) * (want - gain);
                o[i] = old[i] * gain * p->out_gain * from_full;
                peak = now > peak ? now : peak;
                least = gain < least ? gain : least;
            }
            s->level[c] = level;
            s->gain[c] = gain;
            if (p->statistics) s->peak[c] = peak, s->gain_min[c] = least;
            snd_line_wrote(&s->line[c], (unsigned)n);
        }
    }
}

static void limiter_answer(const void *state, uint8_t *out, unsigned size) {
    const Limiter *s = state;
    if (size < sizeof s->peak + sizeof s->gain_min) return;
    memcpy(out, s->peak, sizeof s->peak);
    memcpy(out + sizeof s->peak, s->gain_min, sizeof s->gain_min);
}

// ---- filter (type 6). Its parameters are brought to REV15's form when they arrive.
typedef struct { float z[LANES][2]; } FilterState;

static void filter_check(const void *param) {
    const SndFxFilter *p = param;
    if (p->channels < 1 || p->channels > LANES) rt_fatal("sound effect: filter channel count");
}

static void *filter_new(const void *param, int rev) {
    (void)param, (void)rev;
    return fresh(sizeof(FilterState));
}

static void filter_run(void *state, const void *param, float *in[LANES], float *out[LANES], int channels, int frames) {
    FilterState *s = state;
    const SndFxFilter *p = param;
    for (int c = 0; c < channels; c++) snd_filter(p->b, p->a, s->z[c], in[c], out[c], frames);
}

// ---- the types that run on a set of channels
typedef struct {
    size_t status, bytes;                 // where the parameters' status byte is; how many of their bytes the sound hangs on
    void (*check)(const void *param);     // before every new or changed set of parameters
    void *(*start)(const void *param, int rev);
    void (*take)(void *state, const void *param);      // new or changed parameters; may be NULL
    void (*run)(void *state, const void *param, float *in[LANES], float *out[LANES], int channels, int frames);
    void (*answer)(const void *state, uint8_t *out, unsigned size);
    void (*drop)(void *state);            // the state's lines, before the state itself is freed; may be NULL
} Kind;

static const Kind kinds[SND_FX_TYPES] = {
    [SND_FX_DELAY] = {offsetof(SndFxDelay, status), offsetof(SndFxDelay, status), delay_check, delay_new, NULL, delay_run, NULL, delay_drop},
    [SND_FX_REVERB] = {offsetof(SndFxReverb, status), offsetof(SndFxReverb, status), reverb_check, reverb_new, reverb_take,
                       reverb_state_run, NULL, reverb_drop},
    [SND_FX_REVERB3D] = {offsetof(SndFxReverb3d, status), offsetof(SndFxReverb3d, status), reverb3d_check, reverb3d_new, reverb3d_take,
                         reverb_state_run, NULL, reverb_drop},
    [SND_FX_FILTER] = {offsetof(SndFxFilter, status), offsetof(SndFxFilter, status), filter_check, filter_new, NULL, filter_run, NULL, NULL},
    [SND_FX_LIMITER] = {offsetof(SndFxLimiter, status), offsetof(SndFxLimiter, status), limiter_check, limiter_new, NULL,
                        limiter_run, limiter_answer, limiter_drop},
    [SND_FX_COMPRESSOR] = {offsetof(SndFxCompressor, status), offsetof(SndFxCompressor, statistics), compressor_check, compressor_new,
                           compressor_take, compressor_run, compressor_answer, NULL},
};
static const Kind *kind_of(int type) { return type < SND_FX_TYPES && kinds[type].run ? &kinds[type] : NULL; }

static int channels_of(int type, const uint8_t *param) {
    return type == SND_FX_FILTER ? ((const SndFxFilter *)param)->channels : ((const SndFxPorts *)param)->channels;
}

// Whether the state was built for other dimensions: the channels, the rate, or the length of its lines.
static int other_shape(int type, const uint8_t *a, const uint8_t *b) {
    if (type == SND_FX_REVERB3D) return ((const SndFxReverb3d *)a)->rate != ((const SndFxReverb3d *)b)->rate;
    if (channels_of(type, a) != channels_of(type, b)) return type != SND_FX_FILTER;
    if (type == SND_FX_DELAY)
        return ((const SndFxDelay *)a)->rate != ((const SndFxDelay *)b)->rate ||
               ((const SndFxDelay *)a)->delay_max != ((const SndFxDelay *)b)->delay_max;
    if (type == SND_FX_REVERB) return ((const SndFxReverb *)a)->khz != ((const SndFxReverb *)b)->khz;
    if (type == SND_FX_LIMITER) return ((const SndFxLimiter *)a)->delay_max != ((const SndFxLimiter *)b)->delay_max;
    return 0;
}

void snd_fx_drop(SndFx *fx) {
    if (!fx->state) return;
    const Kind *k = kind_of(fx->type);
    if (k && k->drop) k->drop(fx->state);
    free(fx->state);
    fx->state = NULL;
}

void snd_fx_update(SndFx *fx, const SndEffect *w, int rev) {
    _Alignas(8) uint8_t param[sizeof fx->param];
    memcpy(param, w->param, sizeof param);
    if (w->type == SND_FX_FILTER && rev < 15) {
        SndFxFilterQ14 q;
        SndFxFilter f = {0};
        memcpy(&q, w->param, sizeof q);
        memcpy(f.in, q.in, sizeof f.in);
        memcpy(f.out, q.out, sizeof f.out);
        for (int i = 0; i < 3; i++) f.b[i] = q14(q.b[i]);
        for (int i = 0; i < 2; i++) f.a[i] = q14(q.a[i]);
        f.channels = q.channels;
        f.status = q.status;
        memcpy(param, &f, sizeof f);
    }
    const Kind *k = kind_of(w->type);
    if (w->is_new || w->type != fx->type) snd_fx_drop(fx);
    if (k) {
        const int status = param[k->status];
        const int fresh_start = w->type != SND_FX_REVERB3D &&
                                (status == SND_FX_FRESH || (w->type == SND_FX_FILTER && status == SND_FX_CHANGED && rev < 6));
        if (fx->state && (fresh_start || other_shape(w->type, param, fx->param))) snd_fx_drop(fx);
        // Compared without the status: the game may repeat "changed" with the same numbers, which must not disturb the
        // sound.
        const size_t after = k->status + 1;
        if (!fx->state || memcmp(param, fx->param, k->status) ||
            (k->bytes > after && memcmp(param + after, fx->param + after, k->bytes - after)))
            fx->waiting = 1;
    }
    fx->type = w->type;
    fx->enabled = w->enabled;
    fx->mix = w->mix;
    fx->order = w->order;
    memcpy(fx->param, param, sizeof param);
    // The meters are cleared at once, also while the limiter is off: the answer to this very update shows them.
    if (fx->state && fx->type == SND_FX_LIMITER && ((const SndFxLimiter *)param)->reset_statistics) limiter_forget_meters(fx->state);
}

void snd_fx_answer(const SndFx *fx, void *out, unsigned size) {
    const Kind *k = kind_of(fx->type);
    if (k && k->answer && fx->state) k->answer(fx->state, out, size);
}

// ---- running a slot
static float *bus_buffer(const SndBus *bus, unsigned index) {
    if (index >= (unsigned)bus->buffers) rt_fatal("sound effect: mix buffer %u of %d", index, bus->buffers);
    return bus->samples + (size_t)index * (size_t)bus->frame;
}

// From REV11 on the game numbers six channels front, centre, bass, back; the effects count front, back, centre, bass.
// The delay is the other way round: its own order changed with REV11.
static int port(int type, int rev, int channels, int c) {
    static const uint8_t swapped[LANES] = {0, 1, 4, 5, 2, 3};
    const int swap = type == SND_FX_DELAY ? rev < 11 : (type == SND_FX_REVERB || type == SND_FX_REVERB3D) && rev >= 11;
    return channels == 6 && swap ? swapped[c] : c;
}

static void run_kind(SndFx *fx, const Kind *k, const SndBus *bus, int rev) {
    const int channels = channels_of(fx->type, fx->param);
    if (channels < 1 || channels > LANES) {
        if (fx->enabled) rt_fatal("sound effect: %d channels in effect type %d", channels, fx->type);
        return;
    }
    float *in[LANES] = {0}, *out[LANES] = {0};
    for (int c = 0; c < channels; c++) {
        const int at = port(fx->type, rev, channels, c);
        in[c] = bus_buffer(bus, fx->param[at]);
        out[c] = bus_buffer(bus, fx->param[LANES + at]);
    }
    if (!fx->enabled) {
        for (int c = 0; c < channels; c++)
            if (in[c] != out[c]) memcpy(out[c], in[c], (size_t)bus->frame * sizeof(float));
        return;
    }
    if (fx->waiting) {
        k->check(fx->param);
        if (!fx->state) fx->state = k->start(fx->param, rev);
        if (k->take) k->take(fx->state, fx->param);
        fx->waiting = 0;
    }
    k->run(fx->state, fx->param, in, out, channels, bus->frame);
}

static void run_mix(const SndFx *fx, const SndBus *bus) {
    const SndFxMix *p = (const SndFxMix *)fx->param;
    if (!fx->enabled) return;
    if (p->count > 24) rt_fatal("sound effect: %u buffers in a buffer mix", p->count);
    for (unsigned c = 0; c < p->count; c++) {
        const float *in = bus_buffer(bus, p->in[c]);
        float *out = bus_buffer(bus, p->out[c]);
        const float gain = 32768.0f * p->gain[c];
        for (int i = 0; i < bus->frame; i++) out[i] += ceilf(in[i] * gain) / 32768.0f;   // whole 16-bit steps, as the console
    }
}

// ---- samples to and from the game's own effect code (types 2 and 8)
static int32_t to_int(float v) {
    double d = (double)v * 32768.0;
    return d != d ? 0 : d >= 2147483647.0 ? INT32_MAX : d <= -2147483648.0 ? INT32_MIN : (int32_t)d;
}

static SndFxRing *ring_at(uint64_t address, uint32_t capacity) {
    return ipc_guest(address, sizeof(SndFxRing) + (uint64_t)capacity * 4);
}

// One channel's block starts `skip` samples behind the ring's cursor. A cursor outside the ring leaves the ring alone.
static int ring_ok(uint32_t cursor, uint32_t skip, uint32_t capacity) { return (uint64_t)cursor + skip <= capacity; }

// The buffer goes into the ring as 32-bit samples and keeps what they can hold, so that the game's code and the mix agree.
static void ring_send(SndFxRing *ring, uint32_t capacity, uint32_t cursor, uint32_t skip, float *buf, int n) {
    const int ok = ring_ok(cursor, skip, capacity);
    uint32_t at = ok ? (cursor + skip) % capacity : 0;
    for (int i = 0; i < n; i++) {
        int32_t v = to_int(buf[i]);
        buf[i] = (float)v / 32768.0f;
        if (!ok) continue;
        ring->samples[at] = v;
        if (++at == capacity) at = 0;
    }
}

static void ring_receive(const SndFxRing *ring, uint32_t capacity, uint32_t cursor, uint32_t skip, float *buf, int n) {
    if (!ring_ok(cursor, skip, capacity)) {
        memset(buf, 0, (size_t)n * sizeof *buf);
        return;
    }
    uint32_t at = (cursor + skip) % capacity;
    for (int i = 0; i < n; i++) {
        buf[i] = (float)ring->samples[at] / 32768.0f;
        if (++at == capacity) at = 0;
    }
}

static void run_aux(const SndFx *fx, const SndBus *bus) {
    SndFxAux p;
    memcpy(&p, fx->param, sizeof p);
    if (!p.send || !p.back || !p.capacity || !p.channels) return;
    if (p.channels > 24 || p.capacity > 16u << 20) rt_fatal("sound effect: auxiliary ring of %u channels, %u samples", p.channels, p.capacity);
    SndFxRing *send = ring_at(p.send, p.capacity), *back = ring_at(p.back, p.capacity);
    const uint32_t frame = (uint32_t)bus->frame, last = (p.channels - 1) * frame, to = send->dsp[SND_RING_WRITE], from = back->dsp[SND_RING_READ];
    for (unsigned c = 0; c < p.channels; c++) {
        float *in = bus_buffer(bus, p.in[c]), *out = bus_buffer(bus, p.out[c]);
        if (!fx->enabled) {
            if (in != out) memcpy(out, in, frame * sizeof(float));
            continue;
        }
        ring_send(send, p.capacity, to, c * frame, in, bus->frame);
        ring_receive(back, p.capacity, from, c * frame, out, bus->frame);
    }
    if (fx->enabled) {
        if (ring_ok(to, last, p.capacity)) send->dsp[SND_RING_WRITE] = (to + last + frame) % p.capacity;
        if (ring_ok(from, last, p.capacity)) back->dsp[SND_RING_READ] = (from + last + frame) % p.capacity;
        return;
    }
    SndFxRing *both[2] = {send, back};
    for (int i = 0; i < 2; i++) both[i]->dsp[SND_RING_READ] = both[i]->dsp[SND_RING_WRITE] = both[i]->dsp[SND_RING_TOTAL] = 0;
}

// The game reads these counters against its own; one that would overtake the game's by a whole turn stops just short of it.
static void ring_count(SndFxRing *ring, int word, uint32_t n) {
    const uint32_t game = ring->cpu[word], ahead = ring->dsp[word] - game;
    ring->dsp[word] = ahead + n < ahead ? game - 1 : ring->dsp[word] + n;
}

static void run_capture(const SndFx *fx, const SndBus *bus) {
    SndFxAux p;
    memcpy(&p, fx->param, sizeof p);
    if (!p.send || !p.capacity || !p.channels) return;
    if (p.channels > 24 || p.capacity > 16u << 20) rt_fatal("sound effect: capture ring of %u channels, %u samples", p.channels, p.capacity);
    SndFxRing *ring = ring_at(p.send, p.capacity);
    if (!fx->enabled) {
        ring->dsp[SND_RING_READ] = ring->dsp[SND_RING_WRITE] = ring->dsp[SND_RING_TOTAL] = 0;
        return;
    }
    const uint32_t frame = (uint32_t)bus->frame, last = (p.channels - 1) * frame, to = ring->dsp[SND_RING_WRITE];
    for (unsigned c = 0; c < p.channels; c++) ring_send(ring, p.capacity, to, c * frame, bus_buffer(bus, p.in[c]), bus->frame);
    if (!ring_ok(to, last, p.capacity)) return;
    if (ring->dsp[SND_RING_TOTAL] - ring->cpu[SND_RING_TOTAL] >= p.capacity) ring_count(ring, SND_RING_LOST, last + frame);
    ring->dsp[SND_RING_WRITE] = (to + last + frame) % p.capacity;
    ring_count(ring, SND_RING_TOTAL, last + frame);
}

void snd_fx_run(SndFx *fx, const SndBus *bus, int rev) {
    const Kind *k = kind_of(fx->type);
    if (k) run_kind(fx, k, bus, rev);
    else if (fx->type == SND_FX_MIX) run_mix(fx, bus);
    else if (fx->type == SND_FX_AUX) run_aux(fx, bus);
    else if (fx->type == SND_FX_CAPTURE) run_capture(fx, bus);
    else if (fx->enabled) {
        static uint32_t told;             // one line per type that no game was seen to use
        const uint32_t bit = fx->type < 32 ? 1u << fx->type : 0;
        if (bit & ~told) rt_log("audio: effect type %u not implemented", fx->type);
        told |= bit;
    }
}
