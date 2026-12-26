// Volumetric fog (TOTK_VFOG, percent, 0 = off): fog that lies in the world, thickest near the ground, and that light
// shines into. The game's own fog (TOTK_FOG, vk_frame.c) is a colour laid over things by their distance; this one is
// walked through, so sunlight stands in it in shafts, a doorway throws its light into it and a placed light glows.
//
// It is the first of the late stage (vk_scene.c late[]), on the finished scene: sky, water and transparents are fogged
// by what lies behind them. Two compute passes:
// 1. vfog_march.comp, a quarter of the scene's size: the walk along each view ray, lit by the environment cube, by the
//    sun through the game's four shadow cascades and by the placed lights (vk_wlight.c vk_wlight_list).
// 2. vfog_apply.comp: the scene colour keeps the share that comes through and gains the fog's light.
// The fog's ground is the height Link stands at, followed slowly, so a jump does not move the fog and a valley and a
// sky island both have theirs. Without this frame's cascades (menus, some interiors) the sun gives no light; without
// the environment cube there is no fog at all.
#include "vk_vfog.h"

#include <math.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "platform/platform.h"
#include "vfog_apply_spv.h"
#include "vfog_march_spv.h"
#include "vk_exec.h"
#include "vk_frame.h"
#include "vk_gamelights.h"
#include "vk_prof.h"
#include "vk_wlight.h"

// The extinction (per metre) at the ground at 100 %: things vanish some 50 m away
#define VFOG_THICK 0.06f
// The walk through the shadow maps: its reach (m) and steps. The way past it is taken as sunlit, up to VFOG_FAR
#define VFOG_REACH 160.0f
#define VFOG_STEPS 32.0f
#define VFOG_FAR 4000.0f
// How far behind the map's depth a point may lie and still be lit, in the map's depth units (vk_beams.c BEAMS_BIAS)
#define VFOG_BIAS 0.002f
// The share of the sun's light (light block row 5) and of a placed light's strength that the fog scatters
#define VFOG_SUN_GAIN 0.14f
#define VFOG_LIGHT_GAIN 0.25f
#define VFOG_LIGHT_NEAR 0.5f   // metres from the camera: a placed light has no glow up to here,
#define VFOG_LIGHT_FULL 4.0f   // and all of it from here on
// The same for the game's own lamps, on L / sqrt(L + VFOG_LAMP_KNEE) for a lamp whose light one metre off is L: a cave
// torch has 100 and a wall lamp 7, and one share for both leaves the lamp unseen or drowns the cave in the torch's glow
#define VFOG_LAMP_GAIN 1.1f
#define VFOG_LAMP_KNEE 10.0f
// A lamp's glow grows no further nearer than this (m): the game's lamps are points of a centimetre
#define VFOG_LAMP_CORE 0.3f
// How far past a wall (m) a lamp still lights the fog; the game's 4 m would show as a glow on the other side
#define VFOG_WALL_BIAS 1.0f
// The environment cube's level the light from around is read from: 8x8 texels a face
enum { ENV_LEVEL = 3 };

static struct {
    unsigned seen;
    int on, debug;
    int lamps_on;
    float thick, height, start, sun, lamps, tint[3];
} P = {.seen = ~0u};

static float setting(const char *key, float lo, float hi) { return fminf(fmaxf((float)cfg_double(key), lo), hi); }

static void read_cfg(void) {
    unsigned v = cfg_version();
    if (__atomic_load_n(&P.seen, __ATOMIC_ACQUIRE) == v) return;
    float s = setting("TOTK_VFOG", 0, 100) / 100.0f, tint[3];
    vk_frame_tint(setting("TOTK_VFOG_HUE", 0, 360), setting("TOTK_VFOG_TINT", 0, 100) / 100.0f, tint);
    P.thick = VFOG_THICK * s * s;   // squared: the thin fogs, where most of the choice is, get most of the slider
    P.height = setting("TOTK_VFOG_HEIGHT", 2, 300);
    P.start = setting("TOTK_VFOG_START", 0, 200);
    P.sun = setting("TOTK_VFOG_SUN", 0, 300) / 100.0f;
    P.lamps = setting("TOTK_VFOG_LAMPS", 0, 300) / 100.0f;
    memcpy(P.tint, tint, sizeof tint);
    __atomic_store_n(&P.lamps_on, s > 0 && P.lamps > 0, __ATOMIC_RELAXED);
    __atomic_store_n(&P.debug, cfg_int("TOTK_VFOG_DEBUG"), __ATOMIC_RELAXED);
    __atomic_store_n(&P.on, s > 0, __ATOMIC_RELAXED);
    __atomic_store_n(&P.seen, v, __ATOMIC_RELEASE);
}

