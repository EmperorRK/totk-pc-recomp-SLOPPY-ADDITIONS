// The console's Opus decoder (nn::codec, hardware Opus) with libopus.
//
// The game owns a decoder as a block of its memory, and that address names it here. A Decoder is not changed while it
// lives, except for libopus' state under `busy`. A call takes a reference first, so the game may finish or start over
// a decoder that another of its threads still uses.
#include <limits.h>
#include <opus/opus.h>
#include <stdlib.h>

#include "audio_cat.h"
#include "host.h"
#include "platform/platform.h"

enum { INVALID = 0x1fcd1 };                      // the result for arguments the console would refuse
enum { WORK_BYTES = 0x9000 };                    // what the game has to reserve; it stays unused

typedef struct Decoder {
    struct Decoder *next;
    uint64_t address;
    int rate, channels;
    volatile int32_t users;                      // the list counts as one
    PlatMutex busy;
    OpusDecoder *opus;
    int cat;                                     // the volume its sound follows (audio_cat.c)
} Decoder;
static struct { PlatMutex lock; Decoder *first; } list = {.lock = PLAT_MUTEX_INIT};

static void leave(Decoder *d) {
    if (!d || plat_dec32(&d->users)) return;
    opus_decoder_destroy(d->opus);
    free(d);
}

// Takes the decoder of this address out of the list, if there is one, and puts `with` in its place. The caller leaves
// the one it gets.
static Decoder *exchange(uint64_t address, Decoder *with) {
    plat_mutex_lock(&list.lock);
    Decoder **at = &list.first;
    while (*at && (*at)->address != address) at = &(*at)->next;
    Decoder *old = *at;
    if (old) *at = old->next;
    if (with) with->next = list.first, list.first = with;
    plat_mutex_unlock(&list.lock);
    return old;
}

static Decoder *enter(Cpu *c, const char *call) {
    const uint64_t address = arg_x(c, 0);
    plat_mutex_lock(&list.lock);
    Decoder *d = list.first;
    while (d && d->address != address) d = d->next;
    if (d) plat_inc32(&d->users);
    plat_mutex_unlock(&list.lock);
    if (!d) rt_fatal("Opus: %s on %#llx, which is no decoder", call, (unsigned long long)address);
    return d;
}

static int playable(int rate, int channels) {
    return (channels == 1 || channels == 2) && (rate == 48000 || rate == 24000 || rate == 16000 || rate == 12000 || rate == 8000);
}

// size_t GetHardwareOpusDecoderWorkBufferSize(int rate, int channels, int option)
static void work_size(Cpu *c) { ret_x(c, playable((int)arg_x(c, 0), (int)arg_x(c, 1)) ? WORK_BYTES : 0); }

// Result InitializeHardwareOpusDecoder(decoder, int rate, int channels, void *work, size_t bytes, int option)
static void initialize(Cpu *c) {
    const int rate = (int)arg_x(c, 1), channels = (int)arg_x(c, 2);
    if (!arg_x(c, 0) || !playable(rate, channels) || arg_x(c, 4) < WORK_BYTES) {
        ret_x(c, INVALID);
        return;
    }
    int error = OPUS_OK;
    Decoder *d = calloc(1, sizeof *d);
    if (d) d->opus = opus_decoder_create(rate, channels, &error);
    if (!d || !d->opus) rt_fatal("Opus: no decoder for %d Hz, %d channels: %s", rate, channels, d ? opus_strerror(error) : "out of memory");
    d->address = arg_x(c, 0);
    d->rate = rate;
    d->channels = channels;
    d->users = 1;
    plat_mutex_init(&d->busy);
    leave(exchange(d->address, d));
    ret_x(c, 0);
}

static void finalize(Cpu *c) {
    Decoder *d = exchange(arg_x(c, 0), NULL);
    if (!d) rt_fatal("Opus: Finalize on %#llx, which is no decoder", (unsigned long long)arg_x(c, 0));
    leave(d);
}

static void sample_rate(Cpu *c) {
    Decoder *d = enter(c, "GetSampleRate");
    ret_x(c, (uint64_t)d->rate);
    leave(d);
}

static void channel_count(Cpu *c) {
    Decoder *d = enter(c, "GetChannelCount");
    ret_x(c, (uint64_t)d->channels);
    leave(d);
}

