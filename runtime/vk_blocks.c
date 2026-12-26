#include "vk_blocks.h"
#include <stdlib.h>
#include "cfg.h"
#include "host.h"
#include "platform/platform.h"
#include "vk_upload.h"

enum { BLOCK = 64 << 20 };
_Static_assert(STAGING_MOST * 2 == BLOCK, "two of the largest fill a block");

typedef struct {
    VmaPool pool;               // NULL: there is none, the common blocks do
    uint32_t type;
    VkDeviceSize block;
    int ready;                  // atomic: tried to make it
} Blocks;
static Blocks staging, scratch, textures;
static PlatMutex making = PLAT_MUTEX_INIT;

// Makes the pool on its first use, `keep` blocks of it for good.
static void make(Blocks *b, const char *what, VkDeviceSize block, size_t keep, const VkBufferCreateInfo *buffer, const VkImageCreateInfo *image,
                 const VmaAllocationCreateInfo *use) {
    VkCtx *c = vk_ctx();
    plat_mutex_lock(&making);
    if (!b->ready) {
        VkResult r = !block ? VK_ERROR_FEATURE_NOT_PRESENT
                   : buffer ? vmaFindMemoryTypeIndexForBufferInfo(c->vma, buffer, use, &b->type)
                            : vmaFindMemoryTypeIndexForImageInfo(c->vma, image, use, &b->type);
        VmaPoolCreateInfo pi = {.memoryTypeIndex = b->type, .blockSize = block, .minBlockCount = keep};
        if (r == VK_SUCCESS && vmaCreatePool(c->vma, &pi, &b->pool) != VK_SUCCESS) b->pool = NULL;
        b->block = block;
        if (b->pool) rt_log("vk: %s pool: blocks of %llu MiB in memory type %u, %u kept", what, (unsigned long long)(block >> 20), b->type, (unsigned)keep);
        else rt_log("vk: %s pool %s: the default pools do", what, block ? "unavailable" : "off");
        __atomic_store_n(&b->ready, 1, __ATOMIC_RELEASE);
    }
    plat_mutex_unlock(&making);
}
static int ready(Blocks *b) { return __atomic_load_n(&b->ready, __ATOMIC_ACQUIRE); }

typedef struct { VkBufferCreateInfo bi; VmaAllocationCreateInfo use; VkBuffer buffer; VmaAllocation alloc; VmaAllocationInfo info; VkResult r; } Try;

static int again(void *arg) {
    Try *t = arg;
    vk_mem_collect();           // what the GPU finished meanwhile
    t->r = rt_oom_forced(RT_OOM_STAGING) ? VK_ERROR_OUT_OF_DEVICE_MEMORY
                                         : vmaCreateBuffer(vk_ctx()->vma, &t->bi, &t->use, &t->buffer, &t->alloc, &t->info);
    return t->r == VK_SUCCESS;
}

static VkBufferCreateInfo copy_buffer(VkDeviceSize size) {
    return (VkBufferCreateInfo){.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size ? size : 16,
                                .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT};
}

// Without memory it waits, and frees what it can, before it ends the game. The caller may hold the locks of the textures and
// of the uploads, and may be in the middle of a batch, so the batch is not submitted.
void *vk_staging(VkDeviceSize size, VkBuffer *buffer, VmaAllocation *alloc) {
    Try t = {.bi = copy_buffer(size), .use = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
             .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT}};
    if (!ready(&staging)) make(&staging, "staging", BLOCK, 2, &t.bi, NULL, &t.use);
    if (t.bi.size <= STAGING_MOST) t.use.pool = staging.pool;
    t.r = rt_oom_forced(RT_OOM_STAGING) ? VK_ERROR_OUT_OF_DEVICE_MEMORY
                                        : vmaCreateBuffer(vk_ctx()->vma, &t.bi, &t.use, &t.buffer, &t.alloc, &t.info);
    VkResult first = t.r;
    if (first == VK_ERROR_OUT_OF_HOST_MEMORY || first == VK_ERROR_OUT_OF_DEVICE_MEMORY) {
        vk_oom_release();
        rt_oom_wait("vk: staging buffer", t.bi.size, again, &t);
    }
    if (t.r != VK_SUCCESS)
        rt_fatal("vk: staging buffer of %llu bytes failed (%d, first %d)", (unsigned long long)size, (int)t.r, (int)first);
    *buffer = t.buffer;
    if (alloc) *alloc = t.alloc;
    else upload_keep(t.buffer, t.alloc, t.bi.size);
    return t.info.pMappedData;
}

