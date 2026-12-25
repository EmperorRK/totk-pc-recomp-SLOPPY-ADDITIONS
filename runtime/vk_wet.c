// Wet surfaces (TOTK_WET_SURFACES, percent, 0 = off): in the rain ground, stone and grass turn darker and glossier, puddles
// spread on level ground and mirror what stands around them, and rings run over them while drops fall. Everything
// builds up and dries slowly. Under roofs and in caves it stays dry. TOTK_WET_ALWAYS keeps an amount of it without rain.
//
// The effect is a stage of the scene (vk_scene.c stages[]): it changes the lit opaque scene before the game draws its
// sky, water and rain. Three compute passes (shaders/wet_*.comp, wet_common.glsl):
// 1. wet_cover.comp, a quarter of the scene's size: how open the sky is above each pixel, from the game's shadow cascades
//    and its mask of interiors, averaged over the frames before.
// 2. wet_trace.comp, half size: what the water on each pixel reflects: the scene on screen, else the environment cube.
// 3. wet_apply.comp, full size: the soaked, darker surface, the reflection and the sun's glint.
//
// How wet it is belongs to the world, not to a pixel: two levels, the film on surfaces and the filling of the puddles,
// follow the wetness and the rain the game reports in its frame blocks (VkFrame.wet, .rain; advance).
#include "vk_wet.h"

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
#include "wet_apply_spv.h"
#include "wet_cover_spv.h"
#include "wet_trace_spv.h"

static struct {
    unsigned seen;
    int strength, puddles, always, debug;   // percent; TOTK_WET_DEBUG: 1 film, puddles, open sky as red, green, blue;
                                            // 2 the reflections alone
} P = {.seen = ~0u};

static int pct(const char *key) {
    int v = (int)cfg_double(key);
    return v < 0 ? 0 : v > 100 ? 100 : v;
}

static void read_cfg(void) {
    unsigned v = cfg_version();
    if (__atomic_load_n(&P.seen, __ATOMIC_ACQUIRE) == v) return;
    __atomic_store_n(&P.strength, pct("TOTK_WET_SURFACES"), __ATOMIC_RELAXED);
    __atomic_store_n(&P.puddles, pct("TOTK_WET_PUDDLES"), __ATOMIC_RELAXED);
    __atomic_store_n(&P.always, pct("TOTK_WET_ALWAYS"), __ATOMIC_RELAXED);
    __atomic_store_n(&P.debug, cfg_int("TOTK_WET_DEBUG"), __ATOMIC_RELAXED);
    __atomic_store_n(&P.seen, v, __ATOMIC_RELEASE);
}

int vk_wet_wanted(void) {
    read_cfg();
    return __atomic_load_n(&P.strength, __ATOMIC_RELAXED) > 0;
}

// wet_common.glsl's uniform block (std140)
typedef struct {
    float size[4], part[4], proj[4], wet[4], cfg[4], cam[4], sun_view[4], sun_color[4], splits[4], view[12], m[64], fog[24],
        reproj[16];
} WetUBO;
enum { UBO_SLOTS = 8, UBO_STRIDE = 1024, NB = 13, B_IN = 8, B_SCENE = 9, B_OUT = 10, B_RW = 11, B_UBO = 12 };

// Seconds for the film and the puddles to build up to two thirds in full rain, and to dry by as much after it
#define FILM_RISE 14.0f
#define FILM_DRY 6.0f      // the game's own level already falls slowly, about a minute from soaked to dry
#define POOL_RISE 55.0f
#define POOL_DRY 150.0f

typedef struct {
    VkImage img;
    VmaAllocation alloc;
    VkImageView view;
} Img;

