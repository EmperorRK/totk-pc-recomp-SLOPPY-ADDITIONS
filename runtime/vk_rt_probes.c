// The world light probes of the ray-traced bounce light (RTGI): light that the sun puts on one surface and that
// surface passes on to others, which the game's own ambient light knows nothing about.
//
// Two nested grids of probes surround the camera, fixed to the world (runtime/shaders/hwrt_probe.glsl says what a probe
// keeps and how the grids move with the camera). Each frame, after the trace has built the frame's scene
// (vk_hwrt.c trace_frame), vk_rt_probes_update records four dispatches:
//   1. hwrt_probe_albedo.comp: the colour cache takes in the surface colours the picture shows this frame;
//   2. hwrt_probe_trace.comp: every probe shoots PROBE_RAYS rays and writes what each brings back into the ray image;
//   3. hwrt_probe_blend.comp, mode 1: the rays' distances go into the probes' distance tiles;
//   4. hwrt_probe_blend.comp, mode 0: the rays' light goes into the irradiance tiles, and the probes' state.
// With rt_ambient on the probes keep the sky's light as well, beside the bounced light, and the light of lamps and fires
// bounces: a fifth dispatch, before the others, fades a few slices of the cache that remembers where the game's lamps
// shine (hwrt_probe_albedo.comp).
//
// The pass that scales the game's ambient light (vk_hwrt.c skylight_apply, hwrt_skylight.frag) then reads the probes
// for every pixel and adds their light to the same target.
//
// This file owns the images and the frame's uniform block. The numbers below repeat hwrt_probe.glsl's and must stay
// equal to them.
#include "vk_rt_probes.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "host.h"
#include "hwrt_probe_albedo_spv.h"
#include "hwrt_probe_blend_spv.h"
#include "hwrt_probe_trace_spv.h"
#include "platform/platform.h"
#include "vk_prof.h"
#include "vk_rt_mat.h"
#include "vk_rt_scene.h"

#define PROBE_CASCADES 2
#define PROBE_NX 24
#define PROBE_NY 12
#define PROBE_NZ 24
#define PROBE_COUNT (PROBE_NX * PROBE_NY * PROBE_NZ)
#define PROBE_RAYS 32
#define PROBE_IRR 8
#define PROBE_DIST 16
#define PROBE_VOX 4
#define PROBE_LIGHTS 4
#define TILES_X (PROBE_NX * PROBE_NY)
#define TILES_Y (PROBE_NZ * PROBE_CASCADES)

// The first grid's spacing in metres and how much coarser each next one is
#define PROBE_SPACING 2.0f
#define PROBE_COARSER 4.0f
// How far a probe's ray goes (m). Light from further away than this does not reach a probe.
#define PROBE_REACH 200.0f
// The time over which a probe forgets what it held (s): a frame's share is 1 - exp(-dt / PROBE_MEMORY). Shorter
// follows a moving sun or an opened door sooner and shows more of the 32 rays' noise.
#define PROBE_MEMORY 0.6f
// The depth bias of the shadow map lookup, the one the light beams use on the same maps (vk_beams.c BEAMS_BIAS)
#define PROBE_SHADOW_BIAS 0.002f
// The light of the game's lamps on a place out of the picture fades with this time constant (s), LAMP_SLICES slices of
// the cache a frame: every slice is visited once in LAMP_SWEEP frames.
#define LAMP_MEMORY 30.0f
#define VOX_SLICES (PROBE_NZ * PROBE_VOX * PROBE_CASCADES)
#define LAMP_SLICES 4
#define LAMP_SWEEP (VOX_SLICES / LAMP_SLICES)
// The colour of a surface the colour cache does not know, until the rays have found enough that it does: dry ground
static const float PROBE_ALBEDO[3] = {0.30f, 0.28f, 0.22f};

