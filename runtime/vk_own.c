// Pipelines and barriers of our own passes (vk_own.h).
#include "vk_own.h"

int own_layout(OwnLayout *l, VkShaderStageFlags stage, uint32_t params, uint32_t args, const VkDescriptorType *type) {
    const VkDevice dev = vk_ctx()->device;
    OwnLayout o = {.stage = stage, .params = params, .args = args};
    *l = (OwnLayout){0};
    o.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(dev, "vkCmdPushDescriptorSetKHR");
    if (!o.push) return 0;
    VkDescriptorSetLayoutBinding b[OWN_ARGS];
    for (uint32_t i = 0; i < args; i++) o.type[i] = type[i], b[i] = (VkDescriptorSetLayoutBinding){i, type[i], 1, stage, NULL};
    const VkDescriptorSetLayoutCreateInfo si = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                                .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                                .bindingCount = args, .pBindings = b};
    if (vkCreateDescriptorSetLayout(dev, &si, NULL, &o.sets) != VK_SUCCESS) return 0;
    const VkPushConstantRange range = {stage, 0, params};
    const VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                           .pSetLayouts = &o.sets, .pushConstantRangeCount = 1, .pPushConstantRanges = &range};
    if (vkCreatePipelineLayout(dev, &li, NULL, &o.layout) != VK_SUCCESS) return vkDestroyDescriptorSetLayout(dev, o.sets, NULL), 0;
    *l = o;
    return 1;
}

void own_layout_free(OwnLayout *l) {
    if (l->layout) vkDestroyPipelineLayout(vk_ctx()->device, l->layout, NULL), vkDestroyDescriptorSetLayout(vk_ctx()->device, l->sets, NULL);
    *l = (OwnLayout){0};
}

VkShaderModule own_module(const uint32_t *code, size_t size) {
    const VkShaderModuleCreateInfo mi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = size, .pCode = code};
    VkShaderModule m;
    return vkCreateShaderModule(vk_ctx()->device, &mi, NULL, &m) == VK_SUCCESS ? m : VK_NULL_HANDLE;
}

VkPipeline own_compute(const OwnLayout *l, const uint32_t *code, size_t size) {
    const VkDevice dev = vk_ctx()->device;
    const VkShaderModule m = own_module(code, size);
    if (!m) return VK_NULL_HANDLE;
    const VkComputePipelineCreateInfo ci = {
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .layout = l->layout,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"}};
    VkPipeline p;
    const VkResult r = vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &ci, NULL, &p);
    vkDestroyShaderModule(dev, m, NULL);
    return r == VK_SUCCESS ? p : VK_NULL_HANDLE;
}

void own_bind(VkCommandBuffer cb, const OwnLayout *l, VkPipeline p, const OwnArg *arg, const void *params) {
    const VkPipelineBindPoint at = l->stage == VK_SHADER_STAGE_COMPUTE_BIT ? VK_PIPELINE_BIND_POINT_COMPUTE : VK_PIPELINE_BIND_POINT_GRAPHICS;
    VkWriteDescriptorSet w[OWN_ARGS];
    for (uint32_t i = 0; i < l->args; i++) {
        w[i] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = i, .descriptorCount = 1, .descriptorType = l->type[i]};
        if (l->type[i] == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER) w[i].pBufferInfo = &arg[i].buffer;
        else w[i].pImageInfo = &arg[i].image;
    }
    vkCmdBindPipeline(cb, at, p);
    rec_push(l->push, cb, at, l->layout, 0, l->args, w);
    vkCmdPushConstants(cb, l->layout, l->stage, 0, l->params, params);
}

void own_barrier(VkCommandBuffer cb, VkPipelineStageFlags2 from, VkAccessFlags2 did, VkPipelineStageFlags2 to, VkAccessFlags2 will) {
    const VkMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = from, .srcAccessMask = did, .dstStageMask = to, .dstAccessMask = will};
    const VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &d);
}

void own_image_barrier(VkCommandBuffer cb, VkImage img, VkImageLayout was, VkImageLayout is, VkPipelineStageFlags2 from,
                       VkAccessFlags2 did, VkPipelineStageFlags2 to, VkAccessFlags2 will) {
    const VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, .srcStageMask = from, .srcAccessMask = did,
                                     .dstStageMask = to, .dstAccessMask = will, .oldLayout = was, .newLayout = is,
                                     .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                     .image = img, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    const VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &d);
}
