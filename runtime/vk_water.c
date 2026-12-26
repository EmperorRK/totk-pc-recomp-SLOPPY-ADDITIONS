// Realistic water: seven strengths, each 0 by default and live, that change the water the game draws.
//   TOTK_WATER_WAVES     finer waves of several sizes on top of the game's, and the view of the bed bent by them
//   TOTK_WATER_CLARITY   how much farther one sees down to the bed
//   TOTK_WATER_TINT      how strongly TOTK_WATER_TINT_COLOR colours the water
//   TOTK_WATER_CAUSTICS  sunlight gathered by the waves on the bed
//   TOTK_WATER_RAIN      rings of raindrops, while it rains (VkFrame.rain) and only under an open sky
//   TOTK_WATER_FOAM      foam along the shore and around what stands in the water, by the water's depth
//   TOTK_WATER_GLOW      sunlight through the waves between the eye and the sun
//
// Where. The sea, lakes and rivers are not transparents: after the first half-size lighting pass the game draws them
// into the G-buffer of the finished opaque scene (object class red 51), a second lighting pass follows and the
// composite lights them like any surface (docs/pipeline.md, "Water"). The water's fragment shader reads the lit bed
// from the first lighting pass (its sixth target), dims it by the depth of the water and writes it into the scene
// colour; its own colour goes into the albedo, its waves into the normal. So one compute pass between that G-buffer
// pass and the second lighting changes all of it, and the game's lighting, reflections and sun glint follow.
//
// The plan recognises the point by the order of passes: the G-buffer pass, the lighting pass, the G-buffer again, and
// then the first pass that is neither. A frame without water in view has no second G-buffer pass; the still pools of
// the first one (class green 32) then get their waves right before the composite.
//
// The game gives its G-buffer targets no storage usage, so the normal and the albedo are written to images of our own
// and copied back; the scene colour is written in place (vk_teximage.c vkx_spec gives it storage usage).
#include "vk_water.h"

#include <math.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include "vk_exec.h"
#include "vk_pass.h"
#include "vk_prof.h"
#include "vk_scene.h"
#include "water_spv.h"

enum { WAVES, CLARITY, TINT, CAUSTICS, RAIN, FOAM, GLOW, NK };
static struct {
    unsigned seen;
    int k[NK], any, tint, debug;   // percent; TOTK_WATER_DEBUG: 1 the light let through before (red) and now (green) and
                                   // the depth (blue, 10 m), 2 the caustics, 3 the foam (red), the light through waves
                                   // (green) and the roughness (blue)
} P = {.seen = ~0u};

// TOTK_WATER_TINT_COLOR's colours (linear light), in the order of cfg_table.c's list
static const struct { const char *name; float rgb[3]; } TINTS[] = {
    {"turquoise", {0.06f, 0.62f, 0.60f}}, {"blue", {0.03f, 0.22f, 0.70f}},   {"green", {0.07f, 0.45f, 0.17f}},
    {"brown", {0.36f, 0.23f, 0.09f}},     {"violet", {0.32f, 0.12f, 0.66f}}, {"red", {0.62f, 0.05f, 0.04f}},
};

static void read_cfg(void) {
    static const char *const KEY[NK] = {"TOTK_WATER_WAVES", "TOTK_WATER_CLARITY", "TOTK_WATER_TINT",
                                        "TOTK_WATER_CAUSTICS", "TOTK_WATER_RAIN", "TOTK_WATER_FOAM",
                                        "TOTK_WATER_GLOW"};
    unsigned v = cfg_version();
    if (__atomic_load_n(&P.seen, __ATOMIC_ACQUIRE) == v) return;
    int any = 0;
    for (int i = 0; i < NK; i++) {
        int s = (int)cfg_double(KEY[i]);
        s = s < 0 ? 0 : s > 100 ? 100 : s, any |= s;
        __atomic_store_n(&P.k[i], s, __ATOMIC_RELAXED);
    }
    const char *t = cfg_value("TOTK_WATER_TINT_COLOR");
    int tint = 0;
    for (int i = 0; t && i < (int)(sizeof TINTS / sizeof *TINTS); i++)
        if (!strcmp(t, TINTS[i].name)) tint = i;
    __atomic_store_n(&P.tint, tint, __ATOMIC_RELAXED);
    __atomic_store_n(&P.debug, cfg_int("TOTK_WATER_DEBUG"), __ATOMIC_RELAXED);
    __atomic_store_n(&P.any, any, __ATOMIC_RELAXED);
    __atomic_store_n(&P.seen, v, __ATOMIC_RELEASE);
}

