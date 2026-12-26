#include "vk_twin.h"
#include <stdlib.h>
#include "host.h"
#include "platform/platform.h"

enum { TWINS = 8, LARGEST = 64 << 20 };

typedef struct { VkFormat colour, depth; uint32_t bytes; const char *name; int compared; } Pair;
static Pair pairs[] = {{VK_FORMAT_R32_SFLOAT, VK_FORMAT_D32_SFLOAT, 4, "R32_SFLOAT", -1},
                       {VK_FORMAT_R16_UNORM, VK_FORMAT_D16_UNORM, 2, "R16_UNORM", -1}};

// Vulkan copies between a colour and a depth image only through a buffer. Each twin has its own, of its size.
typedef struct {
    VkImage image;
    VkBuffer texels;
    VmaAllocation image_mem, texels_mem;
    VkImageView view[2];        // the first layer, all layers
} Body;
typedef struct {
    VkImage of;
    const Pair *pair;
    uint32_t w, h, layers;
    uint64_t filled;            // the dispatch it was last copied for
    Body body;
} Twin;

static PlatMutex lock = PLAT_MUTEX_INIT;    // contexts that record chunks of one submission share the twins
static Twin twins[TWINS];

uint64_t vktw_dispatch(void) {
    static uint64_t last;
    return __atomic_add_fetch(&last, 1, __ATOMIC_RELAXED);
}

// TOTK_DEPTH_TWIN: 0 none, 1 where the driver does not compare, 2 always (to try them on a driver that does)
static const Pair *pair_of(const VkTexImage *img) {
    static int knob = -1;
    if (knob < 0) knob = rt_knob("DEPTH_TWIN", "1");
    if (!knob || img->aspect & VK_IMAGE_ASPECT_DEPTH_BIT || img->samples > 1 || img->depth > 1) return NULL;
    for (Pair *p = pairs; p < pairs + sizeof pairs / sizeof *pairs; p++) {
        if (p->colour != img->format) continue;
        if (p->compared < 0) {
            VkFormatProperties3 more = {.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3};
            VkFormatProperties2 of = {.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2, .pNext = &more};
            vkGetPhysicalDeviceFormatProperties2(vk_ctx()->phys, p->colour, &of);
            p->compared = !!(more.optimalTilingFeatures & VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_DEPTH_COMPARISON_BIT);
            rt_log("vk: %s under a shadow sampler: %s", p->name, p->compared && knob < 2 ? "the driver compares it" : "compute shaders get a depth twin");
        }
        return p->compared && knob < 2 ? NULL : p;
    }
    return NULL;
}

static void destroy(const Body *b) {
    VkCtx *c = vk_ctx();
    for (int i = 0; i < 2; i++)
        if (b->view[i]) vkDestroyImageView(c->device, b->view[i], NULL);
    if (b->image) vmaDestroyImage(c->vma, b->image, b->image_mem);
    if (b->texels) vmaDestroyBuffer(c->vma, b->texels, b->texels_mem);
}

static void destroy_later(void *body) { destroy(body), free(body); }

static int create(Body *b, const Pair *p, uint32_t w, uint32_t h, uint32_t layers) {
    VkCtx *c = vk_ctx();
    const VmaAllocationCreateInfo on_gpu = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    const VkImageCreateInfo image = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = p->depth, .extent = {w, h, 1},
        .mipLevels = 1, .arrayLayers = layers, .samples = VK_SAMPLE_COUNT_1_BIT,
        .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT};
    const VkBufferCreateInfo texels = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = (VkDeviceSize)w * h * layers * p->bytes,
                                       .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT};
    int ok = vmaCreateImage(c->vma, &image, &on_gpu, &b->image, &b->image_mem, NULL) == VK_SUCCESS &&
             vmaCreateBuffer(c->vma, &texels, &on_gpu, &b->texels, &b->texels_mem, NULL) == VK_SUCCESS;
    for (int all = 0; ok && all < 2; all++) {
        const VkImageViewCreateInfo view = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = b->image, .format = p->depth,
            .viewType = all ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D,
            .subresourceRange = {.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT, .levelCount = 1, .layerCount = all ? layers : 1}};
        ok = vkCreateImageView(c->device, &view, NULL, &b->view[all]) == VK_SUCCESS;
    }
    if (!ok) destroy(b), *b = (Body){0};
    return ok;
}

