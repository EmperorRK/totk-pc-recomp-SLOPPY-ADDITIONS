// Tier 2 Experimental Hardware Ray Tracing (Milestone 6 — opt-in via TOTK_HWRT=rtao|shadows|both, restart required).
// Captures TotK's G-buffer post-VS clip-space triangles via per-draw disjoint VK_EXT_transform_feedback slices
// (zero counter-buffer hazards, zero vkCmdBindPipeline conflicts), converts them to exact view-space triangles in
// hwrt_compact.comp, builds a dynamic per-frame BLAS + 1-instance TLAS via VK_KHR_acceleration_structure, traces
// RT Sun Shadows & Hardware RTAO via VK_KHR_ray_query (hwrt_trace.comp), and applies edge-aware joint-bilateral
// denoising & multi-bounce HDR compositing onto the scene target (hwrt_denoise.comp).
// With hwrt_sunlight on (the default), the scene is built and traced before the lighting composite instead, and the sun
// visibility goes into the game's own sunlight term (vk_hwrt_sunlight, hwrt_sunlight.frag); the pass after the composite
// then adds only RTAO and GI.
#include "vk_hwrt.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "hwrt_compact_spv.h"
#include "hwrt_temporal_spv.h"
#include "rt_matrix.h"   // Phase 10C: temporal reprojection (see hwrt_temporal.comp)
#include "hwrt_denoise_spv.h"
#include "hwrt_sunlight_spv.h"
#include "hwrt_trace_spv.h"
#include "msaa_fs_spv.h"   // the shared fullscreen-triangle vertex shader
#include "nvn_api.h"
#include "platform/platform.h"
#include "vk_exec.h"
#include "vk_prof.h"
#include "vk_rec.h"
#include "vk_rt_mat.h"
#include "vk_rt_mv.h"
#include "vk_rt_scene.h"
#include "vk_scene.h"

// Phase 10B: a vertex record is clip_pos (16 B) plus the UV0 vec4 (16 B) when the draw's fragment stage samples a
// material texture with an interpolated varying; draws without one keep the 16-byte position-only record. The ring is
// sized for the wider record: 1048576 triangles x 96 B = 96 MiB, the same order as the 72 MiB Phase 10A ring.
#define HWRT_MAX_XFB_TRIS   1048576u
#define HWRT_XFB_BYTES      ((VkDeviceSize)HWRT_MAX_XFB_TRIS * 96ull)
#define HWRT_XFB_STRIDE_MAX 32u
#define HWRT_RT_UV_BYTES    ((VkDeviceSize)HWRT_MAX_BLAS_TRIS * 48ull)  // 3 x vec4: UV0 + packed normal
#define HWRT_MAX_BLAS_TRIS  1048576u                                   // 1M BLAS tris (~36 MiB packed float3)
#define HWRT_RT_VERT_BYTES  ((VkDeviceSize)HWRT_MAX_BLAS_TRIS * 36ull) // 36 bytes/tri (3 * vec3)
#define HWRT_TRI_META_BYTES ((VkDeviceSize)HWRT_MAX_BLAS_TRIS * 4ull)  // 4 MiB per-tri flags + mat_id

typedef struct {
    int mode;         // startup-constant: 0=off, 1=rtao, 2=shadows, 3=both
    float strength;   // 0..1.5 (live)
    float softness;   // 0..1.0 (live)
    int static_cache; // 0|1 persistent world-space static BLAS cache (live)
    int debug;        // 0..9 (live)
    int alpha_test;   // 0|1 alpha cutout live toggle (TOTK_RT_ALPHA_TEST, default on)
    float alpha_cut;  // 0..1 cutoff (TOTK_RT_ALPHA_CUT percent, default 50)
    float shadow_dist; // metres along the sun direction a primary shadow ray looks for a caster (default 60)
    int casters;      // 0|1 capture the sun's shadow cascade passes too (live)
    unsigned cascades; // bit n: capture cascade layer n (live, default all four)
    int sunlight;     // 0|1 the shadows act on the game's sunlight term before the composite (live, default 1)
    int cutout_near;  // cm: a sun ray ignores alpha-tested hits nearer than this (0..400, live, default 150)
} HwrtSnap;

static struct {
    int mode_cached;  // -1 until queried
    unsigned seen;
    int cur;
    HwrtSnap snap[2];
    PlatMutex lock;
} P = {.mode_cached = -1, .seen = ~0u, .lock = PLAT_MUTEX_INIT};

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

static int parse_mode(const char *v) {
    if (!v) return 0;
    if (!strcmp(v, "both")) return 3;
    if (!strcmp(v, "shadows")) return 2;
    if (!strcmp(v, "rtao")) return 1;
    return 0;
}

int vk_hwrt_supported(void) {
    VkCtx *c = vk_ctx();
    return c && c->has_ray_query && c->has_accel_struct && c->has_transform_feedback && c->has_buffer_device_address;
}

static int startup_mode(void) {
    int m = __atomic_load_n(&P.mode_cached, __ATOMIC_ACQUIRE);
    if (m >= 0) return m;
    plat_mutex_lock(&P.lock);
    if (P.mode_cached < 0) {
        int want = parse_mode(cfg_value("TOTK_HWRT"));
        if (want && !vk_hwrt_supported()) {
            VkCtx *c = vk_ctx();
            rt_log("vk_hwrt: TOTK_HWRT requested but GPU lacks required extensions (rq=%d as=%d xfb=%d bda=%d); disabled",
                   c ? c->has_ray_query : 0, c ? c->has_accel_struct : 0,
                   c ? c->has_transform_feedback : 0, c ? c->has_buffer_device_address : 0);
            want = 0;
        } else if (want) {
            rt_log("vk_hwrt: Tier 2 Experimental Hardware RT armed (mode=%s, disjoint XFB + BLAS/TLAS + VK_KHR_ray_query)",
                   cfg_value("TOTK_HWRT"));
        }
        __atomic_store_n(&P.mode_cached, want, __ATOMIC_RELEASE);
    }
    m = P.mode_cached;
    plat_mutex_unlock(&P.lock);
    return m;
}

int vk_hwrt_xfb_enabled(void) { return startup_mode() != 0; }

static HwrtSnap read_snap(void) {
    int mode = startup_mode();
    unsigned v = cfg_version();
    if (__atomic_load_n(&P.seen, __ATOMIC_ACQUIRE) != v) {
        plat_mutex_lock(&P.lock);
        if (P.seen != v) {
            HwrtSnap *s = &P.snap[!P.cur];
            s->mode = mode;
            s->strength = clampf((float)cfg_double("TOTK_HWRT_STRENGTH"), 0.0f, 150.0f) / 100.0f;
            s->softness = clampf((float)cfg_double("TOTK_HWRT_SOFTNESS"), 0.0f, 100.0f) / 100.0f;
            s->static_cache = cfg_bool("TOTK_RT_STATIC_CACHE");
            int dbg = (int)cfg_double("TOTK_HWRT_DEBUG");
            // 20, not 10: the temporal and GI diagnostics are numbered 12..17, and this clamp silently turned every one of them
    // into view 10 - which is why six attempts to look at a diagnostic showed a plausible picture of something else.
    s->debug = dbg < 0 ? 0 : dbg > 21 ? 21 : dbg;
            const char *av = cfg_value("TOTK_RT_ALPHA_TEST");
            s->alpha_test = av && *av ? (atoi(av) != 0) : 1;
            s->alpha_cut = clampf((float)cfg_double("TOTK_RT_ALPHA_CUT"), 0.0f, 100.0f) / 100.0f;
            // How far a shadow ray looks. 120 m was the constant until 2026-12-04 and it makes anything thin and far
            // cast a bar across the whole field at a low sun - geometry the game's own shadow map never shades, which is
            // why the picture disagreed with the rest of the art. 60 m keeps every nearby caster.
            s->shadow_dist = clampf((float)cfg_double("TOTK_HWRT_SHADOW_DIST"), 20.0f, 150.0f);
            // The G-buffer passes hold only what the camera's own culling kept, so a caster behind the camera or above
            // the frame was missing from the BLAS and its shadow with it. The sun's shadow map draws exactly the
            // casters the game itself shades with, wherever they are relative to the camera.
            const char *cv = cfg_value("TOTK_HWRT_CASTERS");
            s->casters = cv && *cv ? (atoi(cv) != 0) : 1;
            const char *lv = cfg_value("TOTK_HWRT_CASCADES");
            s->cascades = lv && *lv ? (unsigned)atoi(lv) & 15u : 15u;
            // Darkening the finished colour also darkens the ambient light, fog and emissive surfaces a shadow does not
            // touch; inside the sunlight term the rays take away direct sunlight only, as the game's shadow maps do.
            const char *sv = cfg_value("TOTK_HWRT_SUNLIGHT");
            s->sunlight = sv && *sv ? (atoi(sv) != 0) : 1;
            // Grass blades are alpha-tested and dense, so a sun ray leaving a blade or the ground between blades hits
            // the next blade within a metre: the field read about half shadowed. The game's shadow map leaves grass
            // out. A near cutout hit is skipped; a bush or a tree near the surface still shades it through the shadow
            // map, because the sunlight term keeps the smaller of the two.
            const char *nv = cfg_value("TOTK_HWRT_CUTOUT_NEAR");
            int near_cm = nv && *nv ? atoi(nv) : 150;
            s->cutout_near = near_cm < 0 ? 0 : near_cm > 400 ? 400 : near_cm;
            __atomic_store_n(&P.cur, !P.cur, __ATOMIC_RELEASE);
            __atomic_store_n(&P.seen, v, __ATOMIC_RELEASE);
        }
        plat_mutex_unlock(&P.lock);
    }
    return P.snap[__atomic_load_n(&P.cur, __ATOMIC_ACQUIRE)];
}

int vk_hwrt_wanted(void) {
    if (!vk_hwrt_xfb_enabled()) return 0;
    HwrtSnap s = read_snap();
    return s.mode != 0 && (s.strength > 0.0f || s.debug > 0);
}

static struct {
    PlatMutex lock;
    int tried, ok, logged_init, logged_world, logged_cells;
    int frame_started;
    VkDeviceSize xfb_cursor;
    // Triangles streamed this frame. Records are 48 or 96 bytes a triangle depending on the draw, so the byte cursor
    // does not count them: the compactor numbers triangles by this and finds each one's bytes through its slice.
    uint32_t tri_cursor;
    uint32_t frame_draws;
    uint32_t frame_idx;
    uint64_t draws_seen, draws_alpha_state, draws_scan_kill, draws_flagged;
    uint64_t draws_alpha_tex, draws_alpha_view, draws_alpha_slot;
    // Shadow-cascade capture (RT_DRAW_OWN_XFORM): the camera block the pass's draws were last seen with and its inverse,
    // and per frame: draws and triangles taken per cascade layer, draws refused for want of a usable camera block.
    uint64_t cas_addr;
    double cas_inv[16];
    int cas_ok;
    uint32_t cas_layer, cas_logged;
    uint32_t cas_draws[4], cas_tris[4], cas_refused, cas_full;
    float cas_extent[4];

