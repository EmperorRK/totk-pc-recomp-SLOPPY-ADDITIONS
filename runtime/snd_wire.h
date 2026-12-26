// What the game's sound library and the audio renderer service send each other in RequestUpdate, byte for byte.
// The game's own nn::audio code writes the requests and reads the answers, so nothing here can be chosen freely: the
// asserts hold every size, and the offsets that later fields depend on.
//
// A request is a SndUpdateHead with the size of each section, then the sections back to back in the order
// snd_service.c lists them. Numbers marked Q14 are fixed point: 0x4000 is 1.0.
#pragma once
#include <stddef.h>
#include <stdint.h>

#define SND_SIZE(type, bytes) _Static_assert(sizeof(type) == (bytes), #type " size")
#define SND_AT(type, field, offset) _Static_assert(offsetof(type, field) == (offset), #type "." #field " offset")

// ---- opening a renderer
typedef struct {
    int32_t rate, frame_samples;          // output samples per second; samples per render frame
    int32_t mix_buffers, submixes, voices, sinks, effects, perf_frames;
    uint8_t voice_drop, unused, device, execution_mode;
    int32_t splitters, splitter_dests;
    uint32_t external_context, revision;
} SndOpen;
SND_SIZE(SndOpen, 0x34);

// The interface revision is the text "REV" and one character, '0' + number: REV11 for 1.2.1, REV15 for 1.4.3.
#define SND_REV_WORD(n) (0x30564552u + ((uint32_t)(n) << 24))
static inline int snd_rev(uint32_t word) { return (int)(word >> 24) - '0'; }

// ---- the update's frame: section sizes in bytes, the same layout for the request and the answer
typedef struct {
    uint32_t revision;
    uint32_t behavior, pools, voices, channels, effects, mixes, sinks, perf, splitters, render_info;
    uint32_t unused[4], total;
} SndUpdateHead;
SND_SIZE(SndUpdateHead, 0x40);

typedef struct { uint64_t address, size; uint32_t state, unused[3]; } SndPool;
typedef struct { uint32_t state, unused[3]; } SndPoolAnswer;
SND_SIZE(SndPool, 0x20);
SND_SIZE(SndPoolAnswer, 0x10);
enum { SND_POOL_ASK_DETACH = 2, SND_POOL_DETACHED, SND_POOL_ASK_ATTACH, SND_POOL_ATTACHED };

// ---- voices
typedef struct { uint32_t id; float gain[24]; uint8_t in_use, unused[11]; } SndChannelGains;   // one voice channel into 24 buffers
SND_SIZE(SndChannelGains, 0x70);

typedef struct { uint8_t on, unused; int16_t b[3], a[2]; } SndFilterQ14;   // y = b0 x + b1 x' + b2 x'' + a1 y' + a2 y''
typedef struct { uint8_t on, unused[3]; float b[3], a[2]; } SndFilter;     // the same in REV15's floats
SND_SIZE(SndFilterQ14, 0xc);
SND_SIZE(SndFilter, 0x18);

typedef struct {
    uint64_t address, size;
    int32_t start, end;                   // the samples to play: [start, end)
    uint8_t loop, last_of_stream, taken, unused;   // taken: the service has seen this buffer in an earlier update
    int32_t loop_count;                   // below 0: endless
    uint64_t context_address, context_size;        // ADPCM: the decoder state at `start`
    int32_t loop_start, loop_end;
} SndBuffer;
SND_SIZE(SndBuffer, 0x38);

typedef struct {
    uint32_t id, node;
    uint8_t is_new, in_use, play, format;
    uint32_t rate;
    int32_t priority, sort_order;
    uint32_t channels;
    float pitch, volume;
} SndVoiceHead;                           // up to the filters, whose size depends on the revision
SND_SIZE(SndVoiceHead, 0x24);
typedef struct __attribute__((packed, aligned(4))) {   // it starts 4 bytes past a multiple of 8 in both revisions
    uint32_t buffer_count;
    uint16_t buffer_index, unused0;       // the buffer the game's side plays now
    uint32_t unused1;
    uint64_t extra_address, extra_size;   // ADPCM: 8 pairs of coefficients
    int32_t mix;
    uint32_t splitter;
    SndBuffer buffers[4];
    int32_t channel_ids[6];
    uint8_t clear_drops, flush_count, unused2[2], flags, unused3, quality, unused4[17];
} SndVoiceTail;                           // from the filters on
SND_SIZE(SndVoiceTail, 0x134);
SND_AT(SndVoiceTail, extra_address, 0x0c);
SND_AT(SndVoiceTail, buffers, 0x24);
SND_AT(SndVoiceTail, channel_ids, 0x104);
enum { SND_VOICE_BYTES = 0x170, SND_VOICE_BYTES_REV15 = 0x188 };
enum { SND_PLAY, SND_STOP, SND_PAUSE };
enum { SND_PCM8 = 1, SND_PCM16, SND_PCM24, SND_PCM32, SND_FLOAT, SND_ADPCM };
typedef struct { uint64_t played; uint32_t buffers_done, drops; } SndVoiceAnswer;
SND_SIZE(SndVoiceAnswer, 0x10);

// ---- mixes and splitters
#define SND_NONE 0xffffffffu              // no splitter
typedef struct {
    float volume;
    uint32_t rate;
    int32_t buffers;                      // the mix buffers it owns; mixes take theirs from the renderer's in id order
    uint8_t in_use, dirty, unused0[2];
    int32_t id;
    uint32_t effects, node, unused1[2];
    float gain[24][24];                   // from this mix's buffer into the destination's
    int32_t dest;
    uint32_t dest_splitter, unused2;
} SndMix;
SND_SIZE(SndMix, 0x930);
#define SND_DIRTY_MIXES 0xcafebabeu       // a mix section with only the changed mixes: this, their count, 0x20 bytes in all

