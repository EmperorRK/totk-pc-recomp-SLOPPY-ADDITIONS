// Sky and environment colour (TOTK_SKY_BRIGHTNESS, _SATURATION, _TINT, _HUE and the same four of TOTK_ENV_): the colour
// of the sky, and that of the light on everything under it, changed while the game runs. Also the cloud shadows
// (TOTK_CLOUD_SHADOWS), whose number lies in the same block as part of that light.
//
// The sky. TotK draws a 256x256 RGBA16F picture of its scattered sky once a frame, before anything that needs it: the
// sky dome, the haze over far land, the fog on transparent things and the probe of the surroundings all look it up. So
// it is recoloured right after it was drawn (a compute pass into an image of ours, copied back), and all of them agree.
// The colours of the fog layers are rows of the light block and get the same change in the uniform copy (vk_frame.c
// vk_frame_edit).
//
// The environment, which is the light that falls on things. In the sun it is row 5 of the light block, changed in the
// uniform copy too. In the shade it is the environment cube near the camera and two colours of the environment block
// (VK_C13_FAR_AMBIENT) further off. Both are changed for the lighting only and put back:
// - The game measures the cube on the GPU each frame, for its exposure and its ambient light, and copies the result into
//   the environment block; the next frame's probe is lit by that and the cube is filtered from the probe. A cube that
//   stayed changed was measured with the change in it, and at 200 % the picture went white within a second.
// - That copy lands in the environment block in the middle of the frame, so a uniform copy taken at the start is
//   dropped (vk_exec.c scan_drop) and an edit there does not reach the lighting.
// So as the first lighting pass starts, after the measurement, both are saved, changed in place, and where the bloom
// chain starts, after everything they light is drawn, the saved ones go back. The probe is lit by the changed sunlight,
// so half of the change is in the cube already: it gets the other half (the square root of the factors).
// Lamps, fires and glowing things keep their colours.
#include "vk_skycolor.h"

#include <math.h>
#include <string.h>

#include "cfg.h"
#include "env_edit_spv.h"
#include "host.h"
#include "platform/platform.h"
#include "recolor_spv.h"
#include "vk_exec.h"
#include "vk_frame.h"
#include "vk_prof.h"

enum { SKY, ENV, KINDS, CLOUDS = KINDS };   // CLOUDS: settings() gives VK_C13_CLOUDS' limit in sat
typedef struct { float k[3], sat; int on; } Recolor;

static struct {
    PlatMutex lock;
    unsigned seen;
    Recolor r[KINDS];
    float clouds;   // the most that may be added to the map of cloud shadows (VK_C13_CLOUDS); 1 leaves the game's
    int on;
} P = {.lock = PLAT_MUTEX_INIT, .seen = ~0u};

static float setting(const char *key, float lo, float hi) { return fminf(fmaxf((float)cfg_double(key), lo), hi); }

static Recolor read_one(const char *bright, const char *sat, const char *tint, const char *hue) {
    Recolor r;
    float b = setting(bright, 0, 400) / 100.0f, t = setting(tint, 0, 100) / 100.0f;
    vk_frame_tint(setting(hue, 0, 360), t, r.k);
    for (int i = 0; i < 3; i++) r.k[i] *= b;
    // A full tint is one colour: what the tint takes from the picture's own colours is taken from their saturation
    r.sat = setting(sat, 0, 300) / 100.0f * (1.0f - t);
    r.on = b != 1.0f || r.sat != 1.0f;
    return r;
}