// hwrt_probe.glsl ProbeFrame (std140)
typedef struct {
    float origin[PROBE_CASCADES][4];
    int32_t base[PROBE_CASCADES][4];
    int32_t prev[PROBE_CASCADES][4];
    float rot[3][4];
    float sun_dir[4], sun_col[4];
    float vrow[3][4];
    float proj[4], misc[4], alb[4], opt[4], splits[4];
    float sm[64];
    float env[4], lpos[PROBE_LIGHTS][4], lcol[PROBE_LIGHTS][4];
} ProbeUbo;
typedef char probe_ubo_size_check[(sizeof(ProbeUbo) == 704u) ? 1 : -1];

#define UBO_STRIDE 1024u
#define UBO_SLOTS  8u

// IMG_VOX: the colour cache, a 3D image. IMG_NONE: one texel that stands in for the game's shadow cascades in a
// frame that has none, IMG_NOCUBE one that stands in for its environment cube. IMG_LVOX: the lamps' light by place, the
// colour cache's shape.
enum { IMG_RAYS, IMG_IRR, IMG_DIST, IMG_STATE, IMG_VOX, IMG_LVOX, IMG_NONE, IMG_NOCUBE, IMG_N };

static struct {
    int tried, ok, fresh;
    VkImage img[IMG_N];
    VmaAllocation alloc[IMG_N];
    VkImageView view[IMG_N];
    VkBuffer ubo;
    VmaAllocation ubo_alloc;
    uint8_t *ubo_ptr;
    uint32_t slot, slot_frame, fade_at;   // fade_at: the next slice of IMG_LVOX to fade
    VkDescriptorSetLayout dsl_trace, dsl_blend, dsl_alb;
    VkPipelineLayout l_trace, l_blend, l_alb;
    VkPipeline p_trace, p_blend, p_alb;
    int32_t prev[PROBE_CASCADES][3];   // the grids' low corners when the images were last written
    int have_prev;
    uint64_t last_ns;                  // when the last update was recorded
    uint32_t rng;
    float alb[3];                      // the stand-in colour, a running mean of what the rays found in the picture
    uint32_t hits, back, seen;         // the last counters read back: rays that met something, a back face, a known colour
} P;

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

// Image i: w x h, or w x h x d with a 3D view when d is over 1
static int make_img(VkCtx *c, int i, VkFormat fmt, uint32_t w, uint32_t h, uint32_t d, VkImageViewType type) {
    const uint32_t layers = type == VK_IMAGE_VIEW_TYPE_CUBE ? 6u : 1u;
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
                            .flags = layers == 6 ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0u,
                            .imageType = d > 1 ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D, .format = fmt,
                            .extent = {w, h, d}, .mipLevels = 1, .arrayLayers = layers, .samples = VK_SAMPLE_COUNT_1_BIT,
                            .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT |
                                     VK_IMAGE_USAGE_TRANSFER_DST_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(c->vma, &ii, &ai, &P.img[i], &P.alloc[i], NULL) != VK_SUCCESS) {
        P.img[i] = VK_NULL_HANDLE;
        return 0;
    }
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = P.img[i],
                                .viewType = type, .format = fmt,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, layers}};
    return vkCreateImageView(c->device, &vi, NULL, &P.view[i]) == VK_SUCCESS;
}

static int make_layout(VkCtx *c, const VkDescriptorType *types, uint32_t n, int with_scene, uint32_t pc_bytes,
                       VkDescriptorSetLayout *dsl, VkPipelineLayout *layout) {
    VkDescriptorSetLayoutBinding b[13];
    for (uint32_t i = 0; i < n; i++)
        b[i] = (VkDescriptorSetLayoutBinding){i, types[i], 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL};
    VkDescriptorSetLayoutCreateInfo dl = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                          .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                          .bindingCount = n, .pBindings = b};
    if (vkCreateDescriptorSetLayout(c->device, &dl, NULL, dsl) != VK_SUCCESS) return 0;
    // The trace also reads the scene: the TLAS and the material heap, in the sets the main trace has them in
    VkDescriptorSetLayout sets[3] = {*dsl, vk_rt_scene_tlas_dsl(), vk_rt_mat_dsl()};
    VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, pc_bytes};
    VkPipelineLayoutCreateInfo pl = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                     .setLayoutCount = with_scene ? 3u : 1u, .pSetLayouts = sets,
                                     .pushConstantRangeCount = pc_bytes ? 1u : 0u, .pPushConstantRanges = &pr};
    return vkCreatePipelineLayout(c->device, &pl, NULL, layout) == VK_SUCCESS;
}

