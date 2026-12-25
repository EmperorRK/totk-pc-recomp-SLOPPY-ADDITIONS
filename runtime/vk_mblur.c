// Camera motion blur (TOTK_MOTION_BLUR, percent, 0 = off): the picture smears along the way the camera moved it, as
// film exposed for part of a frame does. A turn of the camera or a fast run blurs the world; a still camera blurs
// nothing.
//
// It runs where the sun shafts run, at the first pass of the game's bloom chain (vk_scene.c vk_scene_plan,
// VK_JOB_SCENE_LATE), when the scene colour holds the sky, the water and the transparents too, and after the shafts,
// so their light is blurred with the rest. Two compute passes at the scene's size:
// 1. mblur.comp: every pixel is averaged along its line of motion into a picture of our own. The line is the
//    camera's motion alone (the pixel's view-space place carried into the previous scene's picture, VkExecJob.reproj),
//    so things that move by themselves are blurred as if they stood still in the world. Characters are left sharp
//    (the G-buffer's object classes), or Link, whom the camera follows, would smear with every step.
// 2. mblur_copy.comp: that picture goes back into the scene colour.
// The strength is the share of the way between two scenes that the blur covers: 50 is a film camera's half-open
// shutter. The blur is capped at 4 % of the picture's width. A scene whose camera is far from the last one's (a cut,
// a warp) is left alone: vk_scene.c clears reproj_ok for it.
//
// With TOTK_MOTION_BLUR_OBJECTS the line is instead each pixel's own, camera and object together: the motion vectors
// the upscalers use (vk_dlaa.c vk_dlaa_scene_motion), with every moving object drawn again into them. Without an
// upscaler that motion is made for the blur alone. The blur then is mblur_tiles.comp (which motion reaches a pixel from
// beside it) and mblur_objects.comp. A frame without the vectors takes the camera's line as above.
//
// The blur is made before DLSS or FSR takes the scene (vk_pass.c: the scene effects' row comes before DLSS's) and
// after the game's bloom has made its first reduction, like the sun shafts.
#include "vk_mblur.h"

#include <math.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "mblur_copy_spv.h"
#include "mblur_objects_spv.h"
#include "mblur_spv.h"
#include "mblur_tiles_spv.h"
#include "platform/platform.h"
#include "vk_cfx.h"
#include "vk_dlaa.h"
#include "vk_exec.h"
#include "vk_prof.h"
#include "vk_scene.h"

static struct {
    unsigned seen;
    int objects;
    int strength, debug;   // percent; TOTK_MOTION_BLUR_DEBUG: 1 the blur's direction and length as colour
} P = {.seen = ~0u};

static void read_cfg(void) {
    unsigned v = cfg_version();
    if (__atomic_load_n(&P.seen, __ATOMIC_ACQUIRE) == v) return;
    int s = (int)cfg_double("TOTK_MOTION_BLUR");
    __atomic_store_n(&P.strength, s < 0 ? 0 : s > 100 ? 100 : s, __ATOMIC_RELAXED);
    __atomic_store_n(&P.objects, s > 0 && cfg_bool("TOTK_MOTION_BLUR_OBJECTS"), __ATOMIC_RELAXED);
    __atomic_store_n(&P.debug, cfg_int("TOTK_MOTION_BLUR_DEBUG"), __ATOMIC_RELAXED);
    __atomic_store_n(&P.seen, v, __ATOMIC_RELEASE);
}

int vk_mblur_wanted(void) {
    read_cfg();
    return __atomic_load_n(&P.strength, __ATOMIC_RELAXED) > 0;
}

int vk_mblur_objects_wanted(void) {
    read_cfg();
    return __atomic_load_n(&P.objects, __ATOMIC_RELAXED);
}

