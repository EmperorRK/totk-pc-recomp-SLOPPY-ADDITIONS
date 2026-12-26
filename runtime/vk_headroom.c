// Video memory ahead of need. VMA takes memory from the driver in blocks, and taking one costs 8 to 19 ms: a hitch when the
// replay is the one that finds the blocks full, as it is several times in the first minute of a game. So a thread sees to it
// that there is always half a block free, and takes the next block itself when there is not.
//
// It asks with an allocation of half a block, the most VMA still puts into a block, that may not take new memory. Where
// that finds no place it allocates the same for real and keeps it: VMA gives a second empty block back to the driver at
// the next chance, and this holds the new one. What it kept in the block before goes. So half a block of each kind is
// held back at most.
//
// A spare block is memory the game does not use, and it counts where others ask how much is left (vk_room.c). So there is
// none while memory is short, nor for a while after an allocation failed.
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "platform/platform.h"
#include "vk.h"

enum { LOOK_MS = 500, HOLD_MS = 30000, SMALL_HEAP = 1 << 30 };   // VMA_SMALL_HEAP_MAX_SIZE

typedef struct {
    VmaPool pool;                   // NULL: VMA's own for the memory type
    VkDeviceSize block;             // 0: there is none of this kind
    uint32_t type;
    VmaAllocation kept;
} Spare;

static struct {
    PlatThread *thread;             // NULL: it does not run
    PlatEvent wake;
    PlatMutex lock;                 // of all below; held for calls into VMA only
    int stop;
    const VkCtx *ctx;
    Spare of[VK_MAX_MEMORY_TYPES], textures;
} h = {.lock = PLAT_MUTEX_INIT};
static uint32_t seen;               // atomic: the memory types somebody took memory of
static uint64_t none_until;         // atomic: plat_now_ms

static void VKAPI_PTR taken(VmaAllocator a, uint32_t type, VkDeviceMemory m, VkDeviceSize size, void *user) {   // any thread, in a VMA call
    (void)a, (void)m, (void)size, (void)user;
    const uint32_t bit = 1u << type;
    if (!(__atomic_fetch_or(&seen, bit, __ATOMIC_RELEASE) & bit) || size >= 32 << 20) plat_event_set(&h.wake);
}

const VmaDeviceMemoryCallbacks *vk_headroom_callbacks(void) {
    static const VmaDeviceMemoryCallbacks calls = {.pfnAllocate = taken};
    if (cfg_get("TOTK_VRAM_HEADROOM") && !cfg_bool("TOTK_VRAM_HEADROOM")) return NULL;
    static int made;
    if (!made) made = 1, plat_event_init(&h.wake, 0, 0);
    return &calls;
}

