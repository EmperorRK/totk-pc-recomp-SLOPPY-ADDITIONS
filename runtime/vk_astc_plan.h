// How an upload of ASTC blocks is cut up for the decoder on the GPU (vk_astc.c). Sizes only, no Vulkan calls.
#pragma once
#include "vk.h"

// Scratch a step takes at most, before rounding up: the blocks, the texels and, with bc, the BC3 blocks. The pool gives
// buffers of up to 32 MiB (vk_blocks.c vk_scratch_buffer) and the deswizzle wants one beside this. More would need a
// device allocation, which took 18-27 ms on an integrated GPU for a 3000x3000 texture of 8x8 blocks.
enum { ASTC_STEP_MOST = 20 << 20 };

typedef struct {
    VkAstcRegion r;                             // a region of the caller's or a part of one: whole slices or whole rows of blocks
    uint32_t across, down;                      // blocks
    VkDeviceSize blocks_at, texels_at, bc_at;   // bytes, each from the start of its share of the scratch
    int step;
} AstcPart;

typedef struct {
    AstcPart *part;                             // in the caller's order, the texels too; the parts of a step follow one another
    int parts, steps;
    VkDeviceSize blocks, texels, bc;            // bytes, the most of all steps
    uint64_t all_texels;
} AstcPlan;

// Parts of regions that share a step share the scratch; the steps take turns with it. bc: also room for BC3 blocks, and
// parts start on a row of them. split: larger regions are cut; else each stays in one piece, however large.
void astc_plan(AstcPlan *p, const VkAstcRegion *rg, int n, uint32_t bw, uint32_t bh, int bc, int split);
void astc_plan_free(AstcPlan *p);
