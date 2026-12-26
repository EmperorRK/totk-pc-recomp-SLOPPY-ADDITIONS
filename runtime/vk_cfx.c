// The shared parts of the port's small compute effects. See vk_cfx.h.
#include "vk_cfx.h"

#include <string.h>

#include "host.h"
#include "platform/platform.h"

static struct {
    PlatMutex lock;
    int tried, ok;
    PFN_vkCmdPushDescriptorSetKHR push;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    VkSampler samp;
} X = {.lock = PLAT_MUTEX_INIT};

enum { B_BUF = VK_CFX_SRC + VK_CFX_DST, BINDINGS };

void vk_cfx_lock(void) { plat_mutex_lock(&X.lock); }
void vk_cfx_unlock(void) { plat_mutex_unlock(&X.lock); }

static VkDescriptorType type_of(uint32_t b) {
    return b < VK_CFX_SRC ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER
         : b < B_BUF      ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                          : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
}

static int init(VkCtx *c) {
    if (X.tried) return X.ok;
    X.tried = 1;
    X.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    VkDescriptorSetLayoutBinding b[BINDINGS];
    for (uint32_t i = 0; i < BINDINGS; i++)
        b[i] = (VkDescriptorSetLayoutBinding){.binding = i, .descriptorCount = 1, .descriptorType = type_of(i),
                                              .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT};
    VkDescriptorSetLayoutCreateInfo di = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                          .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                          .bindingCount = BINDINGS, .pBindings = b};
    VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, VK_CFX_PC};
    VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                     .pSetLayouts = &X.dsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    VkSamplerCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_LINEAR,
                              .minFilter = VK_FILTER_LINEAR, .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
    if (!X.push || vkCreateDescriptorSetLayout(c->device, &di, NULL, &X.dsl) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &li, NULL, &X.layout) != VK_SUCCESS ||
        vkCreateSampler(c->device, &si, NULL, &X.samp) != VK_SUCCESS) {
        rt_log("vk: the compute effects' layout could not be created: sharpening, watercolor, depth effects, adaptive "
               "exposure and TAA stay off");
        return 0;
    }
    return X.ok = 1;
}

VkPipeline vk_cfx_pipe(VkCfxPipe *p, const uint32_t *code, size_t bytes, const char *name) {
    if (p->tried) return p->pipe;
    p->tried = 1;
    VkCtx *c = vk_ctx();
    if (!init(c)) return VK_NULL_HANDLE;
    VkShaderModuleCreateInfo mi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = bytes, .pCode = code};
    VkShaderModule m = VK_NULL_HANDLE;
    VkResult r = vkCreateShaderModule(c->device, &mi, NULL, &m);
    if (r == VK_SUCCESS) {
        VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                          .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                    .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"},
                                          .layout = X.layout};
        r = vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &ci, NULL, &p->pipe);
        vkDestroyShaderModule(c->device, m, NULL);
    }
    if (r != VK_SUCCESS) {
        p->pipe = VK_NULL_HANDLE;
        rt_log("vk: %s off: its pipeline could not be created (%d)", name, (int)r);
    }
    return p->pipe;
}

int vk_cfx_image(VkCfxImg *i, uint32_t w, uint32_t h, VkFormat fmt, int *fresh) {
    if (fresh) *fresh = 0;
    if (i->img && i->w == w && i->h == h && i->fmt == fmt) return 1;
    // A submitted command buffer may still use the old one, and the dynamic resolution changes the size in play:
    // waiting for the GPU there would be a hitch
    if (i->view) vk_defer_view(i->view);
    if (i->img) vk_defer_image(i->img, i->mem);
    const uint8_t attachment = i->attachment;
    *i = (VkCfxImg){.attachment = attachment};
    VkCtx *c = vk_ctx();
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = fmt,
                            .extent = {w, h, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
                            .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                     VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                     (attachment ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT : 0)};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    VkImage img = VK_NULL_HANDLE;
    VmaAllocation mem = NULL;
    if (vmaCreateImage(c->vma, &ii, &ai, &img, &mem, NULL) != VK_SUCCESS) return 0;
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img,
                                .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = fmt,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkImageView view = VK_NULL_HANDLE;
    if (vkCreateImageView(c->device, &vi, NULL, &view) != VK_SUCCESS) return vmaDestroyImage(c->vma, img, mem), 0;
    VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                               .srcStageMask = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
                               .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                               .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                               .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = img,
                               .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1,
                           .pImageMemoryBarriers = &b};
    vkCmdPipelineBarrier2(vk_upload_begin(), &di);
    vk_upload_end();
    *i = (VkCfxImg){img, mem, view, w, h, fmt, attachment};
    if (fresh) *fresh = 1;
    return 1;
}

