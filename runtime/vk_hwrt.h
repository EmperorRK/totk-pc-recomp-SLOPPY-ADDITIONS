// Tier 2 Experimental Hardware Ray Tracing (Milestone 6 — opt-in; set up at start, so turning it on needs a restart).
// Captures TotK's G-buffer clip-space triangles via per-draw disjoint VK_EXT_transform_feedback slices,
// compacts them into exact view-space triangles, builds a dynamic per-frame BLAS + TLAS
// (VK_KHR_acceleration_structure), and traces hardware-accelerated RT Sun Shadows + Hardware RTAO via VK_KHR_ray_query.
// Phase 10B: the G-buffer vertex record carries UV0 beside the clip position, and a candidate hit on a draw whose
// fragment shader can discard is tested against that draw's material texture at the barycentric UV (alpha cutout).
#pragma once
#include <stdint.h>
#include "vk.h"
#include "vk_rt_shader.h"

typedef struct VkExec VkExec;
typedef struct VkExecJob VkExecJob;

int  vk_hwrt_supported(void);                     // 1 if GPU has ray_query + accel_struct + xfb + buffer_device_address
int  vk_hwrt_xfb_enabled(void);                   // startup-constant: 1 when TOTK_HWRT was not off at start and the GPU supports it
// The menu's ray tracing levels (rt_preset). apply: writes the settings the level "off", "low", "medium" or "high"
// stands for (cfg_set, not saved); 0 for any other name. current: the level the settings add up to, "custom" when none.
int  vk_hwrt_preset_apply(const char *name);
const char *vk_hwrt_preset_current(void);
int  vk_hwrt_wanted(void);                        // 1 when HWRT is enabled and strength > 0 or debug > 0
int  vk_hwrt_pass_prepare(VkExec *ex);            // before vkCmdBeginRendering: clears XFB ring on frame start, arms pass
void vk_hwrt_alpha_stats(uint64_t *draws, uint64_t *alpha_state, uint64_t *scan_kill, uint64_t *flagged);
void vk_hwrt_draw_begin(VkExec *ex, int prim, uint32_t count, uint32_t instances, uint32_t vs_ubo_mask,
                        const VkRtPipeInfo *rt, VkImageView alpha_view, int alpha_state, int solid,
                        int two_sided);           // right before vkCmdDraw*
void vk_hwrt_draw_end(VkExec *ex);                // right after vkCmdDraw* (never active during BindPipeline!)
void vk_hwrt_pass_end(VkExec *ex);                // before vkCmdEndRendering: clears pass capture flag
void vk_hwrt_world_frame_end(void);   // at the tonemap of a frame that drew the world
void vk_hwrt_note_depth(uint32_t w, uint32_t h, uint64_t img);   // the depth image the next trace reads was picked
void vk_hwrt_frame_reset(uint32_t w, uint32_t h);                   // marks next G-buffer pass as start of a new frame
// 1 when a job before the lighting composite is due: the sun shadows go into the game's sunlight term
// (hwrt_sunlight) or the sky visibility into its ambient light (hwrt_sky)
int  vk_hwrt_sunlight_wanted(void);
// 1 when vk_hwrt_sunlight will take ambient light away and must know what the game's light volumes add to that target
int  vk_hwrt_lamps_wanted(void);
// Before the first light volume: keeps the ambient target (VkExecJob.amb) as it is then
void vk_hwrt_lamps_begin(VkExec *ex, const VkExecJob *j);
// Before the lighting composite: traces, then min-blends the ray-traced sun visibility into the lighting target's
// alpha and scales the ambient target (VkExecJob.amb) by the sky visibility
void vk_hwrt_sunlight(VkExec *ex, const VkExecJob *j);
// For the placed lights' pass (vk_wlight.c): the channel (0..3) that holds the ray-traced visibility of the light with
// this serial in this frame's trace, with the half-size RGBA8 image and its size; -1 when the trace did not take it.
int  vk_hwrt_light_vis(uint32_t serial, VkImageView *view, uint32_t *hw, uint32_t *hh);
// Detailed character shadows (hwrt_chars): the draw hook that gives the composite's character draws the full-size sun
// visibility, and the image behind VK_MATL_SUN_ID (0: none). With rt_ambient the hook gives those draws their ambient
// light from the probes too, the image behind VK_MATL_AMB_ID.
struct VkFxDraw;
int  vk_hwrt_char_draw(VkExec *ex, struct VkFxDraw *d);
int  vk_hwrt_char_view(VkImageView *view, VkImage *image);
int  vk_hwrt_char_amb_view(VkImageView *view, VkImage *image);
void vk_hwrt_exec(VkExec *ex, const VkExecJob *j);// compacts XFB -> builds BLAS/TLAS -> rayQueryEXT -> denoise & apply
void vk_hwrt_release(void);
