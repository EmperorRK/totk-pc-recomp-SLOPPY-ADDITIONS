// Building pipelines ahead of the draws: those of earlier runs before the game starts, the compute ones beside it, and
// everything there is a shader for once when the game is installed, for the driver's own cache.
#pragma once
#include "vk.h"

// What vk_pipekeys.h knows, on all processors, their shaders first. apart as in vkpb_key.
void vkwm_known(int apart);
void vkwm_guest_runs(void);                     // from any thread: the rest is done at a low priority

// On threads that run when nothing else wants to: compute pipelines for all shaders there are in dir, and with
// TOTK_LIB_PREBUILD_KEEP the parts of that many shaders met in play.
void vkwm_start(const char *dir);
void vkwm_stop(void);

int vkwm_translators(void);                     // how many to run at a time
int vkwm_prepare(const char *dir);              // all of shader-prepared.bin; 0: there is none
