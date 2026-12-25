#include "vk_transient.h"
#include <stdlib.h>
#include <string.h>
#include "host.h"
#include "platform/platform.h"
#include "vk_rec.h"

#define BLOCK (4u << 20)
#define KEEP_BLOCKS 16      // blocks kept for reuse; making one costs an allocation in the driver
#define POOLS 4096
#define BATCH 16

typedef struct Block { struct Block *next; VkBuffer buf; VmaAllocation mem; uint8_t *map; uint64_t size, used; } Block;

// A pool is made once and then moves between the free list and one VkTransient, so two can never have it. holder is what
// vkt_pool_open reads: 0 from before the reset until the pool is handed out again.
typedef struct Pool { struct Pool *next; VkDescriptorPool pool; uint64_t holder, fence; } Pool;

typedef struct { VkDescriptorSetLayout layout; VkDescriptorPool pool; int left, take; VkDescriptorSet set[BATCH]; } Batch;
typedef struct { uint64_t addr, size; } Range;

struct VkTransient {
    uint64_t serial, fence;
    Block *block;               // the one being filled first
    Pool *pool;                 // the one being used first
    Batch batch[16];            // by layout
    Range *range;               // open addressing, size 0: free
    uint32_t nrange, crange;    // crange: a power of two
};

static PlatMutex lock = PLAT_MUTEX_INIT;
static Block *free_block;       // lock
static int nfree_block;         // lock
static Pool *free_pool;         // lock
static Pool *all_pool[POOLS];   // only ever grows until the shutdown
static uint32_t npool;          // atomic
static uint64_t serials, nbatch, ntaken, nreset;   // atomic

static void *need(void *p) {
    if (!p) rt_fatal("vk: out of memory");
    return p;
}

// ---- scratch memory

typedef struct { VkDeviceSize size; Block *b; VkResult res; } MakeBlock;

static int make_block_once(void *arg) {
    MakeBlock *m = arg;
    // Coherent, since nobody flushes these blocks: some Intel drivers offer cached memory only without it, and the GPU
    // then reads what an earlier submission left there.
    const VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = m->size,
                                   .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                            VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                            VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT};
    const VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                        .flags = VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT,
                                        .requiredFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT};
    VmaAllocationInfo info;
    m->res = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    if (!rt_oom_forced(RT_OOM_CHUNK)) m->res = vmaCreateBuffer(vk_ctx()->vma, &bi, &ai, &m->b->buf, &m->b->mem, &info);
    if (m->res != VK_SUCCESS) return 0;
    m->b->map = info.pMappedData;
    m->b->size = m->size;
    return 1;
}

static int make_block_again(void *arg) {
    vk_mem_collect();   // the fence thread cannot while the caller holds its lock
    return make_block_once(arg);
}

static Block *new_block(uint64_t size) {
    if (size <= BLOCK) {
        size = BLOCK;
        plat_mutex_lock(&lock);
        Block *b = free_block;
        if (b) free_block = b->next, nfree_block--;
        plat_mutex_unlock(&lock);
        if (b) return b->used = 0, b;
    }
    MakeBlock m = {size, need(calloc(1, sizeof(Block))), VK_SUCCESS};
    if (!make_block_once(&m) && (m.res == VK_ERROR_OUT_OF_DEVICE_MEMORY || m.res == VK_ERROR_OUT_OF_HOST_MEMORY)) {
        vk_oom_release();
        rt_oom_wait("vk: transient buffer", size, make_block_again, &m);
    }
    if (m.res != VK_SUCCESS) rt_fatal("vk: transient buffer of %llu bytes failed (%d)", (unsigned long long)size, (int)m.res);
    return m.b;
}

uint8_t *vkt_alloc(VkTransient *t, uint64_t size, VkBuffer *buf, VkDeviceSize *off) {
    size = (size + 255) & ~255ull;
    Block *b = t->block;
    if (!b || b->size - b->used < size) {
        b = new_block(size);
        // What is left of the current block stays in use when a request has a block of its own
        if (size > BLOCK && t->block) b->next = t->block->next, t->block->next = b;
        else b->next = t->block, t->block = b;
    }
    *buf = b->buf;
    *off = b->used;
    b->used += size;
    return b->map + *off;
}

// ---- descriptor sets