int vk_vfog_wanted(void) {
    read_cfg();
    return __atomic_load_n(&P.on, __ATOMIC_RELAXED);
}

int vk_vfog_lamps_wanted(void) {
    read_cfg();
    return __atomic_load_n(&P.lamps_on, __ATOMIC_RELAXED);
}

// vfog_march.comp's uniform block (std140). Its lights: the placed ones, then the game's
enum { PLACED = WLIGHT_FOG, LIGHTS = PLACED + VK_GAMELIGHTS_MAX };
typedef struct {
    float size[4], proj[4], fog[4], cfg[4], sun[4], sun_col[4], tint[4], splits[4], view[12], m[64], lpos[LIGHTS][4], lcol[LIGHTS][4],
        lwall[LIGHTS][4], lcone[PLACED][2][4];
} VfogUBO;
enum { UBO_SLOTS = 8, UBO_STRIDE = 2048, PC_BYTES = 32 };
_Static_assert(sizeof(VfogUBO) <= UBO_STRIDE, "the fog's uniform block outgrew its slot");

static struct {
    PlatMutex lock;
    int tried, ok, logged;
    PFN_vkCmdPushDescriptorSetKHR push;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    VkPipeline p_march, p_apply;
    VkSampler lin_samp, near_samp;
    VkBuffer ubo_buf;
    VmaAllocation ubo_alloc;
    uint8_t *ubo_ptr;
    uint32_t ubo_slot;
    VkImage img;   // a quarter of the scene's size, RGBA16F: the fog's light and what comes through
    VmaAllocation alloc;
    VkImageView view;
    uint32_t qw, qh;
    VkImage no_shadow_img;   // bound in place of the cascades when there are none: 1x1, four layers, never read
    VmaAllocation no_shadow_alloc;
    VkImageView no_shadow;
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

static int make_no_shadow(VkCtx *c) {
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                            .format = VK_FORMAT_R8_UNORM, .extent = {1, 1, 1}, .mipLevels = 1, .arrayLayers = 4,
                            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_SAMPLED_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(c->vma, &ii, &ai, &G.no_shadow_img, &G.no_shadow_alloc, NULL) != VK_SUCCESS) return 0;
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = G.no_shadow_img,
                                .viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY, .format = VK_FORMAT_R8_UNORM,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 4}};
    if (vkCreateImageView(c->device, &vi, NULL, &G.no_shadow) != VK_SUCCESS) return 0;
    VkCommandBuffer cb = vk_upload_begin();
    VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                               .srcStageMask = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
                               .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                               .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                               .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = G.no_shadow_img,
                               .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 4}};
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1,
                           .pImageMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &di);
    vk_upload_end();
    return 1;
}

// One layout for both passes: two sampled images, the image written, the cube, the uniform block, the wall cubes of the
// game's lamps (vfog_apply.comp leaves them alone).
static int init(VkCtx *c) {
    G.tried = 1;
    G.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    VkDescriptorSetLayoutBinding b[6];
    for (uint32_t i = 0; i < 5; i++)
        b[i] = (VkDescriptorSetLayoutBinding){.binding = i, .descriptorCount = 1,
                                              .descriptorType = i == 2 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                                                              : i == 4 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                                                                       : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                              .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT};
    b[5] = b[3], b[5].binding = 5, b[5].descriptorCount = VK_GAMELIGHTS_MAX;
    VkDescriptorSetLayoutCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                           .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                           .bindingCount = 6, .pBindings = b};
    VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, PC_BYTES};
    VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                     .pSetLayouts = &G.dsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    VkSamplerCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_LINEAR,
                              .minFilter = VK_FILTER_LINEAR, .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = 0};
    VkSamplerCreateInfo ni = si;
    ni.magFilter = ni.minFilter = VK_FILTER_NEAREST;
    VkBufferCreateInfo bci = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = UBO_SLOTS * UBO_STRIDE,
                              .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT};
    VmaAllocationCreateInfo bai = {.usage = VMA_MEMORY_USAGE_AUTO,
                                   .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                                            VMA_ALLOCATION_CREATE_MAPPED_BIT};
    VmaAllocationInfo binfo = {0};
    if (!G.push || vkCreateDescriptorSetLayout(c->device, &dci, NULL, &G.dsl) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &li, NULL, &G.layout) != VK_SUCCESS ||
        vkCreateSampler(c->device, &si, NULL, &G.lin_samp) != VK_SUCCESS ||
        vkCreateSampler(c->device, &ni, NULL, &G.near_samp) != VK_SUCCESS ||
        vmaCreateBuffer(c->vma, &bci, &bai, &G.ubo_buf, &G.ubo_alloc, &binfo) != VK_SUCCESS ||
        !make_pipe(c, vfog_march_spv, sizeof vfog_march_spv, &G.p_march) ||
        !make_pipe(c, vfog_apply_spv, sizeof vfog_apply_spv, &G.p_apply) || !make_no_shadow(c)) {
        rt_log("vk: volumetric fog off: their pipelines could not be created");
        return 0;
    }
    G.ubo_ptr = (uint8_t *)binfo.pMappedData;
    return G.ok = 1;
}