static struct {
    PlatMutex lock;
    int tried, ok, logged;
    PFN_vkCmdPushDescriptorSetKHR push;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    VkPipeline p_cover, p_trace, p_apply;
    VkSampler lin_samp, near_samp;
    VkBuffer ubo_buf;
    VmaAllocation ubo_alloc;
    uint8_t *ubo_ptr;
    uint32_t ubo_slot, frame;
    Img cover[2], refl;        // quarter size: the open sky, this frame's and the last one's; half size: the reflections
    uint32_t fw, fh;
    int hist;                  // cover[hist] was written last, in frame hist_frame (0: never)
    uint64_t hist_frame;
    Img normal;                // full size: the G-buffer's normals as the composite read them, of frame normal_frame
    uint32_t nw, nh;
    uint64_t normal_frame;
    int wet;                   // the last scene was wet: keep the next one's normals
    Img none;                  // a black texel with six layers, for an input the frame lacks
    VkImageView none_cube, none_array;
    float film, pool;          // 0..1, see advance
    uint64_t last_ns;
    double time_s;
} G = {.lock = PLAT_MUTEX_INIT};

static void img_barrier(VkCommandBuffer cb, VkImage img, uint32_t layers, VkPipelineStageFlags2 ss, VkAccessFlags2 sa,
                        VkPipelineStageFlags2 ds, VkAccessFlags2 da, VkImageLayout old_l) {
    VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                               .srcStageMask = ss, .srcAccessMask = sa, .dstStageMask = ds, .dstAccessMask = da,
                               .oldLayout = old_l, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                               .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = img,
                               .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, layers}};
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1,
                           .pImageMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &di);
}

static int make_pipe(VkCtx *c, const uint32_t *code, size_t bytes, VkPipeline *out) {
    VkShaderModuleCreateInfo mi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = bytes, .pCode = code};
    VkShaderModule m = VK_NULL_HANDLE;
    if (vkCreateShaderModule(c->device, &mi, NULL, &m) != VK_SUCCESS) return 0;
    VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                      .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"},
                                      .layout = G.layout};
    VkResult r = vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &ci, NULL, out);
    vkDestroyShaderModule(c->device, m, NULL);
    return r == VK_SUCCESS;
}

static int make_view(VkCtx *c, VkImage img, VkFormat f, VkImageViewType t, uint32_t layers, VkImageView *out) {
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img, .viewType = t, .format = f,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, layers}};
    return vkCreateImageView(c->device, &vi, NULL, out) == VK_SUCCESS;
}

static int make_img(VkCtx *c, uint32_t w, uint32_t h, uint32_t layers, VkFormat f, VkImageUsageFlags usage, Img *o) {
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = f,
                            .flags = layers == 6 ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0, .extent = {w, h, 1},
                            .mipLevels = 1, .arrayLayers = layers, .samples = VK_SAMPLE_COUNT_1_BIT,
                            .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = usage};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    return vmaCreateImage(c->vma, &ii, &ai, &o->img, &o->alloc, NULL) == VK_SUCCESS &&
           make_view(c, o->img, f, VK_IMAGE_VIEW_TYPE_2D, 1, &o->view);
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