// The settings as of now, for the replay threads and the snapshot alike
static int settings(int kind, Recolor *out) {
    unsigned v = cfg_version();
    if (__atomic_load_n(&P.seen, __ATOMIC_ACQUIRE) == v && !__atomic_load_n(&P.on, __ATOMIC_RELAXED)) return 0;
    plat_mutex_lock(&P.lock);
    if (P.seen != v) {
        P.r[SKY] = read_one("TOTK_SKY_BRIGHTNESS", "TOTK_SKY_SATURATION", "TOTK_SKY_TINT", "TOTK_SKY_HUE");
        P.r[ENV] = read_one("TOTK_ENV_BRIGHTNESS", "TOTK_ENV_SATURATION", "TOTK_ENV_TINT", "TOTK_ENV_HUE");
        P.clouds = 1.0f - setting("TOTK_CLOUD_SHADOWS", 0, 150) / 100.0f;
        __atomic_store_n(&P.on, P.r[SKY].on || P.r[ENV].on || P.clouds < 1.0f, __ATOMIC_RELAXED);
        __atomic_store_n(&P.seen, v, __ATOMIC_RELEASE);
    }
    if (kind < KINDS) *out = P.r[kind];
    float clouds = P.clouds;
    plat_mutex_unlock(&P.lock);
    if (kind == CLOUDS) return out->sat = clouds, clouds < 1.0f;
    return out->on;
}

int vk_skycolor_wanted(void) {
    Recolor r;
    return settings(SKY, &r) || settings(ENV, &r);
}

static void apply(const Recolor *r, float c[3]) {
    float y = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
    for (int i = 0; i < 3; i++) c[i] = fmaxf(y + (c[i] - y) * r->sat, 0) * r->k[i];
}

void vk_skycolor_sun(float rgb[3]) {
    Recolor r;
    if (settings(ENV, &r)) apply(&r, rgb);
}

void vk_skycolor_fog(float rgb[3]) {
    Recolor r;
    if (settings(SKY, &r)) apply(&r, rgb);
}

void vk_skycolor_light(float *c9) {
    static const uint16_t fog[] = {VK_C9_FOG_FAR, VK_C9_FOG_NEAR, VK_C9_FOG_HEIGHT, VK_C9_FOG_HEIGHT_COPY, VK_C9_FOG_LOW};
    Recolor r;
    if (settings(SKY, &r))
        for (size_t i = 0; i < sizeof fog / sizeof fog[0]; i++) apply(&r, c9 + fog[i] * 4);
    if (settings(ENV, &r)) apply(&r, c9 + VK_C9_SUN_COLOR * 4);
}

// ---- The pictures and the block

enum { C13_SAVE = 0, C13_WORK = 1024, C13_BUF = 2048, CUBE_LEVELS = 8 };   // the buffer: the block saved, and changed
// The part of the block that is copied: it holds the rows that change on both game versions (vk_frame.h)
enum { C13_PART = VK_C13_BYTES_143 };
_Static_assert(C13_PART <= C13_WORK && (VK_C13_FAR_AMBIENT + 2) * 16 <= C13_PART, "the environment block's part");

typedef struct { VkImage img; VmaAllocation alloc; VkImageView view[CUBE_LEVELS]; } OwnImg;
static struct {
    PlatMutex lock;
    int tried, ok, logged_sky, logged_env, logged_clouds;
    PFN_vkCmdPushDescriptorSetKHR push;
    VkDescriptorSetLayout dsl, dsl_env;
    VkPipelineLayout layout, layout_env;
    VkPipeline pipe, pipe_env;
    VkSampler samp;
    OwnImg sky;          // the sky lookup recoloured
    OwnImg save, work;   // the environment cube as the game made it, and recoloured
    uint32_t cube_w, cube_levels;
    VkFormat cube_fmt;
    VkBuffer buf;
    VmaAllocation buf_alloc;
} G = {.lock = PLAT_MUTEX_INIT};
typedef struct { float k[4]; int32_t size[2]; } RecolorPC;
typedef struct { float k[4]; float clouds; } EnvPC;

#define CS VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT
#define XF VK_PIPELINE_STAGE_2_TRANSFER_BIT
#define ALL VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT
#define GEN VK_IMAGE_LAYOUT_GENERAL