    PFN_vkCmdPushDescriptorSetKHR push;
    PFN_vkCmdBindTransformFeedbackBuffersEXT cmd_bind_xfb;
    PFN_vkCmdBeginTransformFeedbackEXT cmd_begin_xfb;
    PFN_vkCmdEndTransformFeedbackEXT cmd_end_xfb;

    // Pipelines & descriptor layouts
    VkDescriptorSetLayout dsl_comp, dsl_trace0, dsl_den;
    VkPipelineLayout l_comp, l_trace, l_den;
    VkPipeline p_comp, p_trace, p_den;
    VkSampler lin_samp, near_samp;

    // Geometry capture & live dynamic BLAS buffers (static cache & multi-instance TLAS live in vk_rt_scene)
    VkBuffer xfb_buf, stats_buf, readback_buf, rt_vert_buf, tri_meta_buf, rt_uv_buf;
    VmaAllocation xfb_alloc, stats_alloc, readback_alloc, rt_vert_alloc, tri_meta_alloc, rt_uv_alloc;
    void *readback_ptr;
    uint64_t rt_vert_addr;

    VkBuffer blas_buf, scratch_buf;
    VmaAllocation blas_alloc, scratch_alloc;
    VkAccelerationStructureKHR blas;
    uint64_t blas_addr, scratch_addr;

    // Half-res raw RT output image (RG16F: r = sun_vis, g = rtao_vis)
    VkImage raw_img;
    // Phase 10C: ping-pong history for the temporal pass. rgba16f so the accumulated signal and the frame
    // count survive; the temporal shader reads one and writes the other, then they swap.
    VkImage hist_img[2];
    VmaAllocation hist_alloc[2];
    VkImageView hist_view[2];
    int hist_parity, hist_ready;
    // hist_ready means the images EXIST; hist_valid means one has been written at least once. The layout choice
    // depends on the second: declaring GENERAL for an image that was never initialized is what produced the layout
    // validation error when this was first attempted.
    int hist_valid;
    VkBuffer cam_buf;                 // the temporal pass's camera block: basis, position, previous rows
    VmaAllocation cam_alloc;
    void *cam_ptr;
    float prev_rows[12];              // last frame's view rows, for reprojection
    float prev_px, prev_py;
    int have_prev_cam;
    VkDescriptorSetLayout dsl_temporal;
    VkPipelineLayout l_temporal;
    VkPipeline p_temporal;
    VmaAllocation raw_alloc;
    VkImageView raw_view;
    uint32_t hw, hh;
    // In-light shadows (vk_hwrt_sunlight): the alpha-only MIN-blend pass over the lighting target, made on first use for
    // that target's format. traced: this frame's rays are done (res_view holds them); in_light: and they went into the
    // sunlight term, so the pass after the composite must not darken the colour again. Both are cleared at frame start.
    VkDescriptorSetLayout dsl_sun;
    VkPipelineLayout l_sun;
    VkPipeline p_sun;
    VkFormat sun_fmt;
    int sun_failed, traced, in_light;
    VkImageView res_view;
    uint32_t sun_applied, sun_missed;   // per 600 frames: frames whose shadows went into the light, frames that fell back
} H = {.lock = PLAT_MUTEX_INIT};

static uint64_t buf_bda(VkCtx *c, VkBuffer b) {
    VkBufferDeviceAddressInfo ai = {.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, .buffer = b};
    return vkGetBufferDeviceAddress(c->device, &ai);
}

static int make_buf(VkCtx *c, VkDeviceSize sz, VkBufferUsageFlags usage, VmaMemoryUsage musage,
                    VmaAllocationCreateFlags flags, VkBuffer *b, VmaAllocation *a, void **mapped) {
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = sz, .usage = usage,
                             .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
    VmaAllocationCreateInfo ai = {.usage = musage, .flags = flags};
    VmaAllocationInfo info = {0};
    if (vmaCreateBuffer(c->vma, &bi, &ai, b, a, &info) != VK_SUCCESS) {
        *b = VK_NULL_HANDLE;
        return 0;
    }
    if (mapped) *mapped = info.pMappedData;
    return 1;
}

static VkPipeline make_cs(VkCtx *c, VkPipelineLayout lay, const uint32_t *code, size_t bytes) {
    VkShaderModuleCreateInfo mi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = bytes, .pCode = code};
    VkShaderModule m = VK_NULL_HANDLE;
    if (vkCreateShaderModule(c->device, &mi, NULL, &m) != VK_SUCCESS) return VK_NULL_HANDLE;
    VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                      .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"},
                                      .layout = lay};
    VkPipeline p = VK_NULL_HANDLE;
    VkResult r = vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &ci, NULL, &p);
    vkDestroyShaderModule(c->device, m, NULL);
    return r == VK_SUCCESS ? p : VK_NULL_HANDLE;
}

static void free_raw_img(VkCtx *c) {
    if (H.raw_view) vkDestroyImageView(c->device, H.raw_view, NULL);
    for (int i = 0; i < 2; i++) {
        if (H.hist_view[i]) vkDestroyImageView(c->device, H.hist_view[i], NULL), H.hist_view[i] = VK_NULL_HANDLE;
        if (H.hist_img[i]) vmaDestroyImage(c->vma, H.hist_img[i], H.hist_alloc[i]), H.hist_img[i] = VK_NULL_HANDLE;
    }
    H.hist_ready = 0, H.hist_parity = 0;
    if (H.raw_img) vmaDestroyImage(c->vma, H.raw_img, H.raw_alloc);
    H.raw_view = VK_NULL_HANDLE, H.raw_img = VK_NULL_HANDLE;
    H.hw = H.hh = 0;
}

static int ensure_raw_img(VkCtx *c, uint32_t w, uint32_t h) {
    uint32_t hw = (w + 1) / 2, hh = (h + 1) / 2;
    if (H.raw_img && H.hw == hw && H.hh == hh) return 1;
    vk_queue_lock();
    vkDeviceWaitIdle(c->device);
    vk_queue_unlock();
    free_raw_img(c);
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                            .format = VK_FORMAT_R16G16B16A16_SFLOAT, .extent = {hw, hh, 1}, .mipLevels = 1, .arrayLayers = 1,   // four channels: r shadow, g RTAO, b GI escape, a spare
                            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(c->vma, &ii, &ai, &H.raw_img, &H.raw_alloc, NULL) != VK_SUCCESS) {
        H.raw_img = VK_NULL_HANDLE;
        return 0;
    }
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = H.raw_img,
                                .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R16G16B16A16_SFLOAT,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (vkCreateImageView(c->device, &vi, NULL, &H.raw_view) != VK_SUCCESS) {
        free_raw_img(c);
        return 0;
    }
    H.hw = hw, H.hh = hh;

    // Phase 10C: the history pair. If it cannot be allocated the temporal pass simply stays off; the RT suite is useful
    // without it and must not be lost because of it.
    H.hist_ready = 0;
    for (int i = 0; i < 2; i++) {
        VkImageCreateInfo hi = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                                .format = VK_FORMAT_R16G16B16A16_SFLOAT, .extent = {hw, hh, 1}, .mipLevels = 1,
                                .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                                .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT};
        VmaAllocationCreateInfo hai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
        if (vmaCreateImage(c->vma, &hi, &hai, &H.hist_img[i], &H.hist_alloc[i], NULL) != VK_SUCCESS) {
            H.hist_img[i] = VK_NULL_HANDLE, H.hist_alloc[i] = NULL;
            continue;
        }
        VkImageViewCreateInfo hv = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = H.hist_img[i],
                                    .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R16G16B16A16_SFLOAT,
                                    .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        if (vkCreateImageView(c->device, &hv, NULL, &H.hist_view[i]) != VK_SUCCESS) {
            vmaDestroyImage(c->vma, H.hist_img[i], H.hist_alloc[i]);
            H.hist_img[i] = VK_NULL_HANDLE, H.hist_alloc[i] = NULL, H.hist_view[i] = VK_NULL_HANDLE;
        }
    }
    // The temporal pass needs the camera: this frame's rigid inverse to unproject, and last frame's rows to reproject.
    H.have_prev_cam = 0;
    if (!H.cam_buf) {
        VkBufferCreateInfo bci = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 128,
                                  .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT};
        VmaAllocationCreateInfo bai = {.usage = VMA_MEMORY_USAGE_AUTO,
                                       .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                                                VMA_ALLOCATION_CREATE_MAPPED_BIT};
        VmaAllocationInfo binf;
        if (vmaCreateBuffer(c->vma, &bci, &bai, &H.cam_buf, &H.cam_alloc, &binf) == VK_SUCCESS) {
            H.cam_ptr = binf.pMappedData;
        } else {
            H.cam_buf = VK_NULL_HANDLE, H.cam_alloc = NULL, H.cam_ptr = NULL;
        }
    }
    H.hist_parity = 0;
    H.hist_ready = (H.hist_img[0] && H.hist_img[1] && H.hist_view[0] && H.hist_view[1]) ? 1 : 0;
    if (!H.hist_ready) rt_log("vk_hwrt: temporal history unavailable; 10C denoise stays off");

    return 1;
}