static int init(VkCtx *c) {
    G.tried = 1;
    G.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    VkDescriptorSetLayoutBinding b[NB];
    for (uint32_t i = 0; i < NB; i++)
        b[i] = (VkDescriptorSetLayoutBinding){.binding = i, .descriptorCount = 1,
                                              .descriptorType = i == B_OUT || i == B_RW ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                                                              : i == B_UBO ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                                                                           : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                              .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT};
    VkDescriptorSetLayoutCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                           .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                           .bindingCount = NB, .pBindings = b};
    VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                     .pSetLayouts = &G.dsl};
    VkSamplerCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_LINEAR,
                              .minFilter = VK_FILTER_LINEAR, .mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR,
                              .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = 3.0f};
    VkSamplerCreateInfo ni = si;
    ni.magFilter = ni.minFilter = VK_FILTER_NEAREST, ni.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    VkBufferCreateInfo bci = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = UBO_SLOTS * UBO_STRIDE,
                              .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT};
    VmaAllocationCreateInfo bai = {.usage = VMA_MEMORY_USAGE_AUTO,
                                   .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                                            VMA_ALLOCATION_CREATE_MAPPED_BIT};
    VmaAllocationInfo binfo = {0};
    const VkFormat nf = VK_FORMAT_R8G8B8A8_UNORM;
    if (!G.push || vkCreateDescriptorSetLayout(c->device, &dci, NULL, &G.dsl) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &li, NULL, &G.layout) != VK_SUCCESS ||
        vkCreateSampler(c->device, &si, NULL, &G.lin_samp) != VK_SUCCESS ||
        vkCreateSampler(c->device, &ni, NULL, &G.near_samp) != VK_SUCCESS ||
        vmaCreateBuffer(c->vma, &bci, &bai, &G.ubo_buf, &G.ubo_alloc, &binfo) != VK_SUCCESS ||
        !make_img(c, 1, 1, 6, nf, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &G.none) ||
        !make_view(c, G.none.img, nf, VK_IMAGE_VIEW_TYPE_CUBE, 6, &G.none_cube) ||
        !make_view(c, G.none.img, nf, VK_IMAGE_VIEW_TYPE_2D_ARRAY, 6, &G.none_array) ||
        !make_pipe(c, wet_cover_spv, sizeof wet_cover_spv, &G.p_cover) ||
        !make_pipe(c, wet_trace_spv, sizeof wet_trace_spv, &G.p_trace) ||
        !make_pipe(c, wet_apply_spv, sizeof wet_apply_spv, &G.p_apply)) {
        rt_log("vk: wet surfaces off: their pipelines could not be created");
        return 0;
    }
    G.ubo_ptr = (uint8_t *)binfo.pMappedData;
    VkCommandBuffer cb = vk_upload_begin();
    img_barrier(cb, G.none.img, 6, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED);
    VkClearColorValue black = {{0, 0, 0, 0}};
    VkImageSubresourceRange all = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 6};
    vkCmdClearColorImage(cb, G.none.img, VK_IMAGE_LAYOUT_GENERAL, &black, 1, &all);
    vk_upload_end();
    return G.ok = 1;
}

static int ensure_imgs(VkCtx *c, uint32_t fw, uint32_t fh) {
    if (G.refl.img && G.fw == fw && G.fh == fh) return 1;
    defer_img(&G.cover[0]), defer_img(&G.cover[1]), defer_img(&G.refl);
    G.hist_frame = 0;
    const VkFormat f = VK_FORMAT_R16G16B16A16_SFLOAT;
    const VkImageUsageFlags u = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    uint32_t qw = (fw + 3) / 4, qh = (fh + 3) / 4;
    if (!make_img(c, qw, qh, 1, f, u, &G.cover[0]) || !make_img(c, qw, qh, 1, f, u, &G.cover[1]) ||
        !make_img(c, (fw + 1) / 2, (fh + 1) / 2, 1, f, u, &G.refl)) {
        free_img(c, &G.cover[0]), free_img(c, &G.cover[1]), free_img(c, &G.refl);
        return 0;
    }
    VkCommandBuffer cb = vk_upload_begin();
    Img *all[3] = {&G.cover[0], &G.cover[1], &G.refl};
    for (int i = 0; i < 3; i++)
        img_barrier(cb, all[i]->img, 1, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0,
                    VK_IMAGE_LAYOUT_UNDEFINED);
    vk_upload_end();
    G.fw = fw, G.fh = fh;
    return 1;
}

// ---- The normals
//
// The scene effects run where the pass after the lighting composite begins. In rain that pass is often the half-size
// particles, whose RGBA16F target lies in the same pool memory as the normals (a 1600x900 scene: its first 512 rows)
// and is cleared by then. So the normals are copied where the composite begins, which still reads them itself.
static struct {
    VkExecTarget scene, depth, normal;
    uint64_t frame;   // of these targets; 0: none, or copied already
} S;

static uint64_t frame_now(void) { return __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED) + 1; }

