// Phase 10C — full-resolution camera motion vectors for the ray tracing path. Builds an RG16F image the size of the
// render every frame from the G-buffer depth and the two frames' camera view-projections, so RT denoising and
// reflections do not depend on DLSS/FSR/DLAA being armed. See shaders/rt_mv.comp for the convention.
#include "vk_rt_mv.h"

#include <math.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "rt_mv_spv.h"
#include "vk_exec.h"
#include "vk_rec.h"
#include "vk_scene.h"

static struct {
    int tried, ok, logged;
    PFN_vkCmdPushDescriptorSetKHR push;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout lay;
    VkPipeline pipe;
    VkSampler near_samp;

    VkImage img;
    VmaAllocation alloc;
    VkImageView view;
    uint32_t w, h;
    int ever_written;
    uint64_t frames;
} M;

static int mv_enabled(void) {
    const char *v = cfg_value("TOTK_RT_MV");
    return v && *v ? (atoi(v) != 0) : 1;
}

int vk_rt_mv_enabled(void) { return mv_enabled(); }
VkImageView vk_rt_mv_view(void) { return M.ok ? M.view : VK_NULL_HANDLE; }
uint32_t vk_rt_mv_width(void) { return M.w; }
uint32_t vk_rt_mv_height(void) { return M.h; }

static void img_barrier(VkCommandBuffer cb, VkImageLayout old_l, VkImageLayout new_l,
                        VkPipelineStageFlags2 ss, VkAccessFlags2 sa, VkPipelineStageFlags2 ds, VkAccessFlags2 da) {
    VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                               .srcStageMask = ss, .srcAccessMask = sa,
                               .dstStageMask = ds, .dstAccessMask = da,
                               .oldLayout = old_l, .newLayout = new_l,
                               .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .image = M.img,
                               .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1,
                          .pImageMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &d);
}

static void free_img(VkCtx *c) {
    if (M.view) vkDestroyImageView(c->device, M.view, NULL);
    if (M.img) vmaDestroyImage(c->vma, M.img, M.alloc);
    M.view = VK_NULL_HANDLE, M.img = VK_NULL_HANDLE, M.w = M.h = 0, M.ever_written = 0;
}

static int ensure_img(VkCtx *c, uint32_t w, uint32_t h) {
    if (M.img && M.w == w && M.h == h) return 1;
    vk_queue_lock();
    vkDeviceWaitIdle(c->device);
    vk_queue_unlock();
    free_img(c);
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                            .format = VK_FORMAT_R16G16_SFLOAT, .extent = {w, h, 1}, .mipLevels = 1, .arrayLayers = 1,
                            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(c->vma, &ii, &ai, &M.img, &M.alloc, NULL) != VK_SUCCESS) {
        M.img = VK_NULL_HANDLE;
        return 0;
    }
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = M.img,
                                .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R16G16_SFLOAT,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (vkCreateImageView(c->device, &vi, NULL, &M.view) != VK_SUCCESS) {
        free_img(c);
        return 0;
    }
    M.w = w, M.h = h;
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
    if (vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &ci, NULL, &p) != VK_SUCCESS) p = VK_NULL_HANDLE;
    vkDestroyShaderModule(c->device, m, NULL);
    return p;
}

int vk_rt_mv_init(VkCtx *c) {
    if (!c) return 0;
    if (M.tried) return M.ok;
    M.tried = 1;
    if (!mv_enabled()) {
        rt_log("vk_rt_mv: off (TOTK_RT_MV=0); RT denoising and reflections run without motion vectors");
        return 0;
    }
    M.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    if (!M.push) {
        rt_log("vk_rt_mv: no push descriptor entry point; motion vectors off");
        return 0;
    }
    VkDescriptorSetLayoutBinding b[2] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayoutCreateInfo dl = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                          .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                          .bindingCount = 2, .pBindings = b};
    VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 192};
    VkPipelineLayoutCreateInfo pl = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                     .pSetLayouts = &M.dsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    VkSamplerCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
                              .magFilter = VK_FILTER_NEAREST, .minFilter = VK_FILTER_NEAREST,
                              .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
                              .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
    if (vkCreateDescriptorSetLayout(c->device, &dl, NULL, &M.dsl) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &pl, NULL, &M.lay) != VK_SUCCESS ||
        vkCreateSampler(c->device, &si, NULL, &M.near_samp) != VK_SUCCESS) {
        rt_log("vk_rt_mv: descriptor layout/pipeline layout/sampler creation failed; motion vectors off");
        return 0;
    }
    M.pipe = make_cs(c, M.lay, rt_mv_spv, sizeof rt_mv_spv);
    if (!M.pipe) {
        rt_log("vk_rt_mv: compute pipeline creation failed; motion vectors off");
        return 0;
    }
    rt_log("vk_rt_mv: full-resolution RT motion vectors armed (RG16F, independent of DLSS/FSR/DLAA)");
    return M.ok = 1;
}

int vk_rt_mv_run(VkExec *ex, VkImageView depth_view, uint32_t w, uint32_t h) {
    if (!M.ok || !ex || !depth_view || !w || !h) return 0;
    VkCtx *c = vk_ctx();
    if (!c) return 0;
    const VkSceneCam *cam = vk_scene_camera();
    if (!cam || !cam->valid || !cam->valid) return 0;
    if (!ensure_img(c, w, h)) return 0;
    VkCommandBuffer cb = ex->cb;
    if (!M.ever_written)
        img_barrier(cb, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                    VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                    VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    else
        img_barrier(cb, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                    VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, M.pipe);
    VkDescriptorImageInfo ii[2] = {
        {M.near_samp, depth_view, VK_IMAGE_LAYOUT_GENERAL},
        {VK_NULL_HANDLE, M.view, VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet wr[2] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii[0]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &ii[1]}};
    rec_push(M.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, M.lay, 0, 2, wr);
    float pc[48];
    memset(pc, 0, sizeof pc);
    pc[0] = (float)w, pc[1] = (float)h, pc[2] = cam->zfar, pc[3] = cam->prev_valid ? 1.0f : 0.0f;
    pc[4] = cam->px, pc[5] = cam->py;
    memcpy(&pc[8], cam->vp, 16 * sizeof(float));
    memcpy(&pc[24], cam->prev_vp, 16 * sizeof(float));
    pc[40] = cam->cam_world[0], pc[41] = cam->cam_world[1], pc[42] = cam->cam_world[2];
    pc[44] = cam->prev_cam_world[0], pc[45] = cam->prev_cam_world[1], pc[46] = cam->prev_cam_world[2];
    vkCmdPushConstants(cb, M.lay, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
    vkCmdDispatch(cb, (w + 7u) / 8u, (h + 7u) / 8u, 1);
    // Leave it sampleable by the trace/denoise pass this frame.
    img_barrier(cb, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    M.ever_written = 1;
    M.frames++;
    ex->recorded += 3;
    if (!M.logged) {
        M.logged = 1;
        rt_log("vk_rt_mv: first frame written %ux%u, prev_valid=%d", w, h, cam->prev_valid);
    }
    return 1;
}

void vk_rt_mv_release(VkCtx *c) {
    if (!c || !M.tried) return;
    free_img(c);
    if (M.pipe) vkDestroyPipeline(c->device, M.pipe, NULL);
    if (M.lay) vkDestroyPipelineLayout(c->device, M.lay, NULL);
    if (M.dsl) vkDestroyDescriptorSetLayout(c->device, M.dsl, NULL);
    if (M.near_samp) vkDestroySampler(c->device, M.near_samp, NULL);
    memset(&M, 0, sizeof M);
}