#define SND_SPLIT_HEAD 0x48444e53u        // "SNDH": magic, splitter count, destination count; 0x20 bytes
#define SND_SPLIT_INFO 0x49444e53u        // "SNDI": magic, id, rate, destination count, then the ids and 12 unused bytes
#define SND_SPLIT_DEST 0x44444e53u        // "SNDD": magic, id, 24 gains, mix, (REV12 on: two filters), in use
enum { SND_SPLIT_HEAD_BYTES = 0x20, SND_SPLIT_INFO_BYTES = 0x10, SND_SPLIT_INFO_TAIL = 12 };

// ---- sinks
typedef struct {
    uint8_t type, in_use, unused0[2];
    uint32_t node;
    uint64_t unused1[3];
    union {
        struct {
            char name[0x100];
            uint32_t inputs;
            int8_t input[6];
            uint8_t unused, downmix_on;
            float downmix[4];             // front, centre, surround, LFE
        } device;
        struct {
            uint64_t address;
            uint32_t size, channels, samples, last_read;
            uint8_t format, unused[3], input[6], unused2[2];
        } ring;
    };
} SndSink;
SND_SIZE(SndSink, 0x140);
SND_AT(SndSink, device.inputs, 0x120);
SND_AT(SndSink, ring.input, 0x3c);
enum { SND_SINK_DEVICE = 1, SND_SINK_RING };
typedef struct { uint32_t written_at, unused[7]; } SndSinkAnswer;
SND_SIZE(SndSinkAnswer, 0x20);

// ---- effects
typedef struct {
    uint8_t type, is_new, enabled, unused0;
    int32_t mix;
    uint64_t buffer_address, buffer_size;
    int32_t order;                        // effects of one mix run in this order
    uint32_t unused1;
    uint8_t param[0xa0];                  // one of the SndFx* structures below
} SndEffect;
SND_SIZE(SndEffect, 0xc0);
enum { SND_FX_MIX = 1, SND_FX_AUX, SND_FX_DELAY, SND_FX_REVERB, SND_FX_REVERB3D, SND_FX_FILTER, SND_FX_LIMITER,
       SND_FX_CAPTURE, SND_FX_COMPRESSOR, SND_FX_TYPES };
// `status` in the parameters: 0 start over, 1 changed, 2 as before.
enum { SND_FX_FRESH, SND_FX_CHANGED, SND_FX_SAME };

typedef struct { uint8_t in[24], out[24]; float gain[24]; uint32_t count; } SndFxMix;
SND_SIZE(SndFxMix, 148);

typedef struct { uint8_t in[6], out[6]; uint16_t channels_max, channels; } SndFxPorts;   // how the effects below begin

typedef struct {
    uint8_t in[24], out[24];
    uint32_t channels, rate, capacity, channels_max;
    uint64_t send, send_samples, back, back_samples;   // two rings in the game's memory (SndFxRing)
    uint32_t sample_bytes, total, frame;
} SndFxAux;                               // also SND_FX_CAPTURE, which has only the send ring
SND_AT(SndFxAux, send, 64);
typedef struct { uint32_t cpu[16], dsp[16]; int32_t samples[]; } SndFxRing;
enum { SND_RING_READ, SND_RING_WRITE, SND_RING_LOST, SND_RING_TOTAL };   // words of each half

typedef struct {
    SndFxPorts p;
    uint32_t delay_max, delay;            // ms
    uint32_t rate, in_gain, feedback, wet, dry, spread, lowpass;   // Q14
    uint8_t status;
} SndFxDelay;
SND_AT(SndFxDelay, status, 52);

typedef struct {
    SndFxPorts p;
    int32_t khz;                          // Q14, as every number but the modes
    int32_t early_mode, early_gain, pre_delay, late_mode, late_gain, decay, hf_decay, coloration, in_gain, wet, dry;
    uint8_t status;
} SndFxReverb;
SND_AT(SndFxReverb, status, 64);

typedef struct {
    SndFxPorts p;
    uint32_t unused, rate;
    float room_hf, hf_reference, decay, hf_decay, room, early, late, diffusion;   // gains in 1/100 dB
    float early_delay, late_delay, density, dry;   // seconds, percent, factor
    uint8_t status;
} SndFxReverb3d;
SND_AT(SndFxReverb3d, status, 72);

typedef struct { uint8_t in[6], out[6]; int16_t b[3], a[2]; uint8_t channels, status; } SndFxFilterQ14;
typedef struct { uint8_t in[6], out[6]; uint32_t unused; float b[3], a[2]; uint8_t channels, status, unused2[2]; } SndFxFilter;
SND_SIZE(SndFxFilterQ14, 24);
SND_SIZE(SndFxFilter, 40);

typedef struct {
    SndFxPorts p;
    int32_t rate, lookahead_max, attack_us, release_us, lookahead;
    float attack, release, threshold, in_gain, out_gain;
    int32_t delay, delay_max;             // samples
    uint8_t status, statistics, reset_statistics, unused;
} SndFxLimiter;
SND_SIZE(SndFxLimiter, 68);

typedef struct {
    SndFxPorts p;
    int32_t rate;
    float threshold, ratio;               // dB
    int32_t attack_us, release_us;
    float detector, attack, release, out_gain;   // smoothing factors 0..1; dB
    uint8_t status, makeup, statistics, reset_statistics;
} SndFxCompressor;
SND_AT(SndFxCompressor, status, 52);
