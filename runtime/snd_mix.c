// The mix graph of the sound renderer.
//
// The game describes a graph: voices play into mixes, a mix plays into another mix, either straight or through a
// splitter with several destinations, and mix 0 is the end. The order in which the mixes are worked off follows from the
// graph alone (order_mixes): a mix comes after everything that plays into it. It is found again whenever the game changes
// the routing, not every frame.
#include "snd_mix.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "ipc.h"
#include "snd_fx.h"
#include "snd_volume.h"

enum { GAINS = 24, MIXES_MAX = 256, BUFFERS_MAX = 512 };

typedef struct {
    float gain[GAINS];
    int32_t mix;
    uint8_t used;
    SndFilter filter[2];
    float z[2][2];
} SplitDest;
typedef struct { uint32_t count; uint32_t *dest; } Splitter;
typedef struct { uint64_t address; uint32_t size, at, before, answered; } RingSink;   // write offsets: now, last frame, two frames ago

struct SndMixer {
    SndOpen open;
    int mixes, rev, frame;
    float *samples;                       // open.mix_buffers rows of a frame
    SndMix *mix;
    int *first;                           // each mix's first buffer
    int *order, ordered, stale;           // submixes in working order; stale: the routing changed since
    SndChannelGains *channel;
    Splitter *splitter;
    SplitDest *dest;
    SndFx *fx;
    int *fx_order, fx_used;               // the slots in use by mix and then by the game's order
    SndSink *sink;
    RingSink *ring;
    int told_no_sink, told_channels, told_sink;
    SndVoiceRoom room;
    float voice[SND_CHANNELS][SND_FRAME_MAX], filtered[SND_FRAME_MAX];
};

static void *table(int n, size_t bytes) {
    void *p = calloc(n > 0 ? (size_t)n : 1, bytes);
    if (!p) rt_fatal("sound mixer: out of memory");
    return p;
}

SndMixer *snd_mix_new(const SndOpen *open) {
    if (open->frame_samples < 1 || open->frame_samples > SND_FRAME_MAX || open->mix_buffers < 1 || open->mix_buffers > BUFFERS_MAX ||
        open->submixes < 0 || open->submixes >= MIXES_MAX || open->splitters < 0 || open->splitter_dests < 0)
        rt_fatal("sound mixer: %d samples a frame, %d mix buffers, %d submixes, splitters %d/%d", open->frame_samples,
                 open->mix_buffers, open->submixes, open->splitters, open->splitter_dests);
    SndMixer *m = table(1, sizeof *m);
    m->open = *open;
    m->frame = open->frame_samples;
    m->mixes = open->submixes + 1;
    m->stale = 1;
    m->samples = table(open->mix_buffers * m->frame, sizeof *m->samples);
    m->mix = table(m->mixes, sizeof *m->mix);
    m->first = table(m->mixes, sizeof *m->first);
    m->order = table(m->mixes, sizeof *m->order);
    m->channel = table(open->voices * SND_CHANNELS, sizeof *m->channel);
    m->splitter = table(open->splitters, sizeof *m->splitter);
    m->dest = table(open->splitter_dests, sizeof *m->dest);
    m->fx = table(open->effects, sizeof *m->fx);
    m->fx_order = table(open->effects, sizeof *m->fx_order);
    m->sink = table(open->sinks, sizeof *m->sink);
    m->ring = table(open->sinks, sizeof *m->ring);
    return m;
}

void snd_mix_free(SndMixer *m) {
    if (!m) return;
    for (int i = 0; i < m->open.effects; i++) snd_fx_drop(&m->fx[i]);
    for (int i = 0; i < m->open.splitters; i++) free(m->splitter[i].dest);
    void *all[] = {m->samples, m->mix, m->first, m->order, m->channel, m->splitter, m->dest, m->fx, m->fx_order, m->sink, m->ring, m};
    for (size_t i = 0; i < sizeof all / sizeof *all; i++) free(all[i]);
}