// ---- The plan (replay order: the replay thread, or the scan of a chunked replay)

static struct {
    VkExecTarget scene, depth, normal, albedo, obj_id;
    VkExecTarget sun, bed, bed_depth;  // the first lighting pass: its first, sixth and eighth targets
    VkExecTarget shadow;
    uint64_t c4, c9, c13, clock, frame, shadow_frame;
    int step;                          // 0: nothing, 1: G-buffer seen, 2: lit, 3: water drawn since
} S;

static uint64_t frame_now(void) { return __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED); }

static VkExecTarget keep(const VkExecTarget *t, VkFormat f) {
    return t && t->image && t->img && !t->level && t->format == f ? *t : (VkExecTarget){0};
}

static int fill_job(VkExecJob *j) {
    memset(j, 0, sizeof *j);
    if (!vk_frame_read(S.c4, S.c9, &j->fr)) return 0;
    vk_frame_read_env(S.c13, &j->fr);
    j->kind = VK_JOB_WATER;
    j->scene = S.scene, j->depth = S.depth, j->normal = S.normal, j->albedo = S.albedo, j->obj_id = S.obj_id;
    j->sun = S.sun, j->amb = S.bed, j->lamps = S.bed_depth;
    if (S.shadow.img && S.shadow_frame == frame_now()) j->shadow = S.shadow;
    // The game's clock of its moving surfaces, to stop with it in photo mode and menus
    if (S.clock && mem_guest_readable(S.clock, 16)) j->pc[0] = *(const float *)(uintptr_t)S.clock;
    return 1;
}

int vk_water_plan(const VkExec *ex, int pass, VkExecJob *j) {
    read_cfg();
    if (!__atomic_load_n(&P.any, __ATOMIC_RELAXED)) {
        S.step = 0;
        return 0;
    }
    if (!pass) return 0;
    for (int s = 1; s >= 0; s--) {   // the fragment stage's blocks, else the vertex stage's
        const p_bind_buf *b = ex->ubo[s];
        if ((s || !S.c4) && b[1].addr && b[1].size == VK_C4_BYTES) S.c4 = b[1].addr;
        if ((s || !S.c9) && b[6].addr && b[6].size == VK_C9_BYTES) S.c9 = b[6].addr;
        if ((s || !S.c13) && b[10].addr && b[10].size == vk_frame_env_bytes()) S.c13 = b[10].addr;
        if ((s || !S.clock) && b[11].addr && b[11].size == VK_C14_BYTES) S.clock = b[11].addr + VK_C14_CLOCK * 16;
    }
    if (vk_pass_is_shadow_cascade(ex)) {
        S.shadow = ex->depth, S.shadow_frame = frame_now();
        return 0;
    }
    if (S.step && S.frame != frame_now()) S.step = 0;   // images of an earlier frame may be freed
    VkPassGbuf g;
    if (vk_pass_gbuffer(ex, &g) && g.scene && g.lin_depth && g.obj_id && g.albedo && ex->pass_ncolor >= 6) {
        if (S.step >= 2 && S.scene.image == g.scene->image) S.step = 3;
        else S.step = 1, S.sun = S.bed = S.bed_depth = (VkExecTarget){0};
        S.frame = frame_now();
        S.scene = *g.scene, S.depth = *g.lin_depth, S.obj_id = *g.obj_id, S.albedo = *g.albedo;
        S.normal = g.normal ? *g.normal : (VkExecTarget){0};
        return 0;
    }
    if (!S.step) return 0;
    int due = 0;
    if (S.step == 3) {
        due = 1;
    } else if (vk_pass_is_lighting(ex, &S.scene)) {
        S.step = 2;
        S.sun = keep(&ex->color[0], VK_FORMAT_R8G8B8A8_UNORM);
        S.bed = keep(&ex->color[5], VK_FORMAT_B10G11R11_UFLOAT_PACK32);
        S.bed_depth = keep(&ex->color[7], VK_FORMAT_R32_SFLOAT);
    } else if (vk_pass_is_composite(ex, &S.scene)) {
        due = 1;
    }
    if (!due) return 0;
    S.step = 0;
    return S.c4 && fill_job(j);
}

// ---- The pass

