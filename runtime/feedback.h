// Draws that sample a target of the pass they are drawn in, at their own pixel. The console's GPU gives them what earlier
// draws wrote; in Vulkan that takes a barrier, a layout of its own, a copy of the target, or cutting the draw into runs.
#pragma once
#include "vk.h"
#include "vk_exec.h"
#include "vk_passreads.h"

// Before a draw with fragment shader fs is recorded, and before its descriptors are made: what it samples of the open
// pass is ready then. Gives the attachments (bit i colour i, bit 8 depth) it goes on sampling as such, in the feedback
// layout; the pipeline has to know.
uint32_t feedback_prepare(VkExec *ex, VkprReads *reads, const GfxShader *fs);
// The copies it samples instead of the targets; 0: none. A descriptor made with another number may name another copy.
uint64_t feedback_binding_key(const VkExec *ex);
// Notes what a draw of this state writes. With sampled (from feedback_prepare) not 0: gives the colour targets among it.
uint32_t feedback_written(VkExec *ex, const VkPipeState *s, uint32_t sampled);

typedef struct {
    uint32_t self, written;     // colour targets it samples and writes; those it writes
    int position;               // its vertex shader reads a position of three floats from location 0
} FbDraw;
typedef struct FbSplits FbSplits;       // one recording context's memory of how draws were cut
// Records an indexed draw whose surfaces lie on each other as runs with a barrier between them. 0: nothing recorded, it is
// to be drawn whole.
int feedback_split(VkExec *ex, FbSplits **kept, const FbDraw *loop, const VkPipeState *st, const p_draw_idx *d, int host_readable);
void feedback_forget_splits(FbSplits **kept);
void feedback_copies_release(VkCtx *c);         // the device is idle
// Also here: vk_exec_snapshot_of and vk_exec_feedback_cleared (vk_exec.h).
