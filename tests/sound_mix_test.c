// The mix graph: constant sounds go in, and the levels at the end tell which way they went.
#include "services_check.h"
#include "snd_mix.h"

void *ipc_guest(uint64_t address, uint64_t size) { (void)size; return (void *)(uintptr_t)address; }
float snd_volume_voice(SndVoice *v) { (void)v; return 0.5f; }

enum { FRAME = 240, VOICES = 3, MIXES = 5, BUFFERS = 10, SINKS = 2, EFFECTS = 3 };
static const SndOpen form = {48000, FRAME, BUFFERS, MIXES - 1, VOICES, SINKS, EFFECTS, 0, 0, 0, 1, 0, 2, 5, 0, SND_REV_WORD(11)};
static SndMix mixes[MIXES];
static SndSink sinks[SINKS];
static SndEffect effects[EFFECTS];
static SndVoice voices[VOICES];
static SndTally tally;
static float tone[100000];                // stereo, left 1 and right 1/2
static SndMixer *m;

static void start(void) {
    snd_mix_free(m);
    m = snd_mix_new(&form);
    memset(mixes, 0, sizeof mixes);
    memset(sinks, 0, sizeof sinks);
    memset(effects, 0, sizeof effects);
    memset(voices, 0, sizeof voices);
    for (int i = 0; i < MIXES; i++) mixes[i] = (SndMix){.volume = 1, .buffers = 2, .in_use = 1, .id = i, .dest = 0, .dest_splitter = SND_NONE};
    for (int i = 0; i < MIXES; i++) mixes[i].gain[0][0] = mixes[i].gain[1][1] = 1;
    sinks[0] = (SndSink){.type = SND_SINK_DEVICE, .in_use = 1, .device = {.inputs = 2, .input = {0, 1}}};
    for (int i = 0; i < 100000; i++) tone[i] = i & 1 ? 0.5f : 1.0f;
}
static void voice(int k, int mix, uint32_t splitter) {
    SndVoice *v = &voices[k];
    *v = (SndVoice){.state = SND_PLAYING};
    v->head = (SndVoiceHead){.in_use = 1, .format = SND_FLOAT, .rate = 48000, .channels = 2, .pitch = 1, .volume = 0.5f};
    v->tail.mix = mix, v->tail.splitter = splitter;
    v->slot[0].b = (SndBuffer){.address = (uintptr_t)tone, .size = sizeof tone, .end = 50000, .loop = 1, .loop_count = -1};
    v->slot[0].queued = 1;
    SndChannelGains g[2] = {{.id = (uint32_t)k * 6, .in_use = 1}, {.id = (uint32_t)k * 6 + 1, .in_use = 1}};
    g[0].gain[0] = g[1].gain[1] = 1;
    v->tail.channel_ids[0] = k * 6, v->tail.channel_ids[1] = k * 6 + 1;
    snd_mix_take_channels(m, (const uint8_t *)g, sizeof g);
}
static SndFeed frame(void) {
    snd_mix_take_mixes(m, (const uint8_t *)mixes, sizeof mixes);
    snd_mix_take_effects(m, (const uint8_t *)effects, 11);
    snd_mix_take_sinks(m, (const uint8_t *)sinks);
    return snd_mix_frame(m, voices, &tally);
}

static void test_chain(void) {            // every order of a chain of submixes, forwards and backwards
    static const int chains[][3] = {{1, 2, 3}, {3, 2, 1}, {2, 4, 1}, {4, 1, 3}};
    for (int k = 0; k < 4; k++) {
        start();
        const int *c = chains[k];
        voice(0, c[0], SND_NONE);
        mixes[c[0]].dest = c[1], mixes[c[1]].dest = c[2], mixes[c[2]].dest = 0;
        mixes[c[0]].volume = 0.5f, mixes[c[1]].gain[0][0] = 0.25f, mixes[c[2]].gain[1][0] = 2;
        mixes[0].volume = 0.75f;
        const SndFeed f = frame();
        SAME(f.channels, 2);
        NEAR(f.gain, 0.75, 0);
        const double left = 0.25 * 0.5 * 0.25, right = 0.125 * 0.5;   // 0.25: the voice's volume and its category's
        for (int i = 0; i < FRAME; i += 100) {
            NEAR(f.samples[0][i], left + right * 2, 1e-7);
            NEAR(f.samples[1][i], right, 1e-7);
        }
    }
    mixes[2].in_use = 0;                  // into a mix that is not there: silence; and mixes in a ring do not hang
    mixes[1].dest = 3, mixes[3].dest = 1;
    const SndFeed f = frame();
    NEAR(f.samples[0][0], 0, 0);
    start();
    voice(0, 1, SND_NONE);
    mixes[1].dest = 2, mixes[2].in_use = 0;   // mix 3 has the buffers now that 2 would have had
    NEAR(frame().samples[0][0], 0, 0);
}

