// TOTK_ASTC_TIME: how long the GPU takes for ASTC textures (vk_astc_time.c). vk_astc.c vk_astc_record calls these in this
// order while it has the upload batch, so one upload is open at a time. Without the setting they do nothing.
#pragma once
#include "vk.h"

void astc_time_open(VkCommandBuffer cb, uint32_t bw, uint32_t bh, const VkAstcRegion *rg, int regions);
void astc_time_step(VkCommandBuffer cb, uint64_t texels);   // before the decoder's dispatches of a step
void astc_time_step_end(VkCommandBuffer cb);                // after them
void astc_time_close(VkCommandBuffer cb);
void astc_time_release(void);                               // the device goes
