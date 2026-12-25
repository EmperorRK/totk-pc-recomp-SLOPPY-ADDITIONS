// The layout and last access of a colour image while one command buffer works on it. Each step asks for what it needs
// (img_to) and leaves the state for the next step, so steps can be left out or reordered without wrong barriers.
#pragma once
#include "vk.h"

typedef struct {
    VkImage img;
    VkImageLayout layout;
    VkPipelineStageFlags2 stage;   // of the last use
    VkAccessFlags2 write;          // what that use wrote with; 0: it only read
} ImgState;

#define IMG_WRITES (VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT)

// s->layout UNDEFINED: the old content is dropped. Nothing is recorded for a read after a read in the same layout and
// stage.
static inline void img_to(VkCommandBuffer cb, ImgState *s, VkImageLayout layout, VkPipelineStageFlags2 stage, VkAccessFlags2 access) {
    if (s->layout != layout || s->write || (access & IMG_WRITES) || s->stage != stage) {
        const VkImageMemoryBarrier2 b = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, .srcStageMask = s->stage, .srcAccessMask = s->write,
            .dstStageMask = stage, .dstAccessMask = access, .oldLayout = s->layout, .newLayout = layout,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = s->img,
            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        vkCmdPipelineBarrier2(cb, &(VkDependencyInfo){.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &b});
    }
    s->layout = layout, s->stage = stage, s->write = access & IMG_WRITES;
}

static inline void img_read_by_copy(VkCommandBuffer cb, ImgState *s) {
    img_to(cb, s, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
}
static inline void img_write_by_copy(VkCommandBuffer cb, ImgState *s) {
    img_to(cb, s, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
}

// After copies into a buffer: the CPU sees them once the submission's fence has signalled.
static inline void img_copied_to_host(VkCommandBuffer cb) {
    const VkMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT, .dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT,
                                .dstAccessMask = VK_ACCESS_2_HOST_READ_BIT};
    vkCmdPipelineBarrier2(cb, &(VkDependencyInfo){.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &b});
}