static void barrier(VkCommandBuffer cb, VkImage img, VkPipelineStageFlags2 ss, VkAccessFlags2 sa,
                    VkPipelineStageFlags2 ds, VkAccessFlags2 da, VkImageLayout old) {
    VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                               .srcStageMask = ss, .srcAccessMask = sa, .dstStageMask = ds, .dstAccessMask = da,
                               .oldLayout = old, .newLayout = GEN,
                               .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = img,
                               .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0,
                                                    VK_REMAINING_ARRAY_LAYERS}};
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1,
                           .pImageMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &di);
}

static void mem_barrier(VkCommandBuffer cb, VkPipelineStageFlags2 ss, VkAccessFlags2 sa, VkPipelineStageFlags2 ds,
                        VkAccessFlags2 da) {
    VkMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = ss, .srcAccessMask = sa,
                          .dstStageMask = ds, .dstAccessMask = da};
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &di);
}

static int make_img(VkCtx *c, OwnImg *o, VkFormat fmt, uint32_t w, uint32_t levels, uint32_t layers) {
    *o = (OwnImg){0};
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = fmt,
                            .extent = {w, w, 1}, .mipLevels = levels, .arrayLayers = layers,
                            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                     VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(c->vma, &ii, &ai, &o->img, &o->alloc, NULL) != VK_SUCCESS) return 0;
    for (uint32_t i = 0; i < levels; i++) {
        VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = o->img,
                                    .viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY, .format = fmt,
                                    .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, i, 1, 0, layers}};
        if (vkCreateImageView(c->device, &vi, NULL, &o->view[i]) != VK_SUCCESS) return 0;
    }
    VkCommandBuffer cb = vk_upload_begin();
    barrier(cb, o->img, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, ALL, 0, VK_IMAGE_LAYOUT_UNDEFINED);
    vk_upload_end();
    return 1;
}

static void drop_img(OwnImg *o) {   // once the GPU is past it
    for (int i = 0; i < CUBE_LEVELS; i++) if (o->view[i]) vk_defer_view(o->view[i]);
    if (o->img) vk_defer_image(o->img, o->alloc);
    *o = (OwnImg){0};
}

static int make_pipe(VkCtx *c, const uint32_t *code, size_t bytes, VkDescriptorType t0, VkDescriptorType t1,
                     uint32_t pc_bytes, VkDescriptorSetLayout *dsl, VkPipelineLayout *layout, VkPipeline *pipe) {
    VkDescriptorSetLayoutBinding b[2] = {
        {.binding = 0, .descriptorType = t0, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 1, .descriptorType = t1, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT}};
    VkDescriptorSetLayoutCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                           .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                           .bindingCount = 2, .pBindings = b};
    VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, pc_bytes};
    VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                     .pSetLayouts = dsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    VkShaderModuleCreateInfo mi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = bytes, .pCode = code};
    VkShaderModule m = VK_NULL_HANDLE;
    if (vkCreateDescriptorSetLayout(c->device, &dci, NULL, dsl) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &li, NULL, layout) != VK_SUCCESS ||
        vkCreateShaderModule(c->device, &mi, NULL, &m) != VK_SUCCESS)
        return 0;
    VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                      .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"},
                                      .layout = *layout};
    VkResult r = vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &ci, NULL, pipe);
    vkDestroyShaderModule(c->device, m, NULL);
    return r == VK_SUCCESS;
}

static int init(VkCtx *c) {   // under G.lock
    if (G.tried) return G.ok;
    G.tried = 1;
    G.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    VkSamplerCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
                              .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
    VkBufferCreateInfo bci = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = C13_BUF,
                              .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                                       VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    G.ok = G.push && vkCreateSampler(c->device, &si, NULL, &G.samp) == VK_SUCCESS &&
           vmaCreateBuffer(c->vma, &bci, &ai, &G.buf, &G.buf_alloc, NULL) == VK_SUCCESS &&
           make_pipe(c, recolor_spv, sizeof recolor_spv, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                     VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, sizeof(RecolorPC), &G.dsl, &G.layout, &G.pipe) &&
           make_pipe(c, env_edit_spv, sizeof env_edit_spv, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                     VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, sizeof(EnvPC), &G.dsl_env, &G.layout_env, &G.pipe_env) &&
           make_img(c, &G.sky, VK_FORMAT_R16G16B16A16_SFLOAT, 256, 1, 1);
    if (!G.ok) rt_log("vk: sky and environment colour off: their pipelines could not be created");
    return G.ok;
}

