// TOTK_SKIP_VS, TOTK_SKIP_FS, TOTK_SKIP_CS: shaders whose draws or dispatches are left out, to find the one a GPU hangs
// in and to play on without it. Up to 16 each, by the id the pass marks print or its first digits.
#pragma once
#include "gfx.h"
int vksk_draw(const GfxShader *vs, const GfxShader *fs);        // 1: leave it out
int vksk_dispatch(const GfxShader *cs);
