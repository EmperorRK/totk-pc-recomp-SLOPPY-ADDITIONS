// Sharp SSAA Downscale Filter — Catmull-Rom / Lanczos-3 (Milestone 4B — runtime/vk_scale.c).
// Runs in gfx_present.c whenever the cropped game image is larger than the destination swapchain rectangle.
#pragma once
#include <stdint.h>
#include "vk.h"

// Returns 1 if sharp SSAA downscaling recorded the output into dst (TRANSFER_DST_OPTIMAL), 0 to fall back to blit.
int  vk_scale_downscale(VkCommandBuffer cb, int slot, VkImage src, VkFormat src_fmt,
                        uint32_t src_w, uint32_t src_h, const int src_rect[4],
                        VkImage dst, const int dst_rect[4], int is_hdr_pq);
void vk_scale_release(void);
