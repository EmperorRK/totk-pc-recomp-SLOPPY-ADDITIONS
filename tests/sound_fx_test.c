// The effects of the sound renderer. The reverbs, the delay and the compressor are held to the levels the console's
// tables gave (`levels`, measured once), the others to sums worked out here.
#include "services_check.h"
#include "snd_fx.h"
#include "sound_fx_cases.h"

void *ipc_guest(uint64_t address, uint64_t size) { (void)size; return (void *)(uintptr_t)address; }

enum { FRAME = 240, ROWS = 12 };
static float samples[ROWS * FRAME];
static const SndBus bus = {samples, ROWS, FRAME};

// Sum of |sample| of every output, channel c counted c + 1 times, over six stretches of 40 frames.
static const double levels[CASES][6] = {
    {36796.32, 6979.627, 1575.682, 409.7096, 84.39952, 21.76311},
    {5532.245, 2685.575, 1245.06, 598.2593, 295.985, 135.3177},
    {37790.34, 32199.13, 20127.5, 12613.64, 7917.369, 4945.277},
    {1680.295, 1216.876, 657.1049, 492.2634, 389.8051, 198.8407},
    {31240.79, 27062.97, 20056.16, 16549.33, 12249.08, 9298.642},
    {3503.208, 578.4351, 145.8132, 37.51538, 8.222948, 1.526067},
    {13878.97, 6358.837, 3315.536, 1594.666, 797.931, 382.6544},
    {1319.705, 540.7884, 423.3071, 284.2757, 132.1432, 84.0539},
    {37699.58, 19344.25, 14974.94, 10788.94, 8001.834, 5575.008},
    {6947.882, 3520.547, 2866.159, 1854.925, 1344.311, 982.8584},
    {11423.86, 1691.209, 284.1644, 53.49789, 10.15755, 1.928682},
    {790.0723, 466.9792, 456.8603, 205.9109, 156.6841, 90.31483},
    {4898.682, 11421.18, 5362.535, 3237.37, 2155.591, 1498.873},
    {700.9859, 1652.359, 0, 1154.922, 797.0018, 0},
    {10183.86, 10156.34, 10152.3, 10185.91, 10156.96, 10153.02},
    {2382.909, 2380.322, 2372.541, 2383.452, 2380.072, 2372.054},
};
static void test_levels(void) {
    for (int k = 0; k < CASES; k++) {
        SndEffect e;
        SndFx fx = {0};
        const int channels = fx_case(k, &e);
        double sum[6] = {0};
        for (int f = 0; f < 240; f++) {
            fx_input(k, f, samples);
            snd_fx_update(&fx, &e, 10);
            fx_after(&e);
            snd_fx_run(&fx, &bus, 10);
            for (int i = 0; i < channels * FRAME; i++) sum[f / 40] += fabs(samples[6 * FRAME + i]) * (1 + i / FRAME);
        }
        for (int i = 0; i < 6; i++) CHECK(fabs(sum[i] - levels[k][i]) <= 1e-4 * levels[k][i] + 1e-3, "case %d, stretch %d: %.7g, wanted %.7g", k, i, sum[i], levels[k][i]);
        snd_fx_drop(&fx);
        SAME(fx.state != NULL, 0);
    }
}

// A small change to a running reverb or delay changes what still sounds by as little: nothing is torn or started over.
static void test_change_is_smooth(void) {
    static float want[60 * FRAME];
    for (int k = 1; k <= 12; k += k == 1 ? 5 : 6) {   // a reverb, a 3D reverb, a delay
        float most = 0, apart = 0;
        for (int changed = 0; changed < 2; changed++) {
            SndEffect e;
            SndFx fx = {0};
            fx_case(k, &e);
            for (int f = 0; f < 60; f++) {
                fx_input(k, f, samples);
                if (f == 8 && changed) {
                    if (e.type == SND_FX_REVERB) ((SndFxReverb *)e.param)->wet -= 20, ((SndFxReverb *)e.param)->status = SND_FX_CHANGED;
                    else if (e.type == SND_FX_DELAY) ((SndFxDelay *)e.param)->wet -= 20, ((SndFxDelay *)e.param)->status = SND_FX_CHANGED;
                    else ((SndFxReverb3d *)e.param)->room -= 1, ((SndFxReverb3d *)e.param)->status = SND_FX_CHANGED;
                }
                snd_fx_update(&fx, &e, 10);
                fx_after(&e);
                snd_fx_run(&fx, &bus, 10);
                for (int i = 0; i < FRAME; i++) {
                    const float now = samples[6 * FRAME + i];
                    if (!changed) want[f * FRAME + i] = now;
                    else if (f >= 8) most = fmaxf(most, fabsf(now)), apart = fmaxf(apart, fabsf(now - want[f * FRAME + i]));
                }
            }
            snd_fx_drop(&fx);
        }
        CHECK(most > 0.001f && apart > 0 && apart < 0.01f * most, "case %d: %g apart of %g", k, apart, most);
    }
}

