// Hardware Vulkan MSAA (2x / 4x / 8x) for TotK's deferred + forward hybrid renderer.
// Layer A: N-sample MSAA G-buffer with depth-cluster smart resolve (zero phantom depth halos, flag preservation).
// Layer B: N-sample MSAA forward 3D passes on S.scene + D32F with subpixel depth testing & Karis HDR resolve.
// Layer C: Exact hardware subpixel coverage deferred silhouette blending right after lighting composite.
#pragma once
#include <vulkan/vulkan.h>

typedef struct VkExec VkExec;
typedef struct VkExecJob VkExecJob;
typedef struct VkExecTarget VkExecTarget;

int  vk_msaa_max_samples(void);           // highest supported sample count on GPU (1, 2, 4, or 8)
int  vk_msaa_upscaler_blocked(void);      // 1 if DLSS / FSR 3 / FSR 4 temporal upscaling is active (MSAA yields)
int  vk_msaa_samples(void);               // effective live sample count (1 = off, or 2 / 4 / 8)
int  vk_msaa_sample_shading(void);        // 1 if TOTK_MSAA_SHADING=supersample and GPU supports sampleRateShading
int  vk_msaa_wanted(void);                // 1 when MSAA is active (samples > 1)

// Called on OP_CLEAR_COLOR / OP_CLEAR_DS before 1x clear so MSAA companions use LOAD_OP_CLEAR cleanly (no MSAA ClearImage VUID).
void vk_msaa_capture_clear_color(const VkExecTarget *t, const VkClearColorValue *cv);
void vk_msaa_capture_clear_ds(const VkExecTarget *t, const VkClearDepthStencilValue *dsv);

// Pass lifecycle hooks in vk_passes.c (called outside render pass before the pass's barrier and vkCmdBeginRendering, and on flush).
void vk_msaa_flush(VkExec *ex);           // resolves any dirty MSAA G-buffer or forward scene back to 1x
int  vk_msaa_will_attach(const VkExec *ex); // 1 if upcoming pass will use MSAA companions (keeps 1x targets in GENERAL)
void vk_msaa_pre_pass(VkExec *ex);        // before the pass's barrier: resolves incompatible dirty MSAA targets
int  vk_msaa_attach(VkExec *ex, VkRenderingAttachmentInfo ca[8], VkRenderingAttachmentInfo *da);
void vk_msaa_frame_end(void);             // resets per-frame state at tonemap done

// Layer C: runs in vk_scene_exec right after lighting composite (before HWRT / XeGTAO / SSR / DoF).
void vk_msaa_lit_edge_exec(VkExec *ex, const VkExecJob *j);
void vk_msaa_release(void);