static int init_hwrt(VkCtx *c) {
    H.tried = 1;
    if (!vk_hwrt_supported()) return 0;

    H.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    H.cmd_bind_xfb = (PFN_vkCmdBindTransformFeedbackBuffersEXT)vkGetDeviceProcAddr(c->device, "vkCmdBindTransformFeedbackBuffersEXT");
    H.cmd_begin_xfb = (PFN_vkCmdBeginTransformFeedbackEXT)vkGetDeviceProcAddr(c->device, "vkCmdBeginTransformFeedbackEXT");
    H.cmd_end_xfb = (PFN_vkCmdEndTransformFeedbackEXT)vkGetDeviceProcAddr(c->device, "vkCmdEndTransformFeedbackEXT");
    if (!H.push || !H.cmd_bind_xfb || !H.cmd_begin_xfb || !H.cmd_end_xfb) {
        rt_log("vk_hwrt: missing XFB or push descriptor entry points");
        return 0;
    }

    // 1. Allocate disjoint XFB capture buffer, valid-triangle stats buffer, host readback, RT vertex & tri_meta buffers
    if (!make_buf(c, HWRT_XFB_BYTES,
                  VK_BUFFER_USAGE_TRANSFORM_FEEDBACK_BUFFER_BIT_EXT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                  VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                  VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, 0, &H.xfb_buf, &H.xfb_alloc, NULL) ||
        !make_buf(c, 80,
                  VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                  VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, 0, &H.stats_buf, &H.stats_alloc, NULL) ||
        !make_buf(c, 80,
                  VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                  VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                  VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT,
                  &H.readback_buf, &H.readback_alloc, &H.readback_ptr) ||
        !make_buf(c, HWRT_RT_VERT_BYTES,
                  VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
                  VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                  VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, 0, &H.rt_vert_buf, &H.rt_vert_alloc, NULL) ||
        !make_buf(c, HWRT_TRI_META_BYTES,
                  VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                  VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, 0, &H.tri_meta_buf, &H.tri_meta_alloc, NULL) ||
        !make_buf(c, HWRT_RT_UV_BYTES,
                  VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                  VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, 0, &H.rt_uv_buf, &H.rt_uv_alloc, NULL)) {
        rt_log("vk_hwrt: failed to allocate XFB/RT vertex buffers");
        return 0;
    }
    if (H.readback_ptr) memset(H.readback_ptr, 0, 80);
    H.rt_vert_addr = buf_bda(c, H.rt_vert_buf);

    // Phase 10B: the bindless material heap must exist before the trace layout is created; without it the cutout has no
    // texture to test and the pass is not built at all (rather than binding an empty set and failing validation).
    if (!vk_rt_mat_init(c)) {
        rt_log("vk_hwrt: bindless material heap unavailable; hardware RT disabled");
        return 0;
    }
    // Phase 10C: motion vectors are optional; a GPU that cannot run this pass still gets the rest of the RT suite.
    vk_rt_mv_init(c);

    // 2. Initialize persistent world-space static BLAS cache & multi-instance TLAS (vk_rt_scene.c)
    if (!vk_rt_scene_init(c)) {
        rt_log("vk_hwrt: vk_rt_scene_init failed");
        return 0;
    }

    // 3. Query dynamic live BLAS size and allocate BLAS + shared aligned scratch buffer
    // Phase 10B: not OPAQUE. The trace shader confirms opaque triangles at once and alpha-tests the rest against the
    // bindless material heap; VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR keeps the persistent static cells out of that path.
    VkAccelerationStructureGeometryKHR blas_geom = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
        .geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR,
        .flags = 0,
        .geometry.triangles = {
            .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR,
            .vertexFormat = VK_FORMAT_R32G32B32_SFLOAT,
            .vertexData.deviceAddress = H.rt_vert_addr,
            .vertexStride = 12,
            .maxVertex = HWRT_MAX_BLAS_TRIS * 3u - 1u,
            .indexType = VK_INDEX_TYPE_NONE_KHR}};
    VkAccelerationStructureBuildGeometryInfoKHR blas_bgi = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR,
        .type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
        .flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR,
        .mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR,
        .geometryCount = 1,
        .pGeometries = &blas_geom};
    uint32_t max_blas_prim = HWRT_MAX_BLAS_TRIS;
    VkAccelerationStructureBuildSizesInfoKHR blas_sz = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    c->vkGetAccelerationStructureBuildSizesKHR(c->device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                                               &blas_bgi, &max_blas_prim, &blas_sz);

    uint64_t align = c->rt_scratch_align ? (uint64_t)c->rt_scratch_align : 256ull;
    VkDeviceSize rs_scratch = vk_rt_scene_min_scratch();
    VkDeviceSize scratch_need = blas_sz.buildScratchSize > rs_scratch ? blas_sz.buildScratchSize : rs_scratch;
    if (scratch_need < 4096) scratch_need = 4096;

    if (!make_buf(c, blas_sz.accelerationStructureSize,
                  VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                  VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, 0, &H.blas_buf, &H.blas_alloc, NULL) ||
        !make_buf(c, scratch_need + align,
                  VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                  VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, 0, &H.scratch_buf, &H.scratch_alloc, NULL)) {
        rt_log("vk_hwrt: failed to allocate BLAS/scratch buffers");
        return 0;
    }

    VkAccelerationStructureCreateInfoKHR asci = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR,
        .buffer = H.blas_buf, .offset = 0, .size = blas_sz.accelerationStructureSize,
        .type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR};
    if (c->vkCreateAccelerationStructureKHR(c->device, &asci, NULL, &H.blas) != VK_SUCCESS) {
        rt_log("vk_hwrt: vkCreateAccelerationStructureKHR(BLAS) failed");
        return 0;
    }

    VkAccelerationStructureDeviceAddressInfoKHR asdai = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR,
        .accelerationStructure = H.blas};
    H.blas_addr = c->vkGetAccelerationStructureDeviceAddressKHR(c->device, &asdai);
    H.scratch_addr = (buf_bda(c, H.scratch_buf) + align - 1ull) & ~(align - 1ull);

    // 4. Descriptor set layouts, pipeline layouts, samplers, and compute pipelines
    VkDescriptorSetLayoutBinding b_comp[6] = {
        {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {5, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayoutBinding b_tr0[6] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        // 10D: the G-buffer albedo, so a bounce ray can return the colour of the surface it landed on.
        {5, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayoutBinding b_den[6] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {4, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {5, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};

    VkDescriptorSetLayoutCreateInfo d_comp = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                              .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                              .bindingCount = 6, .pBindings = b_comp};
    VkDescriptorSetLayoutCreateInfo d_tr0 = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                             .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                             .bindingCount = 6, .pBindings = b_tr0};
    VkDescriptorSetLayoutCreateInfo d_den = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                             .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                             .bindingCount = 6, .pBindings = b_den};

    VkSamplerCreateInfo sl = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
                              .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR,
                              .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
                              .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
    VkSamplerCreateInfo sn = sl;
    sn.magFilter = sn.minFilter = VK_FILTER_NEAREST;

    if (vkCreateDescriptorSetLayout(c->device, &d_comp, NULL, &H.dsl_comp) != VK_SUCCESS ||
        vkCreateDescriptorSetLayout(c->device, &d_tr0, NULL, &H.dsl_trace0) != VK_SUCCESS ||
        vkCreateDescriptorSetLayout(c->device, &d_den, NULL, &H.dsl_den) != VK_SUCCESS ||
        vkCreateSampler(c->device, &sl, NULL, &H.lin_samp) != VK_SUCCESS ||
        vkCreateSampler(c->device, &sn, NULL, &H.near_samp) != VK_SUCCESS) {
        rt_log("vk_hwrt: descriptor/sampler init failed");
        return 0;
    }

    VkPushConstantRange pr_comp = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 80};
    VkPushConstantRange pr_tr   = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 128};
    VkPushConstantRange pr_den  = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 48};
    VkDescriptorSetLayout tr_sets[3] = {H.dsl_trace0, vk_rt_scene_tlas_dsl(), vk_rt_mat_dsl()};
    VkPipelineLayoutCreateInfo lc = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                     .pSetLayouts = &H.dsl_comp, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr_comp};
    VkPipelineLayoutCreateInfo lt = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 3,
                                     .pSetLayouts = tr_sets, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr_tr};
    VkPipelineLayoutCreateInfo ld = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                     .pSetLayouts = &H.dsl_den, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr_den};
    if (vkCreatePipelineLayout(c->device, &lc, NULL, &H.l_comp) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &lt, NULL, &H.l_trace) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &ld, NULL, &H.l_den) != VK_SUCCESS) {
        rt_log("vk_hwrt: pipeline layout init failed");
        return 0;
    }

    H.p_comp  = make_cs(c, H.l_comp,  hwrt_compact_spv, sizeof hwrt_compact_spv);
    H.p_trace = make_cs(c, H.l_trace, hwrt_trace_spv,   sizeof hwrt_trace_spv);
    // Phase 10C: the temporal pass. Four sampled inputs, one storage target, and the camera block.
    VkDescriptorSetLayoutBinding b_tmp[8] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {4, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {5, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {6, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {7, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayoutCreateInfo dl_tmp = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                              .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                              .bindingCount = 8, .pBindings = b_tmp};
    VkPushConstantRange pr_tmp = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 48};
    VkPipelineLayoutCreateInfo pl_tmp = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                         .setLayoutCount = 1, .pSetLayouts = &H.dsl_temporal,
                                         .pushConstantRangeCount = 1, .pPushConstantRanges = &pr_tmp};
    if (vkCreateDescriptorSetLayout(c->device, &dl_tmp, NULL, &H.dsl_temporal) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &pl_tmp, NULL, &H.l_temporal) != VK_SUCCESS) {
        rt_log("vk_hwrt: temporal layout failed; 10C stays off");
        H.dsl_temporal = VK_NULL_HANDLE, H.l_temporal = VK_NULL_HANDLE;
    }
    H.p_den   = make_cs(c, H.l_den,   hwrt_denoise_spv, sizeof hwrt_denoise_spv);
    if (!H.p_comp || !H.p_trace || !H.p_den) {
        rt_log("vk_hwrt: compute pipeline creation failed (comp=%p trace=%p den=%p)",
               (void *)H.p_comp, (void *)H.p_trace, (void *)H.p_den);
        return 0;
    }

    rt_log("vk_hwrt: initialized live BLAS (%.1f MiB) + scratch (%.1f MiB) + XFB (%.1f MiB) + UV/normal (%.1f MiB) + world static cache",
           blas_sz.accelerationStructureSize / 1048576.0,
           (scratch_need + align) / 1048576.0, HWRT_XFB_BYTES / 1048576.0, HWRT_RT_UV_BYTES / 1048576.0);
    return H.ok = 1;
}

static void mem_barrier(VkCommandBuffer cb, VkPipelineStageFlags2 ss, VkAccessFlags2 sa,
                        VkPipelineStageFlags2 ds, VkAccessFlags2 da) {
    VkMemoryBarrier2 mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                           .srcStageMask = ss, .srcAccessMask = sa,
                           .dstStageMask = ds, .dstAccessMask = da};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &mb};
    vkCmdPipelineBarrier2(cb, &d);
}

static void img_barrier(VkCommandBuffer cb, VkImage img, VkImageLayout old_l, VkImageLayout new_l,
                        VkPipelineStageFlags2 ss, VkAccessFlags2 sa, VkPipelineStageFlags2 ds, VkAccessFlags2 da) {
    VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                               .srcStageMask = ss, .srcAccessMask = sa,
                               .dstStageMask = ds, .dstAccessMask = da,
                               .oldLayout = old_l, .newLayout = new_l,
                               .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .image = img,
                               .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &d);
}

static uint64_t tri_upper_bound(int prim, uint32_t count, uint32_t inst) {
    if (!inst) inst = 1;
    switch (prim) {
    case NVN_DRAW_PRIMITIVE_TRIANGLES:
        return (uint64_t)(count / 3u) * inst;
    case NVN_DRAW_PRIMITIVE_TRIANGLE_STRIP:
    case NVN_DRAW_PRIMITIVE_TRIANGLE_FAN:
    case NVN_DRAW_PRIMITIVE_QUAD_STRIP:
    case NVN_DRAW_PRIMITIVE_POLYGON:
        return count >= 3u ? (uint64_t)(count - 2u) * inst : 0ull;
    case NVN_DRAW_PRIMITIVE_QUADS:
        return (uint64_t)(count / 4u) * 2ull * inst;
    default:
        return 0ull;
    }
}

void vk_hwrt_frame_reset(void) {
    H.frame_started = 0;
}