static Pool *new_pool(void) {
    static const VkDescriptorPoolSize room[] = {
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4096}, {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 4096},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2048}, {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1024},
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1024}, {VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, 256},
        {VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, 256}};
    const VkDescriptorPoolCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 256,
                                           .poolSizeCount = sizeof room / sizeof room[0], .pPoolSizes = room};
    Pool *p = need(calloc(1, sizeof *p));
    if (vkCreateDescriptorPool(vk_ctx()->device, &ci, NULL, &p->pool) != VK_SUCCESS) rt_fatal("vk: descriptor pool failed");
    plat_mutex_lock(&lock);
    if (npool == POOLS) rt_fatal("vk: %u descriptor pools in use", POOLS);   // a million sets not handed back: a leak
    all_pool[npool] = p;
    __atomic_store_n(&npool, npool + 1, __ATOMIC_RELEASE);
    plat_mutex_unlock(&lock);
    return p;
}

static void add_pool(VkTransient *t) {
    plat_mutex_lock(&lock);
    Pool *p = free_pool;
    if (p) free_pool = p->next;
    plat_mutex_unlock(&lock);
    if (!p) p = new_pool();
    p->fence = t->fence;
    __atomic_store_n(&p->holder, t->serial, __ATOMIC_SEQ_CST);
    __atomic_fetch_add(&ntaken, 1, __ATOMIC_RELAXED);
    p->next = t->pool, t->pool = p;
}

// n sets from the current pool: 0 when it has no room for them.
static int sets_from_pool(VkTransient *t, VkDescriptorSetLayout layout, int n, VkDescriptorSet *out) {
    if (!t->pool) return 0;
    VkDescriptorSetLayout all[BATCH];
    for (int i = 0; i < n; i++) all[i] = layout;
    const VkDescriptorSetAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = t->pool->pool,
                                            .descriptorSetCount = (uint32_t)n, .pSetLayouts = all};
    VkResult r = vkAllocateDescriptorSets(vk_ctx()->device, &ai, out);
    if (r != VK_SUCCESS && r != VK_ERROR_OUT_OF_POOL_MEMORY && r != VK_ERROR_FRAGMENTED_POOL)
        rt_fatal("vk: descriptor set allocation failed (%d)", (int)r);
    return r == VK_SUCCESS;
}

VkDescriptorSet vkt_set(VkTransient *t, VkDescriptorSetLayout layout, int many, VkDescriptorPool *pool) {
    Batch *b = NULL;
    int n = 1;
    if (many) {   // 1, 2, 4 .. BATCH at a time, as long as the slot keeps seeing this layout
        b = &t->batch[(uint32_t)((uintptr_t)layout >> 4) * 0x9E3779B1u >> 28];
        if (b->layout != layout) b->layout = layout, b->left = 0, b->take = 1;
        if (b->left) {
            if (pool) *pool = b->pool;
            return b->set[--b->left];
        }
        n = b->take;
        if (b->take < BATCH) b->take *= 2;
    }
    VkDescriptorSet got[BATCH];
    if (!sets_from_pool(t, layout, n, got)) {
        n = 1;   // use up the current pool before a new one is taken
        if (!sets_from_pool(t, layout, 1, got)) {
            add_pool(t);
            if (!sets_from_pool(t, layout, 1, got)) rt_fatal("vk: a descriptor set does not fit into an empty pool");
        }
    }
    if (n > 1) {
        b->left = n - 1, b->pool = t->pool->pool;
        memcpy(b->set, got + 1, sizeof got[0] * (size_t)(n - 1));
        __atomic_fetch_add(&nbatch, 1, __ATOMIC_RELAXED);
    }
    if (pool) *pool = t->pool->pool;
    return got[0];
}

int vkt_pool_open(uint64_t pool, uint64_t serial, uint64_t *holder) {
    uint32_t n = __atomic_load_n(&npool, __ATOMIC_ACQUIRE);
    for (uint32_t i = 0; i < n; i++)
        if ((uint64_t)(uintptr_t)all_pool[i]->pool == pool) {
            *holder = __atomic_load_n(&all_pool[i]->holder, __ATOMIC_SEQ_CST);
            return *holder == serial;
        }
    *holder = 0;
    return -1;
}

// ---- written ranges

static Range *range_slot(Range *r, uint32_t cap, uint64_t addr, uint64_t size) {
    uint32_t i = (uint32_t)((addr * 0x9E3779B97F4A7C15ull ^ size) >> 32) & (cap - 1);
    while (r[i].size && (r[i].addr != addr || r[i].size != size)) i = (i + 1) & (cap - 1);
    return &r[i];
}

