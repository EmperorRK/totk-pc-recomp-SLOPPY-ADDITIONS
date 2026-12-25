#include "frame_ring.h"
#include "host.h"
#include "present_pixels.h"
#include <stdlib.h>
#include <string.h>

static VkDeviceSize slot_bytes(const FrameRing *r) { return (VkDeviceSize)r->max_w * r->max_h * 4; }

static int refused(FrameRing *r, const char *what) {
    r->off = 1;
    rt_log("gfx: %s off: no memory for its %s (%ux%u, %u pictures)", r->name, what, r->max_w, r->max_h, r->slots);
    return 0;
}

static int make_buffer(FrameRing *r) {
    const VkBufferCreateInfo want = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = slot_bytes(r) * r->slots,
                                     .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    const VmaAllocationCreateInfo where = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                           .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT};
    VmaAllocationInfo got = {0};
    if (vmaCreateBuffer(vk_ctx()->vma, &want, &where, &r->buf, &r->buf_mem, &got) != VK_SUCCESS) r->buf = VK_NULL_HANDLE;
    else if (!got.pMappedData) vmaDestroyBuffer(vk_ctx()->vma, r->buf, r->buf_mem), r->buf = VK_NULL_HANDLE;
    if (!r->buf) return 0;
    __atomic_store_n(&r->pixels, (uint8_t *)got.pMappedData, __ATOMIC_RELEASE);
    return 1;
}

static int make_image(FrameRing *r, VkFormat format) {
    const VkImageCreateInfo want = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = format,
                                    .extent = {r->max_w, r->max_h, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
                                    .tiling = VK_IMAGE_TILING_OPTIMAL,
                                    .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT};
    const VmaAllocationCreateInfo where = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(vk_ctx()->vma, &want, &where, &r->img, &r->img_mem, NULL) != VK_SUCCESS) r->img = VK_NULL_HANDLE;
    r->format = format;
    return r->img != VK_NULL_HANDLE;
}

// Pictures keep the screen's own format, so their bytes are the ones on screen and the reader converts them as a
// screenshot is converted. Only when the GPU cannot blit into that format do they become plain RGBA8.
static VkFormat picture_format(VkFormat screen) {
    if (!present_pixels_known(screen)) return VK_FORMAT_R8G8B8A8_UNORM;
    VkFormatProperties can;
    vkGetPhysicalDeviceFormatProperties(vk_ctx()->phys, screen, &can);
    const VkFormatFeatureFlags need = VK_FORMAT_FEATURE_BLIT_DST_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT;
    return (can.optimalTilingFeatures & need) == need ? screen : VK_FORMAT_R8G8B8A8_UNORM;
}

int frame_ring_ready(FrameRing *r, VkFormat screen) {
    if (r->off || !r->slots) return 0;
    if (!r->slot && !(r->slot = calloc(r->slots, sizeof *r->slot))) return refused(r, "list");
    if (!r->buf && !make_buffer(r)) return refused(r, "pictures");
    const VkFormat format = picture_format(screen);
    if (r->img && r->format != format) {   // the swapchain was rebuilt, for which the queue went idle
        vmaDestroyImage(vk_ctx()->vma, r->img, r->img_mem);
        r->img = VK_NULL_HANDLE;
    }
    return r->img || make_image(r, format) || refused(r, "scaling");
}

void frame_ring_record(FrameRing *r, VkCommandBuffer cb, ImgState *src, const int from[4], int w, int h, int hdr, uint64_t key,
                       uint64_t frame, unsigned fence) {
    const unsigned at = (unsigned)(key % r->slots);
    struct RingSlot *s = &r->slot[at];
    // Empty before anything of the new picture is there: a reader still copying the old one sees it and drops its copy
    __atomic_store_n(&s->holds, 0, __ATOMIC_SEQ_CST);
    s->writing = r->in_fence[fence] = key;
    s->pic = (RingPicture){w, h, hdr, r->format, kern_now_ns(), frame};

    ImgState small = {r->img, VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_TRANSFER_BIT, 0};
    img_read_by_copy(cb, src);
    img_write_by_copy(cb, &small);
    const VkImageSubresourceLayers color = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    const VkImageBlit scale = {.srcSubresource = color, .dstSubresource = color,
                               .srcOffsets = {{from[0], from[1], 0}, {from[0] + from[2], from[1] + from[3], 1}},
                               .dstOffsets = {{0, 0, 0}, {w, h, 1}}};
    vkCmdBlitImage(cb, src->img, src->layout, small.img, small.layout, 1, &scale, VK_FILTER_LINEAR);
    img_read_by_copy(cb, &small);
    const VkBufferImageCopy out = {.bufferOffset = slot_bytes(r) * at, .imageSubresource = color,
                                   .imageExtent = {(uint32_t)w, (uint32_t)h, 1}};
    vkCmdCopyImageToBuffer(cb, small.img, small.layout, r->buf, 1, &out);
    const VkMemoryBarrier2 to_cpu = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                     .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT, .dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT,
                                     .dstAccessMask = VK_ACCESS_2_HOST_READ_BIT};
    vkCmdPipelineBarrier2(cb, &(VkDependencyInfo){.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &to_cpu});
}

void frame_ring_finished(FrameRing *r, unsigned fence) {
    const uint64_t key = r->in_fence[fence];
    if (!key) return;
    r->in_fence[fence] = 0;
    struct RingSlot *s = &r->slot[key % r->slots];
    if (s->writing != key) return;   // a later submission already writes over it
    s->writing = 0;
    __atomic_store_n(&s->holds, key, __ATOMIC_RELEASE);
    __atomic_store_n(&r->newest, key, __ATOMIC_RELEASE);
}

uint64_t frame_ring_newest(const FrameRing *r) { return __atomic_load_n(&r->newest, __ATOMIC_ACQUIRE); }

int frame_ring_read(FrameRing *r, uint64_t key, uint8_t *rgba, RingPicture *pic) {
    int there = 0;
    plat_mutex_lock(&r->reading);
    const uint8_t *pixels = __atomic_load_n(&r->pixels, __ATOMIC_ACQUIRE);
    if (key && pixels) {
        const unsigned at = (unsigned)(key % r->slots);
        struct RingSlot *s = &r->slot[at];
        if (__atomic_load_n(&s->holds, __ATOMIC_ACQUIRE) == key) {
            *pic = s->pic;
            vmaInvalidateAllocation(vk_ctx()->vma, r->buf_mem, slot_bytes(r) * at, slot_bytes(r));
            memcpy(rgba, pixels + slot_bytes(r) * at, (size_t)pic->w * (size_t)pic->h * 4);
            __atomic_thread_fence(__ATOMIC_ACQUIRE);
            there = __atomic_load_n(&s->holds, __ATOMIC_RELAXED) == key;
        }
    }
    plat_mutex_unlock(&r->reading);
    if (there) present_pixels_to_srgb(rgba, rgba, (size_t)pic->w * (size_t)pic->h, pic->format, pic->hdr, 1);
    return there;
}

void frame_ring_free(FrameRing *r) {
    VkCtx *c = vk_ctx();
    plat_mutex_lock(&r->reading);
    if (r->img && c) vmaDestroyImage(c->vma, r->img, r->img_mem);
    if (r->buf && c) vmaDestroyBuffer(c->vma, r->buf, r->buf_mem);
    r->img = VK_NULL_HANDLE, r->buf = VK_NULL_HANDLE, r->pixels = NULL;
    if (r->slot) memset(r->slot, 0, sizeof *r->slot * r->slots);
    plat_mutex_unlock(&r->reading);
}