// Inverts a row-major 4x4 in double. 0 when it is singular.
static int inv4(const double m[16], double o[16]) {
    double a[16];
    a[0] = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] - m[9] * m[6] * m[15] + m[9] * m[7] * m[14] + m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
    a[4] = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] + m[8] * m[6] * m[15] - m[8] * m[7] * m[14] - m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
    a[8] = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] - m[8] * m[5] * m[15] + m[8] * m[7] * m[13] + m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
    a[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] + m[8] * m[5] * m[14] - m[8] * m[6] * m[13] - m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
    a[1] = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] + m[9] * m[2] * m[15] - m[9] * m[3] * m[14] - m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
    a[5] = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] - m[8] * m[2] * m[15] + m[8] * m[3] * m[14] + m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
    a[9] = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] + m[8] * m[1] * m[15] - m[8] * m[3] * m[13] - m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
    a[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] - m[8] * m[1] * m[14] + m[8] * m[2] * m[13] + m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
    a[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] - m[5] * m[2] * m[15] + m[5] * m[3] * m[14] + m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
    a[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] + m[4] * m[2] * m[15] - m[4] * m[3] * m[14] - m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
    a[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] - m[4] * m[1] * m[15] + m[4] * m[3] * m[13] + m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
    a[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] + m[4] * m[1] * m[14] - m[4] * m[2] * m[13] - m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
    a[3] = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] + m[5] * m[2] * m[11] - m[5] * m[3] * m[10] - m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
    a[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] - m[4] * m[2] * m[11] + m[4] * m[3] * m[10] + m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
    a[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] + m[4] * m[1] * m[11] - m[4] * m[3] * m[9] - m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
    a[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] - m[4] * m[1] * m[10] + m[4] * m[2] * m[9] + m[8] * m[1] * m[6] - m[8] * m[2] * m[5];
    double det = m[0] * a[0] + m[1] * a[4] + m[2] * a[8] + m[3] * a[12];
    if (!(fabs(det) > 1e-30) || !isfinite(det)) return 0;
    for (int i = 0; i < 16; i++) o[i] = a[i] / det;
    return 1;
}

// The clip-to-world inverse of the camera block the draw's vertex stage reads (c4: rows 0..2 the 3x4 view, 3..6 the
// 4x4 view-projection, 7..10 the projection, all row-major; the layout vk_scene.c reads for the main camera). In a
// shadow cascade pass the block is the cascade's light camera, so the inverse takes the cascade's clip positions,
// which transform feedback streams, back to world space. The block is taken as of the submission
// (vk_usnap_bytes) and refused unless its view-projection is the product of its projection and view: a block of
// another layout, or one rewritten since, is not used. Memoised by address for the draws of one pass.
static int cascade_inverse(VkExec *ex, const double **inv) {
    const p_bind_buf *b = &ex->ubo[0][1];   // vertex stage, c4
    if (!b->addr || (b->size && b->size < 11 * 16)) return 0;
    if (b->addr == H.cas_addr) {
        *inv = H.cas_inv;
        return H.cas_ok;
    }
    H.cas_addr = b->addr;
    H.cas_ok = 0;
    const float *u = (const float *)vk_usnap_bytes(b->addr, 11 * 16);
    if (!u) {
        if (!mem_guest_readable(b->addr, 11 * 16)) return 0;
        u = (const float *)(uintptr_t)b->addr;
    }
    double vp[16], pv[16], scale = 0.0;
    for (int i = 0; i < 44; i++)
        if (!isfinite(u[i])) return 0;
    for (int i = 0; i < 16; i++) vp[i] = u[12 + i], scale = fmax(scale, fabs(vp[i]));
    for (int r = 0; r < 4; r++)
        for (int k = 0; k < 4; k++) {
            double acc = (double)u[28 + r * 4 + 3] * (k == 3 ? 1.0 : 0.0);
            for (int j = 0; j < 3; j++) acc += (double)u[28 + r * 4 + j] * (double)u[j * 4 + k];
            pv[r * 4 + k] = acc;
        }
    if (!(scale > 0.0)) return 0;
    for (int i = 0; i < 16; i++)
        if (fabs(pv[i] - vp[i]) > 1e-3 * scale + 1e-3 * fabs(vp[i])) return 0;
    if (!inv4(vp, H.cas_inv)) return 0;
    // Diagnostic: once per layer every 600 frames, what the block holds - its view-projection rows, and whether its view
    // is the main camera's (then it is not the cascade's light camera, and the inverse would misplace the triangles).
    if (H.cas_layer < 4 && (H.frame_idx % 600u) == 20u && !(H.cas_logged & (1u << H.cas_layer))) {
        H.cas_logged |= 1u << H.cas_layer;
        const VkSceneCam *mc = vk_scene_camera();
        double dv = 0.0;
        for (int i = 0; mc && i < 12; i++) dv = fmax(dv, fabs((double)mc->view[i] - (double)u[i]));
        rt_log("vk_hwrt: cascade %u block %#llx: max |view - main camera view| %.4g; vp r0 %.4g %.4g %.4g %.4g r1 %.4g %.4g "
               "%.4g %.4g r2 %.4g %.4g %.4g %.4g r3 %.4g %.4g %.4g %.4g", H.cas_layer, (unsigned long long)b->addr, dv,
               vp[0], vp[1], vp[2], vp[3], vp[4], vp[5], vp[6], vp[7], vp[8], vp[9], vp[10], vp[11], vp[12], vp[13],
               vp[14], vp[15]);
    }
    if ((H.frame_idx % 600u) == 21u) H.cas_logged = 0;
    // Logged so the layers can be told apart: an orthographic block (row 3 of the view-projection is (0, 0, 0, w)) by its
    // half-width, 1 / |row 0|; a perspective block has no single width and is logged as -1.
    double rx = sqrt(vp[0] * vp[0] + vp[1] * vp[1] + vp[2] * vp[2]);
    int ortho = fabs(vp[12]) + fabs(vp[13]) + fabs(vp[14]) < 1e-6 * scale;
    if (H.cas_layer < 4 && rx > 0.0) H.cas_extent[H.cas_layer] = ortho ? (float)(1.0 / rx) : -1.0f;
    *inv = H.cas_inv;
    return H.cas_ok = 1;
}

