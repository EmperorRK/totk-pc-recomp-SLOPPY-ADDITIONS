// The port's own temporal anti-aliasing, an engine of the scene upscaler (scene_upscaler = taa). See vk_taa.c.
#pragma once
#include "vk.h"

typedef struct {
    VkImageView color, depth, motion;   // the jittered scene, its depth, motion in render pixels (vk_dlaa.c mv_pass)
    VkImageView out;                    // RGBA16F storage image of the output size
    uint32_t w, h, ow, oh;
    float jx, jy;
    int reset;                          // no history: the last frame was another place
} VkTaaFrame;

int  vk_taa_run(VkCommandBuffer cb, const VkTaaFrame *f);   // 0: its pipeline or images could not be made
void vk_taa_release(void);