// ---- sections of an update
void snd_mix_take_channels(SndMixer *m, const uint8_t *p, uint32_t bytes) {
    for (uint32_t i = 0; i < bytes / sizeof(SndChannelGains); i++) {
        SndChannelGains g;
        memcpy(&g, p + i * sizeof g, sizeof g);
        if (g.id >= (uint32_t)m->open.voices * SND_CHANNELS) rt_fatal("sound mixer: voice channel %u of %d", g.id, m->open.voices * SND_CHANNELS);
        m->channel[g.id] = g;
    }
}

void snd_mix_take_effects(SndMixer *m, const uint8_t *p, int rev) {
    m->fx_used = 0;
    m->rev = rev;
    for (int i = 0; i < m->open.effects; i++) {
        SndEffect e;
        memcpy(&e, p + (size_t)i * sizeof e, sizeof e);
        SndFx *fx = &m->fx[i];
        snd_fx_update(fx, &e, rev);
        if (!fx->type) continue;
        int k = m->fx_used++;             // effects of equal order keep the order of their slots
        for (; k > 0; k--) {
            const SndFx *o = &m->fx[m->fx_order[k - 1]];
            if (o->mix < fx->mix || (o->mix == fx->mix && o->order <= fx->order)) break;
            m->fx_order[k] = m->fx_order[k - 1];
        }
        m->fx_order[k] = i;
    }
}

typedef struct { const uint8_t *p; uint32_t left; } Bytes;
static void need(Bytes *b, void *out, uint32_t n, const char *what) {
    if (b->left < n) rt_fatal("sound mixer: the splitter section ends inside %s", what);
    if (out) memcpy(out, b->p, n);
    b->p += n;
    b->left -= n;
}

static void take_splitter(SndMixer *m, Bytes *b) {
    uint32_t head[SND_SPLIT_INFO_BYTES / 4];   // magic, id, rate, destination count
    need(b, head, sizeof head, "a splitter");
    if (head[0] != SND_SPLIT_INFO || head[1] >= (uint32_t)m->open.splitters || head[3] > (uint32_t)m->open.splitter_dests)
        rt_fatal("sound mixer: splitter %#x, id %u of %d, %u destinations of %d", head[0], head[1], m->open.splitters, head[3], m->open.splitter_dests);
    Splitter *s = &m->splitter[head[1]];
    if (s->count != head[3]) {
        free(s->dest);
        s->dest = table((int)head[3], sizeof *s->dest);
        s->count = head[3];
    }
    need(b, s->dest, 4 * s->count, "a splitter's destinations");
    need(b, NULL, SND_SPLIT_INFO_TAIL, "a splitter's destinations");
    for (uint32_t i = 0; i < s->count; i++)
        if (s->dest[i] >= (uint32_t)m->open.splitter_dests) rt_fatal("sound mixer: splitter destination %u of %d", s->dest[i], m->open.splitter_dests);
}

static void take_dest(SndMixer *m, Bytes *b, int rev) {
    struct { uint32_t magic, id; float gain[GAINS]; int32_t mix; } head;
    need(b, &head, sizeof head, "a destination");
    if (head.magic != SND_SPLIT_DEST || head.id >= (uint32_t)m->open.splitter_dests)
        rt_fatal("sound mixer: splitter destination %#x, id %u of %d", head.magic, head.id, m->open.splitter_dests);
    SndFilter filter[2] = {0};
    for (int f = 0; f < 2 && rev >= 12; f++) {
        SndFilterQ14 q;
        if (rev >= 15) need(b, &filter[f], sizeof filter[f], "a destination's filters");
        else need(b, &q, sizeof q, "a destination's filters"), filter[f] = snd_filter_from_q14(&q);
    }
    uint8_t used[4], rest[8];
    need(b, used, sizeof used, "a destination");
    if (rev >= 12) need(b, rest, sizeof rest, "a destination");
    SplitDest *d = &m->dest[head.id];
    for (int f = 0; f < 2; f++) {
        for (int i = 0; i < 5 && filter[f].on; i++)
            if (!isfinite(i < 3 ? filter[f].b[i] : filter[f].a[i - 3])) rt_fatal("sound mixer: a splitter filter is not a number");
        if (!filter[f].on || !d->filter[f].on || !used[0]) memset(d->z[f], 0, sizeof d->z[f]);
        d->filter[f] = filter[f];
    }
    memcpy(d->gain, head.gain, sizeof d->gain);
    d->mix = head.mix;
    d->used = used[0];
}