int vk_hwrt_pass_prepare(VkExec *ex) {
    if (!vk_hwrt_xfb_enabled() || !ex || ex->chunked) return 0;
    VkScenePassKind kind = vk_scene_classify_pass(ex);
    int cap = kind == SCENE_PASS_GBUF ? 1 : 0;
    if (kind == SCENE_PASS_SHADOW) {
        HwrtSnap s = read_snap();
        uint32_t layer = ex->depth.base_layer;
        if (s.casters && layer < 4 && (s.cascades & (1u << layer))) cap = 2;
        H.cas_addr = 0;
        H.cas_layer = layer;
    }
    if (!cap) return 0;
    VkCtx *c = vk_ctx();
    if (!c) return 0;
    if (!H.tried) {
        plat_mutex_lock(&H.lock);
        if (!H.tried) init_hwrt(c);
        plat_mutex_unlock(&H.lock);
    }
    if (!H.ok) return 0;
    if (!H.frame_started) {
        // First G-buffer pass of the frame (outside render pass): zero XFB capture buffer & stats
        VkProfSpan p_clr = vk_prof_begin(ex->cb, PROF_RT_XFB_CLEAR);
        mem_barrier(ex->cb,
                    VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                    VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                    VK_ACCESS_2_TRANSFER_WRITE_BIT);
        vkCmdFillBuffer(ex->cb, H.xfb_buf, 0, HWRT_XFB_BYTES, 0);
        vkCmdFillBuffer(ex->cb, H.stats_buf, 0, 80, 0);
        mem_barrier(ex->cb,
                    VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                    VK_ACCESS_2_TRANSFER_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_TRANSFORM_FEEDBACK_BIT_EXT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                    VK_ACCESS_2_TRANSFORM_FEEDBACK_WRITE_BIT_EXT |
                    VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        vk_prof_end(ex->cb, &p_clr, 0);
        ex->recorded += 4;
        H.xfb_cursor = 0;
        H.tri_cursor = 0;
        H.frame_draws = 0;
        H.frame_started = 1;
        memset(H.cas_draws, 0, sizeof H.cas_draws);
        memset(H.cas_tris, 0, sizeof H.cas_tris);
        H.cas_refused = H.cas_full = 0;
        H.traced = H.in_light = 0;
        vk_rt_scene_frame_begin();
    }
    return cap;
}

void vk_hwrt_draw_begin(VkExec *ex, int prim, uint32_t count, uint32_t instances, uint32_t vs_ubo_mask,
                        const VkRtPipeInfo *rt, VkImageView alpha_view, int alpha_state) {
    if (!ex || !ex->hwrt_pass_cap || !H.ok) return;
    uint64_t tris = tri_upper_bound(prim, count, instances);
    if (!tris) return;
    const double *xform = NULL;
    if (ex->hwrt_pass_cap == 2 && !cascade_inverse(ex, &xform)) {
        H.cas_refused++;
        return;
    }
    // Cap any single giant instanced draw slice so one foliage batch never exhausts the whole frame budget
    if (tris > 131072ull) tris = 131072ull;
    uint32_t stride = rt && rt->stride ? rt->stride : 16u;
    if (stride < 16u || stride > HWRT_XFB_STRIDE_MAX) stride = 16u;
    uint32_t uv_off = stride > 16u ? 16u : 0xffffffffu;
    VkDeviceSize rem = HWRT_XFB_BYTES > H.xfb_cursor ? ((HWRT_XFB_BYTES - H.xfb_cursor) / stride) * stride : 0;
    if (rem < stride) return;
    VkDeviceSize bytes = (VkDeviceSize)tris * stride;
    if (bytes > rem) bytes = rem;
    VkDeviceSize off = H.xfb_cursor;
    uint32_t ntris = (uint32_t)(bytes / stride / 3u);
    if (!ntris) return;
    bytes = (VkDeviceSize)ntris * 3ull * stride;
    // Classify static world vs skinned dynamic geometry:
    // ex->ubo[0][2] (c5) is sticky across NVDA draws, so require the active VS to actually declare bank c5 (bit 5)
    // AND bind >= 2 bone matrices (>= 0x60 bytes; single-bone rigid shapes bind 0x30/0x40 bytes).
    int reads_c5 = (vs_ubo_mask & (1u << 5)) != 0;
    int is_skinned = reads_c5 && (ex->ubo[0][2].addr != 0 && ex->ubo[0][2].size >= 0x60);
    // The draw alpha-tests when the game's NVN colour state says so (the authoritative per-draw state) or when the
    // fragment stage carries a discard instruction. Either signal marks the geometry; the scan alone also supplies the
    // texture the cutout samples.
    int alpha = (rt && rt->alpha) || alpha_state;
    uint32_t flags = is_skinned ? RT_DRAW_CHAR : RT_DRAW_STATIC;
    if (alpha) flags |= RT_DRAW_ALPHA;
    H.draws_seen++;
    if (alpha_state) H.draws_alpha_state++;
    if (rt && rt->alpha) H.draws_scan_kill++;
    if (alpha) H.draws_flagged++;
    if (rt && rt->has_tex) H.draws_alpha_tex++;

    // Phase 10B: one RtDrawMeta record per draw, indexed by the material id the compactor stores in the triangle
    // metadata. Only a draw whose material texture could be registered gets a slot; every other draw stays solid.
    if (vk_rt_mat_meta_ptr(H.frame_idx & 3u)) {
        RtDrawMeta *m = (RtDrawMeta *)vk_rt_mat_meta_ptr(H.frame_idx & 3u) + (H.frame_draws & (RT_MAT_META_MAX - 1u));
        m->tex_slot = 0xFFFFFFFFu;
        m->flags = 0;
        m->alpha_cut = 0.5f;
        m->pad = 0;
        if (rt && alpha && rt->has_tex) {
            H.draws_alpha_view++;
            if (alpha_view) {
                int slot = vk_rt_mat_slot(alpha_view);
                if (slot >= 0) {
                    HwrtSnap sn = read_snap();
                    m->tex_slot = (uint32_t)slot;
                    m->flags = (uint32_t)(sn.alpha_test ? RT_MAT_META_ALPHA : 0u);
                    m->alpha_cut = sn.alpha_cut;
                    H.draws_alpha_slot++;
                }
            }
        }
    }
    // A cascade draw whose slice cannot be recorded is not captured at all: without its transform the compactor would
    // read its light-space positions as camera clip positions.
    if (!vk_rt_scene_record_draw(H.tri_cursor, H.tri_cursor + ntris, (uint32_t)off, flags, H.frame_draws, stride,
                                 uv_off, xform)) {
        if (xform) H.cas_full++;
        return;
    }
    if (xform && H.cas_layer < 4) H.cas_draws[H.cas_layer]++, H.cas_tris[H.cas_layer] += ntris;
    if (rec_owns(ex->cb)) rec_drain();
    H.cmd_bind_xfb(ex->cb, 0, 1, &H.xfb_buf, &off, &bytes);
    H.cmd_begin_xfb(ex->cb, 0, 0, NULL, NULL);
    ex->hwrt_xfb_active = 1;
    H.xfb_cursor += bytes;
    H.tri_cursor += ntris;
    H.frame_draws++;
    ex->recorded += 2;
}

void vk_hwrt_draw_end(VkExec *ex) {
    if (!ex || !ex->hwrt_xfb_active || !H.ok) return;
    if (rec_owns(ex->cb)) rec_drain();
    H.cmd_end_xfb(ex->cb, 0, 0, NULL, NULL);
    ex->hwrt_xfb_active = 0;
    ex->recorded++;
}

void vk_hwrt_pass_end(VkExec *ex) {
    if (!ex) return;
    vk_hwrt_draw_end(ex);
    ex->hwrt_pass_cap = 0;
}

// Builds this frame's ray-traced scene and traces it: compaction, BLAS, static cells and TLAS, the trace, and the temporal
// pass. H.res_view gets the signal the passes after it read (the accumulated one when the temporal pass ran). One trace
// per frame: it consumes H.frame_started. 0 when nothing was traced.
static int trace_frame(VkExec *ex, const VkExecJob *j, const HwrtSnap *sp) {
    const HwrtSnap s = *sp;
    VkCtx *c = vk_ctx();
    if (!c || !H.ok || !H.frame_started) return 0;
    H.frame_started = 0;

    uint32_t raw_tris = H.tri_cursor;
    if (raw_tris > HWRT_MAX_XFB_TRIS) raw_tris = HWRT_MAX_XFB_TRIS;
    if (!raw_tris) return 0;
    uint32_t build_tris = raw_tris > HWRT_MAX_BLAS_TRIS ? HWRT_MAX_BLAS_TRIS : raw_tris;

    uint32_t W = j->scene.width, Hh = j->scene.height;
    if (!ensure_raw_img(c, W, Hh)) return 0;

    VkImageView depth_view = vk_exec_target_view(j->depth.img, VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D,
                                                 VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    if (!depth_view) return 0;
    VkImageView alb_view = j->albedo.img ? vk_exec_target_view(j->albedo.img, j->albedo.format, VK_IMAGE_VIEW_TYPE_2D,
                                                               VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0) : VK_NULL_HANDLE;
    // Phase 10C: this frame's full-res camera motion vectors, independent of any upscaler.
    vk_rt_mv_run(ex, depth_view, W, Hh);
    VkImageView mv_view = vk_rt_mv_view();

    const VkSceneCam *cam = vk_scene_camera();
    if (!cam || !cam->valid) return 0;

    uint32_t prev_stats[20] = {0};
    if (H.readback_ptr) {
        vmaInvalidateAllocation(c->vma, H.readback_alloc, 0, 80);
        memcpy(prev_stats, H.readback_ptr, 80);
        if ((H.frame_idx % 120u) == 0u && H.hw && H.hh) {
            // The temporal pass counts accepted pixels into the stats slot it shares with the other RT passes
            // (index 11, which was spare). Read here because this is where prev_stats is refreshed, every frame.
            double n = (double)(H.hw * H.hh);
            double u = 100.0 * (double)prev_stats[12] / n;
            double h = 100.0 * (double)prev_stats[13] / n;
            double d = 100.0 * (double)prev_stats[14] / n;
            double ni = 100.0 * (double)prev_stats[15] / n;
            double mean_px = prev_stats[12] ? ((double)prev_stats[11] / 16.0) / (double)prev_stats[12] : 0.0;
            double rough_ratio = prev_stats[17] ? (double)prev_stats[16] / (double)prev_stats[17] : 0.0;
            double rows_diff = 0.0;
            if (cam) for (int k = 0; k < 12; k++) {
                double dv = fabs((double)H.prev_rows[k] - (double)cam->view[k]);
                if (dv > rows_diff) rows_diff = dv;
            }
            // The rigid inverse is only an inverse if R * pos + t == 0 for the rows we actually use. Log that residual:
            // if it is not ~0, every reprojection is displaced no matter how well the matrices agree.
            double res[3] = {0, 0, 0};
            if (cam) {
                RtCamInv chk; rt_cam_inv_from_rows(&chk, cam->view);
                for (int r = 0; r < 3; r++)
                    for (int c = 0; c < 3; c++) res[r] += (double)cam->view[r * 4 + c] * (double)chk.pos[c];
                for (int r = 0; r < 3; r++) res[r] += (double)cam->view[r * 4 + 3];
                rt_log("vk_hwrt: 10C cam: |R*pos + t| = %.6f %.6f %.6f   pos %.3f %.3f %.3f",
                       res[0], res[1], res[2], (double)chk.pos[0], (double)chk.pos[1], (double)chk.pos[2]);
            }
            rt_log("vk_hwrt: 10C cam: max |prev_rows - view| = %.6f, prev px/py %.4f/%.4f, cur %.4f/%.4f",
                   rows_diff, (double)H.prev_px, (double)H.prev_py, (double)j->pc[0], (double)j->pc[1]);
            rt_log("vk_hwrt: 10C temporal: reprojectable %.1f%%, had history %.1f%%, passed depth %.1f%%, mean disp %.2f px, roughness history/raw %.3f of %u px", u, h, d, mean_px, rough_ratio, (unsigned)(H.hw * H.hh));
        }
    }

    VkCommandBuffer cb = ex->cb;
    const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    const VkPipelineStageFlags2 ASB = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;

    // 1. Pass 1: Compact & unproject XFB clip-space triangles into camera-centered world space + per-tri metadata
    VkBuffer sl_buf = VK_NULL_HANDLE;
    VkDeviceSize sl_off = 0, sl_sz = 0;
    uint32_t n_slices = 0;
    vk_rt_scene_upload_slices(c, cam, &sl_buf, &sl_off, &sl_sz, &n_slices);

    VkProfSpan p_comp = vk_prof_begin(cb, PROF_RT_COMPACT);
    mem_barrier(cb,
                VK_PIPELINE_STAGE_2_TRANSFORM_FEEDBACK_BIT_EXT | VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                VK_ACCESS_2_TRANSFORM_FEEDBACK_WRITE_BIT_EXT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                CS,
                VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.p_comp);
    VkDescriptorBufferInfo bi_comp[6] = {
        {H.xfb_buf, 0, HWRT_XFB_BYTES},
        {H.stats_buf, 0, 80},
        {H.rt_vert_buf, 0, (VkDeviceSize)build_tris * 36ull},
        {sl_buf, sl_off, sl_sz},
        {H.tri_meta_buf, 0, (VkDeviceSize)build_tris * 4ull},
        {H.rt_uv_buf, 0, (VkDeviceSize)build_tris * 48ull}};
    VkWriteDescriptorSet w_comp[6];
    for (int i = 0; i < 6; i++)
        w_comp[i] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                                           .dstBinding = (uint32_t)i, .descriptorCount = 1,
                                           .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                           .pBufferInfo = &bi_comp[i]};
    rec_push(H.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.l_comp, 0, 6, w_comp);
    float comp_pc[20] = {
        j->pc[0], j->pc[1], j->pc[2], (float)raw_tris,
        (float)build_tris, 180.0f, 160.0f, (float)n_slices,
        cam->view[0], cam->view[1], cam->view[2],  cam->view[3],
        cam->view[4], cam->view[5], cam->view[6],  cam->view[7],
        cam->view[8], cam->view[9], cam->view[10], cam->view[11]};
    vkCmdPushConstants(cb, H.l_comp, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof comp_pc, comp_pc);
    vkCmdDispatch(cb, (build_tris + 127u) / 128u, 1, 1);
    vk_prof_end(cb, &p_comp, H.frame_draws);

    // 2. Copy valid/static/dynamic triangle telemetry + build live dynamic BLAS
    mem_barrier(cb, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                ASB | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR |
                VK_ACCESS_2_TRANSFER_READ_BIT);
    VkProfSpan p_blas = vk_prof_begin(cb, PROF_RT_BLAS);
    if (rec_owns(cb)) rec_drain();

    // Phase 10B: not OPAQUE — this is the per-frame build, not only the size query above. The trace shader confirms
    // opaque triangles at once and alpha-tests the rest against the bindless material heap.
    VkAccelerationStructureGeometryKHR blas_geom = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
        .geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR,
        .flags = 0,
        .geometry.triangles = {
            .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR,
            .vertexFormat = VK_FORMAT_R32G32B32_SFLOAT,
            .vertexData.deviceAddress = H.rt_vert_addr,
            .vertexStride = 12,
            .maxVertex = build_tris * 3u - 1u,
            .indexType = VK_INDEX_TYPE_NONE_KHR}};
    VkAccelerationStructureBuildGeometryInfoKHR blas_bgi = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR,
        .type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
        .flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR,
        .mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR,
        .dstAccelerationStructure = H.blas,
        .geometryCount = 1,
        .pGeometries = &blas_geom,
        .scratchData.deviceAddress = H.scratch_addr};
    VkAccelerationStructureBuildRangeInfoKHR blas_rng = {.primitiveCount = build_tris};
    const VkAccelerationStructureBuildRangeInfoKHR *p_blas_rng = &blas_rng;
    c->vkCmdBuildAccelerationStructuresKHR(cb, 1, &blas_bgi, &p_blas_rng);
    vk_prof_end(cb, &p_blas, build_tris);

    // 3. Update persistent world-space static cell cache (<=1 cell/frame) + build multi-instance world TLAS
    uint32_t active_cells = 0, baked_cells = 0;
    vk_rt_scene_update_and_build(cb, cam, H.rt_vert_buf, H.tri_meta_buf, build_tris,
                                 H.blas_addr, H.scratch_addr, s.static_cache,
                                 &active_cells, &baked_cells);

    if (!H.logged_init || (!H.logged_world && prev_stats[0] > 40000u) ||
        (!H.logged_cells && active_cells >= 2u && prev_stats[1] > 10000u) ||
        (s.debug >= 8 && (H.frame_idx % 120u) == 60u)) {
        if (prev_stats[0] > 40000u) H.logged_world = 1;
        if (active_cells >= 2u && prev_stats[1] > 10000u) H.logged_cells = 1;
        H.logged_init = 1;
        rt_log("vk_hwrt: Hardware RT active (%ux%u, mode=%d, str=%d%%, soft=%d%%, dist=%um, draws=%u, xfb=%u, blas=%u, "
               "valid=%u [stat=%u dyn=%u alpha=%u], alpha %s cut=%d%%, cand=%u tested=%u cut=%u, cells=%u/%u)",
               W, Hh, s.mode, (int)(s.strength * 100.0f + 0.5f), (int)(s.softness * 100.0f + 0.5f),
               (unsigned)(s.shadow_dist + 0.5f),
               H.frame_draws, raw_tris, build_tris, prev_stats[0], prev_stats[1], prev_stats[2], prev_stats[3],
               s.alpha_test ? "on" : "off", (int)(s.alpha_cut * 100.0f + 0.5f),
               prev_stats[4], prev_stats[5], prev_stats[6], active_cells, baked_cells);
        {
            uint64_t scanned = 0, kill = 0, cuttable = 0;
            vk_rt_shader_stats(&scanned, &kill, &cuttable);
            rt_log("vk_hwrt: alpha signals: stages scanned=%llu kill=%llu cuttable=%llu; draws seen=%llu "
                   "alpha-state=%llu scan-kill=%llu has-tex=%llu view=%llu slot=%llu; alpha tris=%u "
                   "(cand=%u tested=%u cut=%u meta=%u slot=%u noslot=%u)",
                   (unsigned long long)scanned, (unsigned long long)kill, (unsigned long long)cuttable,
                   (unsigned long long)H.draws_seen, (unsigned long long)H.draws_alpha_state,
                   (unsigned long long)H.draws_scan_kill, (unsigned long long)H.draws_alpha_tex,
                   (unsigned long long)H.draws_alpha_view, (unsigned long long)H.draws_alpha_slot, prev_stats[3],
                   prev_stats[4], prev_stats[5], prev_stats[6], prev_stats[8], prev_stats[9], prev_stats[10]);
            if (H.draws_flagged && prev_stats[3] == 0 && prev_stats[4] == 0 && (H.frame_idx % 600u) == 0u)
                rt_log("vk_hwrt: WARNING %llu draws are alpha-tested but no alpha triangle reached the BLAS: the "
                       "G-buffer pass did not capture them, or the geometry is in another pass",
                       (unsigned long long)H.draws_flagged);
        }
    }

    if ((H.frame_idx % 600u) == 30u)
    {
        char ext[4][16];
        for (int k = 0; k < 4; k++) {
            if (H.cas_extent[k] < 0.0f) snprintf(ext[k], sizeof ext[k], "persp");
            else snprintf(ext[k], sizeof ext[k], "%.0fm", (double)H.cas_extent[k]);
        }
        rt_log("vk_hwrt: casters %s: cascade draws %u/%u/%u/%u, tris %u/%u/%u/%u, block %s/%s/%s/%s (ortho half-width), "
               "refused %u, table full %u; slices %u; xfb %u of %u tris",
               s.casters ? "on" : "off", H.cas_draws[0], H.cas_draws[1], H.cas_draws[2], H.cas_draws[3],
               H.cas_tris[0], H.cas_tris[1], H.cas_tris[2], H.cas_tris[3], ext[0], ext[1], ext[2], ext[3],
               H.cas_refused, H.cas_full, n_slices, raw_tris, HWRT_MAX_XFB_TRIS);
    }
    if ((H.frame_idx % 600u) == 30u && (s.mode & 2) && s.sunlight) {
        rt_log("vk_hwrt: sunlight: %u frames traced before the composite into the game's sun term, %u fell back to "
               "darkening the finished colour", H.sun_applied, H.sun_missed);
        H.sun_applied = H.sun_missed = 0;
    }

    // 4. Pass 2: Hardware rayQueryEXT trace in camera-centered world space against multi-instance TLAS
    mem_barrier(cb, ASB, VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                CS, VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
    img_barrier(cb, H.raw_img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

    VkProfSpan p_tr = vk_prof_begin(cb, PROF_RT_SHADOW_AO);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.p_trace);
    VkDescriptorSet tr_sets2[2] = {vk_rt_scene_tlas_set(), vk_rt_mat_set()};
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.l_trace, 1, 2, tr_sets2, 0, NULL);
    vk_rt_mat_meta_flush(H.frame_idx & 3u);
    vk_rt_mat_dummy_prime(cb);
    VkDescriptorImageInfo ii_tr[3] = {
        {H.near_samp, depth_view, VK_IMAGE_LAYOUT_GENERAL},
        {VK_NULL_HANDLE, H.raw_view, VK_IMAGE_LAYOUT_GENERAL},
        // 10D: the hit albedo. Bound to the depth view when the G-buffer has no albedo target; alpha.z's bit 1 is 0
        // then and the shader never samples it.
        {H.near_samp, alb_view ? alb_view : depth_view, VK_IMAGE_LAYOUT_GENERAL}};
    VkDescriptorBufferInfo bi_tr[3] = {
        {H.rt_uv_buf, 0, (VkDeviceSize)build_tris * 48ull},
        {H.tri_meta_buf, 0, (VkDeviceSize)build_tris * 4ull},
        {H.stats_buf, 0, 80}};
    VkWriteDescriptorSet w_tr[6] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii_tr[0]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &ii_tr[1]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 2, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &bi_tr[0]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 3, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &bi_tr[1]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 4, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &bi_tr[2]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 5, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii_tr[2]}};
    rec_push(H.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.l_trace, 0, 6, w_tr);
    float cone_tan = 0.006f + s.softness * 0.052f;
    float tr_pc[32] = {
        j->pc[0], j->pc[1], j->pc[2], (float)s.mode,
        cam->sun_world[0], cam->sun_world[1], cam->sun_world[2], cone_tan,
        (float)H.hw, (float)H.hh, (float)W, (float)Hh,
        2.2f, s.shadow_dist, (float)(H.frame_idx & 63u), (float)s.debug,
        // the alpha push block below carries the GI flag in its spare z slot
        
        cam->view[0], cam->view[1], cam->view[2],  cam->view[3],
        cam->view[4], cam->view[5], cam->view[6],  cam->view[7],
        cam->view[8], cam->view[9], cam->view[10], cam->view[11],
        s.alpha_cut, s.alpha_test ? 1.0f : 0.0f,
        // alpha.z packs the GI switches: bit 0 the probe, bit 1 the hit albedo image exists. Both are read per frame; the
        // albedo bit is what makes the probe fall back to the primary pixel instead of sampling a depth view as colour.
        // Bits 2 and up carry the sun rays' near cutout skip in centimetres (at most 400, so the float stays exact).
        (float)(((cfg_double("TOTK_HWRT_GI") > 0.5) ? 1 : 0) | (alb_view ? 2 : 0) | (s.cutout_near << 2)),
        (float)((H.frame_idx & 3u) * RT_MAT_META_MAX)};
    H.frame_idx++;
    vkCmdPushConstants(cb, H.l_trace, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof tr_pc, tr_pc);
    vkCmdDispatch(cb, (H.hw + 7u) / 8u, (H.hh + 7u) / 8u, 1);
    vk_prof_end(cb, &p_tr, 1);
    {
        // After the dispatch, so the next frame reads this frame's candidates/cutout counters: the G-buffer fill of the
        // next frame would otherwise wipe them before the copy could see them.
        mem_barrier(cb, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        VkBufferCopy bc_tr = {0, 0, 80};
        vkCmdCopyBuffer(cb, H.stats_buf, H.readback_buf, 1, &bc_tr);
    }

    // Phase 10C: reproject last frame's filtered signal and blend it with this frame's noisy one, between the trace and
    // the denoise passes. The camera half comes from depth and the previous view rows; the object half from the motion
    // buffer. Off until the history pair exists, and it never fails the pass if it does not.
    // The pipeline can only be made once the camera buffer exists, and that is allocated with the images - after
    // init_hwrt has run. So it is created lazily, once, here.
    if (!H.p_temporal && H.l_temporal && H.cam_ptr) {
        H.p_temporal = make_cs(c, H.l_temporal, hwrt_temporal_spv, sizeof hwrt_temporal_spv);
        if (H.p_temporal) rt_log("vk_hwrt: temporal pass ready (10C)");
        else rt_log("vk_hwrt: temporal pipeline creation failed; 10C stays off");
    }
    // The setting is read once and logged once: the pipeline is created either way, so "ready" says nothing about whether
    // the pass runs, and a previous version of this file read TOTK_HWRT_TEMPORAL nowhere at all while documenting it.
    static int temporal_on = -1, temporal_logged = 0;
    if (temporal_on < 0) temporal_on = cfg_bool("TOTK_HWRT_TEMPORAL") ? 1 : 0;
    if (!temporal_logged) {
        rt_log("vk_hwrt: 10C temporal accumulation %s", temporal_on ? "on" : "off (hwrt_temporal = 0)");
        temporal_logged = 1;
    }
    {
        static int dbg_logged = 0;
        if (!dbg_logged) {
            dbg_logged = 1;
            rt_log("vk_hwrt: debug value reaching the passes = %d (hwrt_debug)", s.debug);
            // The mode, not "something was created": 10D's two parts are read per frame, and a log line that names only
            // the probe would hide a missing albedo image the way "temporal pass ready" once hid an inert setting.
            rt_log("vk_hwrt: 10D GI probe %s, hit albedo %s",
                   cfg_double("TOTK_HWRT_GI") > 0.5 ? "on" : "off (hwrt_gi = 0)",
                   alb_view ? "bound (G-buffer)" : "absent (falls back to the primary pixel)");
        }
    }

    if (temporal_on && H.p_temporal && H.hist_ready && H.cam_ptr && cam) {
        const int rd = H.hist_parity & 1, wr = rd ^ 1;
        RtCamInv ci;
        rt_cam_inv_from_rows(&ci, cam->view);
        float *cbuf = (float *)H.cam_ptr;
        for (int r = 0; r < 3; r++) {
            cbuf[r * 4 + 0] = ci.basis[0 * 3 + r];
            cbuf[r * 4 + 1] = ci.basis[1 * 3 + r];
            cbuf[r * 4 + 2] = ci.basis[2 * 3 + r];
            cbuf[r * 4 + 3] = 0.0f;
        }
        cbuf[12] = ci.pos[0], cbuf[13] = ci.pos[1], cbuf[14] = ci.pos[2], cbuf[15] = 0.0f;
        // DEBUG=5 is the negative control for the ghosting question: feeding this frame's own rows as "previous" makes
        // reprojection identity, so a moving camera must misalign the history. If the raw-vs-filtered difference does not
        // grow under that, the metric cannot see misalignment and no ghosting claim may rest on it.
        const int identity_reproj = (s.debug == 5);
        for (int i = 0; i < 12; i++)
            cbuf[16 + i] = identity_reproj ? cam->view[i]
                        : H.have_prev_cam ? H.prev_rows[i] : cam->view[i];
        cbuf[28] = identity_reproj ? j->pc[0] : H.have_prev_cam ? H.prev_px : j->pc[0];
        cbuf[29] = identity_reproj ? j->pc[1] : H.have_prev_cam ? H.prev_py : j->pc[1];
        cbuf[30] = j->pc[0];
        cbuf[31] = j->pc[1];
        vmaFlushAllocation(c->vma, H.cam_alloc, 0, 128);

        // The history must SURVIVE between frames. Transitioning from UNDEFINED declares the previous contents
        // irrelevant, discarding everything the pass accumulated - the one thing a temporal filter cannot
        // lose. Only before the first write may that happen; after it, the contents ARE the accumulation.
        const VkImageLayout prev_hist_layout = H.hist_valid ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_UNDEFINED;
        img_barrier(cb, H.hist_img[rd], prev_hist_layout, VK_IMAGE_LAYOUT_GENERAL,
                    VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        img_barrier(cb, H.hist_img[wr], prev_hist_layout, VK_IMAGE_LAYOUT_GENERAL,
                    VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

        VkProfSpan p_tmp = vk_prof_begin(cb, PROF_RT_DENOISE);
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.p_temporal);
        VkDescriptorImageInfo ii_t[5] = {
            // The temporal pass reads the RAW signal here, always. An earlier version routed this to the history image - the
            // choice the denoise pass wants - so the pass blended the previous output with itself: the blend was a no-op and
            // the measured roughness ratio was exactly 1.000, which is what gave it away.
            {H.near_samp, H.raw_view, VK_IMAGE_LAYOUT_GENERAL},
            {H.near_samp, depth_view, VK_IMAGE_LAYOUT_GENERAL},
            {H.near_samp, mv_view ? mv_view : depth_view, VK_IMAGE_LAYOUT_GENERAL},
            {H.near_samp, H.hist_view[rd], VK_IMAGE_LAYOUT_GENERAL},
            {VK_NULL_HANDLE, H.hist_view[wr], VK_IMAGE_LAYOUT_GENERAL}};
        VkDescriptorImageInfo ii_alb = {H.near_samp, alb_view ? alb_view : depth_view, VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorBufferInfo bi_tstats = {H.stats_buf, 0, 80};
        VkDescriptorBufferInfo bi_cam = {H.cam_buf, 0, 128};
        VkWriteDescriptorSet w_t[8] = {
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1,
             .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii_t[0]},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1,
             .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii_t[1]},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 2, .descriptorCount = 1,
             .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii_t[2]},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 3, .descriptorCount = 1,
             .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii_t[3]},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 4, .descriptorCount = 1,
             .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &ii_t[4]},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 5, .descriptorCount = 1,
             .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .pBufferInfo = &bi_cam},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 6, .descriptorCount = 1,
             .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii_alb},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 7, .descriptorCount = 1,
             .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &bi_tstats}};
        rec_push(H.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.l_temporal, 0, 8, w_t);
        float tmp_pc[12] = {(float)H.hw, (float)H.hh, H.have_prev_cam ? 1.0f : 0.0f, (float)s.debug,
                            0.02f, 0.5f, 200.0f, 1.5f,
                            // Albedo demodulation is implemented in the shader but OFF: with it on, the sky control
                            // (which carries no ray-traced signal) moved from 1.003 to 0.637, so it is still touching
                            // pixels it must not. Flip this to alb_view ? 1.0f : 0.0f once the control holds.
                            0.0f, 0.0f, 0.0f, 0.0f};   // alpha floor/max, variance scale, sigma multiplier
        vkCmdPushConstants(cb, H.l_temporal, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof tmp_pc, tmp_pc);
        vkCmdDispatch(cb, (H.hw + 7u) / 8u, (H.hh + 7u) / 8u, 1);
        vk_prof_end(cb, &p_tmp, 1);

        for (int i = 0; i < 12; i++) H.prev_rows[i] = cam->view[i];
        H.prev_px = j->pc[0];
        H.prev_py = j->pc[1];
        H.have_prev_cam = 1;
        H.hist_parity = wr;
        H.hist_valid = 1;   // from now on the contents are the accumulation
        ex->recorded += 8;
        // The denoise pass samples what was just written, so the two must be ordered.
        img_barrier(cb, H.hist_img[wr], VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                    CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }

    // The stats copy above happens before the temporal pass, so anything that pass adds is wiped by the next frame's
    // fill before the host ever sees it. A second copy after it keeps the acceptance counter.
    if (temporal_on && H.p_temporal && H.hist_ready && H.cam_ptr) {
        mem_barrier(cb, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        VkBufferCopy bc_t2 = {0, 0, 80};
        vkCmdCopyBuffer(cb, H.stats_buf, H.readback_buf, 1, &bc_t2);
    }

    H.res_view = (temporal_on && H.p_temporal && H.have_prev_cam && H.hist_ready) ? H.hist_view[H.hist_parity] : H.raw_view;
    H.traced = 1;
    return 1;
}