int vk_wet_plan(const VkExec *ex, int pass, VkExecJob *j) {
    if (!pass || !vk_wet_wanted()) return 0;
    VkPassGbuf g;
    if (vk_pass_gbuffer(ex, &g) && g.scene && g.lin_depth && g.normal) {
        S.scene = *g.scene, S.depth = *g.lin_depth, S.normal = *g.normal, S.frame = frame_now();
        return 0;
    }
    if (!S.frame || !vk_pass_is_composite(ex, &S.scene)) return 0;
    int now = S.frame == frame_now();   // images of an earlier frame may be freed
    S.frame = 0;
    if (!now) return 0;
    memset(j, 0, sizeof *j);
    j->kind = VK_JOB_WET_KEEP;
    j->scene = S.scene, j->depth = S.depth, j->normal = S.normal;
    return 1;
}

void vk_wet_keep(VkExec *ex, const VkExecJob *j) {
    VkCtx *c = vk_ctx();
    plat_mutex_lock(&G.lock);
    if (G.wet && vk_scene_normal_view(&j->normal, &j->scene) && !j->normal.level && !j->normal.base_layer &&
        (j->normal.img->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) {
        uint32_t w = j->normal.width, h = j->normal.height;
        if (!G.normal.img || G.nw != w || G.nh != h) {
            defer_img(&G.normal);
            G.nw = w, G.nh = h;
            if (!make_img(c, w, h, 1, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                          &G.normal))
                free_img(c, &G.normal);
        }
        if (G.normal.img) {
            const VkPipelineStageFlags2 ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, CP = VK_PIPELINE_STAGE_2_COPY_BIT;
            const VkImageLayout GEN = VK_IMAGE_LAYOUT_GENERAL;
            VkImageCopy r = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                             .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .extent = {w, h, 1}};
            vk_exec_barrier(ex);   // a target in the feedback layout goes back to GENERAL, which the copy names
            VkProfSpan span = vk_prof_begin(ex->cb, PROF_WET);
            img_barrier(ex->cb, j->normal.image, 1, ALL, VK_ACCESS_2_MEMORY_WRITE_BIT, CP, VK_ACCESS_2_TRANSFER_READ_BIT, GEN);
            img_barrier(ex->cb, G.normal.img, 1, ALL, 0, CP, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED);
            vkCmdCopyImage(ex->cb, j->normal.image, GEN, G.normal.img, GEN, 1, &r);
            img_barrier(ex->cb, G.normal.img, 1, CP, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                        VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, GEN);
            vk_prof_end(ex->cb, &span, 1);
            ex->recorded += 4;
            G.normal_frame = frame_now();
        }
    }
    plat_mutex_unlock(&G.lock);
}

// The film moves toward the wetness the game keeps for its own surfaces, which falls in a lighter rain too, so the rain
// holds it up; the puddles move toward what the rain falling now would keep up: they fill as far as it rains hard. Real
// time, and none while no scene is drawn: a gap (a load, a menu) counts as a tenth of a second.
static void advance(float rain, float wet) {
    uint64_t now = plat_now_ns();
    float dt = G.last_ns ? (float)((double)(now - G.last_ns) * 1e-9) : 0.0f;
    G.last_ns = now;
    if (dt > 0.1f) dt = 0.1f;
    G.time_s = fmod(G.time_s + dt, 3600.0);
    float film = fmaxf(wet, 0.8f * rain), pool = rain > 0.02f ? 0.25f + 0.75f * rain : 0.0f;
    G.film += (film - G.film) * (1.0f - expf(-dt / (film > G.film ? FILM_RISE : FILM_DRY)));
    G.pool += (pool - G.pool) * (1.0f - expf(-dt / (pool > G.pool ? POOL_RISE : POOL_DRY)));
}

typedef struct { VkSampler s; VkImageView v; } Tap;

