// The console's Opus decoder. This file is libopus here: a decoder answers with samples that tell what was asked of it.
#include "services_check.h"
#include MODULE

struct OpusDecoder { int rate, channels, packets, alive; };
static OpusDecoder made[16];
static int count, told_last, told_bytes;
static uint32_t state;
static void (*meanwhile)(void);           // what another thread does during a decode
OpusDecoder *opus_decoder_create(opus_int32 rate, int channels, int *error) { *error = OPUS_OK; made[count] = (OpusDecoder){rate, channels, 0, 1}; return &made[count++]; }
void opus_decoder_destroy(OpusDecoder *d) { CHECK(d->alive, "destroyed twice"); d->alive = 0; }
int opus_decode(OpusDecoder *d, const unsigned char *data, opus_int32 bytes, int16_t *pcm, int frames, int fec) {
    (void)fec;
    if (meanwhile) meanwhile();
    CHECK(d->alive, "a decoder in use is destroyed");
    if (bytes && data[0] == 0xff) return -4;
    if (frames < 3) return -2;
    d->packets++;
    for (int i = 0; i < 3 * d->channels; i++) pcm[i] = (int16_t)(d->packets * 100 + (bytes ? data[0] : 0));
    return 3;
}
int opus_decoder_ctl(OpusDecoder *d, int request, ...) {
    va_list a;
    va_start(a, request);
    if (request == OPUS_RESET_STATE) d->packets = 0;
    else *va_arg(a, uint32_t *) = state;
    va_end(a);
    return OPUS_OK;
}
const char *opus_strerror(int e) { (void)e; return "planted"; }
int audio_cat_decoded(int last, uint64_t in, uint64_t out, uint64_t bytes) { (void)in, (void)out; told_last = last, told_bytes = (int)bytes; return 3; }
void plat_mutex_init(PlatMutex *m) { m->p = NULL; }
void plat_mutex_lock(PlatMutex *m) { CHECK(!m->p, "locked twice"); m->p = m; }
void plat_mutex_unlock(PlatMutex *m) { m->p = NULL; }

static Cpu cpu;
static uint64_t call(void (*fn)(Cpu *), int n, ...) {
    va_list a;
    va_start(a, n);
    for (int i = 0; i < 8; i++) cpu.x[i] = i < n ? va_arg(a, uint64_t) : 0;
    va_end(a);
    fn(&cpu);
    return cpu.x[0];
}
#define U(v) ((uint64_t)(v))
#define P(v) ((uint64_t)(uintptr_t)(v))
static size_t used;
static int samples;
static int16_t pcm[64];
static uint64_t decode_it(uint64_t d, const uint8_t *in, size_t bytes, size_t room) { return call(decode, 7, d, P(&used), P(&samples), P(pcm), U(room), P(in), U(bytes)); }
static void another_finalizes(void) { Cpu c = {.x = {1}}; meanwhile = NULL; finalize(&c); }
static void another_starts_over(void) { Cpu c = {.x = {2, 24000, 1, 0, WORK_BYTES}}; meanwhile = NULL; initialize(&c); }

int main(void) {
    SAME(call(work_size, 3, U(48000), U(2), U(0)), 0x9000);
    SAME(call(work_size, 3, U(8000), U(1), U(0)), 0x9000);
    SAME(call(work_size, 3, U(44100), U(2), U(0)), 0);
    SAME(call(work_size, 3, U(48000), U(3), U(0)), 0);
    SAME(call(initialize, 5, U(0), U(48000), U(2), U(0), U(0x9000)), 0x1fcd1);
    SAME(call(initialize, 5, U(1), U(48000), U(2), U(0), U(0x8fff)), 0x1fcd1);
    SAME(call(initialize, 5, U(1), U(47999), U(2), U(0), U(0x9000)), 0x1fcd1);
    SAME(count, 0);
    SAME(call(initialize, 5, U(1), U(48000), U(2), U(0), U(0x9000)), 0);
    SAME(call(initialize, 5, U(2), U(16000), U(1), U(0), U(0x9000)), 0);
    SAME(call(sample_rate, 1, U(1)), 48000);
    SAME(call(sample_rate, 1, U(2)), 16000);
    SAME(call(channel_count, 1, U(1)), 2);
    const uint8_t packet[12] = {0, 0, 0, 4, 0x11, 0x22, 0x33, 0x44, 7};
    state = 0x11223344;
    SAME(decode_it(1, packet, 12, 12), 0);
    CHECK(used == 12 && samples == 3 && pcm[5] == 107 && pcm[6] == 0 && told_last == 0 && told_bytes == 12, "%zu %d %d %d", used, samples, pcm[5], told_bytes);
    SAME(decode_it(1, packet, 64, 128), 0);
    CHECK(pcm[0] == 207 && told_last == 3 && !log_text[0], "%d, %s", pcm[0], log_text);
    SAME(call(reset, 1, U(1)), 0);
    state = 5;
    SAME(decode_it(1, packet, 12, 12), 0);
    CHECK(pcm[0] == 107 && log_has("0x5 instead of 0x11223344"), "a wrong end state is told");
    SAME(decode_it(1, packet, 12, 12), 0);
    CHECK(!log_text[0], "told twice");
    // Refused, and nothing written.
    used = 99, samples = 98;
    SAME(decode_it(1, packet, 11, 12), 0x1fcd1);
    SAME(decode_it(1, packet, 7, 12), 0x1fcd1);
    SAME(decode_it(1, packet, 12, 11), 0x1fcd1);   // no room for three samples of two channels
    SAME(decode_it(1, NULL, 12, 12), 0x1fcd1);
    SAME(call(decode, 7, U(1), U(0), P(&samples), P(pcm), U(12), P(packet), U(12)), 0x1fcd1);
    SAME(call(decode, 7, U(1), P(&used), U(0), P(pcm), U(12), P(packet), U(12)), 0x1fcd1);
    SAME(call(decode, 7, U(1), P(&used), P(&samples), U(0), U(12), P(packet), U(12)), 0x1fcd1);
    const uint8_t bad[9] = {0, 0, 0, 1, 0, 0, 0, 0, 0xff}, huge[12] = {0x80, 0, 0, 0};
    SAME(decode_it(1, bad, 9, 12), 0x1fcd1);
    SAME(decode_it(1, huge, 0x90000000u, 12), 0x1fcd1);
    CHECK(used == 99 && samples == 98, "written after a refusal");
    CHECK(FATAL(decode_it(3, packet, 12, 12)) && strstr(fatal_text, "0x3"), "an unknown decoder");
    CHECK(FATAL(call(finalize, 1, U(3))) && FATAL(call(reset, 1, U(3))) && FATAL(call(sample_rate, 1, U(3))), "an unknown decoder");
    // Finished or started over while another thread decodes with it.
    meanwhile = another_finalizes;
    SAME(decode_it(1, packet, 12, 12), 0);
    SAME(made[0].alive, 0);
    CHECK(FATAL(call(sample_rate, 1, U(1))), "a finished decoder");
    meanwhile = another_starts_over;
    SAME(decode_it(2, packet, 12, 12), 0);
    CHECK(!made[1].alive && made[2].alive && count == 3, "the decoder before");
    SAME(call(sample_rate, 1, U(2)), 24000);
    call(finalize, 1, U(2));
    SAME(made[2].alive, 0);
    SAME(list.first != NULL, 0);
    DONE("opus");
}