void vkt_written(VkTransient *t, uint64_t addr, uint64_t size) {
    if (!size) return;
    if (t->nrange * 2 >= t->crange) {
        uint32_t cap = t->crange ? t->crange * 2 : 64;
        Range *r = need(calloc(cap, sizeof *r));
        for (uint32_t i = 0; i < t->crange; i++)
            if (t->range[i].size) *range_slot(r, cap, t->range[i].addr, t->range[i].size) = t->range[i];
        free(t->range);
        t->range = r, t->crange = cap;
    }
    Range *r = range_slot(t->range, t->crange, addr, size);
    if (r->size) return;
    *r = (Range){addr, size};
    t->nrange++;
    vk_mem_gpu_pending(addr, size);
}

// ---- from the first command to the fence

static void hand_back(void *arg) {   // completion thread
    VkTransient *t = arg;
    VkCtx *c = vk_ctx();
    for (uint32_t i = 0; i < t->crange; i++)
        if (t->range[i].size) vk_gpu_written(t->range[i].addr, t->range[i].size);
    free(t->range);
    for (Pool *p = t->pool, *next; p; p = next) {
        next = p->next;
        __atomic_store_n(&p->holder, 0, __ATOMIC_SEQ_CST);   // first: a write that is late sees it (vkt_pool_open)
        rec_check_handle(REC_POOL, (uint64_t)(uintptr_t)p->pool, 1, t->fence, vk_sync_fence_done());
        vkResetDescriptorPool(c->device, p->pool, 0);
        __atomic_fetch_add(&nreset, 1, __ATOMIC_RELAXED);
        plat_mutex_lock(&lock);
        p->next = free_pool, free_pool = p;
        plat_mutex_unlock(&lock);
    }
    for (Block *b = t->block, *next; b; b = next) {
        next = b->next;
        plat_mutex_lock(&lock);
        int keep = b->size == BLOCK && nfree_block < KEEP_BLOCKS;
        if (keep) b->next = free_block, free_block = b, nfree_block++;
        plat_mutex_unlock(&lock);
        if (!keep) vmaDestroyBuffer(c->vma, b->buf, b->mem), free(b);
    }
    free(t);
}

VkTransient *vkt_open(uint64_t fence) {
    VkTransient *t = need(calloc(1, sizeof *t));
    t->fence = fence;
    t->serial = __atomic_add_fetch(&serials, 1, __ATOMIC_RELAXED);
    vk_completion_add(fence, hand_back, t);
    return t;
}

uint64_t vkt_serial(const VkTransient *t) { return t->serial; }
uint64_t vkt_fence(const VkTransient *t) { return t->fence; }

void vkt_counts(uint64_t *batches, uint64_t *taken, uint64_t *reset) {
    *batches = __atomic_load_n(&nbatch, __ATOMIC_RELAXED);
    *taken = __atomic_load_n(&ntaken, __ATOMIC_RELAXED);
    *reset = __atomic_load_n(&nreset, __ATOMIC_RELAXED);
}

void vkt_report(void) {   // no lock: its holder may be stuck in the driver
    uint32_t n = __atomic_load_n(&npool, __ATOMIC_ACQUIRE), held = 0;
    uint64_t done = vk_sync_fence_done();
    for (uint32_t i = 0; i < n; i++) held += __atomic_load_n(&all_pool[i]->holder, __ATOMIC_RELAXED) != 0;
    rt_log("vk: %u of %u descriptor pools in use; GPU done %llu, submitted %llu", held, n, (unsigned long long)done,
           (unsigned long long)vk_sync_issued());
    for (uint32_t i = 0, shown = 0; i < n && shown < 64; i++) {
        uint64_t h = __atomic_load_n(&all_pool[i]->holder, __ATOMIC_RELAXED), f = all_pool[i]->fence;
        if (h) shown++, rt_log("vk:   pool %#llx: command buffer %llu, value %llu%s", (unsigned long long)(uintptr_t)all_pool[i]->pool,
                               (unsigned long long)h, (unsigned long long)f, f <= done ? " (done, not reset yet)" : "");
    }
}

void vkt_shutdown(void) {
    VkCtx *c = vk_ctx();
    for (uint32_t i = 0; i < npool; i++) vkDestroyDescriptorPool(c->device, all_pool[i]->pool, NULL), free(all_pool[i]);
    npool = 0, free_pool = NULL;
    for (Block *b = free_block, *next; b; b = next) next = b->next, vmaDestroyBuffer(c->vma, b->buf, b->mem), free(b);
    free_block = NULL, nfree_block = 0;
}