static void free_img(VkCtx *c) {
    if (G.view) vkDestroyImageView(c->device, G.view, NULL), G.view = VK_NULL_HANDLE;
    if (G.img) vmaDestroyImage(c->vma, G.img, G.alloc), G.img = VK_NULL_HANDLE;
    G.qw = G.qh = 0;
}

// The image at the scene's old size. A submitted command buffer may still read it, so it goes once the GPU is past it
// (vk_memory.c vk_defer_image). The dynamic resolution changes the size in play; waiting for the GPU there is a hitch.
static void defer_img(void) {
    vk_defer_view(G.view), G.view = VK_NULL_HANDLE;
    vk_defer_image(G.img, G.alloc), G.img = VK_NULL_HANDLE;
    G.qw = G.qh = 0;
}

static int ensure_img(VkCtx *c, uint32_t qw, uint32_t qh) {
    if (G.img && G.qw == qw && G.qh == qh) return 1;
    defer_img();
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                            .format = VK_FORMAT_R16G16B16A16_SFLOAT, .extent = {qw, qh, 1}, .mipLevels = 1,
                            .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(c->vma, &ii, &ai, &G.img, &G.alloc, NULL) != VK_SUCCESS) return free_img(c), 0;
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = G.img,
                                .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R16G16B16A16_SFLOAT,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (vkCreateImageView(c->device, &vi, NULL, &G.view) != VK_SUCCESS) return free_img(c), 0;
    VkCommandBuffer cb = vk_upload_begin();
    img_barrier(cb, G.img, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0,
                VK_IMAGE_LAYOUT_UNDEFINED);
    vk_upload_end();
    G.qw = qw, G.qh = qh;
    return 1;
}

static void pass(VkCommandBuffer cb, VkPipeline p, VkImageView in0, VkSampler s1, VkImageView in1, VkImageView out,
                 VkImageView cube, const VkImageView *walls, uint32_t slot, const float *pc, uint32_t w, uint32_t h) {
    VkDescriptorImageInfo d[4] = {{G.lin_samp, in0, VK_IMAGE_LAYOUT_GENERAL}, {s1, in1, VK_IMAGE_LAYOUT_GENERAL},
                                  {VK_NULL_HANDLE, out, VK_IMAGE_LAYOUT_GENERAL},
                                  {G.lin_samp, cube, VK_IMAGE_LAYOUT_GENERAL}};
    VkDescriptorBufferInfo bi = {G.ubo_buf, slot * UBO_STRIDE, sizeof(VfogUBO)};
    VkDescriptorImageInfo w6[VK_GAMELIGHTS_MAX];
    for (int i = 0; i < VK_GAMELIGHTS_MAX; i++)
        w6[i] = (VkDescriptorImageInfo){G.lin_samp, walls[i] ? walls[i] : cube, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet wr[6];
    for (uint32_t i = 0; i < 4; i++)
        wr[i] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = i,
                                       .descriptorCount = 1,
                                       .descriptorType = i == 2 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                                                                : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                       .pImageInfo = &d[i]};
    wr[4] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 4,
                                   .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                                   .pBufferInfo = &bi};
    wr[5] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 5,
                                   .descriptorCount = VK_GAMELIGHTS_MAX,
                                   .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = w6};
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p);
    rec_push(G.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, G.layout, 0, 6, wr);
    vkCmdPushConstants(cb, G.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, PC_BYTES, pc);
    vkCmdDispatch(cb, (w + 7) / 8, (h + 7) / 8, 1);
}

