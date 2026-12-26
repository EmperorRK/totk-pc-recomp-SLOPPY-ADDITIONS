// One voice of the sound renderer, against a plain model: the queue written out as one long row of samples, and a loop
// that picks from it one output sample at a time.
#include "services_check.h"
#include "snd_voice.h"

void *ipc_guest(uint64_t address, uint64_t size) { (void)size; return (void *)(uintptr_t)address; }

static SndVoiceRoom room;
static float out[SND_CHANNELS][SND_FRAME_MAX];
static SndTally tally;

typedef struct { SndVoiceHead head; SndFilter filter[2]; SndVoiceTail tail; } Sent;
static Sent sent_of(int format, int channels, uint32_t rate) {
    Sent s = {.head = {.is_new = 1, .in_use = 1, .play = SND_PLAY, .format = (uint8_t)format, .rate = rate, .channels = (uint32_t)channels, .pitch = 1, .volume = 1}};
    for (int i = 0; i < SND_SLOTS; i++) s.tail.buffers[i].taken = 1;
    return s;
}
static void send(SndVoice *v, Sent *s) {
    snd_voice_update(v, &s->head, s->filter, &s->tail);
    s->head.is_new = 0;
    s->tail.flush_count = 0;
    for (int i = 0; i < SND_SLOTS; i++) s->tail.buffers[i].taken = 1;
}
static int frame(SndVoice *v, int n) {
    memset(out, 0, sizeof out);
    snd_voice_begin(v, &tally);
    return snd_voice_render(v, 48000, out, n, &room, &tally);
}
static SndBuffer pcm(const void *data, size_t bytes, int start, int end) { return (SndBuffer){.address = (uintptr_t)data, .size = bytes, .start = start, .end = end}; }

static void test_formats(void) {
    static const uint8_t p8[] = {64, 0x80, 32, 0}, p24[] = {0, 0, 0x40, 0, 0, 0x80, 0, 0, 0x20, 0, 0, 0};
    static const int16_t p16[] = {16384, -32768, 8192, 0};
    static const int32_t p32[] = {1 << 30, INT32_MIN, 1 << 29, 0};
    static const float pf[] = {0.5f, -1, 0.25f, 0};
    const struct { int format; const void *data; int width; } all[] = {{SND_PCM8, p8, 1}, {SND_PCM16, p16, 2}, {SND_PCM24, p24, 3}, {SND_PCM32, p32, 4}, {SND_FLOAT, pf, 4}};
    static const float want[] = {0.5f, -1, 0.25f, 0};
    for (int k = 0; k < 5; k++)
        for (int channels = 1; channels <= 2; channels++) {
            SndVoice v = {0};
            Sent s = sent_of(all[k].format, channels, 48000);
            s.tail.buffers[0] = pcm(all[k].data, (size_t)(3 * all[k].width), 0, 4);   // the data ends one sample early
            send(&v, &s);
            SAME(frame(&v, 6), channels);
            for (int i = 0; i < 6 * channels; i++) {
                const float w = i < 3 ? want[i] : 0;
                CHECK(out[i % channels][i / channels] == w, "format %d x%d, sample %d: %g, wanted %g", all[k].format, channels, i, out[i % channels][i / channels], w);
            }
            SAME(v.done, 1);
            SAME(v.played, 4);
        }
}

