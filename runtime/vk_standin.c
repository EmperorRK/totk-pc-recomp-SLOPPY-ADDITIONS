// Images drawn into in place of what the game named: see vk_standin.h.
#include "vk_standin.h"

#include <stdlib.h>

#include "host.h"
#include "platform/platform.h"
#include "vk_exec.h"

static VkResult make_image(VkFormat format, uint32_t w, uint32_t h, uint32_t layers, uint32_t samples, VkImageUsageFlags more,
                           VkImage *image, VmaAllocation *memory, VmaAllocationInfo *info) {
    VkImageCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = format,
                            .extent = {w, h, 1}, .mipLevels = 1, .arrayLayers = layers, .samples = (VkSampleCountFlagBits)samples,
                            .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | more};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    return vmaCreateImage(vk_ctx()->vma, &ci, &ai, image, memory, info);
}

static VkResult make_view(VkImage image, VkFormat format, uint32_t first, uint32_t n, VkImageView *view) {
    VkImageViewCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = image, .format = format,
                                .viewType = n > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, first, n}};
    return vkCreateImageView(vk_ctx()->device, &ci, NULL, view);
}

#define EVERYTHING VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT
#define ANY_ACCESS (VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT)

static void to_general(VkCommandBuffer cb, VkImage image, uint32_t layers) {
    VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, .dstStageMask = EVERYTHING,
                               .dstAccessMask = ANY_ACCESS, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                               .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .image = image, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, layers}};
    vkCmdPipelineBarrier2(cb, &(VkDependencyInfo){.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1,
                                                  .pImageMemoryBarriers = &b});
}

// A copy behind everything before it and in front of everything after it.
static int ordered_copy(VkCommandBuffer cb, VkImage from, VkImage to, const VkImageCopy *what) {
    VkMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = EVERYTHING,
                          .srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT, .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
                          .dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &d);
    vkCmdCopyImage(cb, from, VK_IMAGE_LAYOUT_GENERAL, to, VK_IMAGE_LAYOUT_GENERAL, 1, what);
    b.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT, b.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    b.dstStageMask = EVERYTHING, b.dstAccessMask = ANY_ACCESS;
    vkCmdPipelineBarrier2(cb, &d);
    return 3;
}

// ---- compressed textures

typedef struct View { struct View *next; uint32_t first, n; VkImageView view; } View;
typedef struct {
    VkImage of, image;
    VmaAllocation memory;
    VkFormat format;
    uint32_t level, w, h;   // w, h: blocks
    int volume;             // of a 3D texture: a slice is a depth of it, else a layer
    View *views;            // made as they are asked for
} Block;
// One for each level drawn: the volumes at the logo and pictures of the map, some dozens.
#define BLOCKS 128
static Block block[BLOCKS];
static int blocks;
static PlatMutex lock = PLAT_MUTEX_INIT;   // held for the table only: tex_drop comes here with the texture lock

static uint32_t at_level(uint32_t size, uint32_t level) { return size >> level ? size >> level : 1; }

static Block *find(VkImage of, uint32_t level, VkFormat format) {
    for (int i = 0; i < blocks; i++)
        if (block[i].of == of && block[i].level == level && block[i].format == format) return &block[i];
    return NULL;
}

static VkImageView view_of(Block *b, uint32_t first, uint32_t n) {
    for (const View *v = b->views; v; v = v->next)
        if (v->first == first && v->n == n) return v->view;
    View *v = malloc(sizeof *v);
    if (!v) rt_fatal("vk: out of memory (stand-in)");
    *v = (View){b->views, first, n, VK_NULL_HANDLE};
    if (make_view(b->image, b->format, first, n, &v->view) != VK_SUCCESS)
        rt_fatal("vk: no view of slices %u to %u of a %ux%u stand-in (format %d)", first, first + n - 1, b->w, b->h, (int)b->format);
    b->views = v;
    return v->view;
}

static void drop(Block *b) {   // once the GPU is done with it
    for (View *v = b->views, *next; v; v = next) next = v->next, vk_defer_view(v->view), free(v);
    vk_defer_image(b->image, b->memory);
}

// The same place on both sides: the texture's side counts texels in a copy from it and the stand-in's in a copy to it.
static VkImageSubresourceLayers layers_of(const Block *b, int texture, uint32_t first, uint32_t n) {
    int depth = texture && b->volume;
    return (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, texture ? b->level : 0, depth ? 0 : first, depth ? 1 : n};
}

static int make(const VkTexImage *img, uint32_t level, VkFormat format, Block *b) {
    uint32_t w = at_level(img->width, level), h = at_level(img->height, level);
    *b = (Block){.of = img->image, .format = format, .level = level, .w = (w + 3) / 4, .h = (h + 3) / 4,
                 .volume = img->type == VK_IMAGE_TYPE_3D};
    uint32_t slices = b->volume ? at_level(img->depth, level) : img->layers ? img->layers : 1;
    if (make_image(format, b->w, b->h, slices, 1, VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &b->image,
                   &b->memory, NULL) != VK_SUCCESS)
        return 0;
    VkCommandBuffer cb = vk_upload_begin();
    to_general(cb, b->image, slices);
    ordered_copy(cb, b->of, b->image, &(VkImageCopy){.srcSubresource = layers_of(b, 1, 0, slices),
                                                     .dstSubresource = layers_of(b, 0, 0, slices),
                                                     .extent = {w, h, b->volume ? slices : 1}});
    vk_upload_end();
    rt_log("vk: draws into level %u of a compressed %ux%u texture (%u %s) go to a %ux%u stand-in (format %d)", level, img->width,
           img->height, slices, b->volume ? "deep" : "layers", b->w, b->h, (int)format);
    return 1;
}