static int init(VkCtx *c) {
    P.tried = 1;
    const VkDescriptorType UBO = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, IMG = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                           BUF = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, TEX = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    const VkDescriptorType trace_b[13] = {UBO, IMG, BUF, BUF, BUF, TEX, TEX, TEX, TEX, TEX, TEX, TEX, TEX};
    const VkDescriptorType blend_b[5] = {UBO, TEX, IMG, IMG, IMG};
    const VkDescriptorType alb_b[8] = {UBO, TEX, TEX, TEX, IMG, TEX, IMG, TEX};
    const VkImageViewType FLAT = VK_IMAGE_VIEW_TYPE_2D;
    if (!make_img(c, IMG_RAYS, VK_FORMAT_R16G16B16A16_SFLOAT, 2 * PROBE_RAYS, PROBE_COUNT * PROBE_CASCADES, 1, FLAT) ||
        !make_img(c, IMG_IRR, VK_FORMAT_R16G16B16A16_SFLOAT, 2 * TILES_X * PROBE_IRR, TILES_Y * PROBE_IRR, 1, FLAT) ||
        !make_img(c, IMG_DIST, VK_FORMAT_R16G16_SFLOAT, TILES_X * PROBE_DIST, TILES_Y * PROBE_DIST, 1, FLAT) ||
        !make_img(c, IMG_STATE, VK_FORMAT_R16_SFLOAT, TILES_X, TILES_Y, 1, FLAT) ||
        !make_img(c, IMG_VOX, VK_FORMAT_R8G8B8A8_UNORM, PROBE_NX * PROBE_VOX, PROBE_NY * PROBE_VOX,
                  PROBE_NZ * PROBE_VOX * PROBE_CASCADES, VK_IMAGE_VIEW_TYPE_3D) ||
        !make_img(c, IMG_LVOX, VK_FORMAT_R16G16B16A16_SFLOAT, PROBE_NX * PROBE_VOX, PROBE_NY * PROBE_VOX, VOX_SLICES,
                  VK_IMAGE_VIEW_TYPE_3D) ||
        !make_img(c, IMG_NOCUBE, VK_FORMAT_R16G16B16A16_SFLOAT, 1, 1, 1, VK_IMAGE_VIEW_TYPE_CUBE) ||
        !make_img(c, IMG_NONE, VK_FORMAT_R16_SFLOAT, 1, 1, 1, VK_IMAGE_VIEW_TYPE_2D_ARRAY)) {
        rt_log("vk_rt_probes: the probes' images could not be made; no bounced light");
        return 0;
    }
    VkBufferCreateInfo bci = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = UBO_STRIDE * UBO_SLOTS,
                              .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT};
    VmaAllocationCreateInfo bai = {.usage = VMA_MEMORY_USAGE_AUTO,
                                   .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                                            VMA_ALLOCATION_CREATE_MAPPED_BIT};
    VmaAllocationInfo binf;
    if (vmaCreateBuffer(c->vma, &bci, &bai, &P.ubo, &P.ubo_alloc, &binf) != VK_SUCCESS) {
        P.ubo = VK_NULL_HANDLE;
        return 0;
    }
    P.ubo_ptr = binf.pMappedData;
    if (!make_layout(c, trace_b, 13, 1, 0, &P.dsl_trace, &P.l_trace) ||
        !make_layout(c, blend_b, 5, 0, 4, &P.dsl_blend, &P.l_blend) ||
        !make_layout(c, alb_b, 8, 0, 32, &P.dsl_alb, &P.l_alb))
        return 0;
    P.p_trace = make_cs(c, P.l_trace, hwrt_probe_trace_spv, sizeof hwrt_probe_trace_spv);
    P.p_blend = make_cs(c, P.l_blend, hwrt_probe_blend_spv, sizeof hwrt_probe_blend_spv);
    P.p_alb = make_cs(c, P.l_alb, hwrt_probe_albedo_spv, sizeof hwrt_probe_albedo_spv);
    if (!P.p_trace || !P.p_blend || !P.p_alb) {
        rt_log("vk_rt_probes: the probe pipelines could not be made; no bounced light");
        return 0;
    }
    P.fresh = 1;
    P.rng = 0x9E3779B9u;
    memcpy(P.alb, PROBE_ALBEDO, sizeof P.alb);
    const double mib = ((double)PROBE_RAYS * PROBE_COUNT * PROBE_CASCADES * 16 +
                        (double)TILES_X * TILES_Y * (PROBE_IRR * PROBE_IRR * 16 + PROBE_DIST * PROBE_DIST * 4 + 2) +
                        (double)PROBE_COUNT * PROBE_CASCADES * PROBE_VOX * PROBE_VOX * PROBE_VOX * 12) / 1048576.0;
    rt_log("vk_rt_probes: %d probes ready (%d grids of %d x %d x %d, %.0f m and %.0f m apart, %d rays a probe a "
           "frame, %.0f MiB)", PROBE_COUNT * PROBE_CASCADES, PROBE_CASCADES, PROBE_NX, PROBE_NY, PROBE_NZ,
           (double)PROBE_SPACING, (double)(PROBE_SPACING * PROBE_COARSER), PROBE_RAYS, mib);
    return 1;
}