static void pass(VkCommandBuffer cb, VkPipeline p, const Tap *t, uint32_t slot, uint32_t w, uint32_t h) {
    VkDescriptorImageInfo d[B_UBO];
    VkDescriptorBufferInfo bi = {G.ubo_buf, slot * UBO_STRIDE, sizeof(WetUBO)};
    VkWriteDescriptorSet wr[NB];
    for (uint32_t i = 0; i < NB; i++) {
        if (i < B_UBO) d[i] = (VkDescriptorImageInfo){t[i].s, t[i].v, VK_IMAGE_LAYOUT_GENERAL};
        wr[i] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = i, .descriptorCount = 1,
                                       .descriptorType = i == B_OUT || i == B_RW ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                                                       : i == B_UBO ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                                                                    : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                       .pImageInfo = i < B_UBO ? &d[i] : NULL, .pBufferInfo = i == B_UBO ? &bi : NULL};
    }
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p);
    rec_push(G.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, G.layout, 0, NB, wr);
    vkCmdDispatch(cb, (w + 7) / 8, (h + 7) / 8, 1);
}

static VkImageView color_view(const VkExecTarget *t) {
    return t->img && t->samples == 1 && (t->img->usage & VK_IMAGE_USAGE_SAMPLED_BIT)
               ? vk_exec_target_view(t->img, t->format, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT, t->level,
                                     t->base_layer, 1, 0)
               : VK_NULL_HANDLE;
}

