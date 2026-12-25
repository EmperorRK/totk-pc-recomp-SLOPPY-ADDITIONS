// The memory pool behind a GPU address, without a lock. The replay asks for every buffer a draw binds, from several
// threads, while the game makes and gives up pools.
//
// This is the quick way for the common case only. When it has no answer, the caller looks into the index of all pools
// under its lock (vk_memory.c, nvn_pool_index.h). When it has one, it is the one the index gives.
#ifndef VK_POOLMAP_H
#define VK_POOLMAP_H
#include "vk.h"

typedef struct {
    uint64_t lo, hi;            // the pool
    uint64_t base, end;         // the buffer: what it covers
    VkBuffer buffer;
    VmaAllocation alloc;        // device memory, or NULL
    void *pool;                 // VkMemSpan.pool
    int cls;
    int ask;                    // no answer from here: virtual pools, and pools without a buffer
} PmPool;

// Changes, by one thread at a time, under the lock of the index. pm_begin and pm_end around them, and around those of the
// index: until pm_end there is no answer.
void pm_begin(void);
void pm_end(void);
int  pm_add(const PmPool *p);   // its number; 0: too many pools, and there is no answer until some are gone
int  pm_remove(int number);     // 1: somebody was given it
void pm_ask(int number);        // from now on no answer from here

int  pm_find(uint64_t addr, uint64_t size, VkMemSpan *out);     // 0: ask the index
uint64_t pm_gen(void);          // changes with every pm_begin and pm_end
void pm_reset(void);
#endif