static void recolor(VkCommandBuffer cb, const Recolor *r, VkImageView in, VkImageView out, uint32_t w, uint32_t layers) {
    VkDescriptorImageInfo di[2] = {{G.samp, in, GEN}, {VK_NULL_HANDLE, out, GEN}};
    VkWriteDescriptorSet wr[2];
    for (uint32_t i = 0; i < 2; i++)
        wr[i] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = i,
                                       .descriptorCount = 1,
                                       .descriptorType = i ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                                                           : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                       .pImageInfo = &di[i]};
    RecolorPC pc = {{r->k[0], r->k[1], r->k[2], r->sat}, {(int32_t)w, (int32_t)w}};
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, G.pipe);
    rec_push(G.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, G.layout, 0, 2, wr);
    vkCmdPushConstants(cb, G.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
    vkCmdDispatch(cb, (w + 7) / 8, (w + 7) / 8, layers);
}

// ---- The sky

int vk_skycolor_draw(VkExec *ex, VkFxDraw *d) {
    (void)d;
    Recolor r;
    if (ex->pass_w != 256 || !vk_pass_is_sky_lookup(ex)) return 0;   // nearly every draw leaves here
    return settings(SKY, &r) ? VK_FX_DRAW_PASS_END : 0;
}

void vk_skycolor_pass_end(VkExec *ex) {
    Recolor r;
    if (!vk_pass_is_sky_lookup(ex) || !settings(SKY, &r)) return;
    const VkTexImage *t = ex->color[0].img;
    const VkImageUsageFlags need = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VkImageView in = (t->usage & need) == need ? vk_exec_target_view(t, t->format, VK_IMAGE_VIEW_TYPE_2D_ARRAY,
                                                                     VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0)
                                               : VK_NULL_HANDLE;
    plat_mutex_lock(&G.lock);
    int ok = init(vk_ctx()) && in, first = !G.logged_sky;
    G.logged_sky = 1;
    plat_mutex_unlock(&G.lock);
    if (first)
        rt_log("vk: the sky recoloured%s: factor %.2f %.2f %.2f, saturation %.2f", ok ? "" : ": not possible here",
               (double)r.k[0], (double)r.k[1], (double)r.k[2], (double)r.sat);
    if (!ok) return;
    if (ex->nfbl) vk_exec_barrier(ex);   // a target in the feedback layout goes back to GENERAL
    VkCommandBuffer cb = ex->cb;
    VkProfSpan span = vk_prof_begin(cb, PROF_SKYCOLOR);
    barrier(cb, t->image, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, CS,
            VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, GEN);
    barrier(cb, G.sky.img, XF, VK_ACCESS_2_TRANSFER_READ_BIT, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, GEN);
    recolor(cb, &r, in, G.sky.view[0], 256, 1);
    barrier(cb, G.sky.img, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, XF, VK_ACCESS_2_TRANSFER_READ_BIT, GEN);
    barrier(cb, t->image, CS, 0, XF, VK_ACCESS_2_TRANSFER_WRITE_BIT, GEN);
    VkImageCopy cp = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                      .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .extent = {256, 256, 1}};
    vkCmdCopyImage(cb, G.sky.img, GEN, t->image, GEN, 1, &cp);
    barrier(cb, t->image, XF, VK_ACCESS_2_TRANSFER_WRITE_BIT, ALL, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
            GEN);
    vk_prof_end(cb, &span, 1);
    ex->recorded += 9;
    vk_exec_draw_new_cb(ex);   // the game's next draw binds its own pipeline and sets again
}