// Random queues of PCM buffers with loops, at random pitches, cut into random frames.
static void test_queue(void) {
    enum { LONG = 60000 };
    static int16_t data[4][400];
    static double row[LONG + 8];
    for (int round = 0; round < 300; round++) {
        SndVoice v = {0};
        Sent s = sent_of(SND_PCM16, 1, 8000 + random_bits() % 90000);
        s.head.pitch = round % 3 ? random_float(0.05f, 4) : 48000.0f / (float)s.head.rate;
        if (round % 10 == 0) s.head.rate = 48000, s.head.pitch = 1;
        int length = 0, begun = 0, empty = 0;
        memset(row, 0, sizeof row);
        for (int i = 0; i < SND_SLOTS; i++) {
            for (int k = 0; k < 400; k++) data[i][k] = (int16_t)random_bits();
            const int start = (int)(random_bits() % 50), end = start + (random_bits() % 5 ? 1 + (int)(random_bits() % 300) : 0);
            SndBuffer *b = &s.tail.buffers[i];
            *b = pcm(data[i], sizeof data[i], start, end);
            b->loop = random_bits() & 1;
            b->loop_count = b->loop ? (int)(random_bits() % 4) : 0;
            b->loop_start = (int)(random_bits() % 350);
            if (end == start) { empty++; continue; }
            begun++;
            for (int turn = 0, from = start; turn <= b->loop_count; turn++, from = b->loop_start > start && b->loop_start < end ? b->loop_start : start)
                for (int k = from; k < end; k++) row[length++] = data[i][k] / 32768.0;
        }
        tally = (SndTally){0};
        send(&v, &s);
        const double step = s.head.rate * (double)s.head.pitch / 48000;
        double at = 0;
        for (int f = 0; f < 400 && at < length; f++) {
            const int n = 1 + (int)(random_bits() % 480);
            const double last = at;
            frame(&v, n);
            for (int i = 0; i < n; i++, at += step) {
                const int whole = (int)(at + 1e-9);
                const double want = at >= length ? 0 : row[whole] + (row[whole + 1] - row[whole]) * (at - whole);
                CHECK(fabs(out[0][i] - want) < 2e-5, "round %d step %g, sample %g of %d: %g, wanted %g", round, step, at, length, out[0][i], want);
            }
            if (last < length && at < length - 2) CHECK(fabs((double)v.played - floor(at)) <= 1, "round %d: %llu played, wanted %g", round, (unsigned long long)v.played, at);
        }
        SAME(v.done, 4);
        SAME(v.played, length);
        SAME(tally.begun, begun);
        SAME(tally.empty, empty);
    }
}

static void test_stream_end(void) {
    static const int16_t one[] = {16384, 16384, 16384}, two[] = {8192, 8192, 8192};
    SndVoice v = {0};
    Sent s = sent_of(SND_PCM16, 1, 48000);
    s.tail.buffers[0] = pcm(one, sizeof one, 0, 3);
    s.tail.buffers[0].last_of_stream = 1;
    s.tail.buffers[1] = pcm(two, sizeof two, 0, 3);
    send(&v, &s);
    frame(&v, 5);                         // the sound behind the end waits for the next frame, and none of it is lost
    CHECK(out[0][2] == 0.5f && out[0][3] == 0, "%g %g", out[0][2], out[0][3]);
    SAME(v.played, 0);
    SAME(v.done, 1);
    frame(&v, 5);
    CHECK(out[0][0] == 0.25f && out[0][2] == 0.25f && out[0][3] == 0, "%g %g %g", out[0][0], out[0][2], out[0][3]);
    SAME(v.played, 3);
    // An empty buffer that ends the stream does the same.
    s.tail.buffers[2] = (SndBuffer){.last_of_stream = 1};
    s.tail.buffers[3] = pcm(two, sizeof two, 0, 3);
    send(&v, &s);
    frame(&v, 2);
    SAME(v.done, 3);
    CHECK(out[0][0] == 0.25f, "the sound after an empty end: %g", out[0][0]);
    frame(&v, 1);
    s.tail.buffers[0] = pcm(one, sizeof one, 0, 3);
    s.tail.buffers[1] = (SndBuffer){.last_of_stream = 1};
    s.tail.buffers[2] = pcm(two, sizeof two, 0, 3);
    send(&v, &s);
    frame(&v, 5);
    CHECK(out[0][2] == 0.5f && out[0][3] == 0 && v.played == 0 && v.done == 6, "an empty end within the frame: %g %g, %u done", out[0][2], out[0][3], v.done);
    frame(&v, 5);
    CHECK(out[0][0] == 0.25f, "the sound after it: %g", out[0][0]);
}

static void test_stop_pause_flush(void) {
    static int16_t ones[1000];
    for (int i = 0; i < 1000; i++) ones[i] = 16384;
    SndVoice v = {0};
    tally = (SndTally){0};
    Sent s = sent_of(SND_PCM16, 1, 48000);
    s.head.play = SND_PAUSE;
    for (int i = 0; i < 3; i++) s.tail.buffers[i] = pcm(ones, sizeof ones, 0, 1000);
    send(&v, &s);
    SAME(frame(&v, 10), 0);
    s.head.play = SND_PLAY;
    send(&v, &s);
    SAME(frame(&v, 10), 1);
    SAME(v.played, 10);
    s.head.play = SND_PAUSE;              // a pause keeps the place
    send(&v, &s);
    SAME(frame(&v, 10), 0);
    SAME(v.played, 10);
    s.head.play = SND_PLAY;
    s.tail.flush_count = 1, s.tail.buffer_index = 0;
    send(&v, &s);
    frame(&v, 10);
    SAME(v.done, 1);
    SAME(v.now, 1);
    SAME(tally.flushed, 1);
    s.head.play = SND_STOP;
    send(&v, &s);
    SAME(frame(&v, 10), 0);
    SAME(v.done, 3);
    SAME(v.now, 3);
    SAME(v.played, 0);
    SAME(v.state, SND_IDLE);
    SAME(tally.stopped, 2);
    s.head.in_use = 0;                    // given up: everything is forgotten
    send(&v, &s);
    SAME(v.done, 0);
}

