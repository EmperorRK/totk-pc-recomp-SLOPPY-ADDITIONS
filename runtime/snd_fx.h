// The effects of the sound renderer (snd_fx.c): one SndFx per effect slot of the game, each working on the mix
// buffers of the mix it belongs to.
#pragma once
#include "snd_wire.h"

typedef struct {
    float *samples;                       // the mix's buffers, one after the other
    int buffers, frame;                   // their count, and the samples in each
} SndBus;

typedef struct SndFx {
    uint8_t type, enabled, waiting;       // waiting: parameters came that the state has not taken yet
    int32_t mix, order;
    uint8_t param[0xa0];
    void *state;                          // the type's own; NULL until the effect is first needed
} SndFx;

// Takes over what the game sent for the slot; `rev` is the interface revision of the update. Stops the game on parameters no console would accept.
void snd_fx_update(SndFx *fx, const SndEffect *wire, int rev);
void snd_fx_run(SndFx *fx, const SndBus *bus, int rev);
void snd_fx_answer(const SndFx *fx, void *out, unsigned size);   // limiter and compressor meters into the update's answer
void snd_fx_drop(SndFx *fx);                                     // frees the state

// Second-order filter over a block, in place or not; z is the filter's memory.
void snd_filter(const float b[3], const float a[2], float z[2], const float *in, float *out, int n);