void snd_mix_take_splitters(SndMixer *m, const uint8_t *p, uint32_t bytes, int rev) {
    if (!bytes) return;                   // nothing about splitters in this update
    Bytes b = {p, bytes};
    uint32_t head[SND_SPLIT_HEAD_BYTES / 4];   // magic, splitters, destinations
    need(&b, head, sizeof head, "its header");
    if (head[0] != SND_SPLIT_HEAD) rt_fatal("sound mixer: splitter section %#x", head[0]);
    for (uint32_t i = 0; i < head[1]; i++) take_splitter(m, &b);
    for (uint32_t i = 0; i < head[2]; i++) take_dest(m, &b, rev);
    // The game pads the section to 16 bytes without clearing the padding.
    if (b.left >= 16) rt_fatal("sound mixer: %u of %u splitter bytes left after %u splitters and %u destinations", b.left, bytes, head[1], head[2]);
    m->stale = 1;
}

static void take_mix(SndMixer *m, const uint8_t *p, int id) {
    SndMix x;
    memcpy(&x, p, sizeof x);
    if (id < 0) id = x.id;
    if (id < 0 || id >= m->mixes) rt_fatal("sound mixer: mix %d of %d", id, m->mixes);
    if (x.in_use && (x.buffers < 0 || x.buffers > m->open.mix_buffers)) rt_fatal("sound mixer: mix %d of %d buffers", id, x.buffers);
    m->mix[id] = x;
    m->stale = 1;
}

// All mixes in id order, or only the changed ones behind a header of their own.
void snd_mix_take_mixes(SndMixer *m, const uint8_t *p, uint32_t bytes) {
    const uint32_t one = sizeof(SndMix), head_bytes = 0x20;
    if (bytes == (uint32_t)m->mixes * one) {
        for (int i = 0; i < m->mixes; i++) take_mix(m, p + (size_t)i * one, i);
        return;
    }
    uint32_t head[2] = {0};
    if (bytes >= head_bytes) memcpy(head, p, sizeof head);
    if (head[0] != SND_DIRTY_MIXES || (uint64_t)head[1] * one != bytes - head_bytes)
        rt_fatal("sound mixer: mix section of %u bytes for %d mixes (%#x, %u)", bytes, m->mixes, head[0], head[1]);
    for (uint32_t i = 0; i < head[1]; i++) take_mix(m, p + head_bytes + (size_t)i * one, -1);
}

void snd_mix_take_sinks(SndMixer *m, const uint8_t *p) { memcpy(m->sink, p, (size_t)m->open.sinks * sizeof *m->sink); }

void snd_mix_answer_effects(const SndMixer *m, uint8_t *out, uint32_t stride) {
    enum { RUNS = 3, RESTS = 4 };
    for (int i = 0; i < m->open.effects; i++, out += stride) {
        out[0] = m->fx[i].enabled ? RUNS : RESTS;
        if (stride > 16) snd_fx_answer(&m->fx[i], out + 16, stride - 16);
    }
}

void snd_mix_answer_sinks(const SndMixer *m, SndSinkAnswer *out) {
    for (int i = 0; i < m->open.sinks; i++) out[i] = (SndSinkAnswer){.written_at = m->sink[i].type == SND_SINK_RING ? m->ring[i].answered : 0};
}

// ---- the order of the mixes
static int live(const SndMixer *m, int32_t id) { return id >= 0 && id < m->mixes && m->mix[id].in_use; }
static const Splitter *splitter(const SndMixer *m, uint32_t id) { return id < (uint32_t)m->open.splitters ? &m->splitter[id] : NULL; }

