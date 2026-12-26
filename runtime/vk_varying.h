// The values between a vertex and a fragment shader. The two are translated apart, and what a fragment shader reads and
// the vertex shader does not write has to be added to the vertex shader, as Maxwell gives (0, 0, 0, 1) there and Vulkan
// wants every one written. For a vertex shader that is built once for all its fragment shaders, what any of them reads
// is added.
#pragma once
#include "gfx.h"

void vkvy_open(int all);                        // all: every vertex shader gets all 32 locations
// Notes that the two are drawn together.
void vkvy_meet(const GfxShader *vs, const GfxShader *fs);

// What to add to vs, a bit per location, and the types in io, which is zero for the others.
uint32_t vkvy_for_pair(const GfxShader *vs, const GfxShader *fs, GfxShaderIo io[32]);
// For all that vs has met, and for fs, which it meets now; fs NULL: as far as known.
uint32_t vkvy_for_all(const GfxShader *vs, const GfxShader *fs, GfxShaderIo io[32]);

void vkvy_counts(uint32_t *shaders, uint64_t *locations);     // that have met one, and what those read