// Splitters: 2 of them, 5 destinations.
typedef struct { uint32_t magic, id; float gain[24]; int32_t mix; uint8_t used[4]; } Dest;
static uint8_t bytes[4096];
static uint32_t length;
static void put(const void *p, uint32_t n) { memcpy(bytes + length, p, n); length += n; }
static void splitters_begin(uint32_t infos, uint32_t dests) {
    const uint32_t head[8] = {SND_SPLIT_HEAD, infos, dests};
    length = 0;
    put(head, sizeof head);
}
static void put_splitter(uint32_t id, uint32_t n, const uint32_t *ids) {
    const uint32_t head[4] = {SND_SPLIT_INFO, id, 48000, n}, rest[3] = {0};
    put(head, sizeof head), put(ids, 4 * n), put(rest, sizeof rest);
}
static void put_dest(uint32_t id, int mix, float g00, float g11, int rev, float b0) {
    Dest d = {.magic = SND_SPLIT_DEST, .id = id, .mix = mix};
    const uint8_t used[4] = {1}, rest[8] = {0};
    d.gain[0] = g00, d.gain[1] = g11;
    put(&d, offsetof(Dest, used));
    for (int f = 0; f < 2 && rev >= 12; f++) {
        const SndFilter wide = {.on = f == 0 && b0 != 0, .b = {b0}};
        const SndFilterQ14 q = {.on = wide.on, .b = {(int16_t)(b0 * 16384)}};
        if (rev >= 15) put(&wide, sizeof wide);
        else put(&q, sizeof q);
    }
    put(used, 4);
    if (rev >= 12) put(rest, 8);
}
static void test_splitters(void) {
    for (int rev = 11; rev <= 15; rev++) {
        if (rev == 13) continue;
        start();
        // A voice's left goes to destinations 0 and 2, its right to 1 and 3; mix 4 passes on to mixes 2 and 3 through the other splitter.
        splitters_begin(2, 5);
        put_splitter(0, 4, (const uint32_t[]){0, 1, 2, 3});
        put_splitter(1, 2, (const uint32_t[]){4, 4});
        put_dest(0, 1, 1, 0, rev, 0), put_dest(1, 1, 0, 1, rev, 0), put_dest(2, 4, 1, 0, rev, 0.5f), put_dest(3, 4, 0, 3, rev, 0), put_dest(4, 2, 1, 0, rev, 0);
        const uint32_t padding[3] = {7, 7, 7};
        put(padding, 12);
        snd_mix_take_splitters(m, bytes, length, rev);
        voice(0, 0, 0);
        mixes[4].dest_splitter = 1;
        mixes[1].volume = 0.1f;
        mixes[2].dest = 3;                // the chain 4 -> 2 -> 3 -> 0 only comes right when the splitter counts for the order
        const SndFeed f = frame();
        const double left = 0.25, right = 0.125, filter = rev >= 12 ? 0.5 : 1;
        NEAR(f.samples[0][5], left * 0.1 + left * filter + right * 3, 1e-6);
        NEAR(f.samples[1][5], right * 0.1, 1e-7);
    }
    snd_mix_take_splitters(m, bytes, 0, 15);
    CHECK(FATAL(snd_mix_take_splitters(m, bytes, length - 40, 15)), "a section that ends early");
    bytes[0] ^= 1;
    CHECK(FATAL(snd_mix_take_splitters(m, bytes, length, 15)), "a wrong header");
    splitters_begin(1, 0);
    put_splitter(2, 0, NULL);
    CHECK(FATAL(snd_mix_take_splitters(m, bytes, length, 15)), "a splitter that does not exist");
    splitters_begin(1, 0);
    put_splitter(0, 1, (const uint32_t[]){5});
    CHECK(FATAL(snd_mix_take_splitters(m, bytes, length, 15)), "a destination that does not exist");
    splitters_begin(0, 0);
    put(tone, 16);
    CHECK(FATAL(snd_mix_take_splitters(m, bytes, length, 15)), "16 bytes too many");
}