// Depth first towards the end of the graph: a mix is entered in the list after all it plays into, filled from the back.
static void order_from(SndMixer *m, int id, uint8_t *seen, int *slot) {
    if (id == 0 || seen[id]) return;      // mix 0 is always last; a ring of mixes is cut where it closes
    seen[id] = 1;
    const SndMix *x = &m->mix[id];
    const Splitter *s = splitter(m, x->dest_splitter);
    for (uint32_t i = 0; s && i < s->count; i++) {
        const SplitDest *d = &m->dest[s->dest[i]];
        if (d->used && live(m, d->mix)) order_from(m, d->mix, seen, slot);
    }
    if (!s && live(m, x->dest)) order_from(m, x->dest, seen, slot);
    m->order[--*slot] = id;
}

static void lay_out(SndMixer *m) {
    int at = 0;
    for (int i = 0; i < m->mixes; i++) {
        m->first[i] = at;
        if (m->mix[i].in_use) at += m->mix[i].buffers;
    }
    if (at > m->open.mix_buffers) rt_fatal("sound mixer: the mixes use %d buffers of %d", at, m->open.mix_buffers);
    uint8_t seen[MIXES_MAX] = {0};
    int slot = m->mixes;
    for (int i = m->mixes - 1; i > 0; i--)
        if (m->mix[i].in_use) order_from(m, i, seen, &slot);
    m->ordered = slot;                    // the first entry used
    m->stale = 0;
}

// ---- one frame
static float *row(SndMixer *m, int buffer) { return m->samples + (size_t)buffer * (size_t)m->frame; }

// A channel into the first buffers of a mix, each with its own gain.
static void add_to_mix(SndMixer *m, int32_t mix, const float *restrict in, const float gain[GAINS], float volume) {
    const int buffers = m->mix[mix].buffers < GAINS ? m->mix[mix].buffers : GAINS;
    for (int b = 0; b < buffers; b++) {
        const float g = gain[b] * volume;
        if (g == 0) continue;
        float *restrict out = row(m, m->first[mix] + b);
        for (int i = 0; i < m->frame; i++) out[i] += in[i] * g;
    }
}

// Channel c of `channels` goes to destinations c, c + channels, ... of the splitter.
static void add_to_splitter(SndMixer *m, const Splitter *s, int c, int channels, const float *in, float volume) {
    for (uint32_t k = (uint32_t)c; k < s->count; k += (uint32_t)channels) {
        SplitDest *d = &m->dest[s->dest[k]];
        if (!d->used || !live(m, d->mix)) continue;
        const float *from = in;
        for (int f = 0; f < 2; f++) {
            if (!d->filter[f].on) continue;
            snd_filter(d->filter[f].b, d->filter[f].a, d->z[f], from, m->filtered, m->frame);
            from = m->filtered;
        }
        add_to_mix(m, d->mix, from, d->gain, volume);
    }
}

static void play_voice(SndMixer *m, SndVoice *v, SndTally *tally) {
    // The volume belongs to the buffer the frame begins with, so it is asked for before the voice moves on.
    const int plays = v->head.in_use && v->state == SND_PLAYING && v->slot[v->now].queued;
    const float volume = plays ? v->head.volume * snd_volume_voice(v) : 0;
    const int channels = snd_voice_render(v, m->open.rate, m->voice, m->frame, &m->room, tally);
    if (!channels) {
        if (plays && !m->told_channels++) rt_log("audio: a voice of %u channels is not played", v->head.channels);
        return;
    }
    const Splitter *s = splitter(m, v->tail.splitter);
    for (int c = 0; c < channels; c++) {
        if (s) {
            add_to_splitter(m, s, c, channels, m->voice[c], volume);
            continue;
        }
        const int32_t id = v->tail.channel_ids[c];
        if (live(m, v->tail.mix) && id >= 0 && id < m->open.voices * SND_CHANNELS) add_to_mix(m, v->tail.mix, m->voice[c], m->channel[id].gain, volume);
    }
}

static void run_effects(SndMixer *m, int mix) {
    const SndBus bus = {row(m, m->first[mix]), m->mix[mix].buffers, m->frame};
    for (int i = 0; i < m->fx_used; i++) {
        SndFx *fx = &m->fx[m->fx_order[i]];
        if (fx->mix == mix) snd_fx_run(fx, &bus, m->rev);
    }
}