// Everything before it in stages `from` is done and visible to `to`. fresh: an image whose texels may be dropped.
static void after(VkCommandBuffer cb, VkPipelineStageFlags2 from, VkAccessFlags2 wrote, VkPipelineStageFlags2 to, VkAccessFlags2 uses,
                  VkImage fresh, uint32_t layers) {
    const VkMemoryBarrier2 all = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = from, .srcAccessMask = wrote,
                                  .dstStageMask = to, .dstAccessMask = uses};
    const VkImageMemoryBarrier2 one = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, .srcStageMask = from, .dstStageMask = to, .dstAccessMask = uses,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = fresh,
        .subresourceRange = {.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT, .levelCount = 1, .layerCount = layers}};
    vkCmdPipelineBarrier2(cb, &(VkDependencyInfo){.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &all,
                                                  .imageMemoryBarrierCount = fresh != VK_NULL_HANDLE, .pImageMemoryBarriers = &one});
}

static void copy(VkCommandBuffer cb, const Twin *t) {
    const VkPipelineStageFlags2 any = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, copies = VK_PIPELINE_STAGE_2_COPY_BIT;
    const VkAccessFlags2 reads = VK_ACCESS_2_TRANSFER_READ_BIT, writes = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    VkBufferImageCopy r = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, t->layers}, .imageExtent = {t->w, t->h, 1}};
    after(cb, any, VK_ACCESS_2_MEMORY_WRITE_BIT, copies, reads | writes, t->body.image, t->layers);
    vkCmdCopyImageToBuffer(cb, t->of, VK_IMAGE_LAYOUT_GENERAL, t->body.texels, 1, &r);
    after(cb, copies, writes, copies, reads, VK_NULL_HANDLE, 0);
    r.imageSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    vkCmdCopyBufferToImage(cb, t->body.texels, t->body.image, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
    after(cb, copies, writes, any, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, VK_NULL_HANDLE, 0);
}

static Twin *twin_of(const VkTexImage *img, const Pair *p) {
    uint32_t layers = img->layers ? img->layers : 1;
    if ((VkDeviceSize)img->width * img->height * layers * p->bytes > LARGEST) return NULL;
    Twin *oldest = twins;
    for (Twin *t = twins; t < twins + TWINS; t++) {
        if (t->of == img->image && t->pair == p && t->w == img->width && t->h == img->height && t->layers == layers) return t;
        if (t->filled < oldest->filled) oldest = t;
    }
    Twin made = {.of = img->image, .pair = p, .w = img->width, .h = img->height, .layers = layers};
    if (!create(&made.body, p, made.w, made.h, layers)) return NULL;
    if (oldest->of) {       // the submission being recorded may sample it
        Body *b = malloc(sizeof *b);
        if (!b) rt_fatal("vk: out of memory (depth twin)");
        *b = oldest->body;
        vk_completion_add_free(vk_sync_issued() + 1, destroy_later, b);
    }
    static int logged;
    if (logged < 8) logged++, rt_log("vk: depth twin of a %s image, %ux%u, %u layers", p->name, made.w, made.h, layers);
    *oldest = made;
    return oldest;
}

VkImageView vktw_view(VkExec *ex, const VkTexImage *img, int array, uint64_t dispatch) {
    VkImageView view = VK_NULL_HANDLE;
    plat_mutex_lock(&lock);
    const Pair *p = pair_of(img);
    Twin *t = p ? twin_of(img, p) : NULL;
    if (t) {
        if (t->filled != dispatch) copy(ex->cb, t), ex->recorded += 5;
        t->filled = dispatch;
        view = t->body.view[array != 0];
    }
    plat_mutex_unlock(&lock);
    return view;
}

void vktw_shutdown(void) {
    for (Twin *t = twins; t < twins + TWINS; t++) destroy(&t->body), *t = (Twin){0};
}