// Linear copies for the deswizzle, blocks and texels for the ASTC decoder. The caller defers its end to the open batch.
VkResult vk_scratch_buffer(VkDeviceSize size, VkBuffer *buffer, VmaAllocation *alloc) {
    VkCtx *c = vk_ctx();
    VkBufferCreateInfo bi = copy_buffer(size);
    VmaAllocationCreateInfo use = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (!ready(&scratch)) {
        // The first frame of a world can need 280 MiB before the GPU gives any back, so keep more where there is plenty
        VkDeviceSize most = 0;
        for (uint32_t h = 0; h < c->mem_props.memoryHeapCount; h++) {
            const VkMemoryHeap *heap = &c->mem_props.memoryHeaps[h];
            if (heap->flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT && heap->size > most) most = heap->size;
        }
        make(&scratch, "upload scratch", BLOCK, most >> 33 ? 2 : 1, &bi, NULL, &use);
    }
    if (bi.size <= BLOCK / 2) use.pool = scratch.pool;
    VkResult r = vmaCreateBuffer(c->vma, &bi, &use, buffer, alloc, NULL);
    if (r == VK_SUCCESS) upload_holds(bi.size);
    return r;
}

// While the device is made: so that no frame of the game has to wait for the first blocks.
void vk_upload_pools_init(void) {
    VkCtx *c = vk_ctx();
    if (!c) return;
    VkBuffer b;
    VmaAllocation a;
    vk_staging(16, &b, &a);
    vmaDestroyBuffer(c->vma, b, a);
    if (vk_scratch_buffer(16, &b, &a) == VK_SUCCESS) vmaDestroyBuffer(c->vma, b, a);
}

// An image of a quarter of a block or more gets memory of its own, which goes back to the driver with it, and so does one
// for which the driver prefers that: VMA does not ask it when a pool is given.
VkResult vk_texture_image(const VkImageCreateInfo *image, VkImage *out, VmaAllocation *alloc) {
    VkCtx *c = vk_ctx();
    VmaAllocationCreateInfo use = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (!ready(&textures)) {
        make(&textures, "texture", (VkDeviceSize)cfg_int("TOTK_TEX_BLOCK_MIB") << 20, 0, NULL, image, &use);
        if (textures.pool) vk_headroom_pool(textures.pool, textures.type, textures.block);
    }
    if (textures.pool) {
        VkMemoryDedicatedRequirements own = {.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS};
        VkMemoryRequirements2 need = {.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2, .pNext = &own};
        VkDeviceImageMemoryRequirements q = {.sType = VK_STRUCTURE_TYPE_DEVICE_IMAGE_MEMORY_REQUIREMENTS, .pCreateInfo = image};
        vkGetDeviceImageMemoryRequirements(c->device, &q, &need);
        if (own.requiresDedicatedAllocation || own.prefersDedicatedAllocation || need.memoryRequirements.size >= textures.block / 4)
            use.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
        else if (need.memoryRequirements.memoryTypeBits >> textures.type & 1)
            use = (VmaAllocationCreateInfo){.pool = textures.pool};
    }
    return vmaCreateImage(c->vma, image, &use, out, alloc, NULL);
}

VkResult vk_texture_image_fallback(const VkImageCreateInfo *image, VkImage *out, VmaAllocation *alloc, int *in_host) {
    static const VmaMemoryUsage where[] = {VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, VMA_MEMORY_USAGE_AUTO_PREFER_HOST};
    VkResult r = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    if (in_host) *in_host = 0;
    for (int i = 0; i < 2 && (r == VK_ERROR_OUT_OF_DEVICE_MEMORY || r == VK_ERROR_OUT_OF_HOST_MEMORY); i++) {
        VmaAllocationCreateInfo use = {.usage = where[i]};
        if (!i && rt_oom_forced(RT_OOM_IMAGE)) continue;
        r = vmaCreateImage(vk_ctx()->vma, image, &use, out, alloc, NULL);
        if (r == VK_SUCCESS && in_host) *in_host = i;
    }
    return r;
}

uint64_t blocks_texture_room(void) {
    if (!ready(&textures) || !textures.pool) return 0;
    VmaStatistics s;
    vmaGetPoolStatistics(vk_ctx()->vma, textures.pool, &s);
    return s.blockBytes - s.allocationBytes;
}

void blocks_shutdown(void) {
    vk_headroom_pool(NULL, 0, 0);       // it keeps something in the blocks of the textures
    Blocks *all[] = {&staging, &scratch, &textures};
    for (int i = 0; i < 3; i++) {
        if (all[i]->pool) vmaDestroyPool(vk_ctx()->vma, all[i]->pool);
        *all[i] = (Blocks){0};
    }
}