static void pass_on(SndMixer *m, int mix) {
    const SndMix *x = &m->mix[mix];
    const Splitter *s = splitter(m, x->dest_splitter);
    for (int c = 0; c < x->buffers && c < GAINS; c++) {
        const float *in = row(m, m->first[mix] + c);
        if (s) add_to_splitter(m, s, c, x->buffers, in, x->volume);
        else if (live(m, x->dest)) add_to_mix(m, x->dest, in, x->gain[c], x->volume);
    }
}

// A ring sink is memory of the game: 16-bit samples, one block per channel. The game is told the offset of two frames ago,
// up to where the console's processor would be done.
static void fill_ring(SndMixer *m, RingSink *r, const SndSink *s, float gain) {
    if (!s->ring.address || !s->ring.size) return;
    const uint32_t size = s->ring.size, channels = s->ring.channels;
    if (channels < 1 || channels > 6 || s->ring.format != SND_PCM16 || size > 256u << 20 || size % 2)
        rt_fatal("sound mixer: ring sink of %u bytes, %u channels, format %u", size, channels, s->ring.format);
    if (r->address != s->ring.address || r->size != size) *r = (RingSink){s->ring.address, size, 0, 0, 0};
    uint8_t *data = ipc_guest(s->ring.address, size);
    uint32_t at = r->at;
    for (uint32_t c = 0; c < channels; c++) {
        if (s->ring.input[c] >= m->open.mix_buffers) rt_fatal("sound mixer: ring sink input %u of %d", s->ring.input[c], m->open.mix_buffers);
        const float *in = row(m, s->ring.input[c]);
        for (int i = 0; i < m->frame; i++) {
            const float v = in[i] * gain * 32768.0f;
            const int16_t out = v >= 32767.0f ? 32767 : v <= -32768.0f ? -32768 : v == v ? (int16_t)v : 0;
            memcpy(data + at, &out, 2);
            at = at + 2 == size ? 0 : at + 2;
        }
    }
    r->answered = r->before;
    r->before = r->at;
    r->at = at;
}

static SndFeed feed_from(SndMixer *m, const SndSink *s, float gain) {
    SndFeed f = {.gain = gain, .front = 1.0f, .centre = 0.7071f, .back = 0.7071f};
    if (s->device.inputs < 1 || s->device.inputs > 6) return f;
    f.channels = (int)s->device.inputs;
    for (int c = 0; c < f.channels; c++)
        if (s->device.input[c] >= 0 && s->device.input[c] < m->open.mix_buffers) f.samples[c] = row(m, s->device.input[c]);
    if (s->device.downmix_on) f.front = s->device.downmix[0], f.centre = s->device.downmix[1], f.back = s->device.downmix[2];
    if (!m->told_sink++) rt_log("audio: the device sink has %d inputs", f.channels);
    return f;
}

SndFeed snd_mix_frame(SndMixer *m, SndVoice *voices, SndTally *tally) {
    if (m->stale) lay_out(m);
    memset(m->samples, 0, (size_t)m->open.mix_buffers * (size_t)m->frame * sizeof *m->samples);
    for (int i = 0; i < m->open.voices; i++) play_voice(m, &voices[i], tally);
    for (int i = m->ordered; i < m->mixes; i++) {
        run_effects(m, m->order[i]);
        pass_on(m, m->order[i]);
    }
    if (m->mix[0].in_use) run_effects(m, 0);

    const float gain = m->mix[0].in_use ? m->mix[0].volume : 1.0f;
    const SndSink *device = NULL;
    int rings = 0;
    for (int i = 0; i < m->open.sinks; i++) {
        const SndSink *s = &m->sink[i];
        if (s->in_use && s->type == SND_SINK_RING) {
            fill_ring(m, &m->ring[i], s, gain);
            rings++;
            continue;
        }
        m->ring[i] = (RingSink){0};
        if (s->in_use && s->type == SND_SINK_DEVICE && !device) device = s;
    }
    if (device) return feed_from(m, device, gain);
    if (!rings && !m->told_no_sink++) rt_log("audio: the game has no device sink in use (%d sinks)", m->open.sinks);
    return (SndFeed){0};
}