// In REV11's order of six channels centre and bass come before the back pair; two effects in the two orders sound the same.
static void test_channel_order(void) {
    static const uint8_t order[6] = {0, 1, 4, 5, 2, 3};   // row of the game's REV11 channel c
    for (int k = 0; k < 2; k++) {
        float want[6 * FRAME];
        for (int rev = 10; rev <= 11; rev++) {
            SndEffect e;
            SndFx fx = {0};
            fx_case(k ? 8 : 0, &e);
            SndFxPorts *p = (SndFxPorts *)e.param;
            p->channels = p->channels_max = 6;
            for (int c = 0; c < 6; c++) {
                const int at = rev == 11 ? order[c] : c;
                p->in[c] = (uint8_t)at, p->out[c] = (uint8_t)(6 + at);
            }
            // REV10 counts front, back, centre, bass; the port c of REV11 holds what REV10 has at order[c].
            for (int f = 0; f < 20; f++) {
                fx_input(0, f, samples);
                snd_fx_update(&fx, &e, rev);
                fx_after(&e);
                snd_fx_run(&fx, &bus, rev);
            }
            snd_fx_drop(&fx);
            if (rev == 10) memcpy(want, samples + 6 * FRAME, sizeof want);
            else CHECK(!memcmp(want, samples + 6 * FRAME, sizeof want), "effect %d", k);
        }
    }
}

static void test_mix(void) {
    SndEffect e = {.type = SND_FX_MIX, .is_new = 1, .enabled = 1};
    SndFxMix *p = (SndFxMix *)e.param;
    p->count = 2;
    p->in[0] = 0, p->out[0] = 3, p->gain[0] = 0.5f;
    p->in[1] = 1, p->out[1] = 3, p->gain[1] = -1;
    SndFx fx = {0};
    snd_fx_update(&fx, &e, 11);
    for (int i = 0; i < FRAME; i++) samples[i] = 0.25f, samples[FRAME + i] = 0.125f, samples[3 * FRAME + i] = 1;
    samples[1] = 1.0f / 65536;            // a quarter of a 16-bit step after the gain: rounded up to a whole one
    snd_fx_run(&fx, &bus, 11);
    NEAR(samples[3 * FRAME], 1.0, 0);
    NEAR(samples[3 * FRAME + 1], 1 + 1 / 32768.0 - 0.125, 1e-7);
    fx.enabled = 0;
    snd_fx_run(&fx, &bus, 11);
    NEAR(samples[3 * FRAME], 1.0, 0);
    p->out[0] = ROWS;                     // a buffer that does not exist
    p->count = 1, e.enabled = 1;
    snd_fx_update(&fx, &e, 11);
    CHECK(FATAL(snd_fx_run(&fx, &bus, 11)), "a mix into buffer %d", ROWS);
}