static struct {
    PlatMutex lock;
    int tried, ok, logged;
    PFN_vkCmdPushDescriptorSetKHR push;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    VkPipeline p_blur, p_copy;
    VkSampler lin_samp;
    VkImage img;   // the scene's size, RGBA16F: the blurred picture
    VmaAllocation alloc;
    VkImageView view;
    uint32_t w, h;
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

enum { PC_BYTES = 112 };   // mblur.comp's push constants; mblur_copy.comp reads the first 16 bytes

// One layout for both passes: the picture read, the depth, the image written, the object classes.
static int init(VkCtx *c) {
    G.tried = 1;
    G.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    VkDescriptorSetLayoutBinding b[4];
    for (uint32_t i = 0; i < 4; i++)
        b[i] = (VkDescriptorSetLayoutBinding){.binding = i, .descriptorCount = 1,
                                              .descriptorType = i == 2 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                                                                       : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                              .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT};
    VkDescriptorSetLayoutCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                           .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                           .bindingCount = 4, .pBindings = b};
    VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, PC_BYTES};
    VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                     .pSetLayouts = &G.dsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    VkSamplerCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_LINEAR,
                              .minFilter = VK_FILTER_LINEAR, .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = 0};
    if (!G.push || vkCreateDescriptorSetLayout(c->device, &dci, NULL, &G.dsl) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &li, NULL, &G.layout) != VK_SUCCESS ||
        vkCreateSampler(c->device, &si, NULL, &G.lin_samp) != VK_SUCCESS ||
        !make_pipe(c, mblur_spv, sizeof mblur_spv, &G.p_blur) ||
        !make_pipe(c, mblur_copy_spv, sizeof mblur_copy_spv, &G.p_copy)) {
        rt_log("vk: motion blur off: its pipelines could not be created");
        return 0;
    }
    return G.ok = 1;
}

static void free_img(VkCtx *c) {
    if (G.view) vkDestroyImageView(c->device, G.view, NULL), G.view = VK_NULL_HANDLE;
    if (G.img) vmaDestroyImage(c->vma, G.img, G.alloc), G.img = VK_NULL_HANDLE;
    G.w = G.h = 0;
}

// The image at the scene's old size. A submitted command buffer may still read it, so it goes once the GPU is past it
// (vk_memory.c vk_defer_image). The dynamic resolution changes the size in play; waiting for the GPU there is a hitch.
static void defer_img(void) {
    vk_defer_view(G.view), G.view = VK_NULL_HANDLE;
    vk_defer_image(G.img, G.alloc), G.img = VK_NULL_HANDLE;
    G.w = G.h = 0;
}

static int ensure_img(VkCtx *c, uint32_t w, uint32_t h) {
    if (G.img && G.w == w && G.h == h) return 1;
    defer_img();
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                            .format = VK_FORMAT_R16G16B16A16_SFLOAT, .extent = {w, h, 1}, .mipLevels = 1,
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
    G.w = w, G.h = h;
    return 1;
}

static void pass(VkCommandBuffer cb, VkPipeline p, VkImageView in0, VkImageView in1, VkImageView out, VkImageView in3,
                 const float *pc, uint32_t w, uint32_t h) {
    VkDescriptorImageInfo d[4] = {{G.lin_samp, in0, VK_IMAGE_LAYOUT_GENERAL}, {G.lin_samp, in1, VK_IMAGE_LAYOUT_GENERAL},
                                  {VK_NULL_HANDLE, out, VK_IMAGE_LAYOUT_GENERAL},
                                  {G.lin_samp, in3, VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet wr[4];
    for (uint32_t i = 0; i < 4; i++)
        wr[i] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = i,
                                       .descriptorCount = 1,
                                       .descriptorType = i == 2 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                                                                : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                       .pImageInfo = &d[i]};
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p);
    rec_push(G.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, G.layout, 0, 4, wr);
    vkCmdPushConstants(cb, G.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, PC_BYTES, pc);
    vkCmdDispatch(cb, (w + 7) / 8, (h + 7) / 8, 1);
}

// Moving objects included (the head comment). 0: no motion vectors this frame, nothing recorded.
static struct {
    VkCfxPipe tiles, blur;
    VkCfxImg out, tile[2];
    int logged;
} O;