static float rnd(void) {
    P.rng ^= P.rng << 13, P.rng ^= P.rng >> 17, P.rng ^= P.rng << 5;
    return (float)(P.rng >> 8) / 16777216.0f;
}

// A rotation picked evenly from all rotations (a unit quaternion from three numbers, Shoemake), as rows
static void random_rotation(float m[3][4]) {
    const float TAU = 6.2831853f;
    float u = rnd(), a = TAU * rnd(), b = TAU * rnd();
    float s0 = sqrtf(1.0f - u), s1 = sqrtf(u);
    float x = s0 * sinf(a), y = s0 * cosf(a), z = s1 * sinf(b), w = s1 * cosf(b);
    float r[3][4] = {{1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w), 0},
                     {2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w), 0},
                     {2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y), 0}};
    memcpy(m, r, sizeof r);
}

static void img_barrier(VkCommandBuffer cb, VkImage img, VkImageLayout old_l, VkPipelineStageFlags2 ss,
                        VkAccessFlags2 sa, VkPipelineStageFlags2 ds, VkAccessFlags2 da) {
    VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, .srcStageMask = ss,
                               .srcAccessMask = sa, .dstStageMask = ds, .dstAccessMask = da, .oldLayout = old_l,
                               .newLayout = VK_IMAGE_LAYOUT_GENERAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = img,
                               .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, VK_REMAINING_ARRAY_LAYERS}};
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1,
                           .pImageMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &di);
}

// The stand-in colour follows what the rays of the frame before found in the picture, slowly: a colour that moved
// with every frame would make the probes' light move with it.
static void take_stats(const uint32_t *st) {
    if (!st) return;
    P.hits = st[4], P.back = st[5], P.seen = st[3];
    if (st[3] < 2000u) return;
    for (int i = 0; i < 3; i++) {
        float mean = (float)st[i] / (255.0f * (float)st[3]);
        P.alb[i] += (mean - P.alb[i]) * 0.02f;
    }
}