// ---- The environment

// What the plan has seen, on the thread that plans (in replay order)
static struct {
    VkExecTarget cube;     // the environment cube, level 0, and the frame it was last drawn in
    uint64_t cube_frame, first;   // first: the frame of the first change
    uint64_t c13;          // the environment block's address
    uint32_t scene_w;      // the width of the scene the open change was made for
    VkExecTarget at_cube;  // what is changed now: the cube (no img: not) and the block (0: not)
    uint64_t at_c13;
    int check;             // a change was just planned and is still to be compared with what the lighting binds
    unsigned changes, missed;
} N;
enum { ENV_APPLY = 1, ENV_RESTORE = 2 };   // VkExecJob.phase

static int restore_job(VkExecJob *j) {
    memset(j, 0, sizeof *j);
    j->kind = VK_JOB_ENV_COLOR;
    j->phase = ENV_RESTORE;
    j->sky_cube = N.at_cube, j->at = N.at_c13;
    N.at_cube = (VkExecTarget){0}, N.at_c13 = 0;
    return 1;
}

int vk_envcolor_plan(const VkExec *ex, int pass, VkExecJob *j) {
    Recolor r, cl;
    int env = settings(ENV, &r), clouds = settings(CLOUDS, &cl), open = N.at_cube.img || N.at_c13;
    if (!pass) return 0;
    if (!open && vk_pass_is_sky_cube(ex)) N.cube = ex->color[0], N.cube_frame = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    if (!env && !clouds && !open) return 0;
    const p_bind_buf *e = &ex->ubo[1][10];
    // The size of this game version only: a block of the other version's size in this slot is something else
    int c13 = e->addr && e->size == (RT_V143 ? VK_C13_BYTES_143 : VK_C13_BYTES);
    if (c13) N.c13 = e->addr;
    if (N.check) {   // the lighting pass has bound its own by now: was it the one that was changed?
        N.check = 0;
        if (c13 && e->addr != N.at_c13 && ((++N.missed & (N.missed - 1)) == 0))
            rt_log("vk: the environment block changed was not the lighting's in %u of %u frames", N.missed, N.changes);
    }
    if (open) {
        // Back where the bloom chain starts. A frame that ends without one (a menu opens) leaves that to the first pass
        // of the next frame that makes or reads what the environment is made from.
        return vk_pass_is_bloom_start(ex, N.scene_w) || vk_pass_is_sky_lookup(ex) || vk_pass_is_env_cube_level(ex)
                   ? restore_job(j) : 0;
    }
    const VkExecTarget *t = &ex->color[0];
    // The half-size lighting pass (vk_pass_is_lighting), which needs no scene colour to be told here. The full-size
    // G-buffer has eight targets of the same formats in most frames; taken for it, the change was undone in mid-frame.
    if (ex->pass_noatt || ex->pass_ncolor != 8 || !t->image || t->level || t->format != VK_FORMAT_R8G8B8A8_UNORM ||
        !vk_pass_scene_shaped(t) || vk_pass_scene_large(t))
        return 0;
    memset(j, 0, sizeof *j);
    j->kind = VK_JOB_ENV_COLOR;
    j->phase = ENV_APPLY;
    // The game renews two of the cube's faces at a time and not in every frame, so the last one seen counts; one that is
    // long gone may be another place's (vk_scene.c holds it as long)
    uint64_t now = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    if (env && N.cube.img && now - N.cube_frame <= 3) j->sky_cube = N.at_cube = N.cube;
    j->at = N.at_c13 = N.c13;
    N.check = N.c13 != 0;
    N.scene_w = t->width * 2;
    if (!j->sky_cube.img && !j->at) return 0;
    if (!N.changes++) N.first = now;
    if (N.changes == 512) rt_log("vk: the environment block changed %u times in %u frames", N.changes, (unsigned)(now - N.first) + 1);
    return 1;
}

