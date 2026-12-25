// How an NVN texture lies in memory: its size, and where each level and layer starts. The structures are in nvn_obj.h.
#pragma once
#include <stdint.h>

#include "nvn_obj.h"

void nvn_tex_layout(const nvn_texdesc *d, nvn_texlayout *o);
uint64_t nvn_tex_level_offset(const nvn_texdesc *d, unsigned level);   // from the start of a layer
// The tile a level uses, log2 of 8-row blocks and of slices: smaller than level 0's once the level is lower than a tile.
void nvn_tex_level_tiles(const nvn_texdesc *d, unsigned level, unsigned *tileH, unsigned *tileD);
// Bytes per texel, or per compressed block of bw x bh texels; 0 for a number that is no format. bw, bh may be NULL.
int nvn_fmt_bpb(int format, int *bw, int *bh);

// Rows one after another instead of tiles. A texture the CPU fills for use as a linear render target (the game's water
// height maps) carries only LINEAR_RENDER_TARGET, which means the same.
static inline int nvn_tex_is_linear(const nvn_texdesc *d) {
    return (d->flags & (NVN_TEXTURE_FLAGS_LINEAR | NVN_TEXTURE_FLAGS_LINEAR_RENDER_TARGET)) != 0;
}
uint32_t nvn_tex_linear_stride(const nvn_texdesc *d);                  // bytes from one row to the next