int vk_rt_probes_update(VkCtx *c, VkCommandBuffer cb, const VkFrame *fr, const VkRtProbeIn *in, VkRtProbeOut *out) {
    memset(out, 0, sizeof *out);
    if (!c || !fr->ok || !in->push || !in->depth) return 0;
    if (!P.tried) P.ok = init(c);
    if (!P.ok) return 0;
    take_stats(in->prev_stats);

    ProbeUbo u;
    memset(&u, 0, sizeof u);
    for (int k = 0; k < PROBE_CASCADES; k++) {
        float sp = PROBE_SPACING;
        for (int i = 0; i < k; i++) sp *= PROBE_COARSER;
        const int dims[3] = {PROBE_NX, PROBE_NY, PROBE_NZ};
        for (int a = 0; a < 3; a++) {
            // The grid's low corner: the cell the camera is in, less half the grid
            int32_t base = (int32_t)floor((double)fr->cam_world[a] / sp) - dims[a] / 2 + 1;
            u.base[k][a] = base;
            u.origin[k][a] = (float)((double)base * sp - (double)fr->cam_world[a]);
            u.prev[k][a] = P.prev[k][a];
        }
        u.origin[k][3] = sp;
        u.base[k][3] = P.have_prev;
    }
    random_rotation(u.rot);
    uint64_t now = plat_now_ns();
    float dt = P.last_ns ? (float)((double)(now - P.last_ns) * 1e-9) : 0.016f;
    P.last_ns = now;
    // A pause (a menu, a loading screen) is no reason to throw the probes' light away in one frame
    if (dt > 0.1f) dt = 0.1f;
    memcpy(u.sun_dir, fr->sun_world, sizeof fr->sun_world);
    u.sun_dir[3] = PROBE_REACH;
    if (fr->light_ok && fr->sun_ok) memcpy(u.sun_col, fr->sun_color, sizeof fr->sun_color);
    u.sun_col[3] = 1.0f - expf(-dt / PROBE_MEMORY);
    // The rotation alone: the scene the rays cross has the camera at its origin, so a point of it goes to view
    // space without the rows' translation
    memcpy(u.vrow, fr->view, sizeof u.vrow);
    u.vrow[0][3] = u.vrow[1][3] = u.vrow[2][3] = 0.0f;
    u.proj[0] = fr->px, u.proj[1] = fr->py, u.proj[2] = fr->zfar, u.proj[3] = vk_depth_near(fr->znear);
    u.misc[0] = in->rec_base, u.misc[1] = in->cover_casts ? 1.0f : 0.0f, u.misc[2] = in->has_cells ? 1.0f : 0.0f;
    u.misc[3] = in->cutout ? 1.0f : 0.0f;
    memcpy(u.alb, P.alb, sizeof P.alb);
    u.alb[3] = in->classes ? 1.0f : 0.0f;
    u.opt[0] = in->shadow ? 1.0f : 0.0f, u.opt[1] = PROBE_SHADOW_BIAS;
    memcpy(u.splits, fr->shadow_split, sizeof fr->shadow_split);
    memcpy(u.sm, fr->shadow_m, sizeof u.sm);
    if (in->ambient) {
        u.env[0] = in->env_scale, u.env[1] = 1.0f, u.env[2] = in->env ? 1.0f : 0.0f, u.env[3] = (float)in->lights;
        memcpy(u.lpos, in->lpos, sizeof u.lpos);
        memcpy(u.lcol, in->lcol, sizeof u.lcol);
    }
    uint32_t slot = P.slot++ % UBO_SLOTS;
    memcpy(P.ubo_ptr + slot * UBO_STRIDE, &u, sizeof u);
    vmaFlushAllocation(c->vma, P.ubo_alloc, slot * UBO_STRIDE, sizeof u);
    for (int k = 0; k < PROBE_CASCADES; k++) memcpy(P.prev[k], u.base[k], sizeof P.prev[k]);
    P.have_prev = 1;

    const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    const VkAccessFlags2 WR = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, RD = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                         RW = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    const VkImageLayout GEN = VK_IMAGE_LAYOUT_GENERAL;
    VkProfSpan span = vk_prof_begin(cb, PROF_RT_GI);
    if (P.fresh) {
        // New images hold nothing: zero is "no light gathered" to every reader (hwrt_probe.glsl probe_light_at)
        const VkClearColorValue zero = {{0.0f, 0.0f, 0.0f, 0.0f}};
        const VkImageSubresourceRange all = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, VK_REMAINING_ARRAY_LAYERS};
        for (int i = 0; i < IMG_N; i++) {
            img_barrier(cb, P.img[i], VK_IMAGE_LAYOUT_UNDEFINED, ALL, 0, VK_PIPELINE_STAGE_2_CLEAR_BIT,
                        VK_ACCESS_2_TRANSFER_WRITE_BIT);
            vkCmdClearColorImage(cb, P.img[i], VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &all);
        }
        P.fresh = 0;
    }
    VkDescriptorBufferInfo ubo = {P.ubo, slot * UBO_STRIDE, sizeof u};
    VkWriteDescriptorSet wt[13];
    uint32_t n = 0;