// An endless loop over nothing is silent and stays, until the game takes it back. With a number of rounds it is over at once.
static void test_empty_loops(void) {
    static const int16_t data[] = {16384, 16384, 16384, 16384};
    for (int kind = 0; kind < 4; kind++) {
        SndVoice v = {0};
        Sent s = sent_of(SND_PCM16, 1, 48000);
        s.tail.buffers[0] = pcm(data, sizeof data, 0, 1);
        SndBuffer b = pcm(data, sizeof data, 0, 4);
        b.loop = 1, b.loop_count = -1;
        if (kind == 0) b.end = 0;
        if (kind == 1) b.address = 0;
        if (kind == 2) b.size = 0;
        if (kind == 3) b.start = 5;
        s.tail.buffers[1] = b;
        s.tail.buffers[2] = pcm(data, sizeof data, 0, 4);
        send(&v, &s);
        frame(&v, 4);
        CHECK(out[0][0] == 0.5f && out[0][1] == 0 && v.done == 1 && v.now == 1 && v.played == 1, "kind %d: %g %g, %u done", kind, out[0][0], out[0][1], v.done);
        s.tail.flush_count = 1, s.tail.buffer_index = 1;
        send(&v, &s);
        frame(&v, 4);
        CHECK(out[0][0] == 0.5f && v.done == 3, "kind %d after the flush: %g, %u done", kind, out[0][0], v.done);
        s.tail.buffers[3] = b;
        s.tail.buffers[3].loop_count = 2;
        send(&v, &s);
        frame(&v, 4);
        SAME(v.done, 4);
    }
}