void vk_cfx_run(VkCommandBuffer cb, VkPipeline p, const VkCfxArgs *a, uint32_t groups_x, uint32_t groups_y) {
    VkDescriptorImageInfo im[B_BUF];
    VkDescriptorBufferInfo bi = {a->buf, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet wr[BINDINGS];
    uint32_t n = 0;
    for (uint32_t i = 0; i < BINDINGS; i++) {
        VkImageView v = i < VK_CFX_SRC ? a->src[i] : i < B_BUF ? a->dst[i - VK_CFX_SRC] : VK_NULL_HANDLE;
        if (i == B_BUF ? !a->buf : !v) continue;
        if (i < B_BUF)
            im[i] = (VkDescriptorImageInfo){i < VK_CFX_SRC ? X.samp : VK_NULL_HANDLE, v, VK_IMAGE_LAYOUT_GENERAL};
        wr[n++] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = i,
                                         .descriptorCount = 1, .descriptorType = type_of(i),
                                         .pImageInfo = i < B_BUF ? &im[i] : NULL,
                                         .pBufferInfo = i == B_BUF ? &bi : NULL};
    }
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p);
    rec_push(X.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, X.layout, 0, n, wr);
    vkCmdPushConstants(cb, X.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, a->pc_bytes, a->pc);
    vkCmdDispatch(cb, groups_x, groups_y, 1);
}

void vk_cfx_barrier(VkCommandBuffer cb) {
    VkMemoryBarrier2 m = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                          .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                          .srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT,
                          .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                          .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT};
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &m};
    vkCmdPipelineBarrier2(cb, &di);
}

void vk_cfx_copy(VkCommandBuffer cb, const VkCfxImg *from, VkImage to, uint32_t level, uint32_t layer) {
    // a blit, as it converts between the formats (RGBA16F into the game's B10G11R11)
    VkOffset3D end = {(int32_t)from->w, (int32_t)from->h, 1};
    VkImageBlit b = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .srcOffsets = {{0, 0, 0}, end},
                     .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, layer, 1}, .dstOffsets = {{0, 0, 0}, end}};
    vk_cfx_barrier(cb);
    vkCmdBlitImage(cb, from->img, VK_IMAGE_LAYOUT_GENERAL, to, VK_IMAGE_LAYOUT_GENERAL, 1, &b, VK_FILTER_NEAREST);
    vk_cfx_barrier(cb);
}

void vk_cfx_pipe_free(VkCfxPipe *p) {
    if (p->pipe) vkDestroyPipeline(vk_ctx()->device, p->pipe, NULL);
    *p = (VkCfxPipe){0};
}

void vk_cfx_image_free(VkCfxImg *i) {
    if (i->view) vkDestroyImageView(vk_ctx()->device, i->view, NULL);
    if (i->img) vmaDestroyImage(vk_ctx()->vma, i->img, i->mem);
    *i = (VkCfxImg){0};
}

void vk_cfx_release(void) {
    VkCtx *c = vk_ctx();
    if (!c || !X.tried) return;
    if (X.samp) vkDestroySampler(c->device, X.samp, NULL);
    if (X.layout) vkDestroyPipelineLayout(c->device, X.layout, NULL);
    if (X.dsl) vkDestroyDescriptorSetLayout(c->device, X.dsl, NULL);
    X.samp = VK_NULL_HANDLE, X.layout = VK_NULL_HANDLE, X.dsl = VK_NULL_HANDLE;
    X.tried = X.ok = 0;
}