#define W_BUF(bind, type, info) \
    wt[n++] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = (bind), \
                                     .descriptorCount = 1, .descriptorType = (type), .pBufferInfo = (info)}
#define W_IMG(bind, type, info) \
    wt[n++] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = (bind), \
                                     .descriptorCount = 1, .descriptorType = (type), .pImageInfo = (info)}
    // 1. The colour cache takes in this frame's picture
    img_barrier(cb, P.img[IMG_VOX], GEN, ALL, VK_ACCESS_2_MEMORY_WRITE_BIT, CS, RW);
    img_barrier(cb, P.img[IMG_LVOX], GEN, ALL, VK_ACCESS_2_MEMORY_WRITE_BIT, CS, RW);
    if (in->albedo && in->full_w >= 4 && in->full_h >= 4) {
        VkDescriptorImageInfo ai[7] = {{in->nearest, in->depth, GEN}, {in->nearest, in->albedo, GEN},
                                       {in->nearest, in->classes ? in->classes : in->depth, GEN},
                                       {VK_NULL_HANDLE, P.view[IMG_VOX], GEN},
                                       {in->lin, in->lamps ? in->lamps : in->depth, GEN},
                                       {VK_NULL_HANDLE, P.view[IMG_LVOX], GEN},
                                       {in->lin, in->added ? in->added : in->depth, GEN}};
        W_BUF(0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, &ubo);
        for (uint32_t i = 0; i < 3; i++) W_IMG(1 + i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ai[i]);
        W_IMG(4, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &ai[3]);
        W_IMG(5, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ai[4]);
        W_IMG(6, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &ai[5]);
        W_IMG(7, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ai[6]);
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, P.p_alb);
        rec_push(in->push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, P.l_alb, 0, n, wt);
        struct { int32_t a[4]; float b[4]; } apc = {{0}, {0}};   // hwrt_probe_albedo.comp ProbeAlbedoPC
        if (in->ambient) {
            apc.a[2] = (int32_t)P.fade_at;
            apc.b[0] = 1.0f, apc.b[1] = expf(-dt * (float)LAMP_SWEEP / LAMP_MEMORY);
            P.fade_at = (P.fade_at + LAMP_SLICES) % VOX_SLICES;
            vkCmdPushConstants(cb, P.l_alb, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof apc, &apc);
            vkCmdDispatch(cb, PROBE_NX * PROBE_VOX / 8, PROBE_NY * PROBE_VOX / 8, LAMP_SLICES);
            img_barrier(cb, P.img[IMG_LVOX], GEN, CS, RW, CS, RW);
        }
        // A different pixel of each 4x4 block every frame, all sixteen in turn
        const uint32_t f = P.slot_frame++ & 15u;
        apc.a[0] = (int32_t)((f * 5u + 1u) & 3u), apc.a[1] = (int32_t)(((f >> 2) * 3u + f) & 3u);
        apc.a[2] = (int32_t)in->full_w - 1, apc.a[3] = (int32_t)in->full_h - 1;
        apc.b[0] = 0.0f, apc.b[2] = in->ambient && in->lamps ? 1.0f : 0.0f;
        apc.b[3] = in->ambient && in->added ? 1.0f : 0.0f;
        vkCmdPushConstants(cb, P.l_alb, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof apc, &apc);
        vkCmdDispatch(cb, (in->full_w / 4 + 7) / 8, (in->full_h / 4 + 7) / 8, 1);
    }
    // 2. The rays. The probes' images are read as the frame before left them (the light at a hit), the ray image is
    //    written whole.
    for (int i = 0; i < IMG_N; i++)
        if (i != IMG_VOX && i != IMG_LVOX)
            img_barrier(cb, P.img[i], GEN, ALL, VK_ACCESS_2_MEMORY_WRITE_BIT, CS, i == IMG_RAYS ? WR : RD);
    img_barrier(cb, P.img[IMG_VOX], GEN, CS, RW, CS, RD);
    img_barrier(cb, P.img[IMG_LVOX], GEN, CS, RW, CS, RD);
    VkDescriptorBufferInfo bufs[3] = {{in->uv_buf, 0, in->uv_bytes}, {in->meta_buf, 0, in->meta_bytes},
                                      {in->stats_buf, 0, in->stats_bytes}};
    VkDescriptorImageInfo ti[9] = {{VK_NULL_HANDLE, P.view[IMG_RAYS], GEN},
                                   {in->lin, P.view[IMG_IRR], GEN},
                                   {in->lin, P.view[IMG_DIST], GEN},
                                   {in->nearest, P.view[IMG_STATE], GEN},
                                   {in->nearest, P.view[IMG_VOX], GEN},
                                   // Without cascades opt.x is 0 and the shader never samples this; the binding
                                   // still needs an array view.
                                   {in->nearest, in->shadow ? in->shadow : P.view[IMG_NONE], GEN},
                                   {in->nearest, P.view[IMG_LVOX], GEN},
                                   // Nor the cube without env.z
                                   {in->lin, in->env ? in->env : P.view[IMG_NOCUBE], GEN},
                                   {in->lin, in->env ? in->env_amb : P.view[IMG_NOCUBE], GEN}};
    n = 0;
    W_BUF(0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, &ubo);
    W_IMG(1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &ti[0]);
    W_BUF(2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &bufs[0]);
    W_BUF(3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &bufs[1]);
    W_BUF(4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &bufs[2]);
    for (uint32_t i = 0; i < 8; i++) W_IMG(5 + i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ti[1 + i]);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, P.p_trace);
    VkDescriptorSet scene[2] = {vk_rt_scene_tlas_set(), vk_rt_mat_set()};
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, P.l_trace, 1, 2, scene, 0, NULL);
    rec_push(in->push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, P.l_trace, 0, n, wt);
    vkCmdDispatch(cb, 1, (PROBE_COUNT * PROBE_CASCADES + 3) / 4, 1);

    // 3. and 4. The blend: distances first (it reads the probes' age from the irradiance tiles), then the light
    img_barrier(cb, P.img[IMG_RAYS], GEN, CS, WR, CS, RD);
    for (int i = IMG_IRR; i <= IMG_STATE; i++) img_barrier(cb, P.img[i], GEN, CS, RD, CS, RW);
    VkDescriptorImageInfo bi[4] = {{in->nearest, P.view[IMG_RAYS], GEN}, {VK_NULL_HANDLE, P.view[IMG_IRR], GEN},
                                   {VK_NULL_HANDLE, P.view[IMG_DIST], GEN}, {VK_NULL_HANDLE, P.view[IMG_STATE], GEN}};
    n = 0;
    W_BUF(0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, &ubo);
    W_IMG(1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &bi[0]);
    for (uint32_t i = 0; i < 3; i++) W_IMG(2 + i, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &bi[1 + i]);
