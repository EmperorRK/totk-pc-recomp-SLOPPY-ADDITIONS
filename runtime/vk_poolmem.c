// The Vulkan memory behind a memory pool of the game (vk_poolmem.h).
#include "vk_poolmem.h"

#include <string.h>

#include "cfg.h"
#include "gfx.h"
#include "host.h"
#include "nvn_api.h"

VkBufferUsageFlags vk_pool_usage(const VkCtx *c) {
    // The game binds any part of a pool as anything
    VkBufferUsageFlags all = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
    all |= VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT;
    all |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT;
    all |= VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (c->has_conditional_rendering) all |= VK_BUFFER_USAGE_CONDITIONAL_RENDERING_BIT_EXT;
    if (c->has_transform_feedback)
        all |= VK_BUFFER_USAGE_TRANSFORM_FEEDBACK_BUFFER_BIT_EXT | VK_BUFFER_USAGE_TRANSFORM_FEEDBACK_COUNTER_BUFFER_BIT_EXT;
    return all;
}

// ---- the game's own pages (VK_EXT_external_memory_host)
#define PAGES_HANDLE VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT

// In which types of memory the driver takes pages of the game. The answer holds for all of the game's memory, and asking
// takes NVIDIA's driver as long as the import: 25 ms a pool while a save loads. So only the first pool asks, and one that
// is refused with the answer of another. Pools are made on several threads.
static uint32_t types_known;

static uint32_t ask_types(VkCtx *c, uint64_t at) {
    PFN_vkGetMemoryHostPointerPropertiesEXT ask =
        (PFN_vkGetMemoryHostPointerPropertiesEXT)vkGetDeviceProcAddr(c->device, "vkGetMemoryHostPointerPropertiesEXT");
    VkMemoryHostPointerPropertiesEXT p = {.sType = VK_STRUCTURE_TYPE_MEMORY_HOST_POINTER_PROPERTIES_EXT};
    VkResult r = ask ? ask(c->device, PAGES_HANDLE, (void *)(uintptr_t)at, &p) : VK_ERROR_EXTENSION_NOT_PRESENT;
    if (r == VK_SUCCESS && p.memoryTypeBits) return p.memoryTypeBits;
    rt_log("vk: the driver takes no memory at %#llx (%d)", (unsigned long long)at, (int)r);
    return 0;
}

// The first of these types that the CPU sees without flushing, or else the first at all; -1: there is none.
static int choose_type(const VkCtx *c, uint32_t types) {
    const VkMemoryPropertyFlags plain = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    for (uint32_t left = types; left; left &= left - 1) {
        int i = __builtin_ctz(left);
        if ((c->mem_props.memoryTypes[i].propertyFlags & plain) == plain) return i;
    }
    return types ? __builtin_ctz(types) : -1;
}

static int import_as(VkCtx *c, PoolMem *m, uint32_t types, int tell) {
    const char *what = "vkCreateBuffer";
    uint64_t size = m->hi - m->lo;
    VkExternalMemoryBufferCreateInfo outside = {.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO, .handleTypes = PAGES_HANDLE};
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .pNext = &outside, .size = size, .usage = vk_pool_usage(c),
                             .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
    VkResult r = vkCreateBuffer(c->device, &bi, NULL, &m->buffer);
    if (r != VK_SUCCESS) m->buffer = VK_NULL_HANDLE;
    else {
        VkMemoryRequirements needs;
        vkGetBufferMemoryRequirements(c->device, m->buffer, &needs);
        int type = choose_type(c, needs.memoryTypeBits & types);
        VkImportMemoryHostPointerInfoEXT pages = {.sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT, .handleType = PAGES_HANDLE,
                                                  .pHostPointer = (void *)(uintptr_t)m->lo};
        VkMemoryAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext = &pages, .allocationSize = size,
                                   .memoryTypeIndex = (uint32_t)type};
        what = "a memory type", r = VK_ERROR_FEATURE_NOT_PRESENT;
        if (type >= 0 && needs.size <= size) {
            what = "vkAllocateMemory", r = vkAllocateMemory(c->device, &ai, NULL, &m->pages);
            if (r != VK_SUCCESS) m->pages = VK_NULL_HANDLE;
            else what = "vkBindBufferMemory", r = vkBindBufferMemory(c->device, m->buffer, m->pages, 0);
        }
    }
    if (r == VK_SUCCESS) return 1;
    if (tell) rt_log("vk: pool %#llx+%#llx cannot be imported: %s failed (%d; types %#x)", (unsigned long long)m->lo, (unsigned long long)size, what, (int)r, types);
    poolmem_free(c, m);
    return 0;
}