// A view of a lamp's wall cube (vk_gamelights.c), or null when the slot holds no cube
static VkImageView wall_view(int tex) {
    view_t v;
    int has = 0;
    const VkTexImage *t = tex >= 0 ? vk_texture_by_id(tex, &v, &has) : NULL;
    if (!t || !t->image || t->samples != 1 || !(t->usage & VK_IMAGE_USAGE_SAMPLED_BIT)) return VK_NULL_HANDLE;
    if (t->view_type != VK_IMAGE_VIEW_TYPE_CUBE && t->view_type != VK_IMAGE_VIEW_TYPE_CUBE_ARRAY) return VK_NULL_HANDLE;
    uint32_t base = has && v.set_layers ? v.min_layer : 0, level = has && v.set_levels ? v.base_level : 0;
    if (base + 6 > t->layers || level >= t->levels) return VK_NULL_HANDLE;
    return vk_exec_target_view(t, t->format, VK_IMAGE_VIEW_TYPE_CUBE, VK_IMAGE_ASPECT_COLOR_BIT, level, base, 6, 0);
}

// The game's lamps after the nl lights the block has; how many it has now
static int add_lamps(VfogUBO *u, int nl, const VkGameLights *g, VkImageView *walls) {
    for (int i = 0; g && i < g->n; i++, nl++) {
        const VkGameLight *l = &g->l[i];
        float core = fmaxf(l->size, VFOG_LAMP_CORE), k = l->size * l->size;
        float at1m = fmaxf(fmaxf(l->col[0], l->col[1]), l->col[2]) * k;
        k *= l->fade * P.lamps * VFOG_LAMP_GAIN / sqrtf(at1m + VFOG_LAMP_KNEE);
        memcpy(u->lpos[nl], l->pos, sizeof l->pos), u->lpos[nl][3] = l->reach;
        for (int c = 0; c < 3; c++) u->lcol[nl][c] = l->col[c] * k;
        u->lcol[nl][3] = core * core;
        walls[nl - (int)(u->tint[3])] = wall_view(l->tex);
        u->lwall[nl][0] = walls[nl - (int)(u->tint[3])] ? l->wall[0] : 0;
        u->lwall[nl][1] = l->wall[1], u->lwall[nl][2] = fminf(l->wall[2], VFOG_WALL_BIAS), u->lwall[nl][3] = 1.0f / fmaxf(l->wall[3], 1e-3f);
    }
    return nl;
}

// The height of the fog's ground: Link's feet, followed within a second or so; further than 30 m off (a warp, a fall)
// it is taken over at once. Called under G.lock, once a scene.
static float ground(float cam_y) {
    static float y;
    static int have;
    static uint64_t last;
    float at[3];
    uint64_t now = plat_now_ns() / 1000;
    float dt = (float)(now - last) * 1e-6f;
    last = now;
    if (!frame_step_player_pos(at)) return have ? y : cam_y - 1.5f;
    if (!have || fabsf(at[1] - y) > 30.0f) y = at[1], have = 1;
    else y += (at[1] - y) * (1.0f - expf(-dt / 0.7f));
    return y;
}