#undef W_BUF
#undef W_IMG
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, P.p_blend);
    rec_push(in->push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, P.l_blend, 0, n, wt);
    for (int32_t mode = 1; mode >= 0; mode--) {
        uint32_t size = mode ? PROBE_DIST : PROBE_IRR;
        vkCmdPushConstants(cb, P.l_blend, VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &mode);
        vkCmdDispatch(cb, TILES_X * size / 8, TILES_Y * size / 8, 1);
        if (mode) img_barrier(cb, P.img[IMG_DIST], GEN, CS, RW, CS, RD);
    }
    // The pass that adds the light samples the probes next, in a fragment shader
    for (int i = IMG_IRR; i <= IMG_STATE; i++)
        img_barrier(cb, P.img[i], GEN, CS, RW | RD, ALL, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    vk_prof_end(cb, &span, 4);

    out->ubo = P.ubo, out->ubo_off = slot * UBO_STRIDE, out->ubo_bytes = sizeof u;
    out->irr = P.view[IMG_IRR], out->dist = P.view[IMG_DIST], out->state = P.view[IMG_STATE];
    out->vox = P.view[IMG_VOX];
    return 1;
}

void vk_rt_probes_describe(char *buf, int n) {
    if (n <= 0) return;
    buf[0] = 0;
    if (!P.ok || !P.have_prev) return;
    const double rays = (double)PROBE_RAYS * PROBE_COUNT * PROBE_CASCADES;
    // Most of what the rays meet is hidden from the camera (the far side of a rock, the ground behind a hill), so the
    // share with a known colour stays low in the open; of the hits the camera can see, nine in ten have one.
    snprintf(buf, (size_t)n, "%.0f %% of the probes' rays met something, %.0f %% a back face, %.0f %% a surface "
             "whose colour the picture has shown; the colour of the others is %.2f %.2f %.2f", 100.0 * P.hits / rays,
             100.0 * P.back / rays, 100.0 * P.seen / rays, (double)P.alb[0], (double)P.alb[1], (double)P.alb[2]);
}