static union { SndFxRing ring; int32_t room[32 + 1000]; } sent, back;
static void test_aux(void) {
    enum { ROOM = 960 };
    SndEffect e = {.type = SND_FX_AUX, .is_new = 1, .enabled = 1};
    SndFxAux *p = (SndFxAux *)e.param;
    p->in[0] = 0, p->in[1] = 1, p->out[0] = 2, p->out[1] = 3;
    p->channels = 2, p->capacity = ROOM, p->send = (uintptr_t)&sent, p->back = (uintptr_t)&back;
    SndFx fx = {0};
    snd_fx_update(&fx, &e, 11);
    for (int i = 0; i < ROOM; i++) back.ring.samples[i] = i;
    for (int f = 0; f < 3; f++) {         // the third frame starts at the front again
        for (int i = 0; i < 2 * FRAME; i++) samples[i] = (float)(f * 480 + i) / 32768 + 0.3f / 32768;
        snd_fx_run(&fx, &bus, 11);
        SAME(sent.ring.dsp[SND_RING_WRITE], (f + 1) * 480 % ROOM);
        SAME(back.ring.dsp[SND_RING_READ], (f + 1) * 480 % ROOM);
        for (int i = 0; i < 480; i++) {
            const int at = (f * 480 + i) % ROOM;
            CHECK(sent.ring.samples[at] == f * 480 + i, "sent %d: %d", at, sent.ring.samples[at]);
            CHECK(samples[2 * FRAME + i] == (float)at / 32768, "back %d", at);
            CHECK(samples[i] == (float)(f * 480 + i) / 32768, "the buffer keeps what the ring holds");
        }
    }
    samples[0] = 1e9f, samples[1] = -1e9f, samples[2] = NAN;
    const uint32_t at = sent.ring.dsp[SND_RING_WRITE];
    snd_fx_run(&fx, &bus, 11);
    SAME(sent.ring.samples[at], INT32_MAX);
    SAME(sent.ring.samples[at + 1], INT32_MIN);
    SAME(sent.ring.samples[at + 2], 0);
    sent.ring.dsp[SND_RING_WRITE] = ROOM + 5;   // a cursor outside is left alone and nothing is written past the end
    snd_fx_run(&fx, &bus, 11);
    SAME(sent.ring.dsp[SND_RING_WRITE], ROOM + 5);
    e.enabled = e.is_new = 0;
    snd_fx_update(&fx, &e, 11);
    samples[0] = 0.75f;
    snd_fx_run(&fx, &bus, 11);
    SAME(sent.ring.dsp[SND_RING_WRITE] | back.ring.dsp[SND_RING_READ], 0);
    NEAR(samples[2 * FRAME], 0.75, 0);
}

static void test_capture(void) {
    memset(&sent, 0, sizeof sent);
    SndEffect e = {.type = SND_FX_CAPTURE, .is_new = 1, .enabled = 1};
    SndFxAux *p = (SndFxAux *)e.param;
    p->channels = 1, p->capacity = 480, p->send = (uintptr_t)&sent;
    SndFx fx = {0};
    snd_fx_update(&fx, &e, 11);
    for (int f = 0; f < 5; f++) {
        if (f == 4) sent.ring.cpu[SND_RING_TOTAL] = 960;   // the game caught up
        for (int i = 0; i < FRAME; i++) samples[i] = (float)(f + 1) / 256;
        snd_fx_run(&fx, &bus, 11);
        SAME(sent.ring.dsp[SND_RING_WRITE], (f + 1) * FRAME % 480);
        SAME(sent.ring.dsp[SND_RING_TOTAL], (f + 1) * FRAME);
        SAME(sent.ring.dsp[SND_RING_LOST], f < 2 ? 0 : f < 4 ? (f - 1) * FRAME : 2 * FRAME);
        SAME(sent.ring.samples[f % 2 * FRAME + 7], (f + 1) * 128);
    }
}

static void test_filter(void) {
    float z[2] = {0};
    const float b[3] = {0.5f, 0.25f, -0.125f}, a[2] = {0.9f, -0.2f};
    double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    for (int at = 0; at < 480;) {
        const int n = 1 + (int)(random_bits() % 50);
        float in[50], out[50];
        for (int i = 0; i < n; i++) in[i] = random_float(-1, 1);
        snd_filter(b, a, z, in, out, n);
        for (int i = 0; i < n; i++) {
            const double y = b[0] * in[i] + b[1] * x1 + b[2] * x2 + a[0] * y1 + a[1] * y2;
            x2 = x1, x1 = in[i], y2 = y1, y1 = y;
            NEAR(out[i], y, 1e-5);
        }
        at += n;
    }
    // As an effect: 16-bit numbers before REV15, floats from then on.
    float first[FRAME];
    for (int rev = 14; rev <= 15; rev++) {
        SndEffect e = {.type = SND_FX_FILTER, .is_new = 1, .enabled = 1};
        const SndFxFilterQ14 q = {.in = {0}, .out = {4}, .b = {8192, 4096, -2048}, .a = {12000, -3000}, .channels = 1};
        const SndFxFilter f = {.in = {0}, .out = {4}, .b = {0.5f, 0.25f, -0.125f}, .a = {12000 / 16384.0f, -3000 / 16384.0f}, .channels = 1};
        if (rev == 14) memcpy(e.param, &q, sizeof q);
        else memcpy(e.param, &f, sizeof f);
        SndFx fx = {0};
        snd_fx_update(&fx, &e, rev);
        for (int i = 0; i < FRAME; i++) samples[i] = i == 0;
        snd_fx_run(&fx, &bus, rev);
        NEAR(samples[4 * FRAME], 0.5, 0);
        NEAR(samples[4 * FRAME + 1], 0.25 + 0.5 * 12000 / 16384, 1e-7);
        if (rev == 14) memcpy(first, samples + 4 * FRAME, sizeof first);
        else CHECK(!memcmp(first, samples + 4 * FRAME, sizeof first), "the two forms differ");
        snd_fx_drop(&fx);
    }
}