void vk_vfog_exec(VkExec *ex, const VkExecJob *j) {
    if (!vk_vfog_wanted()) return;
    const VkTexImage *env = j->sky_cube.img, *sh = j->shadow.img;
    if (!env || env->view_type != VK_IMAGE_VIEW_TYPE_CUBE || env->layers != 6 || env->samples != 1 ||
        env->levels <= ENV_LEVEL || !(env->usage & VK_IMAGE_USAGE_SAMPLED_BIT) || !j->scene.img || !j->depth.img ||
        j->scene.samples != 1 || !(j->scene.img->usage & VK_IMAGE_USAGE_STORAGE_BIT) || !j->fr.ok)
        return;
    // The depth must be this scene's (vk_beams.c vk_beams_exec: the inventory's character picture)
    if (j->depth.width != j->scene.width || j->depth.height != j->scene.height) return;
    int sun = sh && sh->layers >= 4 && sh->samples == 1 && (sh->usage & VK_IMAGE_USAGE_SAMPLED_BIT) && j->fr.sun_ok &&
              j->fr.light_ok;
    VkCtx *c = vk_ctx();
    plat_mutex_lock(&G.lock);
    if (!G.tried) init(c);
    uint32_t fw = j->scene.width, fh = j->scene.height, qw = (fw + 3) / 4, qh = (fh + 3) / 4;
    if (!G.ok || !ensure_img(c, qw, qh)) {
        plat_mutex_unlock(&G.lock);
        return;
    }
    VkImageView depth_v = vk_exec_target_view(j->depth.img, VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D,
                                              VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    VkImageView scene_v = vk_exec_target_view(j->scene.img, VK_FORMAT_B10G11R11_UFLOAT_PACK32, VK_IMAGE_VIEW_TYPE_2D,
                                              VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    VkImageView env_v = vk_exec_target_view(env, env->format, VK_IMAGE_VIEW_TYPE_CUBE, VK_IMAGE_ASPECT_COLOR_BIT,
                                            ENV_LEVEL, 0, 6, 0);
    VkImageView shadow_v = sun ? vk_exec_target_view(sh, sh->format, VK_IMAGE_VIEW_TYPE_2D_ARRAY,
                                                     VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 4, 0) : G.no_shadow;
    if (!depth_v || !scene_v || !env_v || !shadow_v) {
        plat_mutex_unlock(&G.lock);
        return;
    }
    const VkFrame *f = &j->fr;
    float znear = vk_depth_near(f->znear);
    VfogUBO u = {.size = {(float)qw, (float)qh, 1.0f / (float)fw, 1.0f / (float)fh},
                 .proj = {f->px, f->py, f->zfar, znear},
                 .fog = {P.thick, P.height, P.start, f->cam_world[1] - ground(f->cam_world[1])},
                 .cfg = {VFOG_REACH, VFOG_STEPS, VFOG_BIAS, sun ? 1.0f : 0.0f},
                 .sun = {f->sun_view[0], f->sun_view[1], f->sun_view[2], VFOG_FAR},
                 .tint = {P.tint[0], P.tint[1], P.tint[2], 0}};
    // The world-to-view rotation's rows: the shader multiplies a view direction by its transpose
    memcpy(u.view, f->view, sizeof u.view);
    for (int i = 0; i < 3; i++) u.sun_col[i] = f->sun_color[i] * P.sun * VFOG_SUN_GAIN;
    int nl = vk_wlight_list(f, u.lpos, u.lcol, u.lcone);
    for (int i = 0; i < nl; i++) {
        // A light placed at the free camera would fill the whole view with its own glow until the camera leaves: the
        // glow comes in as the camera steps away. What the light shines on does not change.
        float away = sqrtf(u.lpos[i][0] * u.lpos[i][0] + u.lpos[i][1] * u.lpos[i][1] + u.lpos[i][2] * u.lpos[i][2]);
        float t = fminf(fmaxf((away - VFOG_LIGHT_NEAR) / (VFOG_LIGHT_FULL - VFOG_LIGHT_NEAR), 0.0f), 1.0f);
        for (int k = 0; k < 3; k++) u.lcol[i][k] *= VFOG_LIGHT_GAIN * t * t * (3.0f - 2.0f * t);
    }
    for (int i = 0; i < nl; i++) u.lcol[i][3] = 1.0f;   // wlight.comp's 1 / (1 + r^2)
    u.tint[3] = (float)nl;
    VkImageView walls[VK_GAMELIGHTS_MAX] = {0};
    int placed = nl;
    const VkGameLights *lamps = vk_vfog_lamps_wanted() ? vk_gamelights_get(j->gamelights) : NULL;
    nl = add_lamps(&u, nl, lamps, walls);
    u.sun_col[3] = (float)nl;
    memcpy(u.m, f->shadow_m, sizeof u.m);
    memcpy(u.splits, f->shadow_split, sizeof f->shadow_split);
    uint32_t slot = G.ubo_slot++ % UBO_SLOTS;
    memcpy(G.ubo_ptr + slot * UBO_STRIDE, &u, sizeof u);
    vmaFlushAllocation(c->vma, G.ubo_alloc, slot * UBO_STRIDE, sizeof u);
    int debug = __atomic_load_n(&P.debug, __ATOMIC_RELAXED);
    float pc[PC_BYTES / 4] = {(float)fw, (float)fh, (float)qw, (float)qh, f->zfar, znear, debug == 1 ? 1.0f : 0.0f};

    VkCommandBuffer cb = ex->cb;
    const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    const VkAccessFlags2 WR = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, RD = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    VkProfSpan span = vk_prof_begin(cb, PROF_VFOG);
    img_barrier(cb, G.img, ALL, 0, CS, WR, VK_IMAGE_LAYOUT_GENERAL);
    pass(cb, G.p_march, depth_v, G.near_samp, shadow_v, G.view, env_v, walls, slot, pc, qw, qh);
    img_barrier(cb, G.img, CS, WR, CS, RD, VK_IMAGE_LAYOUT_GENERAL);
    pass(cb, G.p_apply, G.view, G.near_samp, depth_v, scene_v, env_v, walls, slot, pc, fw, fh);
    vk_prof_end(cb, &span, 2);
    vk_texture_storage_written(j->scene.img);   // a write-back snapshot of the scene colour made before is stale
    img_barrier(cb, j->scene.image, CS, WR | VK_ACCESS_2_SHADER_STORAGE_READ_BIT, ALL,
                VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL);
    ex->recorded += 14;
    static uint64_t told;
    if (debug == 2 && lamps && plat_now_ns() - told > 1000000000ull) {   // vfog_debug = 2: the lamps, once a second
        told = plat_now_ns();
        rt_log("vk: lamps in the fog: %d of the %d the game drew", lamps->n, lamps->seen);
        for (int i = 0; i < lamps->n; i++) {
            const VkGameLight *l = &lamps->l[i];
            rt_log("vk:   at %.1f %.1f %.1f (view), reach %.1f m, size %.2f, light at 1 m %.2f %.2f %.2f, fade %.2f, wall cube %d%s: "
                   "%.2f %.1f %.2f %.2f", l->pos[0], l->pos[1], l->pos[2], l->reach, l->size, l->col[0] * l->size * l->size,
                   l->col[1] * l->size * l->size, l->col[2] * l->size * l->size,
                   l->fade, l->tex, walls[i] ? "" : " (none)", l->wall[0], l->wall[1], l->wall[2], l->wall[3]);
        }
    }
    if (!G.logged) {
        G.logged = 1;
        rt_log("vk: volumetric fog on a %ux%u scene (walked at %ux%u): %.4f per metre, height %.0f m, camera %.1f m "
               "above its ground, sun %.2f %.2f %.2f%s, %d placed lights, %d of the game's lamps%s", fw, fh, qw, qh, (double)P.thick,
               (double)P.height, (double)u.fog[3], (double)f->sun_color[0], (double)f->sun_color[1],
               (double)f->sun_color[2], sun ? "" : " (no shadow maps: left out)", placed, nl - placed, debug ? " (debug view)" : "");
    }
    plat_mutex_unlock(&G.lock);
}

void vk_vfog_release(void) {
    VkCtx *c = vk_ctx();
    if (!c || !G.tried) return;
    plat_mutex_lock(&G.lock);
    free_img(c);
    if (G.no_shadow) vkDestroyImageView(c->device, G.no_shadow, NULL), G.no_shadow = VK_NULL_HANDLE;
    if (G.no_shadow_img) vmaDestroyImage(c->vma, G.no_shadow_img, G.no_shadow_alloc), G.no_shadow_img = VK_NULL_HANDLE;
    if (G.ubo_buf) vmaDestroyBuffer(c->vma, G.ubo_buf, G.ubo_alloc), G.ubo_buf = VK_NULL_HANDLE, G.ubo_ptr = NULL;
    if (G.p_march) vkDestroyPipeline(c->device, G.p_march, NULL), G.p_march = VK_NULL_HANDLE;
    if (G.p_apply) vkDestroyPipeline(c->device, G.p_apply, NULL), G.p_apply = VK_NULL_HANDLE;
    if (G.lin_samp) vkDestroySampler(c->device, G.lin_samp, NULL), G.lin_samp = VK_NULL_HANDLE;
    if (G.near_samp) vkDestroySampler(c->device, G.near_samp, NULL), G.near_samp = VK_NULL_HANDLE;
    if (G.layout) vkDestroyPipelineLayout(c->device, G.layout, NULL), G.layout = VK_NULL_HANDLE;
    if (G.dsl) vkDestroyDescriptorSetLayout(c->device, G.dsl, NULL), G.dsl = VK_NULL_HANDLE;
    G.tried = G.ok = G.logged = 0;
    plat_mutex_unlock(&G.lock);
}