// The alpha-only MIN-blend pipeline of hwrt_sunlight.frag for a lighting target of format fmt.
static int make_sun_pipe(VkCtx *c, VkFormat fmt) {
    if (!H.l_sun) {
        VkDescriptorSetLayoutBinding b[2] = {
            {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL},
            {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL}};
        VkDescriptorSetLayoutCreateInfo dl = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                              .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                              .bindingCount = 2, .pBindings = b};
        VkPushConstantRange pr = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, 32};
        if (vkCreateDescriptorSetLayout(c->device, &dl, NULL, &H.dsl_sun) != VK_SUCCESS) return 0;
        VkPipelineLayoutCreateInfo pl = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                         .pSetLayouts = &H.dsl_sun, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
        if (vkCreatePipelineLayout(c->device, &pl, NULL, &H.l_sun) != VK_SUCCESS) return 0;
    }
    if (H.p_sun) vkDestroyPipeline(c->device, H.p_sun, NULL), H.p_sun = VK_NULL_HANDLE;
    VkShaderModuleCreateInfo vmi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                    .codeSize = sizeof msaa_fs_spv, .pCode = msaa_fs_spv};
    VkShaderModuleCreateInfo fmi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                    .codeSize = sizeof hwrt_sunlight_spv, .pCode = hwrt_sunlight_spv};
    VkShaderModule vm = VK_NULL_HANDLE, fm = VK_NULL_HANDLE;
    if (vkCreateShaderModule(c->device, &vmi, NULL, &vm) != VK_SUCCESS ||
        vkCreateShaderModule(c->device, &fmi, NULL, &fm) != VK_SUCCESS) {
        if (vm) vkDestroyShaderModule(c->device, vm, NULL);
        return 0;
    }
    VkPipelineShaderStageCreateInfo st[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT,
         .module = vm, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
         .module = fm, .pName = "main"}};
    VkPipelineVertexInputStateCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
                                                 .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkPipelineViewportStateCreateInfo vp = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
                                                 .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE,
                                                 .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1.0f};
    VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                                               .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    // Only alpha is written, as min(destination, source): the colour channels hold the game's other lighting terms.
    VkPipelineColorBlendAttachmentState cba = {
        .blendEnable = VK_TRUE,
        .srcColorBlendFactor = VK_BLEND_FACTOR_ZERO, .dstColorBlendFactor = VK_BLEND_FACTOR_ONE,
        .colorBlendOp = VK_BLEND_OP_ADD,
        .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE, .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
        .alphaBlendOp = VK_BLEND_OP_MIN,
        .colorWriteMask = VK_COLOR_COMPONENT_A_BIT};
    VkPipelineColorBlendStateCreateInfo cb = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
                                              .attachmentCount = 1, .pAttachments = &cba};
    VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT_WITH_COUNT, VK_DYNAMIC_STATE_SCISSOR_WITH_COUNT};
    VkPipelineDynamicStateCreateInfo dy = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
                                           .dynamicStateCount = 2, .pDynamicStates = dyn};
    VkPipelineRenderingCreateInfo ri = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
                                        .colorAttachmentCount = 1, .pColorAttachmentFormats = &fmt};
    VkGraphicsPipelineCreateInfo gi = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &ri,
                                       .stageCount = 2, .pStages = st, .pVertexInputState = &vi,
                                       .pInputAssemblyState = &ia, .pViewportState = &vp, .pRasterizationState = &rs,
                                       .pMultisampleState = &ms, .pColorBlendState = &cb, .pDynamicState = &dy,
                                       .layout = H.l_sun};
    VkResult r = vkCreateGraphicsPipelines(c->device, VK_NULL_HANDLE, 1, &gi, NULL, &H.p_sun);
    vkDestroyShaderModule(c->device, vm, NULL);
    vkDestroyShaderModule(c->device, fm, NULL);
    if (r != VK_SUCCESS) {
        H.p_sun = VK_NULL_HANDLE;
        return 0;
    }
    H.sun_fmt = fmt;
    rt_log("vk_hwrt: sunlight pass ready (lighting target format %d): RT sun shadows go into the game's sun term", (int)fmt);
    return 1;
}

