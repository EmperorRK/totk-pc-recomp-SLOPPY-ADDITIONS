// Per-Call & Per-Option Hardware GPU + CPU Graphics Pipeline Profiler (Phase 9).
// Uses zero-stall ring-buffered Vulkan timestamp queries (vkCmdWriteTimestamp2 via vk_rec.h)
// read back asynchronously on vk_sync's completion thread, plus present-thread queries synced
// to gfx_present's swapchain fence. Zero overhead when disabled.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <vulkan/vulkan.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    PROF_GRP_GAME = 0,
    PROF_GRP_MSAA,
    PROF_GRP_HWRT,
    PROF_GRP_SCENE,
    PROF_GRP_GTAO,
    PROF_GRP_SSRT,
    PROF_GRP_DOF,
    PROF_GRP_COLOR,
    PROF_GRP_SMAA,
    PROF_GRP_UPSCALER,
    PROF_GRP_PRESENT,
    PROF_GRP_COUNT
} VkProfGroup;

typedef enum {
    // Base game (TotK) native render/compute stages
    PROF_GAME_PREPASS = 0,
    PROF_GAME_GBUF,
    PROF_GAME_DEPTH,
    PROF_GAME_DECAL,
    PROF_GAME_SHADOW,
    PROF_GAME_LIGHT,
    PROF_GAME_COMP,
    PROF_GAME_FWD,
    PROF_GAME_BLOOM,
    PROF_GAME_TONEMAP,
    PROF_GAME_HUD,
    PROF_GAME_OTHER,
    // Hardware Vulkan MSAA (Phase 7)
    PROF_MSAA_EXPAND_R32,
    PROF_MSAA_GBUF_RES,
    PROF_MSAA_LIT_EDGE,
    PROF_MSAA_FWD_EXP,
    PROF_MSAA_FWD_RES,
    // Hardware Ray Tracing (Milestone 6 & Phase 10)
    PROF_RT_XFB_CLEAR,
    PROF_RT_COMPACT,
    PROF_RT_BLAS,
    PROF_RT_CELL_BAKE,
    PROF_RT_TLAS,
    PROF_RT_SHARC,
    PROF_RT_SHADOW_AO,
    PROF_RT_REFLECT,
    PROF_RT_GI,
    PROF_RT_DENOISE,
    // Shared scene foundation
    PROF_SCENE_HIZ,
    PROF_SCENE_MV,
    // XeGTAO (Milestone 3)
    PROF_GTAO_TRACE,
    PROF_GTAO_DENOISE,
    PROF_SHAFTS,   // sun shafts (vk_shafts.c): the sky, the march and the apply
    PROF_MBLUR,    // camera motion blur (vk_mblur.c): the blur and the copy back
    PROF_BEAMS,    // light beams (vk_beams.c): the march through the shadow maps and the apply
    PROF_WET,      // wet surfaces (vk_wet.c): the open sky, the reflections and the apply
    PROF_WATER,    // realistic water (vk_water.c): the water in the G-buffer, changed before it is lit
    PROF_SKYCOLOR, // sky and environment colour (vk_skycolor.c): one span per image recoloured
    PROF_VFOG,     // volumetric fog (vk_vfog.c): the march and the apply
    PROF_PARTICLES,   // particles (vk_particles.c): the search for drips and the draws into the scene
    PROF_RAIN_LENS,   // rain on the lens (vk_rain_lens.c): the copy and the drops
    PROF_MAP_FOG,  // fog of war on the map (vk_map_fog.c): the shade over the tiles
    PROF_WLIGHT,   // placed lights (vk_wlight.c): the shading of every light in one pass
    PROF_CONTACT,  // contact shadows (vk_contact.c): the march, in one pass
    PROF_EYELIGHT, // eye light (vk_eyelight.c): the catchlights and the floor in one pass
    PROF_DIST_FADE,// smooth distance fade-in (vk_distfade.c)
    PROF_OUTLINE,  // outlines around enemies and items (vk_outline.c)
    // Tier 1 SSRT (Milestone 5)
    PROF_SSRT_SSR,
    PROF_SSRT_SSGI,
    PROF_SSRT_DENOISE,
    PROF_SSRT_APPLY,
    // Photo-Mode HDR Bokeh DoF (Milestone 2)
    PROF_DOF_BOKEH,
    // Scene-Stage Colour Grading (Milestone 1)
    PROF_COLOR_STAGE2,
    PROF_COLOR_SDR10,
    PROF_EXPOSURE,    // adaptive exposure (vk_exposure.c): the measurement and the scaling
    PROF_DEPTH_FX,    // depth effects (vk_post.c): the focus and the pass
    PROF_WATERCOLOR,  // watercolor (vk_post.c)
    PROF_DEBAND,      // debanding (vk_post.c)
    PROF_SHARPEN,     // sharpening (vk_post.c)
    PROF_MIRROR,      // the mirrored world (vk_post.c)
    PROF_RETRO,       // retro screen filters (vk_post.c)
    // Pre-HUD SMAA 1x (Milestone 4)
    PROF_SMAA_EDGE,
    PROF_SMAA_WEIGHT,
    PROF_SMAA_BLEND,
    // Temporal Upscaler (DLSS / FSR 3 / FSR 4)
    PROF_UP_MV,
    PROF_UP_EVAL,
    // Present & ImGui Overlay
    PROF_PRES_SCALE,
    PROF_PRES_OVERLAY,
    PROF_SCOPE_COUNT
} VkProfScope;

