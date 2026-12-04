// Pre-HUD SMAA 1x Anti-Aliasing (Milestone 4A — runtime/vk_smaa.c).
// Runs immediately after Stage 2 colour grading on 16F scene alias A (before HUD compositing).
#pragma once
#include <stdint.h>
#include "vk.h"

typedef struct VkExec VkExec;

int  vk_smaa_wanted(void);   // 1 when TOTK_SMAA != off
void vk_smaa_exec(VkExec *ex, VkImage scene_img, VkImageView scene_view,
                  VkImage scratch_img, VkImageView scratch_view, uint32_t w, uint32_t h);
void vk_smaa_release(void);