void vk_rt_probes_release(VkCtx *c) {
    if (!c) return;
    if (P.p_trace) vkDestroyPipeline(c->device, P.p_trace, NULL);
    if (P.p_blend) vkDestroyPipeline(c->device, P.p_blend, NULL);
    if (P.p_alb) vkDestroyPipeline(c->device, P.p_alb, NULL);
    if (P.l_trace) vkDestroyPipelineLayout(c->device, P.l_trace, NULL);
    if (P.l_blend) vkDestroyPipelineLayout(c->device, P.l_blend, NULL);
    if (P.l_alb) vkDestroyPipelineLayout(c->device, P.l_alb, NULL);
    if (P.dsl_trace) vkDestroyDescriptorSetLayout(c->device, P.dsl_trace, NULL);
    if (P.dsl_blend) vkDestroyDescriptorSetLayout(c->device, P.dsl_blend, NULL);
    if (P.dsl_alb) vkDestroyDescriptorSetLayout(c->device, P.dsl_alb, NULL);
    for (int i = 0; i < IMG_N; i++) {
        if (P.view[i]) vkDestroyImageView(c->device, P.view[i], NULL);
        if (P.img[i]) vmaDestroyImage(c->vma, P.img[i], P.alloc[i]);
    }
    if (P.ubo) vmaDestroyBuffer(c->vma, P.ubo, P.ubo_alloc);
    memset(&P, 0, sizeof P);
}