void vk_wet_exec(VkExec *ex, const VkExecJob *j) {
    if (!vk_wet_wanted() || !j->fr.ok) return;
    if (!j->scene.img || !j->depth.img || j->scene.samples != 1 || !(j->scene.img->usage & VK_IMAGE_USAGE_STORAGE_BIT) ||
        j->depth.width != j->scene.width || j->depth.height != j->scene.height)
        return;
    VkCtx *c = vk_ctx();
    plat_mutex_lock(&G.lock);
    advance(j->fr.rain, j->fr.wet);
    float k = (float)__atomic_load_n(&P.strength, __ATOMIC_RELAXED) / 100.0f;
    float always = (float)__atomic_load_n(&P.always, __ATOMIC_RELAXED) / 100.0f;
    float film = fmaxf(G.film, always) * k;
    float pool = fmaxf(G.pool, always) * (float)__atomic_load_n(&P.puddles, __ATOMIC_RELAXED) / 100.0f * fminf(1.0f, 2.0f * k);
    int debug = __atomic_load_n(&P.debug, __ATOMIC_RELAXED);
    VkImageView depth_v = VK_NULL_HANDLE, scene_v = VK_NULL_HANDLE, normal_v = VK_NULL_HANDLE, class_v = VK_NULL_HANDLE,
                albedo_v = VK_NULL_HANDLE;
    G.wet = film >= 0.005f || pool >= 0.005f || debug;
    if (G.wet) {
        if (!G.tried) init(c);
        if (G.ok && ensure_imgs(c, j->scene.width, j->scene.height)) {
            depth_v = vk_exec_target_view(j->depth.img, VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D,
                                          VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
            scene_v = vk_exec_target_view(j->scene.img, VK_FORMAT_B10G11R11_UFLOAT_PACK32, VK_IMAGE_VIEW_TYPE_2D,
                                          VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
            normal_v = G.normal_frame == frame_now() && G.nw == j->scene.width && G.nh == j->scene.height
                           ? G.normal.view : vk_scene_normal_view(&j->normal, &j->scene);
            class_v = vk_scene_normal_view(&j->obj_id, &j->scene);
            if (j->albedo.width == j->scene.width && j->albedo.height == j->scene.height) albedo_v = color_view(&j->albedo);
        }
    }
    if (!depth_v || !scene_v || !normal_v || !class_v || !albedo_v) {   // dry, or a scene without its material targets
        plat_mutex_unlock(&G.lock);
        return;
    }
    const VkTexImage *env = j->sky_cube.img, *sh = j->shadow.img;
    VkImageView env_v = VK_NULL_HANDLE, shadow_v = VK_NULL_HANDLE, light_v = color_view(&j->sun), in_v = color_view(&j->interior);
    if (env && env->view_type == VK_IMAGE_VIEW_TYPE_CUBE && env->layers == 6 && env->samples == 1 && env->levels > 3 &&
        (env->usage & VK_IMAGE_USAGE_SAMPLED_BIT))
        env_v = vk_exec_target_view(env, env->format, VK_IMAGE_VIEW_TYPE_CUBE, VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 6, 0);
    if (j->fr.sun_ok && sh && sh->layers >= 4 && sh->samples == 1 && (sh->usage & VK_IMAGE_USAGE_SAMPLED_BIT))
        shadow_v = vk_exec_target_view(sh, sh->format, VK_IMAGE_VIEW_TYPE_2D_ARRAY, VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 4, 0);

    uint32_t fw = G.fw, fh = G.fh, hw = (fw + 1) / 2, hh = (fh + 1) / 2, qw = (fw + 3) / 4, qh = (fh + 3) / 4;
    uint64_t now = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED) + 1;
    int hist_ok = j->reproj_ok && G.hist_frame && now - G.hist_frame <= 2, dst = !G.hist;
    WetUBO u = {.size = {(float)fw, (float)fh, 1.0f / (float)fw, 1.0f / (float)fh},
                .part = {(float)hw, (float)hh, (float)qw, (float)qh},
                .proj = {j->fr.px, j->fr.py, j->fr.zfar, vk_depth_near(j->fr.znear)},
                .wet = {film, pool, fminf(j->fr.rain, 1.0f), (float)G.time_s},
                .cfg = {(float)debug, in_v ? 1.0f : 0.0f, shadow_v ? 1.0f : 0.0f, env_v ? 1.0f : 0.0f},
                .cam = {j->fr.cam_world[0], j->fr.cam_world[1], j->fr.cam_world[2], (float)(G.frame++ & 63)},
                .sun_view = {j->fr.sun_view[0], j->fr.sun_view[1], j->fr.sun_view[2],
                             light_v && j->fr.light_ok && j->fr.sun_ok ? 1.0f : 0.0f},
                .sun_color = {j->fr.sun_color[0], j->fr.sun_color[1], j->fr.sun_color[2], 0},
                .splits = {j->fr.shadow_split[0], j->fr.shadow_split[1], j->fr.shadow_split[2], hist_ok ? 1.0f : 0.0f}};
    memcpy(u.view, j->view, sizeof u.view);
    memcpy(u.m, j->fr.shadow_m, sizeof u.m);
    memcpy(u.fog, j->fr.fog, sizeof u.fog);
    memcpy(u.reproj, j->reproj, sizeof u.reproj);
    uint32_t slot = G.ubo_slot++ % UBO_SLOTS;
    memcpy(G.ubo_ptr + slot * UBO_STRIDE, &u, sizeof u);
    vmaFlushAllocation(c->vma, G.ubo_alloc, slot * UBO_STRIDE, sizeof u);

    VkCommandBuffer cb = ex->cb;
    const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    const VkAccessFlags2 WR = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, RD = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    const VkImageLayout GEN = VK_IMAGE_LAYOUT_GENERAL;
    Tap t[B_UBO] = {{G.near_samp, depth_v}, {G.near_samp, normal_v}, {G.near_samp, class_v}, {G.near_samp, albedo_v},
                    {G.near_samp, shadow_v ? shadow_v : G.none_array}, {G.lin_samp, env_v ? env_v : G.none_cube},
                    {G.lin_samp, light_v ? light_v : G.none.view}, {G.lin_samp, in_v ? in_v : G.none.view},
                    {G.lin_samp, G.cover[G.hist].view}, {G.lin_samp, scene_v}, {VK_NULL_HANDLE, G.cover[dst].view},
                    {VK_NULL_HANDLE, scene_v}};
    VkProfSpan span = vk_prof_begin(cb, PROF_WET);
    img_barrier(cb, G.cover[G.hist].img, 1, ALL, VK_ACCESS_2_MEMORY_WRITE_BIT, CS, RD, GEN);
    img_barrier(cb, G.cover[dst].img, 1, ALL, 0, CS, WR, GEN);
    img_barrier(cb, G.refl.img, 1, ALL, 0, CS, WR, GEN);
    pass(cb, G.p_cover, t, slot, qw, qh);
    img_barrier(cb, G.cover[dst].img, 1, CS, WR, CS, RD, GEN);
    t[B_IN].v = G.cover[dst].view, t[B_OUT].v = G.refl.view;
    pass(cb, G.p_trace, t, slot, hw, hh);
    img_barrier(cb, G.refl.img, 1, CS, WR, CS, RD, GEN);
    img_barrier(cb, j->scene.image, 1, CS, RD, CS, WR | VK_ACCESS_2_SHADER_STORAGE_READ_BIT, GEN);
    t[B_IN].v = G.refl.view, t[B_OUT].v = G.cover[G.hist].view;   // the last pass writes the scene alone
    pass(cb, G.p_apply, t, slot, fw, fh);
    vk_prof_end(cb, &span, 3);
    G.hist = dst, G.hist_frame = now;
    vk_texture_storage_written(j->scene.img);   // a write-back snapshot of the scene colour made before is stale
    img_barrier(cb, j->scene.image, 1, CS, WR | VK_ACCESS_2_SHADER_STORAGE_READ_BIT, ALL,
                VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, GEN);
    ex->recorded += 20;
    if (!G.logged) {
        G.logged = 1;
        rt_log("vk: wet surfaces on a %ux%u scene: film %.2f, puddles %.2f, rain %.2f; shadow maps %s, interiors %s, "
               "environment %s", fw, fh, film, pool, j->fr.rain, shadow_v ? "yes" : "no", in_v ? "yes" : "no",
               env_v ? "yes" : "no");
    }
    plat_mutex_unlock(&G.lock);
}

void vk_wet_release(void) {
    VkCtx *c = vk_ctx();
    if (!c || !G.tried) return;
    plat_mutex_lock(&G.lock);
    free_img(c, &G.cover[0]), free_img(c, &G.cover[1]), free_img(c, &G.refl), free_img(c, &G.normal);
    if (G.none_cube) vkDestroyImageView(c->device, G.none_cube, NULL), G.none_cube = VK_NULL_HANDLE;
    if (G.none_array) vkDestroyImageView(c->device, G.none_array, NULL), G.none_array = VK_NULL_HANDLE;
    free_img(c, &G.none);
    if (G.ubo_buf) vmaDestroyBuffer(c->vma, G.ubo_buf, G.ubo_alloc), G.ubo_buf = VK_NULL_HANDLE, G.ubo_ptr = NULL;
    VkPipeline *p[3] = {&G.p_cover, &G.p_trace, &G.p_apply};
    for (int i = 0; i < 3; i++)
        if (*p[i]) vkDestroyPipeline(c->device, *p[i], NULL), *p[i] = VK_NULL_HANDLE;
    if (G.lin_samp) vkDestroySampler(c->device, G.lin_samp, NULL), G.lin_samp = VK_NULL_HANDLE;
    if (G.near_samp) vkDestroySampler(c->device, G.near_samp, NULL), G.near_samp = VK_NULL_HANDLE;
    if (G.layout) vkDestroyPipelineLayout(c->device, G.layout, NULL), G.layout = VK_NULL_HANDLE;
    if (G.dsl) vkDestroyDescriptorSetLayout(c->device, G.dsl, NULL), G.dsl = VK_NULL_HANDLE;
    G.tried = G.ok = G.logged = 0;
    G.fw = G.fh = 0, G.hist_frame = G.normal_frame = 0;
    plat_mutex_unlock(&G.lock);
}