// water.comp's uniform block (std140)
typedef struct {
    float size[4], proj[4], k[4], cfg[4], tint[4], cam[4], sun_view[4], sun_world[4], splits[4], view[12], m[64], more[4],
          sun_col[4];
} WaterUBO;
enum { UBO_SLOTS = 8, UBO_STRIDE = 1024, NB = 12, B_SCENE = 8, B_NORMAL = 9, B_ALBEDO = 10, B_UBO = 11 };

typedef struct {
    VkImage img;
    VmaAllocation alloc;
    VkImageView view;
} Img;

static struct {
    PlatMutex lock;
    int tried, ok, logged, refused;
    PFN_vkCmdPushDescriptorSetKHR push;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    VkPipeline pipe;
    VkSampler lin_samp, near_samp;
    VkBuffer ubo_buf;
    VmaAllocation ubo_alloc;
    uint8_t *ubo_ptr;
    uint32_t ubo_slot, fw, fh;
    Img normal, albedo;     // what the pass writes, copied into the game's targets
    uint64_t last_ns;
    float clock;            // the game's clock at the last frame
    double time_s;
} G = {.lock = PLAT_MUTEX_INIT};

static void img_barrier(VkCommandBuffer cb, VkImage img, VkPipelineStageFlags2 ss, VkAccessFlags2 sa,
                        VkPipelineStageFlags2 ds, VkAccessFlags2 da, VkImageLayout old_l) {
    VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                               .srcStageMask = ss, .srcAccessMask = sa, .dstStageMask = ds, .dstAccessMask = da,
                               .oldLayout = old_l, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                               .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = img,
                               .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1,
                           .pImageMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &di);
}

static void mem_barrier(VkCommandBuffer cb, VkPipelineStageFlags2 ss, VkAccessFlags2 sa, VkPipelineStageFlags2 ds,
                        VkAccessFlags2 da) {
    VkMemoryBarrier2 mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = ss, .srcAccessMask = sa,
                           .dstStageMask = ds, .dstAccessMask = da};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &mb};
    vkCmdPipelineBarrier2(cb, &d);
}

static VkDescriptorType bind_type(uint32_t i) {
    return i == B_UBO ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : i >= B_SCENE ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                                                                        : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
}

static int init(VkCtx *c) {
    G.tried = 1;
    G.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    VkDescriptorSetLayoutBinding b[NB];
    for (uint32_t i = 0; i < NB; i++)
        b[i] = (VkDescriptorSetLayoutBinding){.binding = i, .descriptorCount = 1, .descriptorType = bind_type(i),
                                              .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT};
    VkDescriptorSetLayoutCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                           .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                           .bindingCount = NB, .pBindings = b};
    VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                     .pSetLayouts = &G.dsl};
    VkSamplerCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_LINEAR,
                              .minFilter = VK_FILTER_LINEAR, .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
                              .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
    VkSamplerCreateInfo ni = si;
    ni.magFilter = ni.minFilter = VK_FILTER_NEAREST;
    VkBufferCreateInfo bci = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = UBO_SLOTS * UBO_STRIDE,
                              .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT};
    VmaAllocationCreateInfo bai = {.usage = VMA_MEMORY_USAGE_AUTO,
                                   .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                                            VMA_ALLOCATION_CREATE_MAPPED_BIT};
    VmaAllocationInfo binfo = {0};
    VkShaderModuleCreateInfo mi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof water_spv,
                                   .pCode = water_spv};
    VkShaderModule m = VK_NULL_HANDLE;
    int ok = G.push && vkCreateDescriptorSetLayout(c->device, &dci, NULL, &G.dsl) == VK_SUCCESS &&
             vkCreatePipelineLayout(c->device, &li, NULL, &G.layout) == VK_SUCCESS &&
             vkCreateSampler(c->device, &si, NULL, &G.lin_samp) == VK_SUCCESS &&
             vkCreateSampler(c->device, &ni, NULL, &G.near_samp) == VK_SUCCESS &&
             vmaCreateBuffer(c->vma, &bci, &bai, &G.ubo_buf, &G.ubo_alloc, &binfo) == VK_SUCCESS &&
             vkCreateShaderModule(c->device, &mi, NULL, &m) == VK_SUCCESS;
    if (ok) {
        VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                          .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                    .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"},
                                          .layout = G.layout};
        ok = vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &ci, NULL, &G.pipe) == VK_SUCCESS;
    }
    if (m) vkDestroyShaderModule(c->device, m, NULL);
    if (!ok) {
        rt_log("vk: realistic water off: its pipeline could not be created");
        return 0;
    }
    G.ubo_ptr = (uint8_t *)binfo.pMappedData;
    return G.ok = 1;
}

