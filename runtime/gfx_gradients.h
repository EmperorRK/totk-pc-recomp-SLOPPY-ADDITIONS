// The gradients of the game's texture samples, put right in a translated shader (gfx_gradients.c).
#pragma once
#include <stdint.h>

// How many samples of the SPIR-V had to be changed. Not 0: *fixed is the changed shader (malloc). Only for a shader as
// the translator made it, as a second time would change everything back.
int gfx_gradients(const uint32_t *spirv, uint64_t words, uint32_t **fixed, uint64_t *fixed_words);
