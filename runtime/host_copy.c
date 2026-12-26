#include "host_copy.h"
#include "gfx.h"
#include "host.h"
#include "outfit_card.h"
#include "present_pixels.h"
#include "screenshot.h"
#include <stdlib.h>
#include <string.h>

static const VkImageSubresourceLayers color = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};

int host_copy_room(HostCopy *c, int w, int h, VkFormat format, int hdr) {
    const VkDeviceSize bytes = (VkDeviceSize)w * (VkDeviceSize)h * 4;
    if (c->buf && c->bytes != bytes) host_copy_free(c);
    if (!c->buf) {
        const VkBufferCreateInfo want = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = bytes, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
        const VmaAllocationCreateInfo where = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                               .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT};
        VmaAllocationInfo got = {0};
        if (vmaCreateBuffer(vk_ctx()->vma, &want, &where, &c->buf, &c->buf_mem, &got) != VK_SUCCESS) c->buf = VK_NULL_HANDLE;
        c->pixels = c->buf ? got.pMappedData : NULL, c->bytes = bytes;
        if (!c->pixels) { host_copy_free(c); return 0; }
    }
    c->w = w, c->h = h, c->format = format, c->hdr = hdr;
    return 1;
}

void host_copy_image(HostCopy *c, VkCommandBuffer cb, ImgState *src) {
    img_read_by_copy(cb, src);
    const VkBufferImageCopy all = {.imageSubresource = color, .imageExtent = {(uint32_t)c->w, (uint32_t)c->h, 1}};
    vkCmdCopyImageToBuffer(cb, src->img, src->layout, c->buf, 1, &all);
    img_copied_to_host(cb);
}

static int make_image(HostCopy *c) {
    VkFormatProperties can;
    vkGetPhysicalDeviceFormatProperties(vk_ctx()->phys, c->format, &can);
    const VkFormatFeatureFlags need = VK_FORMAT_FEATURE_BLIT_DST_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT;
    if ((can.optimalTilingFeatures & need) != need) return 0;
    const VkImageCreateInfo want = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = c->format,
                                    .extent = {(uint32_t)c->w, (uint32_t)c->h, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
                                    .tiling = VK_IMAGE_TILING_OPTIMAL,
                                    .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT};
    const VmaAllocationCreateInfo where = {.usage = VMA_MEMORY_USAGE_AUTO};
    if (vmaCreateImage(vk_ctx()->vma, &want, &where, &c->img, &c->img_mem, NULL) != VK_SUCCESS) c->img = VK_NULL_HANDLE;
    return c->img != VK_NULL_HANDLE;
}

int host_copy_picture(HostCopy *c, VkCommandBuffer cb, ImgState *src, const int from[4]) {
    if (!make_image(c)) return 0;
    ImgState mine = {c->img, VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_TRANSFER_BIT, 0};
    img_to(cb, src, src->layout, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    img_write_by_copy(cb, &mine);
    const VkImageBlit convert = {.srcSubresource = color, .dstSubresource = color,
                                 .srcOffsets = {{from[0], from[1], 0}, {from[0] + from[2], from[1] + from[3], 1}},
                                 .dstOffsets = {{0, 0, 0}, {c->w, c->h, 1}}};
    vkCmdBlitImage(cb, src->img, src->layout, mine.img, mine.layout, 1, &convert, VK_FILTER_NEAREST);
    host_copy_image(c, cb, &mine);
    return 1;
}

void host_copy_arrived(HostCopy *c) { vmaInvalidateAllocation(vk_ctx()->vma, c->buf_mem, 0, VK_WHOLE_SIZE); }

uint8_t *host_copy_rgba(const HostCopy *c, const int cut[4], int fast) {
    const size_t w = (size_t)cut[2], h = (size_t)cut[3];
    uint8_t *out = malloc(w * h * 4);
    for (size_t y = 0; out && y < h; y++) {
        const size_t first = ((size_t)cut[1] + y) * (size_t)c->w + (size_t)cut[0];
        present_pixels_to_srgb(c->pixels + first * 4, out + y * w * 4, w, c->format, c->hdr, fast);
    }
    return out;
}

int host_copy_save(const HostCopy *c, const char *path, const int picture[4]) {
    int cut[4] = {0, 0, c->w, c->h}, part[4];
    const int card = picture && screenshot_card();
    // Counted from the picture, so black bars beside it are never taken for a part of it
    if (picture && (card ? outfit_card_rect(picture[2], picture[3], part) : screenshot_crop(picture[2], picture[3], part)))
        cut[0] = picture[0] + part[0], cut[1] = picture[1] + part[1], cut[2] = part[2], cut[3] = part[3];
    uint8_t *px = host_copy_rgba(c, cut, 0);
    if (!px) return 0;
    const int ok = card ? outfit_card_write(path, px, cut[2], cut[3]) : rt_write_png_try(path, px, (uint32_t)cut[2], (uint32_t)cut[3]);
    free(px);
    if (ok) rt_log("gfx: shot %s (%dx%d)", path, cut[2], cut[3]);
    return ok;
}

void host_copy_free(HostCopy *c) {
    VkCtx *vk = vk_ctx();
    if (vk && c->img) vmaDestroyImage(vk->vma, c->img, c->img_mem);
    if (vk && c->buf) vmaDestroyBuffer(vk->vma, c->buf, c->buf_mem);
    *c = (HostCopy){0};
}