typedef struct VkProfSpan {
    int slot;          // ring slot (or present slot); -1 if inactive
    int span;          // span index inside slot
    uint64_t cpu_t0;   // plat_now_ns() at begin
} VkProfSpan;

typedef struct VkProfScopeStat {
    float gpu_ms;      // EMA-smoothed GPU duration (ms)
    float gpu_peak_ms; // 1-second peak GPU duration (ms)
    float gpu_last_ms; // latest single-frame GPU duration (ms)
    float cpu_ms;      // EMA-smoothed CPU record duration (ms)
    float base_gpu_ms; // pinned baseline GPU ms (when has_baseline == 1)
    uint32_t calls;    // passes / dispatches per frame
    uint32_t draws;    // draw calls summed inside scope
    int active;        // 1 if timed in the last ~1 second
} VkProfScopeStat;

typedef struct VkProfGroupStat {
    float gpu_ms;
    float gpu_peak_ms;
    float cpu_ms;
    float base_gpu_ms;
    uint32_t calls;
    uint32_t draws;
    int active;
} VkProfGroupStat;

typedef struct VkProfSnapshot {
    int valid;
    int has_baseline;
    uint64_t frame;
    float total_gpu_ms;       // sum of all timed scopes (replay + present)
    float base_game_ms;       // PROF_GRP_GAME total GPU ms
    float custom_fx_ms;       // sum of all non-game, non-present custom graphics options
    float present_ms;         // PROF_GRP_PRESENT total GPU ms
    float total_cpu_ms;       // sum of CPU record times
    float base_total_gpu_ms;  // pinned baseline total GPU ms
    float base_custom_fx_ms;  // pinned baseline custom FX GPU ms
    VkProfScopeStat scopes[PROF_SCOPE_COUNT];
    VkProfGroupStat groups[PROF_GRP_COUNT];
} VkProfSnapshot;

int  vk_prof_active(void);
void vk_prof_set_enabled(int on);

// Replay-thread timestamp scopes (cb may be owned by vk_rec; must be called outside render pass)
VkProfSpan vk_prof_begin(VkCommandBuffer cb, VkProfScope scope);
void       vk_prof_end(VkCommandBuffer cb, const VkProfSpan *sp, uint32_t draws);
void       vk_prof_frame_end(uint64_t fence, uint64_t frame);

// Present-thread timestamp scopes (raw VkCommandBuffer in gfx_present.c, synced to g_fence[slot])
void       vk_prof_present_slot_begin(VkCommandBuffer cb, int slot);
VkProfSpan vk_prof_present_begin(VkCommandBuffer cb, int slot, VkProfScope scope);
void       vk_prof_present_end(VkCommandBuffer cb, const VkProfSpan *sp);

// Overlay readback, baseline delta pinning, CSV export, and shutdown
void        vk_prof_snapshot(VkProfSnapshot *out);
void        vk_prof_pin_baseline(void);
void        vk_prof_clear_baseline(void);
int         vk_prof_has_baseline(void);
int         vk_prof_export_csv(char *out_path, size_t cap);
const char *vk_prof_scope_name(VkProfScope s);
const char *vk_prof_group_name(VkProfGroup g);
VkProfGroup vk_prof_scope_group(VkProfScope s);
void        vk_prof_exit_log(void);   // vk_backend.c: the active scopes' averages to the log, once
void        vk_prof_release(void);

#ifdef __cplusplus
}
#endif
