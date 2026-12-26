// The sound output (snd_out.c): the renderer's frames to a playback device, and the pace the device sets.
#pragma once
#include "snd_mix.h"

typedef struct SndOut SndOut;
SndOut *snd_out_open(int rate, int frame);   // plays at once; without a device it only counts frames
void snd_out_close(SndOut *o);
void snd_out_run(SndOut *o, int on);         // off: silence, and what is queued is dropped

// Render thread. One frame of the game's sink, with the player's volumes.
void snd_out_play(SndOut *o, const SndFeed *feed);
// When to render the next frame, at kern_now_ns `now`: 0 at once, a number of ns to wait, or below 0 when no device
// sets the pace (none open, switched off, or it has stopped asking).
int64_t snd_out_pace(SndOut *o, uint64_t now);

int snd_out_channels(void);                  // 2 or 6 for the whole run (TOTK_AUDIO_CHANNELS); any thread
float snd_out_game_volume(void);             // the volume the game gave the output device, 1 at the start
void snd_out_set_game_volume(float v);