// Textures, targets and mirrors go to memory that is the GPU's alone. Of the PC's memory the default blocks stay nearly empty,
// and a spare one there is commit for nothing (512 MiB on an RX 9070). The GPU's memory the CPU can map grows by whole blocks of
// ours, seldom, and more of it can make the process's write watch several times slower (seen on an RTX 4070 and an RX 6800).
static int worth_it(const VkCtx *c, uint32_t type) {
    const VkMemoryPropertyFlags f = c->mem_props.memoryTypes[type].propertyFlags;
    return f & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT && !(f & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
}

static int drop(Spare *s) {
    if (!s->kept) return 0;
    vmaFreeMemory(h.ctx->vma, s->kept);
    s->kept = NULL;
    return 1;
}
static int drop_all(void) {
    int n = drop(&h.textures);
    for (int i = 0; i < VK_MAX_MEMORY_TYPES; i++) n += drop(&h.of[i]);
    return n;
}

static int plenty(const Spare *s) {
    VmaBudget heaps[VK_MAX_MEMORY_HEAPS];
    vmaGetHeapBudgets(h.ctx->vma, heaps);
    const VmaBudget *b = &heaps[h.ctx->mem_props.memoryTypes[s->type].heapIndex];
    return b->usage + 2 * s->block <= b->budget / 100 * 85 && vk_mem_host_room() >= 4 * s->block;   // where it takes the PC's memory
}

static VkResult half_a_block(const Spare *s, VmaAllocationCreateFlags flags, VmaAllocation *out) {
    const VkMemoryRequirements size = {.size = s->block / 2, .alignment = 256, .memoryTypeBits = 1u << s->type};
    const VmaAllocationCreateInfo how = {.flags = flags, .pool = s->pool};
    return vmaAllocateMemory(h.ctx->vma, &size, &how, out, NULL);
}

static void look(Spare *s) {
    if (!s->block) return;
    if (plat_now_ms() < __atomic_load_n(&none_until, __ATOMIC_RELAXED) || !plenty(s)) {
        drop(s);
        return;
    }
    VmaAllocation a;
    if (half_a_block(s, VMA_ALLOCATION_CREATE_NEVER_ALLOCATE_BIT, &a) == VK_SUCCESS) {
        vmaFreeMemory(h.ctx->vma, a);
        return;
    }
    if (half_a_block(s, 0, &a) != VK_SUCCESS) return;
    drop(s);
    s->kept = a;
    static int told;
    if (told++ < 32)
        rt_log("vk: took a block of %.0f MiB ahead of need, memory type %u%s", (double)s->block / (1 << 20), s->type, s->pool ? ", for textures" : "");
}

static void ahead(void *arg) {
    (void)arg;
    plat_thread_priority(PLAT_PRIO_BELOW_NORMAL);
    for (int stop = 0; !stop;) {
        const uint32_t types = __atomic_load_n(&seen, __ATOMIC_ACQUIRE);
        if (types) plat_event_wait_ns(&h.wake, LOOK_MS * 1000000ull);
        else plat_event_wait(&h.wake);
        plat_mutex_lock(&h.lock);
        stop = h.stop;
        const VkPhysicalDeviceMemoryProperties *p = &h.ctx->mem_props;
        for (uint32_t t = 0; t < p->memoryTypeCount && !stop; t++) {
            if (!(__atomic_load_n(&seen, __ATOMIC_ACQUIRE) >> t & 1) || !worth_it(h.ctx, t)) continue;
            const VkDeviceSize heap = p->memoryHeaps[p->memoryTypes[t].heapIndex].size;
            h.of[t].type = t, h.of[t].block = heap <= SMALL_HEAP ? heap / 8 : h.ctx->vma_block;   // as VMA does
            look(&h.of[t]);
            if (h.textures.type == t) look(&h.textures);
        }
        plat_mutex_unlock(&h.lock);
    }
}

void vk_headroom_start(void) {
    if (h.thread || !vk_headroom_callbacks()) return;
    h.ctx = vk_ctx(), h.stop = 0;
    h.thread = plat_thread_new(ahead, NULL, "vk headroom");
    if (!h.thread) rt_log("vk: no thread for video memory ahead of need: the replay waits for its blocks itself");
}

void vk_headroom_stop(void) {
    if (!h.thread) return;
    plat_mutex_lock(&h.lock);
    h.stop = 1;
    plat_mutex_unlock(&h.lock);
    plat_event_set(&h.wake);
    plat_thread_join(h.thread);
    drop_all();
    memset(h.of, 0, sizeof h.of), h.textures = (Spare){0}, h.thread = NULL;
    __atomic_store_n(&seen, 0, __ATOMIC_RELAXED);
}

void vk_headroom_pool(VmaPool pool, uint32_t type, VkDeviceSize block) {
    if (!h.thread) return;
    plat_mutex_lock(&h.lock);
    drop(&h.textures);
    h.textures = (Spare){pool, block, type, NULL};
    plat_mutex_unlock(&h.lock);
}

void vk_headroom_release(void) {
    __atomic_store_n(&none_until, plat_now_ms() + HOLD_MS, __ATOMIC_RELAXED);
    if (!h.thread) return;
    plat_mutex_lock(&h.lock);
    const int n = drop_all();
    plat_mutex_unlock(&h.lock);
    static int told;
    if (n && __atomic_fetch_add(&told, 1, __ATOMIC_RELAXED) < 8) rt_log("vk: an allocation failed: %d spare blocks are free for it", n);
}