int standin_for(const VkTexImage *img, uint32_t level, VkFormat format, uint32_t first, uint32_t n, StandIn *out) {
    static int32_t said;
    if (img->gone) return 0;   // dropped since it was looked up: nobody would drop the stand-in
    Block made = {0};
    plat_mutex_lock(&lock);
    Block *b = find(img->image, level, format);
    if (!b && blocks < BLOCKS) {
        plat_mutex_unlock(&lock);
        int ok = make(img, level, format, &made);
        plat_mutex_lock(&lock);
        b = find(img->image, level, format);   // another thread may have been first, or have taken the last place
        if (!b && ok && blocks < BLOCKS) b = &block[blocks++], *b = made, made.image = VK_NULL_HANDLE;
    }
    if (b) *out = (StandIn){b->image, view_of(b, first, n), b->w, b->h};
    plat_mutex_unlock(&lock);
    if (made.image) drop(&made);
    if (!b && !plat_xchg32(&said, 1))
        rt_log("vk: no stand-in for a compressed %ux%u texture (%d of %d in use): draws into it are left out", img->width,
               img->height, blocks, BLOCKS);
    return b != NULL;
}

int standin_return(VkCommandBuffer cb, VkImage image, uint32_t first, uint32_t n) {
    plat_mutex_lock(&lock);
    int i = 0, commands = 0;
    while (i < blocks && block[i].image != image) i++;
    if (i < blocks) {
        const Block *b = &block[i];
        VkImageCopy c = {.srcSubresource = layers_of(b, 0, first, n), .dstSubresource = layers_of(b, 1, first, n),
                         .dstOffset = {0, 0, b->volume ? (int32_t)first : 0}, .extent = {b->w, b->h, b->volume ? n : 1}};
        commands = ordered_copy(cb, image, b->of, &c);
    }
    plat_mutex_unlock(&lock);
    return commands;
}

void vk_exec_bc_gone(VkImage image) {
    plat_mutex_lock(&lock);
    for (int i = blocks; i-- > 0;)
        if (block[i].of == image) drop(&block[i]), block[i] = block[--blocks];
    plat_mutex_unlock(&lock);
}

// ---- empty slots

// One image serves every pass it covers with the same samples, so the game needs one or two for each size of its scene.
#define EMPTIES 24
typedef struct { uint32_t w, h, layers, samples; VkImage image; VmaAllocation memory; VkImageView view; } Empty;
static Empty empty[EMPTIES];
static int empties;
static PlatMutex empty_lock = PLAT_MUTEX_INIT;

static VkImageView make_empty(uint32_t w, uint32_t h, uint32_t layers, uint32_t samples) {
    static int said;
    Empty e = {.w = w, .h = h, .layers = layers, .samples = samples};
    VmaAllocationInfo info = {0};
    if (empties < EMPTIES && make_image(VK_EXEC_NULL_ATTACH_FMT, w, h, layers, samples, 0, &e.image, &e.memory, &info) == VK_SUCCESS) {
        if (make_view(e.image, VK_EXEC_NULL_ATTACH_FMT, 0, layers, &e.view) == VK_SUCCESS) {
            to_general(vk_upload_begin(), e.image, layers);
            vk_upload_end();
            empty[empties++] = e;
            rt_log("vk: image for empty colour slots: %ux%u, %u layers, %u samples, %.2f MiB (%d of %d)", w, h, layers, samples,
                   (double)info.size / (1 << 20), empties, EMPTIES);
            return e.view;
        }
        vmaDestroyImage(vk_ctx()->vma, e.image, e.memory);
    }
    if (!said++)
        rt_log("vk: no image for the empty colour slots of a %ux%u pass (%d of %d in use): they stay empty, and on AMD the output of "
               "slot 1 may be lost", w, h, empties, EMPTIES);
    return VK_NULL_HANDLE;
}

VkImageView standin_empty(uint32_t w, uint32_t h, uint32_t layers, uint32_t samples) {
    VkImageView view = VK_NULL_HANDLE;
    plat_mutex_lock(&empty_lock);
    for (int i = 0; i < empties && !view; i++)
        if (empty[i].w >= w && empty[i].h >= h && empty[i].layers >= layers && empty[i].samples == samples) view = empty[i].view;
    if (!view) view = make_empty(w, h, layers, samples);
    plat_mutex_unlock(&empty_lock);
    return view;
}

void vk_exec_null_attach_release(void) {
    plat_mutex_lock(&empty_lock);
    while (empties > 0) {
        const Empty *e = &empty[--empties];
        vkDestroyImageView(vk_ctx()->device, e->view, NULL);
        vmaDestroyImage(vk_ctx()->vma, e->image, e->memory);
    }
    plat_mutex_unlock(&empty_lock);
}