static int objects_exec(VkExec *ex, const VkExecJob *j) {
    const VkExecTarget *t = &j->scene;
    VkImageView mv = VK_NULL_HANDLE;
    uint32_t w = t->width, h = t->height;
    if (!vk_dlaa_scene_motion(ex, w, h, &mv)) return 0;
    VkImageView depth_v = vk_exec_target_view(j->depth.img, VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D,
                                              VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    VkImageView scene_v = vk_exec_target_view(t->img, t->format, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT,
                                              t->level, t->base_layer, 1, 0);
    float strength = (float)__atomic_load_n(&P.strength, __ATOMIC_RELAXED) / 100.0f;
    float longest = 0.02f * (float)w;   // each way: 4 % of the width in all, as the camera's blur
    uint32_t k = (uint32_t)ceilf(longest), tw = (w + k - 1) / k, th = (h + k - 1) / k;
    vk_cfx_lock();
    VkPipeline pt = vk_cfx_pipe(&O.tiles, mblur_tiles_spv, sizeof mblur_tiles_spv, "object motion blur");
    VkPipeline pb = vk_cfx_pipe(&O.blur, mblur_objects_spv, sizeof mblur_objects_spv, "object motion blur");
    int ok = depth_v && scene_v && pt && pb && vk_cfx_image(&O.out, w, h, VK_FORMAT_R16G16B16A16_SFLOAT, NULL) &&
             vk_cfx_image(&O.tile[0], tw, th, VK_FORMAT_R16G16B16A16_SFLOAT, NULL) &&
             vk_cfx_image(&O.tile[1], tw, th, VK_FORMAT_R16G16B16A16_SFLOAT, NULL);
    if (ok) {
        VkCommandBuffer cb = ex->cb;
        VkProfSpan span = vk_prof_begin(cb, PROF_MBLUR);
        float tp[8] = {0, (float)k, 0.5f * strength, longest, (float)w, (float)h, (float)tw, (float)th};
        VkCfxArgs a = {.src = {mv}, .dst = {O.tile[0].view}, .pc = tp, .pc_bytes = sizeof tp};
        vk_cfx_barrier(cb);
        vk_cfx_run(cb, pt, &a, (tw + 7) / 8, (th + 7) / 8);
        vk_cfx_barrier(cb);
        tp[0] = 1, a.src[0] = O.tile[0].view, a.dst[0] = O.tile[1].view;
        vk_cfx_run(cb, pt, &a, (tw + 7) / 8, (th + 7) / 8);
        vk_cfx_barrier(cb);
        float bp[8] = {(float)w, (float)h, 0.5f * strength, longest, (float)k, vk_depth_near(j->fr.znear), j->fr.zfar,
                       __atomic_load_n(&P.debug, __ATOMIC_RELAXED) ? 1.0f : 0.0f};
        VkCfxArgs b = {.src = {scene_v, depth_v, mv, O.tile[1].view}, .dst = {O.out.view}, .pc = bp, .pc_bytes = sizeof bp};
        vk_cfx_run(cb, pb, &b, (w + 7) / 8, (h + 7) / 8);
        vk_cfx_copy(cb, &O.out, t->image, t->level, t->base_layer);
        vk_prof_end(cb, &span, 3);
        vk_texture_storage_written(t->img);
        ex->recorded += 20;
        if (!O.logged) O.logged = 1, rt_log("vk: motion blur with moving objects on a %ux%u scene", w, h);
    }
    vk_cfx_unlock();
    return ok;
}

void vk_mblur_exec(VkExec *ex, const VkExecJob *j) {
    if (!vk_mblur_wanted()) return;
    if (!j->reproj_ok || !j->scene.img || !j->depth.img || j->scene.samples != 1 ||
        !(j->scene.img->usage & VK_IMAGE_USAGE_STORAGE_BIT))
        return;
    float px = j->fr.px, py = j->fr.py, zfar = j->fr.zfar;
    if (!j->fr.ok) return;
    if (vk_mblur_objects_wanted() && objects_exec(ex, j)) return;
    VkCtx *c = vk_ctx();
    plat_mutex_lock(&G.lock);
    if (!G.tried) init(c);
    uint32_t w = j->scene.width, h = j->scene.height;
    if (!G.ok || !ensure_img(c, w, h)) {
        plat_mutex_unlock(&G.lock);
        return;
    }
    VkImageView depth_v = vk_exec_target_view(j->depth.img, VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D,
                                              VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    VkImageView scene_v = vk_exec_target_view(j->scene.img, VK_FORMAT_B10G11R11_UFLOAT_PACK32, VK_IMAGE_VIEW_TYPE_2D,
                                              VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    if (!depth_v || !scene_v) {
        plat_mutex_unlock(&G.lock);
        return;
    }
    // Without the object classes (a frame whose G-buffer has none of the right shape) characters blur with the rest
    VkImageView class_v = vk_scene_normal_view(&j->obj_id, &j->scene);
    int debug = __atomic_load_n(&P.debug, __ATOMIC_RELAXED);
    float pc[PC_BYTES / 4] = {(float)w, (float)h, 1.0f / (float)w, 1.0f / (float)h,
                              px, py, zfar, (float)__atomic_load_n(&P.strength, __ATOMIC_RELAXED) / 100.0f,
                              0.04f, class_v ? 1.0f : 0.0f, debug ? 1.0f : 0.0f, vk_depth_near(j->fr.znear)};
    memcpy(&pc[12], j->reproj, 16 * sizeof(float));

    VkCommandBuffer cb = ex->cb;
    const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    const VkAccessFlags2 WR = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, RD = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    VkProfSpan span = vk_prof_begin(cb, PROF_MBLUR);
    img_barrier(cb, G.img, ALL, 0, CS, WR, VK_IMAGE_LAYOUT_GENERAL);
    pass(cb, G.p_blur, scene_v, depth_v, G.view, class_v ? class_v : depth_v, pc, w, h);
    img_barrier(cb, G.img, CS, WR, CS, RD, VK_IMAGE_LAYOUT_GENERAL);
    pass(cb, G.p_copy, G.view, depth_v, scene_v, depth_v, pc, w, h);
    vk_prof_end(cb, &span, 2);
    vk_texture_storage_written(j->scene.img);   // a write-back snapshot of the scene colour made before is stale
    img_barrier(cb, j->scene.image, CS, WR, ALL, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                VK_IMAGE_LAYOUT_GENERAL);
    ex->recorded += 14;
    if (!G.logged) {
        G.logged = 1;
        rt_log("vk: motion blur on a %ux%u scene, strength %d%%, characters %s%s", w, h,
               __atomic_load_n(&P.strength, __ATOMIC_RELAXED), class_v ? "kept sharp" : "not told apart",
               debug ? " (debug view)" : "");
    }
    plat_mutex_unlock(&G.lock);
}

void vk_mblur_release(void) {
    VkCtx *c = vk_ctx();
    if (!c) return;
    vk_cfx_pipe_free(&O.tiles), vk_cfx_pipe_free(&O.blur);
    vk_cfx_image_free(&O.out), vk_cfx_image_free(&O.tile[0]), vk_cfx_image_free(&O.tile[1]);
    memset(&O, 0, sizeof O);
    if (!G.tried) return;
    plat_mutex_lock(&G.lock);
    free_img(c);
    if (G.p_blur) vkDestroyPipeline(c->device, G.p_blur, NULL), G.p_blur = VK_NULL_HANDLE;
    if (G.p_copy) vkDestroyPipeline(c->device, G.p_copy, NULL), G.p_copy = VK_NULL_HANDLE;
    if (G.lin_samp) vkDestroySampler(c->device, G.lin_samp, NULL), G.lin_samp = VK_NULL_HANDLE;
    if (G.layout) vkDestroyPipelineLayout(c->device, G.layout, NULL), G.layout = VK_NULL_HANDLE;
    if (G.dsl) vkDestroyDescriptorSetLayout(c->device, G.dsl, NULL), G.dsl = VK_NULL_HANDLE;
    G.tried = G.ok = G.logged = 0;
    plat_mutex_unlock(&G.lock);
}
