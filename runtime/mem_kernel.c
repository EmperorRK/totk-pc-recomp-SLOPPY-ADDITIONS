// The kernel region: small objects of ours at addresses the guest can read (memory.h). Blocks have sizes that are powers of
// two. A freed one goes to a list for its size, from which the next one of that size comes; the region itself only grows.
#include <string.h>

#include "host.h"
#include "mem_pages.h"
#include "platform/platform.h"

enum { SMALLEST = 6, SIZES = 29, STEP = 0x10000 };   // 64 bytes to the whole region; memory is taken, and aligned, by STEP
typedef struct FreeBlock { struct FreeBlock *next; } FreeBlock;
static FreeBlock *free_blocks[SIZES];
static uint64_t used, committed;                     // from the beginning of the region
static PlatMutex kernel_lock = PLAT_MUTEX_INIT;

static int size_index(uint64_t size) {
    return size <= 1ull << SMALLEST ? 0 : 64 - __builtin_clzll(size - 1) - SMALLEST;
}

void *mem_kernel_alloc(uint64_t size, uint64_t align) {
    if (!mem_layout()->pool) rt_fatal("kernel region: used before mem_init");
    if (align > STEP || (align & (align - 1))) rt_fatal("kernel region: a block aligned to %#llx", (unsigned long long)align);
    int i = size_index(size > align ? size : align);
    if (i >= SIZES) rt_fatal("kernel region: a block of %#llx bytes", (unsigned long long)size);
    plat_mutex_lock(&kernel_lock);
    FreeBlock *block = free_blocks[i];
    if (block) {
        free_blocks[i] = block->next;
    } else {
        uint64_t bytes = 1ull << (i + SMALLEST), at = align_up(used, bytes < STEP ? bytes : STEP);
        if (at + bytes > RT_KERNEL_SIZE) rt_fatal("kernel region: full, %#llx more bytes wanted", (unsigned long long)bytes);
        used = at + bytes;
        if (used > committed) {
            uint64_t more = align_up(used, STEP) - committed;
            pages_commit(RT_KERNEL_BASE + committed, more, "the kernel region");
            committed += more;
        }
        block = (FreeBlock *)(uintptr_t)(RT_KERNEL_BASE + at);
    }
    plat_mutex_unlock(&kernel_lock);
    return memset(block, 0, size ? size : 1);
}

// A block that got its size from its alignment comes back as a smaller one. That loses the rest of it, and nothing else.
void mem_kernel_free(void *p, uint64_t size) {
    if (!p) return;
    if ((uint64_t)(uintptr_t)p - RT_KERNEL_BASE >= RT_KERNEL_SIZE) rt_fatal("kernel region: %p is not in it", p);
    int i = size_index(size);
    FreeBlock *block = p;
    plat_mutex_lock(&kernel_lock);
    block->next = free_blocks[i];
    free_blocks[i] = block;
    plat_mutex_unlock(&kernel_lock);
}
