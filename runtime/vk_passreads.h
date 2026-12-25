// What a draw reads of the pass it is drawn into. Maxwell shows a shader what earlier draws of the pass wrote; Vulkan
// needs to be told, in one of three ways: an order for reads of the fragment's own pixel, a copy, or a new pass.
#pragma once
#include "gfx.h"
#include "vk.h"
#include "vk_exec.h"

// Attachments are masks: bit i colour target i, bit 8 depth. All of this is asked with the pass open.
typedef struct VkprReads VkprReads;
VkprReads *vkpr_new(int keep);          // TOTK_BIND_INC: 0 looks every texture up again, 1, 2 does so to compare

// The attachments that the textures bound for sh show, whole or in part. stage: NVN_STAGE_VS or NVN_STAGE_FS.
uint32_t vkpr_sampled(VkprReads *r, const VkExec *ex, int stage, const GfxShader *sh);

// Reads that vkpr_order does not cover, in a pass that went on through a barrier of the game (VkExec.pass_merged):
int vkpr_unordered(VkprReads *r, const VkExec *ex, const GfxShader *vs, const GfxShader *fs);   // any but a fragment's samples
uint32_t vkpr_kept(const VkExec *ex, const VkPipeState *s, uint32_t sampled);   // of sampled: written before, and not by this draw

// What was written to the attachments so far can be read by the fragments at the same pixel from here on.
void vkpr_order(VkExec *ex, uint32_t attachments);