int poolmem_import(VkCtx *c, PoolMem *m, uint64_t addr, uint64_t size) {
    uint64_t step = c->min_imported_host_alignment ? c->min_imported_host_alignment : 4096;
    m->lo = addr & -step, m->hi = (addr + size + step - 1) & -step;
    // The step may reach into a piece of the heap the game never touched, and the driver refuses reserved pages
    mem_heap_commit(m->lo, m->hi - m->lo);
    uint32_t types = __atomic_load_n(&types_known, __ATOMIC_RELAXED);
    if (types && import_as(c, m, types, 0)) return 1;
    types = ask_types(c, m->lo);
    if (!types || !import_as(c, m, types, 1)) return 0;
    __atomic_store_n(&types_known, types, __ATOMIC_RELAXED);
    return 1;
}

// ---- video memory
// Both buffers and images are placed in it, at any 64 KiB page.
int poolmem_video(VkCtx *c, PoolMem *m, uint64_t size) {
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = vk_pool_usage(c),
                             .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
    VkImageCreateInfo sample = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM,
                                .extent = {256, 256, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
                                .tiling = VK_IMAGE_TILING_OPTIMAL,
                                .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT};
    VkDeviceImageMemoryRequirements question = {.sType = VK_STRUCTURE_TYPE_DEVICE_IMAGE_MEMORY_REQUIREMENTS, .pCreateInfo = &sample};
    VkMemoryRequirements2 image = {.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
    VkResult r = vkCreateBuffer(c->device, &bi, NULL, &m->buffer);
    if (r != VK_SUCCESS) m->buffer = VK_NULL_HANDLE;
    else {
        VkMemoryRequirements needs;
        vkGetBufferMemoryRequirements(c->device, m->buffer, &needs);
        vkGetDeviceImageMemoryRequirements(c->device, &question, &image);
        const VkMemoryRequirements *i = &image.memoryRequirements;
        if (needs.memoryTypeBits & i->memoryTypeBits) needs.memoryTypeBits &= i->memoryTypeBits;
        if (needs.alignment < i->alignment) needs.alignment = i->alignment;
        if (needs.alignment < NVN_VPOOL_PAGE) needs.alignment = NVN_VPOOL_PAGE;
        needs.size = (needs.size + needs.alignment - 1) & -needs.alignment;
        VmaAllocationCreateInfo ai = {.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT, .requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT};
        r = vmaAllocateMemory(c->vma, &needs, &ai, &m->video, NULL);
        if (r != VK_SUCCESS) m->video = NULL;
        else r = vmaBindBufferMemory(c->vma, m->video, m->buffer);
    }
    if (r != VK_SUCCESS) {
        rt_log("vk: no video memory for a pool of %#llx bytes (%d)", (unsigned long long)size, (int)r);
        poolmem_free(c, m);
        return 0;
    }
    if (vk_fix_zero()) {                // a console's pool starts as zeros; here once, not for every image in it
        VkCommandBuffer cb = vk_upload_begin();
        vkCmdFillBuffer(cb, m->buffer, 0, VK_WHOLE_SIZE, 0);
        VkMemoryBarrier2 done = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                                 .srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                 .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                 .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT};
        VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &done};
        vkCmdPipelineBarrier2(cb, &d);
        vk_upload_end();
    }
    return 1;
}

int vk_fix_zero(void) {
    static int on = -1;
    if (on < 0) on = cfg_bool("TOTK_FIX_ZERO");
    return on;
}

void poolmem_free(VkCtx *c, PoolMem *m) {
    if (m->buffer) vkDestroyBuffer(c->device, m->buffer, NULL);
    if (m->pages) vkFreeMemory(c->device, m->pages, NULL);
    if (m->video) vmaFreeMemory(c->vma, m->video);
    m->buffer = VK_NULL_HANDLE, m->pages = VK_NULL_HANDLE, m->video = NULL;
}
