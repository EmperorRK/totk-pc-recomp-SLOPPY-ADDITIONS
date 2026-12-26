// The Vulkan memory behind a memory pool of the game (vk_pools.c): either the game's own pages, or video memory.
#ifndef VK_POOLMEM_H
#define VK_POOLMEM_H
#include "vk.h"

typedef struct {
    VkBuffer buffer;
    uint64_t lo, hi;            // of the game's pages, those the buffer covers: whole ones around the pool
    VkDeviceMemory pages;       // the game's pages as Vulkan knows them
    VmaAllocation video;        // or video memory
} PoolMem;

VkBufferUsageFlags vk_pool_usage(const VkCtx *c);
int  poolmem_import(VkCtx *c, PoolMem *m, uint64_t addr, uint64_t size);    // 0: the driver will not have it
int  poolmem_video(VkCtx *c, PoolMem *m, uint64_t size);                    // for buffers and images alike; 0: no memory
void poolmem_free(VkCtx *c, PoolMem *m);
#endif