static void free_img(VkCtx *c, Img *o) {
    if (o->view) vkDestroyImageView(c->device, o->view, NULL);
    if (o->img) vmaDestroyImage(c->vma, o->img, o->alloc);
    *o = (Img){0};
}

static void defer_img(Img *o) {   // freed once the GPU is past the command buffers that read it
    if (o->view) vk_defer_view(o->view);
    if (o->img) vk_defer_image(o->img, o->alloc);
    *o = (Img){0};
}

static int ensure_imgs(VkCtx *c, uint32_t w, uint32_t h) {
    if (G.albedo.view && G.fw == w && G.fh == h) return 1;
    defer_img(&G.normal), defer_img(&G.albedo);
    Img *all[2] = {&G.normal, &G.albedo};
    for (int i = 0; i < 2; i++) {
        VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                                .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {w, h, 1}, .mipLevels = 1, .arrayLayers = 1,
                                .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                                .usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
        VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
        VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .viewType = VK_IMAGE_VIEW_TYPE_2D,
                                    .format = VK_FORMAT_R8G8B8A8_UNORM,
                                    .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        if (vmaCreateImage(c->vma, &ii, &ai, &all[i]->img, &all[i]->alloc, NULL) != VK_SUCCESS ||
            (vi.image = all[i]->img, vkCreateImageView(c->device, &vi, NULL, &all[i]->view) != VK_SUCCESS)) {
            free_img(c, &G.normal), free_img(c, &G.albedo);
            return 0;
        }
    }
    G.fw = w, G.fh = h;
    return 1;
}

static VkImageView view_as(const VkExecTarget *t, VkFormat f) {
    return t->img && t->img->samples == 1 && (t->img->usage & VK_IMAGE_USAGE_SAMPLED_BIT)
               ? vk_exec_target_view(t->img, f, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT, 0, t->base_layer, 1, 0)
               : VK_NULL_HANDLE;
}

static int same_size(const VkExecTarget *a, const VkExecTarget *b) { return a->width == b->width && a->height == b->height; }

static void copy_back(VkCommandBuffer cb, const Img *from, const VkExecTarget *to) {
    VkImageCopy r = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                     .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, to->base_layer, 1}, .extent = {G.fw, G.fh, 1}};
    vkCmdCopyImage(cb, from->img, VK_IMAGE_LAYOUT_GENERAL, to->img->image, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
    vk_texture_storage_written(to->img);   // a write-back snapshot made before is stale
}

