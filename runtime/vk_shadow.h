// Shadow storage: a CPU-visible pool gets a host-visible buffer of its own that holds a copy of its guest memory, where
// importing guest memory is not possible or costs too much (Linux, Wine, drivers without VK_EXT_external_memory_host).
// amdgpu, for one, invalidates an import whenever its pages are protected anew, about 1.3 ms per 16 MiB at the next
// submit, and pinning the pages clears the write watch.
//
// What the CPU wrote goes into the shadow right before each part of a submission; what the GPU wrote comes back behind
// the submission's fence. vk_shmerge.c sorts out who wrote what.
#ifndef VK_SHADOW_H
#define VK_SHADOW_H
#include "vk.h"
#include "vk_shmerge.h"

typedef struct {
    SmPool m;                   // .shadow NULL: this pool has none
    VkBuffer buffer;            // guest m.lo is at its start
    VmaAllocation alloc;
    uint32_t seen;              // every page write up to this generation is in it
    int touched, syncing;       // the part being recorded may use it, the one being submitted does
    uint64_t used, late;        // the newest submission that uses it, and that copies into it
} ShadowPool;

// Decides whether pools get shadows at all; host_import: importing guest memory is possible.
int shadow_setup(int host_import);
int shadow_make(VkCtx *c, ShadowPool *p, uint64_t lo, uint64_t hi, VkBufferUsageFlags usage);   // 0: no memory
void shadow_touch_first(ShadowPool *p);
static inline void shadow_touch(ShadowPool *p) {        // from the recording threads, at every use
    if (p->m.shadow && !__atomic_load_n(&p->touched, __ATOMIC_ACQUIRE)) shadow_touch_first(p);
}

// The pool is given up: no copy into or out of it from here on. Returns the newest submission that uses it; *touched: the
// one being recorded may as well. shadow_free once none does.
uint64_t shadow_leave(ShadowPool *p, int *touched);
void shadow_free(VkCtx *c, ShadowPool *p);

// A GPU write is recorded, and over; p: the pool with a shadow around it, NULL when there is none.
void shadow_gpu_begin(const ShadowPool *p, uint64_t addr, uint64_t size);
void shadow_gpu_end(const ShadowPool *p, uint64_t addr, uint64_t size);

// The game is about to read this: waits for a GPU write into it that the game was told is done.
void shadow_read(uint64_t addr, uint64_t size);

void shadow_log(uint64_t frame);
void shadow_shutdown(void);
#endif
