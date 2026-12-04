// Phase 10C — full-resolution camera motion vectors for the ray tracing path (see shaders/rt_mv.comp).
// The upscalers' pass only runs with an upscaler armed; this one runs whenever hardware RT does, so SVGF and RT
// reflections have motion vectors in every configuration.
#pragma once
#include <stdint.h>
#include "vk.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct VkExec VkExec;

int  vk_rt_mv_init(VkCtx *c);
void vk_rt_mv_release(VkCtx *c);
int  vk_rt_mv_enabled(void);                                      // cfg TOTK_RT_MV, default 1
// Records this frame's pass. depth: full-res R32F linear depth view in GENERAL layout. 0 when skipped.
int  vk_rt_mv_run(VkExec *ex, VkImageView depth_view, uint32_t w, uint32_t h);
VkImageView vk_rt_mv_view(void);                                  // RG16F, GENERAL layout; VK_NULL_HANDLE if never run
uint32_t vk_rt_mv_width(void);
uint32_t vk_rt_mv_height(void);

#ifdef __cplusplus
}
#endif
