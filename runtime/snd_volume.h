// The player's volumes (snd_volume.c). Everything here follows the settings while the game runs. Render thread only.
#pragma once
#include "snd_voice.h"

float snd_volume_voice(SndVoice *v);      // of the voice's category, 1 while music, effects and voices are all at 100
float snd_volume_player(void);            // TOTK_VOLUME, 0 to 2
int snd_volume_wants_silence(void);       // TOTK_BG_MUTE is on and the game's window is not in front
