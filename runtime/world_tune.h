// Live multipliers of the game's own speeds and strengths (world_tune.c).
#pragma once

// Their floats on the patch page
enum { TUNE_CLOCK = 0x100, TUNE_MAP_CURSOR = 0x104, TUNE_LENS_FLARE = 0x108 };

void world_tune_store(int slot, float v);
void world_tune_live(void);              // follows the settings: gfx_present.c window_settings_live, on a settings change
void world_tune_camera(float k[2]);      // the camera's speed left/right and up/down, 1 the game's own