void vk_water_exec(VkExec *ex, const VkExecJob *j) {
    int k[NK];
    read_cfg();
    for (int i = 0; i < NK; i++) k[i] = __atomic_load_n(&P.k[i], __ATOMIC_RELAXED);
    VkCtx *c = vk_ctx();
    plat_mutex_lock(&G.lock);
    // Seconds that pass only while the game's own clock moves
    uint64_t now = plat_now_ns();
    double dt = G.last_ns ? (double)(now - G.last_ns) * 1e-9 : 0;
    G.last_ns = now;
    if (j->pc[0] != G.clock || !j->pc[0]) G.time_s = fmod(G.time_s + (dt > 0.1 ? 0.1 : dt), 3600.0);
    G.clock = j->pc[0];
    float rain = (float)k[RAIN] / 100.0f * fminf(fmaxf(j->fr.rain, 0.0f), 1.0f);
    if (!k[WAVES] && !k[CLARITY] && !k[TINT] && !k[CAUSTICS] && !k[FOAM] && !k[GLOW] && rain < 0.01f) {   // the rings alone, and it is dry
        plat_mutex_unlock(&G.lock);
        return;
    }
    if (!G.tried) init(c);
    const VkFormat RGBA8 = VK_FORMAT_R8G8B8A8_UNORM, HDR = VK_FORMAT_B10G11R11_UFLOAT_PACK32;
    int fits = j->scene.img && j->normal.img && j->albedo.img && same_size(&j->normal, &j->scene) &&
               same_size(&j->albedo, &j->scene) && same_size(&j->obj_id, &j->scene) && same_size(&j->depth, &j->scene) &&
               (j->scene.img->usage & VK_IMAGE_USAGE_STORAGE_BIT);
    VkImageView depth_v = VK_NULL_HANDLE, normal_v = VK_NULL_HANDLE, class_v = VK_NULL_HANDLE, albedo_v = VK_NULL_HANDLE,
                scene_v = VK_NULL_HANDLE, bed_v = VK_NULL_HANDLE, bedz_v = VK_NULL_HANDLE, light_v = VK_NULL_HANDLE,
                shadow_v = VK_NULL_HANDLE;
    if (G.ok && fits && ensure_imgs(c, j->scene.width, j->scene.height)) {
        depth_v = view_as(&j->depth, VK_FORMAT_R32_SFLOAT), normal_v = view_as(&j->normal, RGBA8);
        class_v = view_as(&j->obj_id, RGBA8), albedo_v = view_as(&j->albedo, RGBA8), scene_v = view_as(&j->scene, HDR);
        bed_v = view_as(&j->amb, HDR), bedz_v = view_as(&j->lamps, VK_FORMAT_R32_SFLOAT), light_v = view_as(&j->sun, RGBA8);
        const VkTexImage *sh = j->shadow.img;
        if (j->fr.sun_ok && sh && sh->layers >= 4 && sh->samples == 1 && (sh->usage & VK_IMAGE_USAGE_SAMPLED_BIT))
            shadow_v = vk_exec_target_view(sh, sh->format, VK_IMAGE_VIEW_TYPE_2D_ARRAY, VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 4, 0);
    }
    if (!depth_v || !normal_v || !class_v || !albedo_v || !scene_v) {
        if (!G.refused++) rt_log("vk: realistic water: a scene without the targets it needs (%ux%u, samples %u) is left as it is",
                                 j->scene.width, j->scene.height, j->scene.samples);
        plat_mutex_unlock(&G.lock);
        return;
    }
    uint32_t fw = G.fw, fh = G.fh;
    int bed_ok = bed_v && bedz_v;
    const float *tint = TINTS[__atomic_load_n(&P.tint, __ATOMIC_RELAXED)].rgb;
    WaterUBO u = {.size = {(float)fw, (float)fh, 1.0f / (float)fw, 1.0f / (float)fh},
                  .proj = {j->fr.px, j->fr.py, j->fr.zfar, vk_depth_near(j->fr.znear)},
                  .k = {(float)k[WAVES] / 100.0f, (float)k[CLARITY] / 100.0f, (float)k[TINT] / 100.0f,
                        (float)k[CAUSTICS] / 100.0f},
                  .cfg = {rain, (float)G.time_s, (float)__atomic_load_n(&P.debug, __ATOMIC_RELAXED), shadow_v ? 1.0f : 0.0f},
                  .tint = {tint[0], tint[1], tint[2], bed_ok ? 1.0f : 0.0f},
                  .cam = {j->fr.cam_world[0], j->fr.cam_world[1], j->fr.cam_world[2], 0},
                  .sun_view = {j->fr.sun_view[0], j->fr.sun_view[1], j->fr.sun_view[2], 0},
                  .sun_world = {j->fr.sun_world[0], j->fr.sun_world[1], j->fr.sun_world[2],
                                light_v && j->fr.sun_ok ? 1.0f : 0.0f},
                  .splits = {j->fr.shadow_split[0], j->fr.shadow_split[1], j->fr.shadow_split[2], 0},
                  .more = {(float)k[FOAM] / 100.0f, (float)k[GLOW] / 100.0f}};
    if (j->fr.light_ok) memcpy(u.sun_col, j->fr.sun_color, sizeof j->fr.sun_color);
    memcpy(u.view, j->fr.view, sizeof u.view);
    memcpy(u.m, j->fr.shadow_m, sizeof u.m);
    uint32_t slot = G.ubo_slot++ % UBO_SLOTS;
    memcpy(G.ubo_ptr + slot * UBO_STRIDE, &u, sizeof u);
    vmaFlushAllocation(c->vma, G.ubo_alloc, slot * UBO_STRIDE, sizeof u);

    // Everything before is done and the pass's images are back in GENERAL (the water sampled its own depth and class
    // targets: vk_contact.c vk_contact_exec has the same case)
    vk_exec_barrier(ex);
    VkCommandBuffer cb = ex->cb;
    const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                TR = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    // An input the frame lacks is not read (tint.w, cfg.w, sun_world.w); the shadow maps' array needs a view of its kind
    VkImageView shadow_b = shadow_v ? shadow_v
                                    : vk_exec_target_view(j->normal.img, RGBA8, VK_IMAGE_VIEW_TYPE_2D_ARRAY,
                                                          VK_IMAGE_ASPECT_COLOR_BIT, 0, j->normal.base_layer, 1, 0);
    VkDescriptorImageInfo d[B_UBO] = {
        {G.near_samp, depth_v}, {G.near_samp, normal_v}, {G.near_samp, class_v}, {G.near_samp, albedo_v},
        {G.near_samp, shadow_b}, {G.lin_samp, bed_ok ? bed_v : depth_v}, {G.near_samp, bed_ok ? bedz_v : depth_v},
        {G.lin_samp, light_v ? light_v : class_v}, {VK_NULL_HANDLE, scene_v}, {VK_NULL_HANDLE, G.normal.view},
        {VK_NULL_HANDLE, G.albedo.view}};
    VkDescriptorBufferInfo bi = {G.ubo_buf, slot * UBO_STRIDE, sizeof u};
    VkWriteDescriptorSet w[NB];
    for (uint32_t i = 0; i < NB; i++) {
        if (i < B_UBO) d[i].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
        w[i] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = i, .descriptorCount = 1,
                                      .descriptorType = bind_type(i), .pImageInfo = i < B_UBO ? &d[i] : NULL,
                                      .pBufferInfo = i == B_UBO ? &bi : NULL};
    }
    VkProfSpan span = vk_prof_begin(cb, PROF_WATER);
    img_barrier(cb, G.normal.img, ALL, 0, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED);
    img_barrier(cb, G.albedo.img, ALL, 0, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, G.pipe);
    rec_push(G.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, G.layout, 0, NB, w);
    vkCmdDispatch(cb, (fw + 7) / 8, (fh + 7) / 8, 1);
    mem_barrier(cb, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, TR, VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT);
    copy_back(cb, &G.normal, &j->normal);
    copy_back(cb, &G.albedo, &j->albedo);
    vk_texture_storage_written(j->scene.img);
    mem_barrier(cb, CS | TR, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT, ALL,
                VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    vk_prof_end(cb, &span, 1);
    ex->recorded += 10;
    vk_exec_draw_new_cb(ex);   // the game's bound compute pipeline and descriptors were replaced: bind them again
    if (!G.logged) {
        G.logged = 1;
        rt_log("vk: realistic water on a %ux%u scene: waves %d, clarity %d, tint %d, caustics %d, rain rings %d (rain %.2f), "
               "foam %d, light through waves %d; "
               "the bed's picture %s, sun visibility %s, shadow maps %s", fw, fh, k[WAVES], k[CLARITY], k[TINT],
               k[CAUSTICS], k[RAIN], j->fr.rain, k[FOAM], k[GLOW], bed_ok ? "yes" : "no", light_v ? "yes" : "no", shadow_v ? "yes" : "no");
    }
    plat_mutex_unlock(&G.lock);
}