static void test_effects(void) {          // in the game's order, on the buffers of their own mix
    start();
    voice(0, 2, SND_NONE);
    for (int i = 0; i < EFFECTS; i++) {
        effects[i] = (SndEffect){.type = SND_FX_MIX, .is_new = 1, .enabled = 1, .mix = 2, .order = 3 - i};
        SndFxMix *p = (SndFxMix *)effects[i].param;
        p->count = 1, p->in[0] = 0, p->out[0] = 1, p->gain[0] = 1;   // 1 += 0
    }
    SndFxMix *p = (SndFxMix *)effects[1].param;
    p->in[0] = 1, p->out[0] = 0;          // the one in the middle: 0 += 1
    ((SndFxMix *)effects[2].param)->gain[0] = 0.5f;
    SndFeed f = frame();
    // The last slot runs first: right = 1/8 + 1/8, left = 1/4 + 1/4, right = 1/4 + 1/2
    NEAR(f.samples[0][9], 0.5, 1e-4);
    NEAR(f.samples[1][9], 0.75, 1e-4);
    uint8_t answer[EFFECTS * 0x10];
    effects[1].enabled = 0;
    f = frame();
    NEAR(f.samples[0][9], 0.25, 1e-4);
    snd_mix_answer_effects(m, answer, 0x10);
    SAME(answer[0], 3);
    SAME(answer[0x10], 4);
    effects[0].mix = effects[1].mix = effects[2].mix = 0;   // on the last mix
    f = frame();
    NEAR(f.samples[1][9], 0.125 + 0.125 + 0.25, 1e-4);
}

static void test_dirty_and_refused(void) {
    start();
    voice(0, 0, SND_NONE);
    frame();
    struct __attribute__((packed)) { uint32_t head[8]; SndMix mix[1]; } some = {{SND_DIRTY_MIXES, 1}, {mixes[0]}};
    some.mix[0].volume = 0.125f;
    snd_mix_take_mixes(m, (const uint8_t *)&some, sizeof some);
    NEAR(snd_mix_frame(m, voices, &tally).gain, 0.125, 0);
    some.head[1] = 2;
    CHECK(FATAL(snd_mix_take_mixes(m, (const uint8_t *)&some, sizeof some)), "a wrong count");
    some.head[1] = 1, some.mix[0].id = MIXES;
    CHECK(FATAL(snd_mix_take_mixes(m, (const uint8_t *)&some, sizeof some)), "a mix that does not exist");
    mixes[3].buffers = 3;                 // 11 buffers of 10
    CHECK(FATAL(frame()), "too many buffers");
    SndChannelGains g = {.id = VOICES * 6};
    CHECK(FATAL(snd_mix_take_channels(m, (const uint8_t *)&g, sizeof g)), "a channel that does not exist");
    SndOpen o = form;
    o.frame_samples = SND_FRAME_MAX + 1;
    CHECK(FATAL(snd_mix_new(&o)), "a frame of %d", o.frame_samples);
}

static void test_sinks(void) {
    static int16_t ring[2 * FRAME * 3];
    start();
    voice(0, 0, SND_NONE);
    mixes[0].volume = 0.5f;
    sinks[1] = (SndSink){.type = SND_SINK_RING, .in_use = 1, .ring = {.address = (uintptr_t)ring, .size = sizeof ring, .channels = 2, .format = SND_PCM16, .input = {1, 0}}};
    SndSinkAnswer a[SINKS];
    for (int k = 0; k < 5; k++) {
        const SndFeed f = frame();
        SAME(f.channels, 2);
        snd_mix_answer_sinks(m, a);
        SAME(a[1].written_at, k < 1 ? 0 : (k - 1) % 3 * FRAME * 4);
        SAME(a[0].written_at, 0);
        SAME(ring[k % 3 * FRAME * 2 + 7], 0.125 * 0.5 * 32768);
        SAME(ring[k % 3 * FRAME * 2 + FRAME + 7], 0.25 * 0.5 * 32768);
        memset(ring + k % 3 * FRAME * 2, 0, FRAME * 4);
    }
    mixes[0].volume = 100;
    frame();
    SAME(ring[5 % 3 * FRAME * 2], 32767);
    sinks[1].ring.format = SND_FLOAT;
    CHECK(FATAL(frame()), "a ring of floats");
    sinks[1] = (SndSink){0};
    sinks[0].device.inputs = 6;
    sinks[0].device.input[2] = -1, sinks[0].device.input[3] = BUFFERS;
    SndFeed f = frame();
    CHECK(f.channels == 6 && f.samples[0] && !f.samples[2] && !f.samples[3], "inputs left out");
    CHECK(f.front == 1 && f.centre == 0.7071f && f.back == 0.7071f, "%g %g %g", f.front, f.centre, f.back);
    sinks[0].device.downmix_on = 1;
    memcpy(sinks[0].device.downmix, (const float[]){0.9f, 0.8f, 0.7f, 0.6f}, 16);
    f = frame();
    CHECK(f.front == 0.9f && f.centre == 0.8f && f.back == 0.7f, "%g %g %g", f.front, f.centre, f.back);
    sinks[0].in_use = 0;
    SAME(frame().channels, 0);
}

int main(void) {
    test_chain();
    test_splitters();
    test_effects();
    test_dirty_and_refused();
    test_sinks();
    DONE("sound_mix");
}