// The save and work images for a cube like t; under G.lock
static int cube_imgs(VkCtx *c, const VkTexImage *t, uint32_t w) {
    if (G.save.img && G.cube_w == w && G.cube_levels == t->levels && G.cube_fmt == t->format) return 1;
    drop_img(&G.save), drop_img(&G.work);
    G.cube_w = w, G.cube_levels = t->levels, G.cube_fmt = t->format;
    if (t->levels <= CUBE_LEVELS && make_img(c, &G.save, t->format, w, t->levels, 6) &&
        make_img(c, &G.work, t->format, w, t->levels, 6))
        return 1;
    drop_img(&G.save), drop_img(&G.work);
    return 0;
}

static void copy_cube(VkCommandBuffer cb, VkImage from, VkImage to) {
    VkImageCopy cp[CUBE_LEVELS];
    for (uint32_t i = 0; i < G.cube_levels; i++)
        cp[i] = (VkImageCopy){.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, i, 0, 6},
                              .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, i, 0, 6},
                              .extent = {G.cube_w >> i, G.cube_w >> i, 1}};
    vkCmdCopyImage(cb, from, GEN, to, GEN, G.cube_levels, cp);
}

// The rows that change, between our buffer (its offset at) and the block
static void rows_back(VkCommandBuffer cb, const VkMemSpan *sp, VkDeviceSize at) {
    VkBufferCopy bc[2] = {{at + VK_C13_CLOUDS * 16, sp->offset + VK_C13_CLOUDS * 16, 16},
                          {at + VK_C13_FAR_AMBIENT * 16, sp->offset + VK_C13_FAR_AMBIENT * 16, 32}};
    vkCmdCopyBuffer(cb, G.buf, sp->buffer, 2, bc);
}