void vk_water_release(void) {
    VkCtx *c = vk_ctx();
    if (!c || !G.tried) return;
    plat_mutex_lock(&G.lock);
    free_img(c, &G.normal), free_img(c, &G.albedo);
    if (G.ubo_buf) vmaDestroyBuffer(c->vma, G.ubo_buf, G.ubo_alloc), G.ubo_buf = VK_NULL_HANDLE, G.ubo_ptr = NULL;
    if (G.pipe) vkDestroyPipeline(c->device, G.pipe, NULL), G.pipe = VK_NULL_HANDLE;
    if (G.lin_samp) vkDestroySampler(c->device, G.lin_samp, NULL), G.lin_samp = VK_NULL_HANDLE;
    if (G.near_samp) vkDestroySampler(c->device, G.near_samp, NULL), G.near_samp = VK_NULL_HANDLE;
    if (G.layout) vkDestroyPipelineLayout(c->device, G.layout, NULL), G.layout = VK_NULL_HANDLE;
    if (G.dsl) vkDestroyDescriptorSetLayout(c->device, G.dsl, NULL), G.dsl = VK_NULL_HANDLE;
    G.tried = G.ok = G.logged = G.refused = 0;
    G.fw = G.fh = 0;
    plat_mutex_unlock(&G.lock);
}
