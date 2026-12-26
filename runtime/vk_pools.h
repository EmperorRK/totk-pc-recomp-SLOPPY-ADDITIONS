// The game's memory pools: which there are, what is behind a GPU address, and how a pool goes while the GPU may still use it.
//
// Three kinds. A pool the CPU sees is the game's own memory, used by the GPU where it is or through a copy (vk_shadow.h,
// vk_mirror.h). A physical one is video memory. A virtual one is only addresses: the game puts physical pools behind its
// 64 KiB pages, and changes that at will.
#ifndef VK_POOLS_H
#define VK_POOLS_H
#include "nvn_api.h"
#include "vk.h"
#include "vk_mirror.h"
#include "vk_poolmem.h"
#include "vk_shadow.h"

enum { POOL_CPU, POOL_PHYSICAL, POOL_VIRTUAL, POOL_KINDS };

struct Pool;
typedef struct {
    struct Pool *physical;      // NULL: nothing is behind this page
    uint64_t off;               // in there
    uint32_t run;               // so many pages from here on lie one behind the other in there
} PoolPage;

typedef struct Pool {
    const pool_t *key;          // the game's object. Only its address counts, the game may have made another one there
    int kind;
    uint32_t flags;             // NVN_MEMORY_POOL_FLAGS_*
    uint64_t lo, size;
    PoolMem mem;                // no buffer: a virtual pool, or one the driver would not import
    PoolPage *page;             // POOL_VIRTUAL
    uint64_t pages;
    int number;                 // in vk_poolmap.c
    int used, leaving;          // something was looked up in it; its end is on its way to the replay thread
    Mirror mirror;              // POOL_CPU: the copy in video memory
    ShadowPool shadow;          // POOL_CPU: its buffer is mem.buffer
    struct Pool *next, **link;  // gone, but the GPU may still use it
} Pool;

void pools_setup(int shadows);          // 1: pools the CPU sees get a copy instead of being imported
extern int pools_shadows;

// The pool around [addr, addr + size), or NULL, for as long as `look` runs. It must not call anything here.
void pool_at(uint64_t addr, uint64_t size, void (*look)(Pool *p, uint64_t addr, uint64_t size, void *arg), void *arg);
void pools_each(void (*look)(Pool *p, uint64_t addr, uint64_t size, void *arg), void *arg);     // of each its lo and size
void pools_shutdown(VkCtx *c);          // the GPU is idle
int  pools_not_imported(void);          // so many have no buffer
#endif