// ---- ADPCM: random frames; the model decodes the whole buffer from its context.
enum { ADPCM_FRAMES = 40, ADPCM_SAMPLES = ADPCM_FRAMES * 14 };
static int16_t coefficients[16];
static void model_decode(const uint8_t *data, int from, int n, int y1, int y2, double *to) {
    for (int i = from; i < from + n; i++) {
        const uint8_t *f = data + i / 14 * 8;
        const int byte = f[1 + i % 14 / 2], half = i % 2 ? byte & 15 : byte >> 4, nibble = half > 7 ? half - 16 : half;
        const int pair = f[0] >> 4 & 7;
        const int64_t sum = ((int64_t)(nibble * (1 << (f[0] & 15))) << 11) + 1024 + (int64_t)coefficients[2 * pair] * y1 + (int64_t)coefficients[2 * pair + 1] * y2;
        int64_t y = sum >> 11;
        y = y > 32767 ? 32767 : y < -32768 ? -32768 : y;
        y2 = y1, y1 = (int)y;
        if (to) *to++ = (double)y / 32768;
    }
}
static void test_adpcm(void) {
    static uint8_t data[4][ADPCM_FRAMES * 8];
    static int16_t context[4][4];
    static double row[40000];
    for (int round = 0; round < 200; round++) {
        SndVoice v = {0};
        Sent s = sent_of(SND_ADPCM, 1, 48000);
        for (int i = 0; i < 16; i++) coefficients[i] = (int16_t)(i % 2 ? -(int)(random_bits() % 1900) : (int)(random_bits() % 3900));
        s.tail.extra_address = (uintptr_t)coefficients, s.tail.extra_size = sizeof coefficients;
        int length = 0;
        for (int i = 0; i < SND_SLOTS; i++) {
            for (int k = 0; k < ADPCM_FRAMES * 8; k++) data[i][k] = (uint8_t)(k % 8 ? random_bits() : (random_bits() % 8 << 4 | random_bits() % 12));
            for (int k = 1; k < 3; k++) context[i][k] = (int16_t)(random_bits() % 8000 - 4000);
            SndBuffer *b = &s.tail.buffers[i];
            const int start = (int)(random_bits() % 200), end = start + 1 + (int)(random_bits() % (ADPCM_SAMPLES - 200));
            *b = pcm(data[i], sizeof data[i], start, end);
            b->context_address = (uintptr_t)context[i], b->context_size = 6;
            b->loop = random_bits() & 1, b->loop_count = b->loop ? (int)(random_bits() % 4) : 0;
            b->loop_start = (int)(random_bits() % (unsigned)end);
            const int inside = b->loop_start > start;
            model_decode(data[i], start, end - start, context[i][1], context[i][2], row + length);
            const int first = length;     // a later round repeats what the first one gave from the loop's start on
            length += end - start;
            for (int turn = 0; turn < b->loop_count; turn++)
                for (int k = inside ? b->loop_start - start : 0; k < end - start; k++) row[length++] = row[first + k];
        }
        send(&v, &s);
        for (int at = 0; at < length;) {
            const int n = 1 + (int)(random_bits() % 480);
            frame(&v, n);
            for (int i = 0; i < n; i++, at++) CHECK(out[0][i] == (at < length ? (float)row[at] : 0), "round %d, sample %d of %d: %g, wanted %g", round, at, length, out[0][i], at < length ? row[at] : 0);
        }
        SAME(v.done, 4);
    }
    // Without a context the last two samples of the buffer before go on.
    SndVoice v = {0};
    Sent s = sent_of(SND_ADPCM, 1, 48000);
    double last[ADPCM_SAMPLES];
    s.tail.extra_address = (uintptr_t)coefficients, s.tail.extra_size = sizeof coefficients;
    for (int i = 0; i < 2; i++) s.tail.buffers[i] = pcm(data[i], sizeof data[i], 0, 28);
    model_decode(data[0], 0, 28, 0, 0, last);
    model_decode(data[1], 0, 28, (int)lround(last[27] * 32768), (int)lround(last[26] * 32768), row);
    send(&v, &s);
    frame(&v, 56);
    for (int i = 0; i < 28; i++) CHECK(out[0][28 + i] == (float)row[i], "sample %d after the change: %g, wanted %g", i, out[0][28 + i], row[i]);
    // Past the end of the data the last sample stands.
    SndVoice w = {0};
    s = sent_of(SND_ADPCM, 1, 48000);
    s.tail.extra_address = (uintptr_t)coefficients, s.tail.extra_size = sizeof coefficients;
    s.tail.buffers[0] = pcm(data[0], 11, 0, 60);   // one frame and two bytes of the second: 14 + 4 samples
    send(&w, &s);
    frame(&w, 60);
    CHECK(out[0][17] == (float)last[17] && out[0][18] == out[0][17] && out[0][59] == out[0][17], "%g %g %g", out[0][17], out[0][18], out[0][59]);
}

static void test_filters_and_speed(void) {
    static int16_t data[200000];
    for (int i = 0; i < 200000; i++) data[i] = (int16_t)(i % 30000);
    SndVoice v = {0};
    Sent s = sent_of(SND_PCM16, 1, 48000);
    s.tail.buffers[0] = pcm(data, sizeof data, 1000, 200000);
    s.filter[0] = (SndFilter){.on = 1, .b = {0.5f}};
    s.filter[1] = (SndFilter){.on = 1, .b = {0, 1}};   // one sample later, over the frame borders as well
    send(&v, &s);
    frame(&v, 3);
    frame(&v, 3);
    for (int i = 0; i < 3; i++) NEAR(out[0][i], (1002 + i) / 65536.0, 1e-7);
    s.filter[0].on = s.filter[1].on = 0;
    s.head.pitch = 10000.5f;              // more source samples to an output sample than fit into the scratch memory
    send(&v, &s);
    frame(&v, 5);
    for (int i = 0; i < 5; i++) {
        const double at = 1006 + i * 10000.5;
        NEAR(out[0][i] * 32768, fmod(floor(at), 30000) + (at - floor(at)), 0.01);
    }
    const int16_t q[6] = {1, 8192, -16384, 4096, 16384, -8192};
    const SndFilter f = snd_filter_from_q14(q);
    CHECK(f.on && f.b[0] == 0.5f && f.b[1] == -1 && f.b[2] == 0.25f && f.a[0] == 1 && f.a[1] == -0.5f, "%g %g %g %g %g", f.b[0], f.b[1], f.b[2], f.a[0], f.a[1]);
}

int main(void) {
    test_formats();
    test_queue();
    test_stream_end();
    test_stop_pause_flush();
    test_empty_loops();
    test_adpcm();
    test_filters_and_speed();
    DONE("sound_voice");
}