// Writes min(game sun visibility, RT sun visibility) into the half-res lighting target's alpha before the composite reads
// it (hwrt_sunlight.frag). 0 when it could not, and the pass after the composite then darkens the colour as before.
static int sunlight_apply(VkExec *ex, const VkExecJob *j, const HwrtSnap *s) {
    const VkExecTarget *t = &j->sun;
    VkCtx *c = vk_ctx();
    if (!c || !t->img || !t->image || !H.res_view || H.sun_failed) return 0;
    VkImageView depth_view = vk_exec_target_view(j->depth.img, VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D,
                                                 VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    if (!depth_view) return 0;
    if ((!H.p_sun || H.sun_fmt != t->format) && !make_sun_pipe(c, t->format)) {
        H.sun_failed = 1;
        rt_log("vk_hwrt: sunlight pass could not be made (format %d); RT shadows darken the finished colour instead",
               (int)t->format);
        return 0;
    }
    VkImageView v = vk_exec_target_view(t->img, t->format, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT, t->level,
                                        t->base_layer, 1, 0);
    if (!v) return 0;
    VkCommandBuffer cb = ex->cb;
    const VkPipelineStageFlags2 CA = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    mem_barrier(cb, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    // Memory barriers, not image barriers: the target stays in GENERAL, and these cover whichever layer it is.
    mem_barrier(cb, CA, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                CA, VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    VkProfSpan p_sun = vk_prof_begin(cb, PROF_RT_DENOISE);
    VkRenderingAttachmentInfo ca = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = v,
                                    .imageLayout = VK_IMAGE_LAYOUT_GENERAL, .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
                                    .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
    VkRenderingInfo ri = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, {t->width, t->height}},
                          .layerCount = 1, .colorAttachmentCount = 1, .pColorAttachments = &ca};
    vkCmdBeginRendering(cb, &ri);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, H.p_sun);
    VkViewport vp = {0.0f, 0.0f, (float)t->width, (float)t->height, 0.0f, 1.0f};
    VkRect2D sc = {{0, 0}, {t->width, t->height}};
    vkCmdSetViewportWithCount(cb, 1, &vp);
    vkCmdSetScissorWithCount(cb, 1, &sc);
    VkDescriptorImageInfo ii[2] = {{H.near_samp, H.res_view, VK_IMAGE_LAYOUT_GENERAL},
                                   {H.near_samp, depth_view, VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet w[2];
    for (uint32_t i = 0; i < 2; i++)
        w[i] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = i,
                                      .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                      .pImageInfo = &ii[i]};
    rec_push(H.push, cb, VK_PIPELINE_BIND_POINT_GRAPHICS, H.l_sun, 0, 2, w);
    float pc[8] = {s->strength > 1.0f ? 1.0f : s->strength, (float)s->debug, (float)H.hw - 1.0f, (float)H.hh - 1.0f,
                   j->pc[2], (float)j->depth.width - 1.0f, (float)j->depth.height - 1.0f, 0.0f};
    vkCmdPushConstants(cb, H.l_sun, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, pc);
    vkCmdDraw(cb, 3, 1, 0, 0);
    vkCmdEndRendering(cb);
    vk_prof_end(cb, &p_sun, 1);
    mem_barrier(cb, CA, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT |
                VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    ex->recorded += 10;
    ex->dirty = VK_EXEC_DIRTY_ALL;
    return 1;
}

// The pass after the lighting composite: the joint-bilateral denoise and the HDR composite of RTAO and GI onto the lit
// scene, plus the sun shadows when they did not go into the sunlight term (in_light 0), and the debug views.
static void denoise_composite(VkExec *ex, const VkExecJob *j, const HwrtSnap *sp, int in_light) {
    const HwrtSnap s = *sp;
    uint32_t W = j->scene.width, Hh = j->scene.height;
    // In the light term with no RTAO, GI or debug view left to add, this pass would rewrite the scene unchanged.
    if (in_light && !(s.mode & 1) && (s.debug == 0 || s.debug == 21) && !(cfg_double("TOTK_HWRT_GI") > 0.5)) return;
    VkImageView scene_view = vk_exec_target_view(j->scene.img, j->scene.format, VK_IMAGE_VIEW_TYPE_2D,
                                                 VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    VkImageView depth_view = vk_exec_target_view(j->depth.img, VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D,
                                                 VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    if (!scene_view || !depth_view || !H.res_view) return;
    VkImageView sun_view = j->sun.img ? vk_exec_target_view(j->sun.img, j->sun.format, VK_IMAGE_VIEW_TYPE_2D,
                                                            VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0) : VK_NULL_HANDLE;
    VkImageView alb_view = j->albedo.img ? vk_exec_target_view(j->albedo.img, j->albedo.format, VK_IMAGE_VIEW_TYPE_2D,
                                                               VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0) : VK_NULL_HANDLE;
    VkImageView mv_view = vk_rt_mv_view();
    VkCommandBuffer cb = ex->cb;
    const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;

    // 4. Pass 3: Joint-bilateral 5x5 denoise & HDR scene composite
    img_barrier(cb, H.raw_img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

    VkProfSpan p_den = vk_prof_begin(cb, PROF_RT_DENOISE);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.p_den);
    VkDescriptorImageInfo ii_den[6] = {
        // Sample the accumulated signal when the temporal pass ran this frame, the raw one otherwise. This is the binding
        // that makes the temporal pass visible at all: while it pointed at the raw image, the pass could smooth perfectly and
        // the composite would never see it.
        {H.near_samp, H.res_view, VK_IMAGE_LAYOUT_GENERAL},
        {H.near_samp, depth_view, VK_IMAGE_LAYOUT_GENERAL},
        {H.lin_samp, sun_view ? sun_view : depth_view, VK_IMAGE_LAYOUT_GENERAL},
        {H.near_samp, alb_view ? alb_view : depth_view, VK_IMAGE_LAYOUT_GENERAL},
        {VK_NULL_HANDLE, scene_view, VK_IMAGE_LAYOUT_GENERAL},
        {H.near_samp, mv_view ? mv_view : depth_view, VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet w_den[6] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii_den[0]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii_den[1]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 2, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii_den[2]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 3, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii_den[3]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 4, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &ii_den[4]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 5, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii_den[5]}};
    rec_push(H.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.l_den, 0, 6, w_den);
    float den_pc[12] = {
        (float)W, (float)Hh, (float)H.hw, (float)H.hh,
        (float)s.mode, s.strength, j->pc[2], (float)(s.debug == 21 ? 0 : s.debug),   // 21 is the sunlight pass's view
        sun_view ? 1.0f : 0.0f, alb_view ? 1.0f : 0.0f, in_light ? 1.0f : 0.0f, 0.0f};
    vkCmdPushConstants(cb, H.l_den, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof den_pc, den_pc);
    vkCmdDispatch(cb, (W + 7u) / 8u, (Hh + 7u) / 8u, 1);
    vk_prof_end(cb, &p_den, 1);

    img_barrier(cb, j->scene.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    ex->recorded += 24;
}

// The checks and lazy initialisation both entry points share; 0 when RT does nothing this frame.
static int hwrt_begin(const VkExecJob *j, HwrtSnap *out) {
    if (!vk_hwrt_xfb_enabled() || !j || !j->scene.img || !j->depth.img) return 0;
    HwrtSnap s = read_snap();
    if (!s.mode || (s.strength <= 0.0f && s.debug == 0)) {
        H.frame_started = 0;
        return 0;
    }
    VkCtx *c = vk_ctx();
    if (!c) return 0;
    if (!H.tried) {
        plat_mutex_lock(&H.lock);
        if (!H.tried) init_hwrt(c);
        plat_mutex_unlock(&H.lock);
    }
    if (!H.ok) return 0;
    *out = s;
    return 1;
}

int vk_hwrt_sunlight_wanted(void) {
    if (!vk_hwrt_xfb_enabled() || H.sun_failed) return 0;
    HwrtSnap s = read_snap();
    return (s.mode & 2) && s.sunlight && (s.strength > 0.0f || s.debug != 0);
}

void vk_hwrt_sunlight(VkExec *ex, const VkExecJob *j) {
    HwrtSnap s;
    if (!j || !j->sun.img || !hwrt_begin(j, &s) || !(s.mode & 2) || !s.sunlight) return;
    if (!trace_frame(ex, j, &s)) return;
    if (sunlight_apply(ex, j, &s)) H.in_light = 1, H.sun_applied++;
}

void vk_hwrt_exec(VkExec *ex, const VkExecJob *j) {
    HwrtSnap s;
    if (!hwrt_begin(j, &s)) return;
    // Traced before the composite already: the sun shadows are in the light, and only RTAO, GI and debug views are left.
    int in_light = H.traced && H.in_light;
    if (!H.traced && !trace_frame(ex, j, &s)) return;
    if (!in_light && (s.mode & 2) && s.sunlight) H.sun_missed++;
    H.traced = H.in_light = 0;
    denoise_composite(ex, j, &s, in_light);
}

void vk_hwrt_alpha_stats(uint64_t *draws, uint64_t *alpha_state, uint64_t *scan_kill, uint64_t *flagged) {
    if (draws) *draws = H.draws_seen;
    if (alpha_state) *alpha_state = H.draws_alpha_state;
    if (scan_kill) *scan_kill = H.draws_scan_kill;
    if (flagged) *flagged = H.draws_flagged;
}

void vk_hwrt_release(void) {
    VkCtx *c = vk_ctx();
    if (!c || !H.tried) return;
    free_raw_img(c);
    if (H.p_comp) vkDestroyPipeline(c->device, H.p_comp, NULL);
    if (H.p_trace) vkDestroyPipeline(c->device, H.p_trace, NULL);
    if (H.p_den) vkDestroyPipeline(c->device, H.p_den, NULL);
    if (H.p_sun) vkDestroyPipeline(c->device, H.p_sun, NULL);
    if (H.l_sun) vkDestroyPipelineLayout(c->device, H.l_sun, NULL);
    if (H.dsl_sun) vkDestroyDescriptorSetLayout(c->device, H.dsl_sun, NULL);
    if (H.l_comp) vkDestroyPipelineLayout(c->device, H.l_comp, NULL);
    if (H.l_trace) vkDestroyPipelineLayout(c->device, H.l_trace, NULL);
    if (H.l_den) vkDestroyPipelineLayout(c->device, H.l_den, NULL);
    if (H.dsl_comp) vkDestroyDescriptorSetLayout(c->device, H.dsl_comp, NULL);
    if (H.dsl_trace0) vkDestroyDescriptorSetLayout(c->device, H.dsl_trace0, NULL);
    if (H.dsl_den) vkDestroyDescriptorSetLayout(c->device, H.dsl_den, NULL);
    if (H.lin_samp) vkDestroySampler(c->device, H.lin_samp, NULL);
    if (H.near_samp) vkDestroySampler(c->device, H.near_samp, NULL);
    if (H.blas && c->vkDestroyAccelerationStructureKHR) c->vkDestroyAccelerationStructureKHR(c->device, H.blas, NULL);
    if (H.scratch_buf) vmaDestroyBuffer(c->vma, H.scratch_buf, H.scratch_alloc);
    if (H.blas_buf) vmaDestroyBuffer(c->vma, H.blas_buf, H.blas_alloc);
    if (H.rt_uv_buf) vmaDestroyBuffer(c->vma, H.rt_uv_buf, H.rt_uv_alloc);
    if (H.tri_meta_buf) vmaDestroyBuffer(c->vma, H.tri_meta_buf, H.tri_meta_alloc);
    if (H.rt_vert_buf) vmaDestroyBuffer(c->vma, H.rt_vert_buf, H.rt_vert_alloc);
    if (H.readback_buf) vmaDestroyBuffer(c->vma, H.readback_buf, H.readback_alloc);
    if (H.stats_buf) vmaDestroyBuffer(c->vma, H.stats_buf, H.stats_alloc);
    if (H.xfb_buf) vmaDestroyBuffer(c->vma, H.xfb_buf, H.xfb_alloc);
    vk_rt_scene_release(c);
    vk_rt_mat_release(c);
    vk_rt_mv_release(c);
    memset(&H, 0, sizeof H);
    H.lock = (PlatMutex)PLAT_MUTEX_INIT;
}