static void test_limiter(void) {
    SndEffect e = {.type = SND_FX_LIMITER, .is_new = 1, .enabled = 1};
    SndFxLimiter *p = (SndFxLimiter *)e.param;
    *p = (SndFxLimiter){.p = {.in = {0}, .out = {5}, .channels_max = 1, .channels = 1}, .rate = 48000, .attack = 0.05f, .release = 0.001f,
                        .threshold = 0.5f, .in_gain = 2, .out_gain = 0.5f, .delay = 70, .delay_max = 100, .statistics = 1};
    SndFx fx = {0};
    snd_fx_update(&fx, &e, 11);
    float now[12];
    double level = 0, gain = 1, peak = 0, least = 1, in[4 * FRAME];
    for (int f = 0; f < 4; f++) {
        for (int i = 0; i < FRAME; i++) in[f * FRAME + i] = samples[i] = random_float(-1, 1) * (f == 1 ? 1.0f : 0.1f);
        snd_fx_run(&fx, &bus, 11);
        for (int i = 0; i < FRAME; i++) {
            const double x = fabs(in[f * FRAME + i]) * 2 * 32768 / 32767;
            level += (x > level ? 0.05 : 0.001) * (x - level);
            const double want = level > 0.5 ? 0.5 / level : 1;
            gain += (gain > want ? 0.05 : 0.001) * (want - gain);
            peak = x > peak ? x : peak, least = gain < least ? gain : least;
            const int t = f * FRAME + i - 70;
            NEAR(samples[5 * FRAME + i], t < 0 ? 0 : in[t] * 2 * gain * 0.5, 2e-5);
        }
    }
    snd_fx_answer(&fx, now, sizeof now);
    NEAR(now[0], peak, 1e-5);
    NEAR(now[6], least, 1e-4);
    p->reset_statistics = 1, p->status = SND_FX_SAME, e.is_new = 0, e.enabled = 0;
    snd_fx_update(&fx, &e, 11);
    snd_fx_answer(&fx, now, sizeof now);
    NEAR(now[0], 0, 0);
    NEAR(now[6], 1, 0);
    snd_fx_drop(&fx);
}

static void test_off_and_refused(void) {
    for (int k = 0; k < CASES; k += 3) {
        SndEffect e;
        SndFx fx = {0};
        fx_case(k, &e);
        e.enabled = 0;
        fx_input(k, 1, samples);
        snd_fx_update(&fx, &e, 10);
        snd_fx_run(&fx, &bus, 10);        // off: the inputs pass
        CHECK(!memcmp(samples, samples + 6 * FRAME, FRAME * sizeof(float)), "case %d off", k);
        e.enabled = 1;
        ((SndFxPorts *)e.param)->channels = 5;
        snd_fx_update(&fx, &e, 10);
        CHECK(FATAL(snd_fx_run(&fx, &bus, 10)), "case %d with 5 channels", k);
        snd_fx_drop(&fx);
    }
    SndEffect e;
    SndFx fx = {0};
    fx_case(14, &e);
    ((SndFxCompressor *)e.param)->threshold = NAN;
    snd_fx_update(&fx, &e, 10);
    CHECK(FATAL(snd_fx_run(&fx, &bus, 10)), "a threshold that is no number");
}

int main(void) {
    test_levels();
    test_change_is_smooth();
    test_channel_order();
    test_mix();
    test_aux();
    test_capture();
    test_filter();
    test_limiter();
    test_off_and_refused();
    DONE("sound_fx");
}
