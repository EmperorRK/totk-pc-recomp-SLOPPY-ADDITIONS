// Mirrors: a copy in video memory of a pool that the CPU can see, for discrete GPUs.
//
// The GPU can read the game's own memory, but on a graphics card every read crosses the PCIe bus: vertices, indices and
// constants of a whole frame that way took 110 ms on a GTX 1050 Ti and on an RTX 3090 Ti alike. So a pool gets a mirror at
// its first use as a buffer, and from then on the replay uses that, at the same offsets. The game's memory stays what the
// CPU, the textures and the game itself read and write.
//
// This file brings what the CPU wrote into the mirrors. vk_wback.h takes what the GPU wrote back into the game's memory.
#ifndef VK_MIRROR_H
#define VK_MIRROR_H
#include "vk.h"
#include "vk_shadow.h"

enum { MIRROR_NONE, MIRROR_ON, MIRROR_NO };     // not asked for yet; there is one; refused
enum { GRAIN_BITS = 16, MASKS = 4 };

typedef struct Mirror {
    uint64_t lo, hi;            // the pages of the game's memory
    VkBuffer guest;             // that memory as the GPU sees it: imported, or its shadow
    ShadowPool *shadow;         // the latter
    VkBuffer buffer;            // the mirror
    VmaAllocation alloc;
    int state;
    uint64_t current;           // the submission it was last brought up to date for; stored after everything else
    uint64_t made;              // the one that made it
    uint32_t seen;              // every page write up to this generation is in it, or marked below
    uint64_t *want;             // a bit a page: to be copied into it
    uint64_t *flushed;          // the same, from the game's own flushes; any thread
    int has_flushed;
    struct { uint64_t value, *pages; } again[MASKS];    // pages copied past what this submission wrote: once more after it
    uint64_t *kept;             // mirror_lazy: a bit for every 64 KiB that is in it
    uint32_t missing;           // and how many are not
    int listed, waiting, why, tries;
    uint64_t next_try;
    // Which words the submissions still on their way have changed (vk_wback.c)
    struct { VkBuffer buffer; VmaAllocation alloc; uint64_t slot, of[MASKS]; int failed; } mask;
    uint64_t written;           // the newest submission that writes back from it
} Mirror;

// To be copied. past: but for the words this submission wrote; for a check, the generation the pages are of.
typedef struct { Mirror *m; uint64_t off, size, past; } MirrorRun;

extern uint64_t mirror_sub;     // the submission being recorded, by a count of its own
void mirror_setup(void);
void mirror_offer(Mirror *m, uint64_t lo, uint64_t hi, VkBuffer guest, ShadowPool *shadow);     // the pool may get one
int mirror_use_first(Mirror *m, uint64_t off, uint64_t n, int make);
int mirror_keeps(const Mirror *m, uint64_t off, uint64_t n);
// Recording threads: these bytes are about to be used. 1: in the mirror. make: one is made when there is none yet.
static inline int mirror_use(Mirror *m, uint64_t off, uint64_t n, int make) {
    int state = __atomic_load_n(&m->state, __ATOMIC_ACQUIRE);
    if (state == MIRROR_NO || (state == MIRROR_NONE && !make)) return 0;
    if (state == MIRROR_ON && __atomic_load_n(&m->current, __ATOMIC_ACQUIRE) == __atomic_load_n(&mirror_sub, __ATOMIC_RELAXED) &&
        (!__atomic_load_n(&m->missing, __ATOMIC_ACQUIRE) || mirror_keeps(m, off, n)))
        return 1;
    return mirror_use_first(m, off, n, make);
}
void mirror_flushed(Mirror *m, uint64_t lo, uint64_t hi);   // the game says it wrote these addresses
void mirror_no_wait(Mirror *m);         // the pool is about to go: no more tries for a mirror
void mirror_leave(Mirror *m);           // it is gone; what is recorded may go on using the mirror
void mirror_free(VkCtx *c, Mirror *m);  // nothing uses it any more
uint64_t mirror_gen(void);              // changes when a pool may have another buffer than before
void mirror_changed(void);

void mirror_frame(uint64_t frame);
void mirror_begin(void);                // a submission starts, nothing of it is recorded yet
int mirror_seal(void);                  // what is marked by now goes with the next mirror_copies; 1: anything
void mirror_copies(VkCommandBuffer cb, uint64_t value);
int mirror_probe_refuse(Mirror *m);     // probe: refused for room; 1: it waits for another try
int mirror_probe_retry(Mirror *m);      // probe: that try, now; 1: it got one
// For checks (vk_mverify.c): up to n runs of pages that should be as in the game's memory, going on from *at.
int mirror_pick(uint64_t *at, MirrorRun *r, int n, uint64_t bytes);
void mirror_log(uint64_t frame);
void mirror_ahead_log(void);
void mirror_shutdown(void);
void mirror_count(uint64_t *n, uint64_t *bytes);     // how many there are
uint64_t mirror_copied(void);           // bytes copied into them so far
int mirror_lazy(void);

// From vk_memory.c
VkBufferUsageFlags vk_pool_usage(const VkCtx *c);
int vk_pool_alone(const Mirror *m);     // 1: its pool is there and overlaps no other, 0: it does, -1: it is gone
#endif
