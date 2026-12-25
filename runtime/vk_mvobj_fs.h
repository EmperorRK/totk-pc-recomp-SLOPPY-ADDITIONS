// The per-object motion fragment shader (runtime/shaders/mvobj_fs.frag) and where in it the input location stands,
// which mo_fs() in vk_exec_draw.c sets to the location the vertex shader writes last frame's position to.
#pragma once
#include "mvobj_fs_spv.h"

#define MVOBJ_FS_LOCATION_WORD mvobj_fs_location_word()

// The index of the stand-in location 31 in mvobj_fs_spv: the third operand of the only "OpDecorate x Location 31".
static inline uint32_t mvobj_fs_location_word(void) {
    enum { HEADER_WORDS = 5, OP_DECORATE = 71, LOCATION = 30, STAND_IN = 31 };
    const uint32_t n = sizeof mvobj_fs_spv / 4, *w = mvobj_fs_spv;
    for (uint32_t i = HEADER_WORDS; i + 3 < n && w[i] >> 16; i += w[i] >> 16)
        if (w[i] == (4u << 16 | OP_DECORATE) && w[i + 2] == LOCATION && w[i + 3] == STAND_IN) return i + 3;
    return 0;   // breaks the module's magic number, which gfx_shader_own rejects
}