void vk_envcolor_exec(VkExec *ex, const VkExecJob *j) {
    int apply = j->phase == ENV_APPLY;
    Recolor r = {.k = {1, 1, 1}, .sat = 1}, half, cl = {.sat = 1};
    if (apply) {
        if (!settings(ENV, &r)) r = (Recolor){.k = {1, 1, 1}, .sat = 1};
        settings(CLOUDS, &cl);
    }
    half = r;
    for (int i = 0; i < 3; i++) half.k[i] = sqrtf(r.k[i]);
    half.sat = sqrtf(r.sat);
    // The records as of now: the plan resolved them without creating entries (vk_pass.c vk_fx_revive)
    const VkTexImage *t = j->sky_cube.img ? vk_texture_get(j->sky_cube.tex) : NULL;
    const VkImageUsageFlags need = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (t && (t->layers != 6 || t->samples != 1 || (t->usage & need) != need)) t = NULL;
    VkMemSpan sp = {0};
    int blk = j->at && vk_mem_resolve(j->at, C13_PART, &sp);
    if (blk) VK_MEM_PICK(sp, C13_PART);   // the copy the draws read
    VkCtx *c = vk_ctx();
    plat_mutex_lock(&G.lock);
    int ok = init(c);
    if (t && ok) {
        if (apply ? !cube_imgs(c, t, j->sky_cube.width) : !G.save.img || G.cube_w != j->sky_cube.width) t = NULL;
    }
    int first = ok && apply && t && !G.logged_env, first_cl = ok && apply && blk && cl.sat < 1.0f && !G.logged_clouds;
    if (first) G.logged_env = 1;
    if (first_cl) G.logged_clouds = 1;
    plat_mutex_unlock(&G.lock);
    if (!ok || (!t && !blk)) return;
    if (first)
        rt_log("vk: the environment light recoloured: factor %.2f %.2f %.2f, saturation %.2f (cube %ux%u, %u levels, "
               "format %d%s)", (double)r.k[0], (double)r.k[1], (double)r.k[2], (double)r.sat, G.cube_w, G.cube_w,
               G.cube_levels, (int)G.cube_fmt, blk ? "" : ", no block");
    if (first_cl) rt_log("vk: cloud shadows: the game's number is held at %.2f", (double)cl.sat);

    vk_exec_barrier(ex);
    VkCommandBuffer cb = ex->cb;
    VkProfSpan span = vk_prof_begin(cb, PROF_SKYCOLOR);
    if (apply) {
        if (t) copy_cube(cb, t->image, G.save.img);
        if (blk) {
            VkBufferCopy bc = {sp.offset, C13_SAVE, C13_PART};
            vkCmdCopyBuffer(cb, sp.buffer, G.buf, 1, &bc);
        }
        mem_barrier(cb, XF, VK_ACCESS_2_TRANSFER_WRITE_BIT, CS,
                    VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        for (uint32_t i = 0; t && i < G.cube_levels; i++)
            recolor(cb, &half, G.save.view[i], G.work.view[i], G.cube_w >> i, 6);
        if (blk) {
            VkDescriptorBufferInfo bi[2] = {{G.buf, C13_SAVE, C13_PART}, {G.buf, C13_WORK, C13_PART}};
            VkWriteDescriptorSet wr[2];
            for (uint32_t i = 0; i < 2; i++)
                wr[i] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = i,
                                               .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                               .pBufferInfo = &bi[i]};
            EnvPC pc = {{r.k[0], r.k[1], r.k[2], r.sat}, cl.sat};
            vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, G.pipe_env);
            rec_push(G.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, G.layout_env, 0, 2, wr);
            vkCmdPushConstants(cb, G.layout_env, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
            vkCmdDispatch(cb, 1, 1, 1);
        }
        mem_barrier(cb, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, XF, VK_ACCESS_2_TRANSFER_READ_BIT);
        if (t) copy_cube(cb, G.work.img, t->image);
        if (blk) rows_back(cb, &sp, C13_WORK);
    } else {
        if (t) copy_cube(cb, G.save.img, t->image);
        if (blk) rows_back(cb, &sp, C13_SAVE);
    }
    mem_barrier(cb, XF, VK_ACCESS_2_TRANSFER_WRITE_BIT, ALL, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    vk_prof_end(cb, &span, 1);
    ex->recorded += 24;
}

static void kill_img(VkCtx *c, OwnImg *o) {
    for (int i = 0; i < CUBE_LEVELS; i++) if (o->view[i]) vkDestroyImageView(c->device, o->view[i], NULL);
    if (o->img) vmaDestroyImage(c->vma, o->img, o->alloc);
    *o = (OwnImg){0};
}

void vk_skycolor_release(void) {
    VkCtx *c = vk_ctx();
    if (!c || !G.tried) return;
    plat_mutex_lock(&G.lock);
    kill_img(c, &G.sky), kill_img(c, &G.save), kill_img(c, &G.work);
    if (G.buf) vmaDestroyBuffer(c->vma, G.buf, G.buf_alloc), G.buf = VK_NULL_HANDLE;
    if (G.pipe) vkDestroyPipeline(c->device, G.pipe, NULL), G.pipe = VK_NULL_HANDLE;
    if (G.pipe_env) vkDestroyPipeline(c->device, G.pipe_env, NULL), G.pipe_env = VK_NULL_HANDLE;
    if (G.samp) vkDestroySampler(c->device, G.samp, NULL), G.samp = VK_NULL_HANDLE;
    if (G.layout) vkDestroyPipelineLayout(c->device, G.layout, NULL), G.layout = VK_NULL_HANDLE;
    if (G.layout_env) vkDestroyPipelineLayout(c->device, G.layout_env, NULL), G.layout_env = VK_NULL_HANDLE;
    if (G.dsl) vkDestroyDescriptorSetLayout(c->device, G.dsl, NULL), G.dsl = VK_NULL_HANDLE;
    if (G.dsl_env) vkDestroyDescriptorSetLayout(c->device, G.dsl_env, NULL), G.dsl_env = VK_NULL_HANDLE;
    G.tried = G.ok = 0;
    plat_mutex_unlock(&G.lock);
}
