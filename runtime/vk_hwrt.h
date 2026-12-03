// Tier 2 Experimental Hardware Ray Tracing (Milestone 6 — opt-in, restart required).
// Captures TotK's G-buffer clip-space triangles via per-draw disjoint VK_EXT_transform_feedback slices,
// compacts them into exact view-space triangles, builds a dynamic per-frame BLAS + TLAS
// (VK_KHR_acceleration_structure), and traces hardware-accelerated RT Sun Shadows + Hardware RTAO via VK_KHR_ray_query.
#pragma once
#include <stdint.h>

typedef struct VkExec VkExec;
typedef struct VkExecJob VkExecJob;

int  vk_hwrt_supported(void);                     // 1 if GPU has ray_query + accel_struct + xfb + buffer_device_address
int  vk_hwrt_xfb_enabled(void);                   // startup-constant: 1 when TOTK_HWRT != off and GPU supports it
int  vk_hwrt_wanted(void);                        // 1 when HWRT is enabled and strength > 0 or debug > 0
int  vk_hwrt_pass_prepare(VkExec *ex);            // before vkCmdBeginRendering: clears XFB ring on frame start, arms pass
void vk_hwrt_draw_begin(VkExec *ex, int prim, uint32_t count, uint32_t instances, uint32_t vs_ubo_mask); // right before vkCmdDraw*
void vk_hwrt_draw_end(VkExec *ex);                // right after vkCmdDraw* (never active during BindPipeline!)
void vk_hwrt_pass_end(VkExec *ex);                // before vkCmdEndRendering: clears pass capture flag
void vk_hwrt_frame_reset(void);                   // marks next G-buffer pass as start of a new frame
void vk_hwrt_exec(VkExec *ex, const VkExecJob *j);// compacts XFB -> builds BLAS/TLAS -> rayQueryEXT -> denoise & apply
void vk_hwrt_release(void);
