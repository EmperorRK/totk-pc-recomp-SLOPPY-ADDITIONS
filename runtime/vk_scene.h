// Shared per-frame scene tracker, Hi-Z depth pyramid, pass classifier, and Phase 1.0 audit hooks.
// Unifies G-buffer/lighting/composite/tonemap/HUD pass discovery for XeGTAO, Photo-Mode DoF,
// Stage 2 Colour Grading, Tier 1 Hi-Z SSR/SSGI, UltraCam Hide HUD, and Tier 2 experimental HW RT.
#pragma once
#include <stdint.h>
#include "vk.h"

typedef struct VkExec VkExec;
typedef struct VkExecJob VkExecJob;

typedef enum VkScenePassKind {
    SCENE_PASS_OTHER = 0,
    SCENE_PASS_GBUF,
    SCENE_PASS_SHADOW,
    SCENE_PASS_LIGHTING,
    SCENE_PASS_COMPOSITE,
    SCENE_PASS_TONEMAP,
    SCENE_PASS_HUD,
} VkScenePassKind;

// 1 if any enabled post-composite scene effect needs VK_IMAGE_USAGE_STORAGE_BIT on B10G11R11 scene targets.
int vk_scene_needs_storage(void);

// Replay / chunk-scan hooks (mirror vk_contact_* ordering).
int vk_scene_plan(const VkExec *ex, int pass, VkExecJob *j);
void vk_scene_exec(VkExec *ex, const VkExecJob *j);
void vk_scene_pass_begin(VkExec *ex);
void vk_scene_flush(VkExec *ex);

// Classify current render pass (used by Hide HUD & Tier 2 XFB capture building blocks).
VkScenePassKind vk_scene_classify_pass(const VkExec *ex);

// Post-tonemap / HUD tracking (used by UltraCam Hide HUD).
void vk_scene_mark_tonemap_done(uint32_t w, uint32_t h);
int  vk_scene_after_tonemap(uint32_t *w, uint32_t *h);

typedef struct VkSceneCam {
    int valid;
    int prev_valid;
    float view[12];          // c4 rows 0..2 (3x4 row-major world->view)
    float vp[16];            // c4 rows 3..6 (4x4 row-major world->clip)
    float prev_vp[16];       // previous frame's VP
    float proj[16];          // c4 rows 7..10 (4x4 row-major view->clip)
    float cam_world[3];      // exact camera world position (-R^T * t)
    float prev_cam_world[3];
    float cam_fwd[3];        // world-space forward direction (-row2 of R)
    float sun_view[3];       // normalized view-space direction toward sun
    float sun_world[3];      // normalized world-space direction toward sun (R^T * sun_view)
    float px, py, znear, zfar;
} VkSceneCam;

// Current frame's world-space camera & sun snapshot (valid during vk_scene_exec / RT passes).
const VkSceneCam *vk_scene_camera(void);

// Shared 5-level R32F Hi-Z depth pyramid built on demand from the G-buffer linear depth target.
// Returns full-mip sampled view (levels 0..4) or VK_NULL_HANDLE if unavailable.
VkImageView vk_scene_hiz_view(uint32_t *w, uint32_t *h, uint32_t *levels);

// Phase 1.0 read-only audit hooks (log once per session).
void vk_scene_audit_shader(const uint32_t *spirv, uint64_t words, int *is_tonemap_out);
void vk_scene_audit_tonemap_draw(const VkExec *ex, const GfxShader *fs);
void vk_scene_audit_swapchain_formats(const VkSurfaceFormatKHR *fmts, uint32_t n);

void vk_scene_release(void);