static void reset(Cpu *c) {
    Decoder *d = enter(c, "Reset");
    plat_mutex_lock(&d->busy);
    const int error = opus_decoder_ctl(d->opus, OPUS_RESET_STATE);
    plat_mutex_unlock(&d->busy);
    leave(d);
    ret_x(c, error == OPUS_OK ? 0 : INVALID);
}

// A packet of the game: its size and the range coder's state at its end, both big-endian, then the Opus data. The state
// shows whether we decoded what the encoder meant; some of the game's encoders left it 0.
enum { PACKET_HEAD = 8 };
static uint32_t big_endian(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

// Returns the samples of each channel, below 0 for a packet or a buffer that cannot be used.
static int decode_packet(Decoder *d, const uint8_t *in, uint32_t bytes, int16_t *out, uint64_t room) {
    const uint64_t most = room / (sizeof *out * (unsigned)d->channels);
    if (most > INT_MAX) return OPUS_BAD_ARG;
    uint32_t state = 0;
    plat_mutex_lock(&d->busy);
    const int samples = opus_decode(d->opus, in + PACKET_HEAD, (opus_int32)bytes, out, (int)most, 0);
    if (samples >= 0) opus_decoder_ctl(d->opus, OPUS_GET_FINAL_RANGE(&state));
    if (samples > 0) d->cat = audio_cat_decoded(d->cat, (uintptr_t)in, (uintptr_t)out, (uint64_t)samples * sizeof *out * (unsigned)d->channels);
    plat_mutex_unlock(&d->busy);
    static volatile int32_t told;
    const uint32_t meant = big_endian(in + 4);
    if (samples >= 0 && bytes && meant && state != meant && !plat_xchg32(&told, 1))
        rt_log("Opus: a packet of %u bytes ends in state %#x instead of %#x (told once)", bytes, state, meant);
    return samples;
}

// Result DecodeOpusInterleavedWithHardware(decoder, size_t *used, int *samples, int16_t *out, size_t out_bytes,
// const void *in, size_t in_bytes)
static void decode(Cpu *c) {
    size_t *used = arg_p(c, 1);
    int *samples = arg_p(c, 2);
    int16_t *out = arg_p(c, 3);
    const uint8_t *in = arg_p(c, 5);
    const uint64_t have = arg_x(c, 6);
    const uint32_t bytes = in && have >= PACKET_HEAD ? big_endian(in) : UINT32_MAX;
    if (!used || !samples || !out || bytes > INT_MAX || bytes > have - PACKET_HEAD) {
        ret_x(c, INVALID);
        return;
    }
    Decoder *d = enter(c, "Decode");
    const int got = decode_packet(d, in, bytes, out, arg_x(c, 4));
    leave(d);
    if (got < 0) {
        rt_log("Opus: a packet of %u bytes was not decoded: %s", bytes, opus_strerror(got));
        ret_x(c, INVALID);
        return;
    }
    *used = PACKET_HEAD + bytes;
    *samples = got;
    ret_x(c, 0);
}

HOST_OVERRIDE("_ZN2nn5codec36GetHardwareOpusDecoderWorkBufferSizeEiii", work_size);
HOST_OVERRIDE("_ZN2nn5codec29InitializeHardwareOpusDecoderEPNS0_23HardwareOpusDecoderTypeEiiPvmi", initialize);
HOST_OVERRIDE("_ZN2nn5codec27FinalizeHardwareOpusDecoderEPNS0_23HardwareOpusDecoderTypeE", finalize);
HOST_OVERRIDE("_ZN2nn5codec32GetHardwareOpusDecoderSampleRateEPKNS0_23HardwareOpusDecoderTypeE", sample_rate);
HOST_OVERRIDE("_ZN2nn5codec34GetHardwareOpusDecoderChannelCountEPKNS0_23HardwareOpusDecoderTypeE", channel_count);
HOST_OVERRIDE("_ZN2nn5codec24ResetHardwareOpusDecoderEPNS0_23HardwareOpusDecoderTypeE", reset);
HOST_OVERRIDE("_ZN2nn5codec33DecodeOpusInterleavedWithHardwareEPNS0_23HardwareOpusDecoderTypeEPmPiPsmPKvm", decode);
