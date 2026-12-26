// The few names of libopus that runtime/ov_opus.c uses, for tests/opus_test.c, which is the decoder itself.
#pragma once
#include <stdint.h>
typedef int32_t opus_int32;
typedef uint32_t opus_uint32;
typedef struct OpusDecoder OpusDecoder;
enum { OPUS_OK = 0, OPUS_BAD_ARG = -1 };
#define OPUS_RESET_STATE 4028
#define OPUS_GET_FINAL_RANGE(p) 4031, (p)
OpusDecoder *opus_decoder_create(opus_int32 rate, int channels, int *error);
void opus_decoder_destroy(OpusDecoder *d);
int opus_decode(OpusDecoder *d, const unsigned char *data, opus_int32 bytes, int16_t *pcm, int frame_size, int fec);
int opus_decoder_ctl(OpusDecoder *d, int request, ...);
const char *opus_strerror(int error);
