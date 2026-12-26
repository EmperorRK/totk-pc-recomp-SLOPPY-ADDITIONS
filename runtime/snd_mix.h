// The mix graph of the sound renderer (snd_mix.c): voices into mixes, mixes into each other, effects on the way, and the
// last mix into the game's sinks. It knows neither the service that feeds it nor the device that plays it.
#pragma once
#include "snd_voice.h"

typedef struct SndMixer SndMixer;
SndMixer *snd_mix_new(const SndOpen *open);
void snd_mix_free(SndMixer *m);

// Sections of an update, as they lie in the request; a malformed one stops the game. `rev` is the update's revision.
void snd_mix_take_channels(SndMixer *m, const uint8_t *p, uint32_t bytes);
void snd_mix_take_effects(SndMixer *m, const uint8_t *p, int rev);
void snd_mix_take_splitters(SndMixer *m, const uint8_t *p, uint32_t bytes, int rev);
void snd_mix_take_mixes(SndMixer *m, const uint8_t *p, uint32_t bytes);
void snd_mix_take_sinks(SndMixer *m, const uint8_t *p);

// Their answers. An effect's is `stride` bytes: its state, and from byte 16 on what it measured.
void snd_mix_answer_effects(const SndMixer *m, uint8_t *out, uint32_t stride);
void snd_mix_answer_sinks(const SndMixer *m, SndSinkAnswer *out);

// What the game's device sink plays in a frame: channels front left and right, centre, bass, back left and right.
typedef struct {
    int channels;                         // 0: no device sink, or one without usable inputs
    const float *samples[6];              // NULL for an input the game left out
    float gain;                           // the last mix's volume
    float front, centre, back;            // the game's factors for folding six channels into two
} SndFeed;
SndFeed snd_mix_frame(SndMixer *m, SndVoice *voices, SndTally *tally);
