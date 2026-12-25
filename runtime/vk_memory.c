// Vulkan memory of the graphics layer: NVN memory pools as Vulkan
// buffers, the virtual-pool page table, GPU address resolution, page write generations for re-uploads, and the
// upload batch (command buffer, staging buffers, deferred destruction) that vk_texture.c records into.
//
// Behaviour ported from MacNativeGames games/totk/third_party/d2r_gfx/gfx/nvn/totk_vpool.c (request checks, unmap
// semantics, 64 KiB pages) and nvn_dirty.c (generation stamps: a texture is stale when a covered page carries a
// generation newer than its upload), @ b75be8cf (MIT, Copyright (c) 2026 jhaizhou; origin d2r-mobile); and from LAS
// Recomp runtime/nvn/vulkan/exec.c:2094-2131 (vk_pages_changed: every write-watch query resets the OS bits, so each
// query stamps the pages it saw with a new generation shared by all users) and textures.c:240-270 (deferred
// destruction) @ da35b83a (MIT, Copyright (c) 2026 Peiikai). MNG aliases host VM (mach_vm_remap) and protects pages
// (fault handler); here virtual pools are a GPU-side page table over device-local memory and dirty pages come from
// GetWriteWatch (mem_written_pages), so neither is needed.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "gfx.h"
#include "host.h"
#include "nvn_api.h"
#include "nvn_pool_index.h"
#include "vk.h"
#include "vk_blocks.h"
#include "vk_bury.h"
#include "vk_landing.h"
#include "vk_pagegen.h"
#include "vk_poolmap.h"
#include "vk_room.h"
#include "vk_shadow.h"
#include "vk_upload.h"
#include "vk_exec.h"
#include "wb_merge_spv.h"
#include "platform/platform.h"

// Timestamps for the tracking cost, in ns; qpc_ms converts.
static uint64_t qpc(void) { return plat_now_ns(); }

static double qpc_ms(uint64_t ticks) { return (double)ticks / 1e6; }

// ---------------------------------------------------------------- pools
enum { POOL_IMPORT = 1, POOL_PHYS, POOL_VIRT };
enum { MS_NONE, MS_ON, MS_REFUSED };

typedef struct { struct PoolRec *phys; uint64_t off; } VPage;   // virtual page -> physical pool and offset

#define FLUSH_RANGES 32                // flush ranges a mirrored pool keeps between two syncs (flush_add)
typedef struct { uint64_t lo, hi; } FlushRange;
#define MASK_SLOTS 4                   // change-mask slots of a mirrored pool (PoolRec.kbuf)

typedef struct PoolRec {
    const pool_t *key;
    int kind;
    int quick;                         // pool_lock: its number in vk_poolmap.c
    uint32_t flags;
    uint64_t lo, size;                 // GPU address range of the pool
    uint64_t import_lo, import_hi;     // POOL_IMPORT: the imported host range (aligned outwards)
    VkBuffer buf;
    VkDeviceMemory mem;                // POOL_IMPORT
    VmaAllocation alloc;               // POOL_PHYS
    VPage *pt;                         // POOL_VIRT: size / 64 KiB entries
    uint64_t npages;
    volatile int32_t used;                // resolved at least once: the GPU may still read it at finalize
    uint8_t dying;                     // pool_lock: its teardown is queued for the replay thread (vk_pool_fini_begin)
    // VRAM mirror (POOL_IMPORT, "VRAM mirror" below). mstate and mbuf change on the replay thread only.
    uint8_t mstate;                    // MS_NONE until the first buffer use, then MS_ON or MS_REFUSED (refused for
                                       // room: MS_ON later from mirror_retry_pass, at a submission's start)
    uint8_t rwhy;                      // MS_REFUSED for room (MR_BUDGET, MR_ALLOC): the reason, while on the retry list
    uint8_t rlisted;                   // pool_lock: on the retry list (rlist)
    uint8_t rearmed;                   // replay: mirror_create called by mirror_retry_pass
    uint8_t rfails;                    // replay: refusals for room so far, for the retry backoff
    uint64_t rafter;                   // replay: the frame before which no retry
    VkBuffer mbuf;                     // MS_ON: device-local copy of [import_lo, import_hi), same offsets as buf
    VmaAllocation malloc_;
    uint32_t acc_sub;                  // replay: the last submission that synced the mirror (mirror_sync)
    uint32_t wb_sub;                   // replay: the last submission that wrote mirror bytes back to guest memory
    uint32_t mk_sub;                   // replay: the submission that made the mirror (written before mstate turns MS_ON)
    uint32_t mgen;                     // every page write up to this generation is in the mirror
                                       // (or in a copy queued before its next use)
    // Lazy granules (TOTK_MIRROR_LAZY, "lazy granules" below): one bit per 64 KiB granule of [import_lo, import_hi), set
    // under mirror_lock at the granule's first use as a buffer and read without it (bits only turn on). gleft: the
    // granules not used yet (0: the whole mirror is kept); gbytes: the bytes of those used. gsub, verify mode only: the
    // submission of each granule's first use.
    uint64_t *gmap;
    uint32_t *gsub;
    uint32_t ngran, gleft;
    uint64_t gbytes;
    FlushRange fl[FLUSH_RANGES + 1];   // flush_lock: nvnMemoryPoolFlushMappedRange pages not copied yet (flush_add)
    int fl_n;                          // flush_lock: ranges in fl; read without the lock to skip an empty list
    uint64_t fl_calls, fl_sum;         // flush_lock: the calls and bytes behind fl, for mirror_sync's statistics
    // Change masks of the write-back merges (replay thread, "change masks" below): MASK_SLOTS slots of one bit per
    // word of the mirror, slot = value % MASK_SLOTS; kstamp: the value whose merges set the slot's bits, 0 none.
    VkBuffer kbuf;
    VmaAllocation kalloc;
    uint64_t kslot;                    // bytes of one slot, aligned for a storage binding
    uint64_t kstamp[MASK_SLOTS];
    uint8_t kfail;                     // the allocation failed: merges of this pool stay unmasked
    ShadowPool sh;                     // POOL_IMPORT with shadow storage: buf is sh.buffer
} PoolRec;

static void mirror_forget(PoolRec *r);   // pool_lock exclusive: off the mirrored list
static void retry_forget(PoolRec *r);    // pool_lock exclusive: off the retry list
static int shadow_on;                    // imported pools get shadow storage instead (vk_shadow.c)
static void pool_retiring(PoolRec *r);  // vk_pool_fini: kept until pool_retire (or vk_mem_shutdown)
static void pool_retire(void *arg);    // completion thread: destroys a finalized pool's record

static void grow(void **arr, int *cap, size_t elem) {
    *cap = *cap ? *cap * 2 : 16;
    void *n = realloc(*arr, (size_t)*cap * elem);
    if (!n) rt_fatal("vk: out of memory (memory bookkeeping)");
    *arr = n;
}

static PlatMutex pool_lock = PLAT_MUTEX_INIT;
// Every change to the index or a page table is made between pm_begin and pm_end, with pool_lock held exclusively.
// Bumped when a buffer use may get another buffer for the same span (a mirror created, refused or forgotten) and at
// every submission's start (mirror syncs are per submission). vk_mem_gen: both together.
static uint64_t mirror_gen;
static pidx pool_index;                // POOL_IMPORT, POOL_PHYS and POOL_VIRT records by GPU address
static volatile int64_t n_dying_resolves;   // lookups that found a record whose teardown is queued (vk_mem_dying_resolves)
static PoolRec **phys_list;            // physical pools by key, for MapVirtual requests
static int nphys, cap_phys;
static int32_t n_imports, n_import_failures;
static PFN_vkGetMemoryHostPointerPropertiesEXT p_host_props;

static VkBufferUsageFlags pool_usage(const VkCtx *c) {
    VkBufferUsageFlags u = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                           VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT |
                           VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                           VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
                           VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
    if (c->has_transform_feedback)
        u |= VK_BUFFER_USAGE_TRANSFORM_FEEDBACK_BUFFER_BIT_EXT | VK_BUFFER_USAGE_TRANSFORM_FEEDBACK_COUNTER_BUFFER_BIT_EXT;
    if (c->has_conditional_rendering) u |= VK_BUFFER_USAGE_CONDITIONAL_RENDERING_BIT_EXT;
    return u;
}

static int memory_type(const VkCtx *c, uint32_t bits, VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < c->mem_props.memoryTypeCount; i++)
        if ((bits >> i & 1) && (c->mem_props.memoryTypes[i].propertyFlags & want) == want) return (int)i;
    for (uint32_t i = 0; i < c->mem_props.memoryTypeCount; i++)
        if (bits >> i & 1) return (int)i;
    return -1;
}

// The memory types a host pointer can be imported as (vkGetMemoryHostPointerPropertiesEXT) are asked once and kept:
// every pool lies in guest memory reserved the same way (memory.c), so the answer is the same for each, and on the
// NVIDIA driver the query cost as much as the import itself (Metroid Prime 4 Recomp 1542a37: about 25 ms per pool
// through a save load). A pool whose import fails with the kept types asks again. Pools are created on several game
// threads without a common lock: the kept answer is one word, read and written atomically.
static uint32_t host_bits;   // memory types of the last successful query; 0: not asked yet
static int import_pool_q(VkCtx *c, PoolRec *r, uint64_t addr, uint64_t size, uint32_t kept);

// CPU-visible storage: the guest pages themselves become the buffer's memory (VK_EXT_external_memory_host).
static int import_pool(VkCtx *c, PoolRec *r, uint64_t addr, uint64_t size) {
    if (shadow_on) {
        if (!shadow_make(c, &r->sh, addr, addr + size, pool_usage(c))) return 0;
        r->import_lo = r->sh.m.lo, r->import_hi = r->sh.m.hi, r->buf = r->sh.buffer;
        plat_inc32(&n_imports);
        return 1;
    }
    uint32_t kept = __atomic_load_n(&host_bits, __ATOMIC_RELAXED);
    if (import_pool_q(c, r, addr, size, kept)) return 1;
    return kept && import_pool_q(c, r, addr, size, 0);
}

// kept: the memory types to import as without asking the driver, failing quietly (import_pool asks again); 0 asks,
// and keeps the answer on success.
static int import_pool_q(VkCtx *c, PoolRec *r, uint64_t addr, uint64_t size, uint32_t kept) {
    if (!p_host_props)
        p_host_props = (PFN_vkGetMemoryHostPointerPropertiesEXT)vkGetDeviceProcAddr(c->device, "vkGetMemoryHostPointerPropertiesEXT");
    uint64_t al = c->min_imported_host_alignment ? c->min_imported_host_alignment : 0x1000;
    r->import_lo = addr & ~(al - 1);
    r->import_hi = (addr + size + al - 1) & ~(al - 1);
    uint64_t n = r->import_hi - r->import_lo;
    // TOTK_HEAP_LAZY: the caller's mem_thaw committed the pool's own chunks; an alignment above 4 KiB can widen the
    // import into a neighbouring chunk the game never touched, and the driver refuses reserved pages.
    mem_heap_commit(r->import_lo, n);
    VkMemoryHostPointerPropertiesEXT hp = {.sType = VK_STRUCTURE_TYPE_MEMORY_HOST_POINTER_PROPERTIES_EXT,
                                           .memoryTypeBits = kept};
    VkResult res = kept ? VK_SUCCESS
                 : p_host_props ? p_host_props(c->device, VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT,
                                               (void *)(uintptr_t)r->import_lo, &hp)
                                : VK_ERROR_EXTENSION_NOT_PRESENT;
    if (res != VK_SUCCESS || !hp.memoryTypeBits) {
        rt_log("vk: pool %#llx+%#llx: host pointer not importable (%d)", (unsigned long long)addr, (unsigned long long)size, (int)res);
        return 0;
    }
    VkExternalMemoryBufferCreateInfo eb = {.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO,
                                           .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT};
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .pNext = &eb, .size = n,
                             .usage = pool_usage(c), .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
    if ((res = vkCreateBuffer(c->device, &bi, NULL, &r->buf)) != VK_SUCCESS) {
        if (!kept) rt_log("vk: pool %#llx: vkCreateBuffer for the import failed (%d)", (unsigned long long)addr, (int)res);
        return 0;
    }
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(c->device, r->buf, &req);
    int type = memory_type(c, req.memoryTypeBits & hp.memoryTypeBits,
                           VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (type < 0 || req.size > n) {
        if (!kept)
            rt_log("vk: pool %#llx: no memory type for the import (buffer %#x, host %#x, size %#llx of %#llx)",
               (unsigned long long)addr, req.memoryTypeBits, hp.memoryTypeBits, (unsigned long long)req.size,
               (unsigned long long)n);
        vkDestroyBuffer(c->device, r->buf, NULL);
        r->buf = VK_NULL_HANDLE;
        return 0;
    }
    VkImportMemoryHostPointerInfoEXT im = {.sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT,
                                           .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT,
                                           .pHostPointer = (void *)(uintptr_t)r->import_lo};
    VkMemoryAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext = &im, .allocationSize = n,
                               .memoryTypeIndex = (uint32_t)type};
    if ((res = vkAllocateMemory(c->device, &ai, NULL, &r->mem)) != VK_SUCCESS ||
        (res = vkBindBufferMemory(c->device, r->buf, r->mem, 0)) != VK_SUCCESS) {
        if (!kept) rt_log("vk: pool %#llx+%#llx: host memory import failed (%d)", (unsigned long long)addr, (unsigned long long)size, (int)res);
        if (r->mem) vkFreeMemory(c->device, r->mem, NULL);
        vkDestroyBuffer(c->device, r->buf, NULL);
        r->buf = VK_NULL_HANDLE;
        r->mem = VK_NULL_HANDLE;
        return 0;
    }
    if (!kept) __atomic_store_n(&host_bits, hp.memoryTypeBits, __ATOMIC_RELAXED);
    plat_inc32(&n_imports);
    return 1;
}

// Physical pool: device-local memory of the pool size that both buffers and optimal-tiling images can be bound to.
static int alloc_physical(VkCtx *c, PoolRec *r) {
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = r->size, .usage = pool_usage(c),
                             .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
    VkResult res = vkCreateBuffer(c->device, &bi, NULL, &r->buf);
    if (res != VK_SUCCESS) { rt_log("vk: physical pool: vkCreateBuffer failed (%d)", (int)res); return 0; }
    VkMemoryRequirements rb;
    vkGetBufferMemoryRequirements(c->device, r->buf, &rb);
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                            .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {256, 256, 1}, .mipLevels = 1, .arrayLayers = 1,
                            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT};
    VkDeviceImageMemoryRequirements di = {.sType = VK_STRUCTURE_TYPE_DEVICE_IMAGE_MEMORY_REQUIREMENTS, .pCreateInfo = &ii};
    VkMemoryRequirements2 ri = {.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
    vkGetDeviceImageMemoryRequirements(c->device, &di, &ri);
    uint32_t bits = rb.memoryTypeBits & ri.memoryRequirements.memoryTypeBits;
    if (!bits) bits = rb.memoryTypeBits;
    VkDeviceSize align = NVN_VPOOL_PAGE;
    if (rb.alignment > align) align = rb.alignment;
    if (ri.memoryRequirements.alignment > align) align = ri.memoryRequirements.alignment;
    VkMemoryRequirements req = {.size = (rb.size + align - 1) & ~(align - 1), .alignment = align, .memoryTypeBits = bits};
    VmaAllocationCreateInfo aci = {.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT,
                                   .requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT};
    if ((res = vmaAllocateMemory(c->vma, &req, &aci, &r->alloc, NULL)) != VK_SUCCESS ||
        (res = vmaBindBufferMemory(c->vma, r->alloc, r->buf)) != VK_SUCCESS) {
        rt_log("vk: physical pool of %#llx bytes: device-local allocation failed (%d)", (unsigned long long)r->size, (int)res);
        if (r->alloc) vmaFreeMemory(c->vma, r->alloc);
        vkDestroyBuffer(c->device, r->buf, NULL);
        r->buf = VK_NULL_HANDLE;
        r->alloc = NULL;
        return 0;
    }
    if (vk_fix_zero()) {   // Switch pool memory starts zeroed; once per pool, not per image placed in it
        VkCommandBuffer cb = vk_upload_begin();
        vkCmdFillBuffer(cb, r->buf, 0, VK_WHOLE_SIZE, 0);
        VkMemoryBarrier2 mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
                               .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT, .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                               .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT};
        VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &mb};
        vkCmdPipelineBarrier2(cb, &di);
        vk_upload_end();
    }
    return 1;
}

int vk_fix_zero(void) {
    static int on = -1;
    if (on < 0) {
        on = cfg_bool("TOTK_FIX_ZERO");
    }
    return on;
}

static int rec_class(const PoolRec *r) {
    if (r->kind != POOL_IMPORT) return VK_MCLS_DEVICE;
    return r->flags & NVN_MEMORY_POOL_FLAGS_CPU_NO_ACCESS ? VK_MCLS_HOST_NOACC
         : r->flags & NVN_MEMORY_POOL_FLAGS_CPU_CACHED ? VK_MCLS_HOST_CACHED : VK_MCLS_HOST_UNC;
}

// What a pool address is to the replay changed: the draws' remembered bindings go.
static void pools_begin(void) {
    pm_begin();
    vk_bind_epoch_bump();
}

static void index_put(PoolRec *r) {
    pidx_ent old, e = {.lo = r->lo, .hi = r->lo + r->size, .base = r->lo, .buf = r, .gpu = r->lo, .key = r->key};
    PmPool m = {.lo = e.lo, .hi = e.hi, .base = r->lo, .end = e.hi, .buffer = r->buf, .alloc = r->alloc, .cls = rec_class(r),
                .ask = !r->buf};
    if (r->kind == POOL_IMPORT) m.base = r->import_lo, m.end = r->import_hi, m.pool = r;
    pools_begin();
    if (pidx_remove(&pool_index, r->key, &old)) pm_remove(((PoolRec *)old.buf)->quick);     // initialized again, not finalized
    if (!pidx_insert(&pool_index, &e)) rt_fatal("vk: out of memory for the pool index");
    r->quick = pm_add(&m);
    pm_end();
}

static PoolRec *phys_find(const pool_t *key) {
    for (int i = 0; i < nphys; i++) if (phys_list[i]->key == key) return phys_list[i];
    return NULL;
}

static void destroy_rec(VkCtx *c, PoolRec *r) {
    if (r->mbuf) vmaDestroyBuffer(c->vma, r->mbuf, r->malloc_);
    if (r->kbuf) vmaDestroyBuffer(c->vma, r->kbuf, r->kalloc);
    if (r->sh.buffer) shadow_free(c, &r->sh), r->buf = VK_NULL_HANDLE;
    if (r->buf) vkDestroyBuffer(c->device, r->buf, NULL);
    if (r->mem) vkFreeMemory(c->device, r->mem, NULL);
    if (r->alloc) vmaFreeMemory(c->vma, r->alloc);
    free(r->pt);
    free(r->gmap);
    free(r->gsub);
    free(r);
}

int vk_pool_init(pool_t *p) {
    VkCtx *c = vk_ctx();
    if (!c) { rt_log("vk: MemoryPoolInitialize before vk_init"); return 0; }
    // The GPU never sees a GPU_NO_ACCESS pool, except a physical one (0x189; 1.4.3 also 0x18c, CPU-visible) through the
    // virtual pools that map it. Either gets device-local memory: 1.4.3's CPU never writes its 0x18c pool's storage
    // (unchanged over 3600 frames of the intro), so the guest storage and the GPU copy need no sync.
    if ((p->flags & NVN_MEMORY_POOL_FLAGS_GPU_NO_ACCESS) && !(p->flags & NVN_MEMORY_POOL_FLAGS_PHYSICAL)) return 1;
    // A pool of zero bytes (TotK makes some now and then) holds no address the GPU can use: it gets no record. A record
    // would import 0 bytes (invalid usage; the driver refuses the memory) and put an empty range into the index at the
    // pool's address, where a lookup of the pool that starts there found the empty one first. vk_pool_fini finds no
    // record for it and does nothing.
    if (!p->size) return 1;
    PoolRec *r = calloc(1, sizeof *r);
    if (!r) rt_fatal("vk: out of memory for a pool record");
    r->key = p;
    r->flags = p->flags;
    r->lo = (uintptr_t)p->mem;
    r->size = p->size;
    int ok;
    if (p->flags & NVN_MEMORY_POOL_FLAGS_VIRTUAL) {
        r->kind = POOL_VIRT;
        r->npages = p->size / NVN_VPOOL_PAGE;
        r->pt = calloc(r->npages ? r->npages : 1, sizeof *r->pt);
        ok = r->pt != NULL;
    } else if (p->flags & NVN_MEMORY_POOL_FLAGS_PHYSICAL) {
        r->kind = POOL_PHYS;
        ok = alloc_physical(c, r);
    } else {
        r->kind = POOL_IMPORT;
        mem_thaw((uintptr_t)p->mem, p->size);   // the import may need write access to the pages
        ok = import_pool(c, r, (uintptr_t)p->mem, p->size);
        if (!ok) {
            // Not fatal for the game: the pool works for the CPU, and vk_mem_resolve reports its addresses as unbacked.
            long n = plat_inc32(&n_import_failures);
            if (n <= 8) rt_log("vk: pool %p (flags %#x, %#llx bytes) has no GPU buffer (%ld so far)", (void *)p->mem,
                               p->flags, (unsigned long long)p->size, n);
            r->buf = VK_NULL_HANDLE;
            ok = 1;
        }
    }
    if (!ok) { free(r->pt); free(r); return 0; }
    plat_mutex_lock(&pool_lock);
    index_put(r);
    if (r->kind == POOL_PHYS) {
        if (nphys == cap_phys) {
            cap_phys = cap_phys ? cap_phys * 2 : 16;
            phys_list = realloc(phys_list, (size_t)cap_phys * sizeof *phys_list);
            if (!phys_list) rt_fatal("vk: out of memory for the physical pool list");
        }
        phys_list[nphys++] = r;
    }
    plat_mutex_unlock(&pool_lock);
    return 1;
}

static uint32_t msub;                  // the VRAM mirror section's submission number (defined there)

// queued: the replay thread's half of a teardown vk_pool_fini_begin queued (vk_backend.c vk_be_pool_fini).
static void pool_fini(const pool_t *p, int queued) {
    VkCtx *c = vk_ctx();
    if (!c) return;
    pidx_ent e;
    plat_mutex_lock(&pool_lock);
    pools_begin();
    PoolRec *r = pidx_remove(&pool_index, p, &e) ? e.buf : NULL;
    if (r && pm_remove(r->quick)) r->used = 1;
    if (r && r->mstate == MS_ON) mirror_forget(r);
    if (r && r->rlisted) retry_forget(r);
    if (r && r->kind == POOL_PHYS) {
        for (int i = 0; i < nphys; i++)
            if (phys_list[i] == r) { phys_list[i] = phys_list[--nphys]; break; }
        for (int i = 0; i < pool_index.n; i++) {   // virtual pages that still map it become unmapped
            PoolRec *v = pool_index.e[i].buf;
            if (v->kind != POOL_VIRT) continue;
            for (uint64_t k = 0; k < v->npages; k++)
                if (v->pt[k].phys == r) v->pt[k].phys = NULL;
        }
    }
    pm_end();
    plat_mutex_unlock(&pool_lock);
    if (!r) return;
    const char *store = r->mstate == MS_ON ? "VRAM mirror" : r->sh.buffer ? "shadow" : "no copy";   // the slow-drain line
    int s_touched = 0;
    uint64_t s_last = r->sh.buffer ? shadow_leave(&r->sh, &s_touched) : 0;
    if (r->kind == POOL_IMPORT) mem_thaw(r->lo, r->size);   // the storage goes back to the guest writable
    // Images cut from this range go first; a used buffer or memory waits until the GPU is done with it, since the
    // guest gets the storage back when this returns.
    vk_texture_range_gone(r->lo, r->size, r->alloc);
    // Queued, the guest got the storage back when vk_pool_fini_begin returned, so a wait here protects nothing and
    // would hold the replay behind the GPU. The record goes by completion below; the open upload batch (a texture
    // upload may read the import buffer) is submitted first, so the retire value's signal covers it in queue order.
    // Not queued, a used buffer or memory is waited for here: TOTK_POOL_FINI_MARKER=1 (default) submits the open
    // upload batch and waits for a queue marker (vk_sync.c vk_queue_marker_wait) with the queue lock released, so the
    // recorder, the present thread and other uploads keep queueing work during the drain; 0 waits for the batch's
    // fence and then vkQueueWaitIdle under the queue lock, as before. Both cover every command submitted before them.
    // The GPU never touches the guest storage of a pool with a shadow, and vk_gpu_written no longer finds the pool. So it
    // waits only for the newest submission that uses the shadow, and most often there is nothing to wait for: draining
    // the queue took an integrated GPU 4 to 8 ms a teardown. The submission being recorded has no value yet to wait for.
    if (queued) vk_upload_flush(0);
    else if (r->used && r->kind != POOL_VIRT && r->sh.buffer && !s_touched && s_last <= vk_sync_issued()) {
        if (s_last > vk_sync_fence_done()) {
            uint64_t t0 = plat_now_ns();
            vk_sync_fence_wait(s_last, UINT64_MAX);
            vk_wait_note(VKW_FINI, plat_now_ns() - t0);
        } else {
            vk_wait_note(VKW_FINI, 0);
        }
    } else if (r->used && r->kind != POOL_VIRT) {
        static int marker = -1;
        if (marker < 0) {
            int m = rt_knob("POOL_FINI_MARKER", "1") != 0;
            rt_log("mem: pool teardowns wait for %s (TOTK_POOL_FINI_MARKER=%d)",
                   m ? "a queue marker outside the queue lock" : "the idle queue under the queue lock", m);
            __atomic_store_n(&marker, m, __ATOMIC_RELAXED);
        }
        uint64_t t0 = plat_now_ns(), iss0 = vk_sync_issued(), done0 = vk_sync_fence_done();
        if (marker) {
            vk_upload_flush(0);
            vk_queue_marker_wait();
        } else {
            vk_upload_flush(1);
            vk_queue_lock();
            vk_queue_fini_hold(1);
            vkQueueWaitIdle(c->gfx_queue);
            vk_queue_fini_hold(0);
            vk_queue_unlock();
        }
        uint64_t dt = plat_now_ns() - t0;
        vk_wait_note(VKW_FINI, dt);
        // The slow drains, for sizing what a per-pool wait would save: the pool's kind and storage, how far the GPU was
        // behind the submissions then, and when the replay last synced its mirror (submissions before the current one).
        static volatile int32_t slow_logged;
        if (dt >= 2000000 && plat_inc32(&slow_logged) <= 32)
            rt_log("mem: pool teardown drain %.2f ms: %s pool %#llx bytes, %s; submitted %llu, done %llu at the start%s%u",
                   dt / 1e6, r->kind == POOL_IMPORT ? "import" : "physical", (unsigned long long)r->size,
                   store, (unsigned long long)iss0,
                   (unsigned long long)done0, r->mstate == MS_ON ? "; mirror last synced submissions ago: " : "; -",
                   r->mstate == MS_ON ? __atomic_load_n(&msub, __ATOMIC_RELAXED) - __atomic_load_n(&r->acc_sub, __ATOMIC_RELAXED) : 0u);
    }
    vk_mem_collect();
    // The record, its buffers and its memory outlive the submission being recorded, of any pool kind. The wait above
    // covers submitted work only. With the synchronous replay another game thread may be recording right now, and that
    // recording may already name this pool: a mirrored pool's sync copies and write-backs, an import pool's buffer
    // through a texture upload or a released cache entry (vk_texture.c slot_resolve), a physical pool's memory under
    // the images vk_texture_range_gone just deferred to that submission. The game frees a pool only once its own GPU
    // work is done, so only the port's work can name it. Freed here, the submission ran with freed memory. A shadow
    // with a deferred copy (TOTK_SHADOW_DEFER) is named by the queue (dq) until the prologue of that submission.
    pool_retiring(r);
    vk_completion_add_free(bury_value(), pool_retire, r);
}

void vk_pool_fini(pool_t *p) { pool_fini(p, 0); }

// Asynchronous replay, game thread (vk_backend.c vk_be_pool_fini): the record stays in the index for the items queued
// before the teardown, marked dying, and the replay thread finishes it with vk_pool_fini_queued in queue order. From now
// on lookups of it go to the index, which counts them. Returns 0 when the pool has no record (nothing to queue), else its range and
// whether it is physical (virtual pools' textures may sit on its memory: vk_texture_range_gone's alloc test).
int vk_pool_fini_begin(const pool_t *p, uint64_t *lo, uint64_t *size, int *phys) {
    if (!vk_ctx()) return 0;
    PoolRec *r = NULL;
    plat_mutex_lock(&pool_lock);
    for (int i = 0; i < pool_index.n && !r; i++)
        if (pool_index.e[i].key == p) r = pool_index.e[i].buf;
    if (r) {
        r->dying = 1;
        pools_begin(), pm_ask(r->quick), pm_end();
        *lo = r->lo, *size = r->size, *phys = r->kind == POOL_PHYS;
    }
    int import = r && r->kind == POOL_IMPORT;
    plat_mutex_unlock(&pool_lock);
    if (import) mem_thaw(*lo, *size);   // as vk_pool_fini: the storage goes back to the guest writable now
    return r != NULL;
}

// Replay thread: the rest of the teardown, keyed by the pool object's address, which is never dereferenced (the game
// may have reused the object).
void vk_pool_fini_queued(const pool_t *key) { pool_fini(key, 1); }

uint64_t vk_mem_dying_resolves(void) { return (uint64_t)__atomic_load_n(&n_dying_resolves, __ATOMIC_RELAXED); }

// Requests were checked by the front end (nvn_pool.c nvnMemoryPoolMapVirtual); apply them in order.
int vk_pool_map_virtual(pool_t *v, int n, const void *requests) {
    const nvn_mapping_t *rq = requests;
    plat_mutex_lock(&pool_lock);
    const pidx_ent *e = pidx_find(&pool_index, (uintptr_t)v->mem, 0);
    PoolRec *r = e && e->key == v ? e->buf : NULL;
    int ok = r && r->kind == POOL_VIRT;
    pools_begin();
    for (int i = 0; ok && i < n; i++) {
        PoolRec *ph = rq[i].physical_pool ? phys_find((const pool_t *)(const void *)rq[i].physical_pool) : NULL;
        if (rq[i].physical_pool && !ph) {
            rt_log("vk: MapVirtual request %d names physical pool %p that has no Vulkan memory", i,
                   (const void *)rq[i].physical_pool);
            ok = 0;
            break;
        }
        uint64_t first = (uint64_t)rq[i].virtual_offset / NVN_VPOOL_PAGE, count = rq[i].size / NVN_VPOOL_PAGE;
        if (first + count > r->npages) { ok = 0; break; }
        for (uint64_t k = 0; k < count; k++)
            r->pt[first + k] = (VPage){ph, ph ? (uint64_t)rq[i].physical_offset + k * NVN_VPOOL_PAGE : 0};
    }
    pm_end();
    plat_mutex_unlock(&pool_lock);
    if (!ok) rt_log("vk: MapVirtual on pool %p failed", (void *)v->mem);
    return ok;
}

// The index's answer, for what vk_poolmap.c has none for: page tables, pools about to go, pools without a buffer, addresses
// outside of any, and everything while the pools change.
static int resolve_locked(uint64_t addr, uint64_t size, VkMemSpan *out);

// resolve_check = 1: every quick answer is compared with the index.
static void resolve_check(uint64_t addr, uint64_t size, const VkMemSpan *quick, uint64_t gen) {
    static int on = -1;
    VkMemSpan s;
    if (on < 0) {
        const char *e = cfg_get("TOTK_RESOLVE_CHECK");
        on = e && *e && strcmp(e, "0");
        if (on) rt_log("mem: quick pool lookups are compared with the index (TOTK_RESOLVE_CHECK)");
    }
    if (!on) return;
    int same = resolve_locked(addr, size, &s) && s.buffer == quick->buffer && s.offset == quick->offset && s.avail == quick->avail &&
               s.alloc == quick->alloc && s.alloc_offset == quick->alloc_offset && s.cls == quick->cls && s.pool == quick->pool;
    if (!same && pm_gen() == gen) rt_fatal("vk: quick lookup of 0x%llx differs from the pool index", (unsigned long long)addr);
}

int vk_mem_resolve(uint64_t addr, uint64_t size, VkMemSpan *out) {
    uint64_t gen = pm_gen();
    if (!pm_find(addr, size, out)) return resolve_locked(addr, size, out);
    if (shadow_on && out->pool) shadow_touch(&((PoolRec *)out->pool)->sh);
    resolve_check(addr, size, out, gen);
    return 1;
}

int vk_mem_span_live(const VkMemSpan *sp) {
    return sp->buffer && sp->pool && !sp->alloc && !shadow_on && ((const PoolRec *)sp->pool)->kind == POOL_IMPORT;
}

static int resolve_locked(uint64_t addr, uint64_t size, VkMemSpan *out) {
    memset(out, 0, sizeof *out);
    plat_mutex_lock_shared(&pool_lock);
    const pidx_ent *e = pidx_find(&pool_index, (uintptr_t)addr, size);
    PoolRec *r = e ? e->buf : NULL;
    int ok = 0;
    if (r && r->dying) plat_inc64(&n_dying_resolves);
    if (r && r->kind == POOL_IMPORT && r->buf) {
        out->cls = rec_class(r);
        out->pool = r;
        out->buffer = r->buf;
        out->offset = addr - r->import_lo;
        out->avail = r->import_hi - addr;
        shadow_touch(&r->sh);
        ok = 1;
    } else if (r && r->kind == POOL_PHYS) {
        out->buffer = r->buf;
        out->offset = out->alloc_offset = addr - r->lo;
        out->avail = r->size - out->offset;
        out->alloc = r->alloc;
        out->cls = VK_MCLS_DEVICE;
        ok = 1;
    } else if (r && r->kind == POOL_VIRT) {
        uint64_t rel = addr - r->lo, k = rel / NVN_VPOOL_PAGE;
        if (k < r->npages && r->pt[k].phys) {
            PoolRec *ph = r->pt[k].phys;
            if (ph->dying) plat_inc64(&n_dying_resolves);
            uint64_t off = r->pt[k].off + rel % NVN_VPOOL_PAGE, end = r->pt[k].off + NVN_VPOOL_PAGE;
            for (uint64_t j = k + 1; j < r->npages && r->pt[j].phys == ph && r->pt[j].off == end; j++) end += NVN_VPOOL_PAGE;
            out->buffer = ph->buf;
            out->offset = out->alloc_offset = off;
            out->avail = end - off;
            out->alloc = ph->alloc;
            out->cls = VK_MCLS_DEVICE;
            ok = out->avail >= size;
            if (ok && !ph->used) plat_xchg32(&ph->used, 1);   // read first: the flag is only ever set
        }
    }
    if (ok && !r->used) plat_xchg32(&r->used, 1);
    plat_mutex_unlock_shared(&pool_lock);
    if (!ok) memset(out, 0, sizeof *out);
    return ok;
}

uint64_t vk_mem_gen(void) {
    return pm_gen() + __atomic_load_n(&mirror_gen, __ATOMIC_ACQUIRE);
}

uint64_t vk_mem_pool_gen(void) { return pm_gen(); }

// ---------------------------------------------------------------- census
static volatile int64_t traffic[VK_MCLS_N][VK_MUSE_N];

static _Thread_local int64_t (*count_to)[VK_MUSE_N];

// Every caller is the replay (vk_exec*, under vk_sync_submit's lock), about ten adds per draw: one writer at a time, so
// a plain add, not a locked one. An add racing the census's reset may be lost. Threads recording chunks in parallel
// count into their own arrays (vk_mem_count_local), added with atomics once per chunk.
int vk_mem_counting = 1;

void vk_mem_count_add(int cls, int use, uint64_t bytes) {
    if ((unsigned)cls >= VK_MCLS_N || (unsigned)use >= VK_MUSE_N) return;
    if (count_to) count_to[cls][use] += (int64_t)bytes;
    else __atomic_store_n(&traffic[cls][use], __atomic_load_n(&traffic[cls][use], __ATOMIC_RELAXED) + (int64_t)bytes,
                          __ATOMIC_RELAXED);
}

void vk_mem_count_local(int64_t (*acc)[VK_MUSE_N]) { count_to = acc; }

void vk_mem_count_flush(int64_t (*acc)[VK_MUSE_N]) {
    for (int c = 0; c < VK_MCLS_N; c++)
        for (int u = 0; u < VK_MUSE_N; u++)
            if (acc[c][u]) __atomic_fetch_add(&traffic[c][u], acc[c][u], __ATOMIC_RELAXED), acc[c][u] = 0;
}

static void flag_names(uint32_t f, char *buf, size_t n) {
    static const char *const names[] = {"CPU_NO_ACCESS", "CPU_UNCACHED", "CPU_CACHED", "GPU_NO_ACCESS", "GPU_UNCACHED",
                                        "GPU_CACHED", "SHADER_CODE", "COMPRESSIBLE", "PHYSICAL", "VIRTUAL"};
    size_t k = 0;
    buf[0] = 0;
    for (int i = 0; i < 10; i++)
        if (f >> i & 1) k += (size_t)snprintf(buf + k, k < n ? n - k : 0, "%s%s", k ? "|" : "", names[i]);
    if (!k) snprintf(buf, n, "none");
}

// One line per (kind, flags) group of the live pools, then the bytes the replay bound or copied per frame by pool
// class since the previous census (the first one: since frame 1200). Logged at frame 1800 (in the world from the
// run-game saves), at frame 600, and with TOTK_TRACE=perf every 1800 frames.

static void mirror_log(uint64_t frame);

static void vram_log(uint64_t frame);

static volatile uint64_t mirror_frame;   // the frame vk_mem_census last saw, for mirror_sync's log lines

void vk_mem_census(uint64_t frame) {
    mirror_frame = frame;
    room_frame(frame);
    heap_meter_frame();
    static uint64_t window_start;
    if ((rt_trace & RT_TRACE_PERF) && frame % 600 == 0) vram_log(frame);
    if ((rt_trace & RT_TRACE_PERF) ? frame % 60 == 0 : frame == 600 || frame == 1800)
        mirror_log(frame), shadow_log(frame);   // mirror_log also logs the write-watch line
    if (frame == 1200) {   // loading is over: the first window starts here
        for (int c = 0; c < VK_MCLS_N; c++)
            for (int u = 0; u < VK_MUSE_N; u++) plat_xchg64(&traffic[c][u], 0);
        window_start = frame;
        return;
    }
    // Frame 600 as well: runs on slow machines end before 1800.
    if (frame != 600 && (frame % 1800 || !(frame == 1800 || (rt_trace & RT_TRACE_PERF)))) return;
    typedef struct { int kind; uint32_t flags; uint64_t n, bytes; } Group;
    Group g[64];
    int ng = 0;
    uint64_t total[4] = {0}, count[4] = {0};
    plat_mutex_lock_shared(&pool_lock);
    for (int i = 0; i < pool_index.n; i++) {
        const PoolRec *r = pool_index.e[i].buf;
        int j = 0;
        while (j < ng && (g[j].kind != r->kind || g[j].flags != r->flags)) j++;
        if (j == ng && ng < 64) g[ng++] = (Group){r->kind, r->flags, 0, 0};
        if (j < ng) g[j].n++, g[j].bytes += r->size;
        total[r->kind] += r->size, count[r->kind]++;
    }
    plat_mutex_unlock_shared(&pool_lock);
    rt_log("mem: census at frame %llu: import %llu pools %.1f MiB (%d without a GPU buffer), physical %llu pools %.1f MiB, "
           "virtual %llu pools %.1f MiB of address space",
           (unsigned long long)frame, (unsigned long long)count[POOL_IMPORT], total[POOL_IMPORT] / 1048576.0,
           n_import_failures, (unsigned long long)count[POOL_PHYS], total[POOL_PHYS] / 1048576.0,
           (unsigned long long)count[POOL_VIRT], total[POOL_VIRT] / 1048576.0);
    // The baseline for the commit a crash report prints: a crash far above it points at growth during play.
    double proc, used, limit;
    plat_commit_info(&proc, &used, &limit);
    uint64_t room = vk_mem_host_room();
    rt_log("mem: commit at frame %llu: this process %.0f MB, the system %.0f of %.0f MB; room for device memory %s%.0f MiB",
           (unsigned long long)frame, proc, used, limit, room == UINT64_MAX ? "not counted " : "",
           room == UINT64_MAX ? 0.0 : room / 1048576.0);
    heap_meter_log(frame);
    if (frame == 600) heap_meter_tree(0);
    if (mem_heap_lazy()) {   // what the heap's first-use commits (memory.c heap_fault) cost and saved so far
        uint64_t nf, ns, hc, hs;
        mem_heap_lazy_stats(&nf, &ns, &hc, &hs);
        rt_log("mem: heap at frame %llu: %llu of %llu MiB committed, %llu first-use faults, %.1f ms in all",
               (unsigned long long)frame, (unsigned long long)(hc >> 20), (unsigned long long)(hs >> 20),
               (unsigned long long)nf, ns / 1e6);
    }
    // Per heap, what VMA holds (blocks, and the allocations inside them) beside what the driver counts for the process:
    // usage above VMA's blocks is the driver's own memory (pipelines, command buffers, descriptor pools).
    VkCtx *vc = vk_ctx();
    if (vc && vc->vma) {
        VmaBudget vb[VK_MAX_MEMORY_HEAPS];
        vmaGetHeapBudgets(vc->vma, vb);
        for (uint32_t h = 0; h < vc->mem_props.memoryHeapCount && h < VK_MAX_MEMORY_HEAPS; h++)
            rt_log("mem: heap %u (flags %#x) at frame %llu: vma %u blocks %.0f MiB, %u allocations %.0f MiB; driver usage "
                   "%.0f of %.0f MiB", h, vc->mem_props.memoryHeaps[h].flags, (unsigned long long)frame,
                   vb[h].statistics.blockCount, vb[h].statistics.blockBytes / 1048576.0, vb[h].statistics.allocationCount,
                   vb[h].statistics.allocationBytes / 1048576.0, vb[h].usage / 1048576.0, vb[h].budget / 1048576.0);
    }
    static const char *const kinds[] = {"", "import", "physical", "virtual"};
    for (int j = 0; j < ng; j++) {
        char f[160];
        flag_names(g[j].flags, f, sizeof f);
        rt_log("mem:   %s %#x %s: %llu pools, %.1f MiB", kinds[g[j].kind], g[j].flags, f, (unsigned long long)g[j].n,
               g[j].bytes / 1048576.0);
    }
    uint64_t frames = window_start && frame > window_start ? frame - window_start : frame;
    if (!vk_mem_counting) {   // TOTK_DRAWCUT on: the table holds nothing worth a line
        for (int c = 0; c < VK_MCLS_N; c++)
            for (int u = 0; u < VK_MUSE_N; u++) plat_xchg64(&traffic[c][u], 0);
        rt_log("mem: traffic not counted (TOTK_DRAWCUT on; =0 counts it)");
        window_start = frame;
        return;
    }
    static const char *const cls[] = {"", "host CPU_NO_ACCESS", "host CPU_UNCACHED", "host CPU_CACHED", "device", "scratch"};
    rt_log("mem: traffic per frame over %llu frames, MiB (bound ranges, not bytes read): class: vertex index uniform "
           "storage indirect copy-src gpu-write cpu-read", (unsigned long long)frames);
    for (int c = 1; c < VK_MCLS_N; c++) {
        double v[VK_MUSE_N];
        for (int u = 0; u < VK_MUSE_N; u++) v[u] = plat_xchg64(&traffic[c][u], 0) / 1048576.0 / (double)(frames ? frames : 1);
        rt_log("mem:   %s: %.2f %.2f %.2f %.2f %.3f %.2f %.2f %.3f", cls[c], v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7]);
    }
    window_start = frame;
}

int vk_mem_span_inplace(const VkMemSpan *sp) {
    const PoolRec *r = sp->pool;
    if (!r || sp->alloc || r->kind != POOL_IMPORT || r->sh.buffer) return 0;
    return sp->buffer == r->buf ? 1 : r->mbuf && sp->buffer == r->mbuf ? 2 : 0;
}

int vk_mem_pool_info(uint64_t addr, uint64_t *lo, uint64_t *size, uint32_t *flags, int *mirrored) {
    plat_mutex_lock_shared(&pool_lock);
    const pidx_ent *e = pidx_find(&pool_index, (uintptr_t)addr, 1);
    const PoolRec *r = e ? e->buf : NULL;
    if (r) *lo = r->lo, *size = r->size, *flags = r->flags, *mirrored = r->mstate == MS_ON;
    plat_mutex_unlock_shared(&pool_lock);
    return r != NULL;
}

// ---------------------------------------------------------------- TOTK_SYNC_AHEAD=1 in place (vk_ahead.h)
// Without shadow storage a GPU write into CPU-visible memory lands in guest memory on the GPU timeline: directly, or
// through the mirror's write-back at the end of the part that wrote it (vk_mem_mirror_part_end) or of its submission
// (vk_mem_mirror_end). Once the frame wait returns a frame early those bytes can still be on their way: vk_landing.c
// knows which, for the invalidates below and the staged mirror syncs. The part of a write (vk_sync_part_seq) is the one
// it was recorded in for an imported pool, and the one whose end merged or copied the range back for a mirror; it is not
// known in a chunked submission and with TOTK_SYNC_AHEAD_PARTS=0.
// A write is plain when it reaches guest memory past the value's change mask: a plain write-back, a merge without a mask,
// a GPU write into a pool without a mirror. Not plain: a word merge that set the mask (wb_merge_record, mode 1), and the
// note of a GPU write into a mirrored pool (vk_mem_gpu_pending), as the merge or the write-back is noted as well.
static PlatMutex aw_lock = PLAT_MUTEX_INIT;   // the counts below; after every other lock of this file
// Run totals (aw_lock): invalidate waits, staged sync bytes and calls, CPU time of the copies, waits for an earlier
// write-back into a synced range; of the waits, those for a part before the writer's last (early), and the staged
// syncs that waited for a write-back of an earlier part of their own value (self)
static uint64_t ah_rd_waits, ah_rd_ns, ah_rd_max, ah_stage_bytes, ah_stage_n, ah_stage_ns, ah_ov_waits, ah_ov_ns, ah_ov_max;
static uint64_t ah_rd_early_n, ah_rd_early_ns, ah_ov_early_n, ah_ov_early_ns, ah_self_n, ah_self_ns, ah_part_merges,
    ah_part_barriers;
static uint64_t ah_inplace_bytes;   // mirror sync bytes still copied from guest memory on the GPU (TOTK_SYNC_AHEAD_MSYNC=0)
// Change masks (TOTK_SYNC_AHEAD_MASK): staged syncs with a masked range, their ranges and words; of the ranges, those
// an earlier value also wrote, and the waits for that value (older); ranges queued again once their writer completed;
// the ranges that waited for their writer instead, by reason (MF_*); masks made and failed, their bytes.
enum { MF_PLAIN, MF_NOMASK, MF_REUSED, MF_SIZE, MF_FULL, MF_N };
static const char *const mf_name[MF_N] = {"plain write-back", "no mask", "slot reused", "size", "resync queue full"};
static int mask_wanted(void);
static uint64_t ah_mask_n, ah_mask_ranges, ah_mask_words, ah_mask_older, ah_older_n, ah_older_ns, ah_resync_n, ah_landed,
    ah_mask_fb[MF_N], ah_mask_pools, ah_mask_fail, ah_mask_bytes;
// Replay thread: the parts of the submission being recorded take part numbers (latched per part, so A/B blocks of
// TOTK_SYNC_AHEAD_PARTS switch between parts), and whether the part noted a GPU write into CPU-visible memory.
static int part_on, part_direct;

static uint64_t part_seq_now(void) { return part_on ? vk_sync_part_seq() : 0; }
int vk_mem_parts_on(void) { return part_seq_now() != 0; }
static void ah_time(uint64_t *n, uint64_t *ns, uint64_t *mx, uint64_t dt) {
    plat_mutex_lock(&aw_lock);
    (*n)++, *ns += dt;
    if (mx && dt > *mx) *mx = dt;
    plat_mutex_unlock(&aw_lock);
}

// The game is about to read this and a GPU write into it is on its way: shadow_read (vk_shadow.c) has the reasons, and
// the rule is the same. Here the submission that writes is known, and waited for instead of the guard, which may be far
// ahead of it. One the game was not told is done does not count: then the game reads before its own wait.
static void ahead_read(uint64_t addr, uint64_t size) {
    uint64_t guard = nvn_sync_ahead_guard();
    if (!guard) return;
    uint64_t done = vk_sync_fence_done(), now = vk_sync_issued();
    int known = land_read_known(addr, size, now);
    Landing l = known ? (Landing){0} : land_newest(addr, addr + size, done, guard + 1);
    if (known || l.value || !land_newest(addr, addr + size, done, UINT64_MAX).value) land_read_note(addr, size, now);
    if (!l.value) return;
    uint64_t t0 = qpc();
    {
        NVN_BLOCKING();
        vk_sync_part_wait(l.part, l.value);
    }
    t0 = qpc() - t0;
    ah_time(&ah_rd_waits, &ah_rd_ns, &ah_rd_max, t0);
    if (l.part && l.part < vk_sync_last_part(l.value)) ah_time(&ah_rd_early_n, &ah_rd_early_ns, NULL, t0);
}

void vk_mem_shadow_read(uint64_t addr, uint64_t size) {
    if (vk_ahead_g.reads && size) ahead_read(addr, size);
    if (vk_ahead_on) vk_ahead_invalidate(addr, size);
    if (shadow_on && size) shadow_read(addr, size);
}

void vk_mem_ahead_log(void) {
    int most;
    uint64_t joined;
    land_stats(&most, &joined);
    plat_mutex_lock(&aw_lock);
    rt_log("mem: sync-ahead in place: the game waited for a GPU write it reads %llu times, %.1f ms in all, longest "
           "%.2f ms; mirror syncs staged on the CPU %.1f MiB in %llu prologues, %.1f ms, waited for an earlier "
           "write-back %llu times, %.1f ms, longest %.2f ms; synced in place %.1f MiB; pending writes at most %d, "
           "joined %llu times", (unsigned long long)ah_rd_waits, qpc_ms(ah_rd_ns), qpc_ms(ah_rd_max), ah_stage_bytes / 1048576.0,
           (unsigned long long)ah_stage_n, qpc_ms(ah_stage_ns), (unsigned long long)ah_ov_waits, qpc_ms(ah_ov_ns),
           qpc_ms(ah_ov_max), ah_inplace_bytes / 1048576.0, most, (unsigned long long)joined);
    rt_log("mem: sync-ahead waits for the writing part: game reads %llu (%.1f ms) and staged syncs %llu (%.1f ms) "
           "waited for a part before their writer's last; staged syncs waited for an earlier part of their own value "
           "%llu times, %.1f ms; parts that merged mirrors back %llu, made GPU writes visible to the CPU %llu",
           (unsigned long long)ah_rd_early_n, qpc_ms(ah_rd_early_ns), (unsigned long long)ah_ov_early_n,
           qpc_ms(ah_ov_early_ns), (unsigned long long)ah_self_n, qpc_ms(ah_self_ns), (unsigned long long)ah_part_merges,
           (unsigned long long)ah_part_barriers);
    if (mask_wanted()) {
        char fbs[256];
        int o = 0;
        for (int k = 0; k < MF_N; k++)
            o += snprintf(fbs + o, sizeof fbs - (size_t)o, "%s%s %llu", k ? ", " : "", mf_name[k],
                          (unsigned long long)ah_mask_fb[k]);
        rt_log("mem: sync-ahead masked syncs %llu (ranges %llu, words %llu; %llu ranges an earlier value also wrote, "
               "waited for it %llu times, %.1f ms), resynced %llu, copied plainly as their writer's part had landed %llu, "
               "fallbacks to the writer's wait by reason %s; masks "
               "%llu (%.1f MiB), failed %llu", (unsigned long long)ah_mask_n, (unsigned long long)ah_mask_ranges,
               (unsigned long long)ah_mask_words, (unsigned long long)ah_mask_older, (unsigned long long)ah_older_n,
               qpc_ms(ah_older_ns), (unsigned long long)ah_resync_n, (unsigned long long)ah_landed, fbs,
               (unsigned long long)ah_mask_pools, ah_mask_bytes / 1048576.0, (unsigned long long)ah_mask_fail);
    }
    plat_mutex_unlock(&aw_lock);
}

int vk_mem_mirror_on(void) { return vk_mirror_on; }

static uint32_t msub;   // the submission being recorded (VRAM mirror section)

static void shadow_gpu(uint64_t addr, uint64_t size, void (*f)(const ShadowPool *p, uint64_t addr, uint64_t size)) {
    plat_mutex_lock_shared(&pool_lock);
    const pidx_ent *e = pidx_find(&pool_index, addr, size);
    const PoolRec *r = e ? e->buf : NULL;
    f(r && r->sh.buffer ? &r->sh : NULL, addr, size);
    plat_mutex_unlock_shared(&pool_lock);
}

void vk_mem_gpu_pending(uint64_t addr, uint64_t size) {
    if (vk_ahead_on) vk_ahead_gpu_write(addr, size, AHW_WRITE, 0);
    if (vk_ahead_g.lag && size) {
        uint64_t f = vk_exec_recording_fence(), seq = f ? part_seq_now() : 0;
        if (seq) part_direct = 1;   // the part's end makes it visible to the CPU (vk_mem_mirror_part_end)
        int plain = 1;
        if (mask_wanted()) {   // into a mirror: the merge's or the write-back's entry says how it reaches guest memory
            plat_mutex_lock_shared(&pool_lock);
            const pidx_ent *e = pidx_find(&pool_index, addr, size);
            const PoolRec *r = e ? e->buf : NULL;
            // Not when the mirror was made in this submission: a parallel chunk worker (TOTK_REPLAY_WORKERS) may have
            // recorded this write against the imported buffer before another one's first use made the mirror.
            if (r && r->kind == POOL_IMPORT && __atomic_load_n(&r->mstate, __ATOMIC_ACQUIRE) == MS_ON &&
                __atomic_load_n(&r->mk_sub, __ATOMIC_RELAXED) != __atomic_load_n(&msub, __ATOMIC_RELAXED))
                plain = 0;
            plat_mutex_unlock_shared(&pool_lock);
        }
        land_put(addr, addr + size, f ? f : vk_sync_issued() + 1, seq, plain);
    }
    if (shadow_on && size) shadow_gpu(addr, size, shadow_gpu_begin);
}

void vk_gpu_written(uint64_t addr, uint64_t size) {
    if (shadow_on && size) shadow_gpu(addr, size, shadow_gpu_end);
    vk_guest_written(addr, size);
}

// ---------------------------------------------------------------- VRAM mirror of buffer-bound pools
// An imported pool keeps vertices, indices, constants
// and storage buffers in system memory, so a discrete GPU reads them over PCIe on every draw (GTX 1050 Ti and RTX
// 3090 Ti: about 110 ms of GPU time per frame in the field). In mirror mode (device class discrete, TOTK_MEMORY) an
// imported pool gets a device-local buffer over its imported range the first time the replay uses it as a vertex,
// index, uniform, storage or indirect buffer (vk_mem_use). From then on those bindings, and the buffer copies, fills
// and uniform updates that touch the pool (vk_mem_pick), use the mirror at the same offsets. Guest memory stays what
// the CPU reads and writes; textures and every host path that reads or writes pool bytes keep using it.
// - CPU -> mirror: the first access of a submission to a mirror syncs it (mirror_sync): the 2 MiB write-watch
//   snapshots of its regions for this epoch (vk_pagegen.c, shared with the texture checks) and every page stamped after the mirror's mgen goes into a copy; so do the
//   nvnMemoryPoolFlushMappedRange ranges, each on its own: one span from the lowest to the highest flush of a 252 MiB
//   pool copied up to the whole pool for a few MiB flushed, 30-50 ms of GPU time over PCIe 3.0 x8 in crowded towns
//   (TOTK_FLUSH_SPAN=1 restores it). Writes between the ranges need no copy: the write watch sees them. The first use
//   copies the whole range. The copies run in a prologue command
//   buffer that vk_sync.c submits right before the part that accessed the mirror first, between full barriers.
//   vk_mem_mirror_begin snaps the regions of the pools the previous submission accessed in a few merged queries.
// - GPU -> guest: what the replay writes into a mirror (storage buffers its shaders write, buffer copies, fills,
//   uniform updates, texture-to-buffer copies: vk_mem_gpu_wrote) goes back into the imported buffer at the end of the
//   submission, exact byte ranges, before the fence signals (vk_mem_mirror_end).
// - TOTK_MEMORY=verify: every submission also copies up to VERIFY_BYTES of mirror pages, round robin, into host memory;
//   at its fence the pages the CPU has not written since their sync are compared with guest memory.
// A pool stays imported when its mirror would not fit the VRAM budget or the system memory left above its floor (vk_room.c), its
// range is not write-watched, it overlaps another pool or the allocation fails. The first two and a failed allocation
// are room that can come back (textures released, other pools freed): those pools get another try later
// (mirror_retry_pass).
// - Lazy granules (TOTK_MIRROR_LAZY=1, default 0; xc2-recomp's XC2_MIRROR_LAZY, MIT): a mirror keeps only the 64 KiB
//   granules the replay has used as a buffer (PoolRec.gmap). Much of what the CPU writes into a mirrored pool is never
//   read by the GPU as a buffer (streaming staging areas, texture storage, which textures upload from guest memory),
//   yet the first use copied the whole pool: about 380 new mirrors after a load, staged on the CPU at 5 GB/s. Now a
//   pool's first use copies nothing by itself; each granule's first use as a binding, copy source or destination, fill
//   or update (mirror_touch, from vk_mem_use and vk_mem_pick with the bytes the command touches) queues a copy of the
//   whole granule into the next prologue, the same copy the whole-range one was, with the same ordering after earlier
//   GPU writes and the same shadow touch; mirror_sync copies the written pages and flush ranges of used granules only.
//   A write mirror_sync skipped lay in a granule not used then, and that granule's first-use copy, which reads guest
//   memory later, holds it. The mirror's allocation stays the whole pool, so the room checks are unchanged.
//   TOTK_MIRROR_LAZY=0: whole-range mirrors; count: granules tracked and logged, copies as with 0. A GPU write into a
//   granule its binding did not mark (vk_mem_gpu_wrote: the write-back would copy stale mirror bytes over guest memory)
//   marks it there and counts as missed; verify mode logs the count with the run totals.
//   Off by default: a reader that declares fewer bytes than the GPU reads gets stale VRAM, which verify mode cannot
//   see (it skips granules not kept). TOTK_MIRROR_LAZY=poison, for tests: lazy, and the prologue fills every new mirror
//   with MIRROR_POISON before any granule copy into it, so such a read shows as broken geometry or colours instead of
//   plausible old bytes.
#define GRAN_SHIFT 16
#define MIRROR_POISON 0x7f7f7f7fu   // a huge float, an index out of every range
#define VERIFY_BYTES (4u << 20)
#define VERIFY_SAMPLES 64
#define VERIFY_LOG 16
enum { MR_BUDGET, MR_UNTRACKED, MR_OVERLAP, MR_ALLOC, MR_N };

int vk_mirror_on;
static int mirror_verify;
static int mirror_lazy;                // TOTK_MIRROR_LAZY: 0 whole-range mirrors, 1 lazy granules, 2 count only
static int mirror_poison;              // TOTK_MIRROR_LAZY=poison: lazy, new mirrors filled with MIRROR_POISON first
static PoolRec **pois;                 // mirror_lock: new mirrors the next prologue fills (mirror_poison)
static int npois, cpois, pois_seal;
static volatile int64_t m_gran_live, m_gran_run, m_mirror_run, m_gran_missed;   // granule bytes kept: live, over the run;
                                                                                 // mirror bytes made over the run
static int mirror_gap = 2;             // pre-snap: hot pools at most this many 2 MiB regions apart share one query
static PoolRec **mlist;                // pool_lock: mirrored pools by import_lo
static int nm, mcap;
static uint32_t msub;                  // replay: number of the submission being recorded
static uint32_t mepoch;                // replay: its write-watch snapshot epoch (vk_texture_epoch)
typedef struct { PoolRec *r; uint64_t off, size; } MRange;
static MRange *pend, *wbl;             // replay: copies for the next prologue; GPU writes into mirrors this submission
static int npend, cpend, nwbl, cwbl;
static int pend_seal, snl_seal;        // mirror_lock: the copies the next prologue takes (vk_mem_mirror_seal)
static VkBufferCopy *mregions;         // replay: vkCmdCopyBuffer regions
static int cregions;
static PlatMutex flush_lock = PLAT_MUTEX_INIT;
static int flush_cap = FLUSH_RANGES;   // ranges a pool keeps; 1 with TOTK_FLUSH_SPAN=1
// The first uses of a submission's mirrors, the copies they queue, the GPU writes noted and their snapshots (pend, wbl, snl, mrep): threads
// recording chunks of one submission take it. A mirror synced in this submission is read without it (vk_mem_use): its
// acc_sub is stored last. Before pool_lock, the shadows' lock (mirror_sync and mirror_create touch them) and flush_lock.
static PlatMutex mirror_lock = PLAT_MUTEX_INIT;

typedef struct {
    uint64_t subs, syncs, upload_bytes, upload_copies, first_n, first_bytes, wb_bytes, wb_copies, wb_ranges;
    uint64_t presnap_t, sync_t, prologues;
    uint64_t snap_bytes, merge_bytes, merge_dispatches, snap_allocs;   // write-back merge
    uint64_t page_bytes, flush_n, flush_bytes, flush_calls, flush_sum;   // what mirror_sync queues, by source
} MirrorAcc;
static MirrorAcc mrep;                 // replay: this submission
static MirrorAcc macc;                 // mirror_stat_lock: since the last summary
static PlatMutex mirror_stat_lock = PLAT_MUTEX_INIT;
static volatile int64_t m_live_n, m_live_bytes, m_refused_n[MR_N], m_refused_bytes[MR_N];
static volatile int32_t m_refused_logged[MR_N];

// Pools refused for room (MR_BUDGET, MR_ALLOC) wait on rlist for another try (mirror_retry_pass), every RETRY_FRAMES
// frames at most RETRY_PER_PASS of them and RETRY_PASS_BYTES (one pool at least; pools are small, #1525's 131
// refused held 391 MiB, so a pass's whole-range copies stay a few ms over PCIe and a slow game, 8 fps, gets them back
// in tens of seconds, not minutes); a pool refused again waits RETRY_FRAMES << min(refusals - 1,
// RETRY_BACKOFF_MAX) frames (0.5 s up to 32 s at 60 fps). The list holds live records only (pool_fini takes them off),
// so it is bounded by the pools, not by the session's length. While a pool is listed its bytes count in m_refused_n
// and m_refused_bytes, so the budget and failed counts are the pools imported for room now.
#define RETRY_FRAMES 30
#define RETRY_PER_PASS 32
#define RETRY_PASS_BYTES (64ull << 20)
#define RETRY_BACKOFF_MAX 6
static int mirror_retry;               // TOTK_MEM_MIRROR_RETRY (mirror_mode)
static PoolRec **rlist;                // pool_lock
static int nrl, crl;                   // nrl: stored atomically, read without the lock to skip an empty list
static uint64_t retry_frame;           // replay: the frame of the last pass
static volatile int64_t m_retry_n, m_retry_made;   // pools given another try, mirrors made by one
static volatile int64_t m_flush_calls, m_flush_bytes, v_pages, v_skipped, v_mismatch;
static volatile int64_t vt_pages, vt_skipped, vt_mismatch, vt_late_wb;   // verify: over the run (vk_mem_verify_log)

static void mirror_mode(int discrete, int host_import) {
    const char *e = cfg_value("TOTK_MEMORY");
    int mode = discrete ? 1 : 0;   // 0 import, 1 mirror, 2 verify
    const char *why = discrete ? "auto, discrete gpu" : "auto, uma";
    if (strcmp(e, "auto")) {
        if (!strcmp(e, "import")) mode = 0, why = "TOTK_MEMORY=import";
        else if (!strcmp(e, "mirror")) mode = 1, why = "TOTK_MEMORY=mirror";
        else if (!strcmp(e, "verify")) mode = 2, why = "TOTK_MEMORY=verify";
        else rt_log("mem: TOTK_MEMORY=%s is not import, mirror, verify or auto: auto", e);
    }
    vk_mirror_on = mode > 0;
    mirror_verify = mode == 2;
    const char *g = cfg_get("TOTK_MIRROR_GAP");
    mirror_gap = g && *g ? atoi(g) : 2;
    if (mirror_gap < 0) mirror_gap = 0;
    // Submissions a region stays unwritten before it is frozen. 60 rather than 300: in a fight 100 of the 257 MiB
    // queried a frame lay in regions idle for 30-299 submissions, and a thaw by a write costs about 60 us.
    if (rt_knob("FLUSH_SPAN", "0")) {
        flush_cap = 1;
        rt_log("mem: a pool's flushes copy one span from the lowest to the highest (TOTK_FLUSH_SPAN=1)");
    }
    const char *lz = cfg_value("TOTK_MIRROR_LAZY");
    mirror_poison = !strcmp(lz, "poison");
    mirror_lazy = !strcmp(lz, "count") ? 2 : strcmp(lz, "0") != 0;
    if (mode && mirror_lazy == 1)
        rt_log("mem: mirrors keep only the 64 KiB granules bindings and copies use (TOTK_MIRROR_LAZY=%s)%s", lz,
               mirror_poison ? "; new mirrors are filled with 0x7f7f7f7f before their first granule copy (tests)" : "");
    else if (mode && mirror_lazy == 2)
        rt_log("mem: mirrors copy their whole range on first use; the granules bindings and copies touch are counted "
               "(TOTK_MIRROR_LAZY=count)");
    mirror_retry = rt_knob("MEM_MIRROR_RETRY", "1");
    if (!mirror_retry && mode)
        rt_log("mem: pools refused a mirror for room stay imported for the session (TOTK_MEM_MIRROR_RETRY=0)");
    const char *fi = cfg_get("TOTK_FREEZE_IDLE");
    int chosen = fi && *fi;
    pg_init(chosen ? atoi(fi) : 60, chosen);
    shadow_on = shadow_setup(host_import);
    rt_log("mem: mode %s (%s): %s", mode == 2 ? "verify" : mode ? "mirror" : "import", why,
           mode ? "pools used as buffers get a device-local mirror" : "every CPU-visible pool is imported host memory");
    vk_ahead_init();
    // Import is the integrated-GPU mode. On a discrete card every draw reads the pools over PCIe (the comment above
    // this section has the measurements), which is the difference between playable and 5 fps when it is not intended.
    if (!mode && discrete)
        rt_log("mem: warning: import on a discrete GPU: the GPU reads the game's pools over PCIe on every draw, far "
               "slower than mirror (the auto default on a discrete GPU); use memory = auto unless testing");
}

// keep: the entries before it are sealed and do not grow.
static void range_add(MRange **a, int *n, int *cap, int keep, PoolRec *r, uint64_t off, uint64_t size) {
    if (*n > keep && (*a)[*n - 1].r == r && (*a)[*n - 1].off + (*a)[*n - 1].size == off) {
        (*a)[*n - 1].size += size;
        return;
    }
    if (*n == *cap) grow((void **)a, cap, sizeof **a);
    (*a)[(*n)++] = (MRange){r, off, size};
}

static int range_cmp(const void *x, const void *y) {
    const MRange *a = x, *b = y;
    if (a->r != b->r) return (uintptr_t)a->r < (uintptr_t)b->r ? -1 : 1;
    return a->off < b->off ? -1 : a->off > b->off;
}

// Records the ranges as one vkCmdCopyBuffer per pool, overlapping and adjacent ranges merged; to_mirror: buf -> mbuf,
// else mbuf -> buf. Returns the commands recorded; adds what they move to *bytes and *copies.
static int copy_ranges(VkCommandBuffer cb, MRange *a, int n, int to_mirror, uint64_t *bytes, uint64_t *copies) {
    qsort(a, (size_t)n, sizeof *a, range_cmp);
    int rec = 0;
    for (int i = 0; i < n;) {
        PoolRec *r = a[i].r;
        uint64_t lim = r->import_hi - r->import_lo;
        int k = 0;
        for (; i < n && a[i].r == r; i++) {
            uint64_t lo = a[i].off, hi = a[i].off + a[i].size;
            if (hi > lim) hi = lim;
            if (lo >= hi) continue;
            if (k && lo <= mregions[k - 1].srcOffset + mregions[k - 1].size) {
                uint64_t end = mregions[k - 1].srcOffset + mregions[k - 1].size;
                if (hi > end) mregions[k - 1].size += hi - end;
                continue;
            }
            if (k == cregions) grow((void **)&mregions, &cregions, sizeof *mregions);
            mregions[k++] = (VkBufferCopy){lo, lo, hi - lo};
        }
        if (!k) continue;
        if (to_mirror) vkCmdCopyBuffer(cb, r->buf, r->mbuf, (uint32_t)k, mregions);
        else vkCmdCopyBuffer(cb, r->mbuf, r->buf, (uint32_t)k, mregions);
        rec++;
        for (int j = 0; j < k; j++) *bytes += mregions[j].size;
        *copies += (uint64_t)k;
    }
    return rec;
}

static void mbarrier(VkCommandBuffer cb, VkPipelineStageFlags2 ss, VkAccessFlags2 sa, VkPipelineStageFlags2 ds,
                     VkAccessFlags2 da) {
    VkMemoryBarrier2 mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = ss, .srcAccessMask = sa,
                           .dstStageMask = ds, .dstAccessMask = da};
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &mb};
    vkCmdPipelineBarrier2(cb, &di);
}

// pool_lock: r's position in pool_index, -1 when it is not there (finalized).
static int index_of(const PoolRec *r) {
    int i = pidx_upper(&pool_index, r->lo) - 1;
    while (i >= 0 && pool_index.e[i].buf != r) i--;
    return i;
}

// mirror_lock: a pool refused for room goes on the retry list, with its backoff. A record that left the index meanwhile
// stays off: pool_fini takes listed records off under pool_lock, so one listed after it would outlive its record.
static void retry_add(PoolRec *r, int why) {
    if (r->rfails < 255) r->rfails++;
    int sh = r->rfails - 1 < RETRY_BACKOFF_MAX ? r->rfails - 1 : RETRY_BACKOFF_MAX;
    r->rafter = mirror_frame + ((uint64_t)RETRY_FRAMES << sh);
    r->rwhy = (uint8_t)why;
    plat_mutex_lock(&pool_lock);
    if (!r->rlisted && index_of(r) >= 0) {
        if (nrl == crl) grow((void **)&rlist, &crl, sizeof *rlist);
        rlist[nrl] = r;
        __atomic_store_n(&nrl, nrl + 1, __ATOMIC_RELAXED);
        r->rlisted = 1;
    } else if (!r->rlisted) {   // finalized: no longer imported for room
        plat_dec64(&m_refused_n[why]);
        plat_add64(&m_refused_bytes[why], -(int64_t)(r->import_hi - r->import_lo));
    }
    plat_mutex_unlock(&pool_lock);
}

// pool_lock exclusive: r off the retry list, its bytes no longer counted as refused.
static void retry_forget(PoolRec *r) {
    for (int i = 0; i < nrl; i++)
        if (rlist[i] == r) {
            rlist[i] = rlist[nrl - 1];
            __atomic_store_n(&nrl, nrl - 1, __ATOMIC_RELAXED);
            break;
        }
    r->rlisted = 0;
    plat_dec64(&m_refused_n[r->rwhy]);
    plat_add64(&m_refused_bytes[r->rwhy], -(int64_t)(r->import_hi - r->import_lo));
}

static void refuse(PoolRec *r, int why, const char *what) {
    __atomic_store_n(&r->mstate, MS_REFUSED, __ATOMIC_RELEASE);
    uint64_t n = r->import_hi - r->import_lo;
    int again = r->rearmed;
    r->rearmed = 0;
    plat_inc64(&m_refused_n[why]);
    plat_add64(&m_refused_bytes[why], (int64_t)n);
    if (plat_inc32(&m_refused_logged[why]) <= 4) {
        char f[160];
        flag_names(r->flags, f, sizeof f);
        rt_log("mem: pool %#llx+%#llx (%s) stays imported%s: %s", (unsigned long long)r->lo, (unsigned long long)r->size,
               f, again ? " after another try" : "", what);
    }
    if (mirror_retry && (why == MR_BUDGET || why == MR_ALLOC)) retry_add(r, why);
}

// Mirrors made in holes of VMA's blocks because the budget had no room for a new block (room_judge), since start.
static volatile int64_t m_inblock_n, m_inblock_bytes;

// Holds a buffer's allocation to the blocks there are, in the memory type it would get without that. 0: the driver wants
// memory of its own for such a buffer.
static int only_in_holes(const VkCtx *c, const VkBufferCreateInfo *bi, VmaAllocationCreateInfo *ai) {
    VkMemoryDedicatedRequirements own = {.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS};
    VkMemoryRequirements2 needs = {.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2, .pNext = &own};
    VkDeviceBufferMemoryRequirements q = {.sType = VK_STRUCTURE_TYPE_DEVICE_BUFFER_MEMORY_REQUIREMENTS, .pCreateInfo = bi};
    uint32_t type;
    vkGetDeviceBufferMemoryRequirements(c->device, &q, &needs);
    if (own.requiresDedicatedAllocation || vmaFindMemoryTypeIndexForBufferInfo(c->vma, bi, ai, &type) != VK_SUCCESS) return 0;
    ai->flags = VMA_ALLOCATION_CREATE_NEVER_ALLOCATE_BIT, ai->memoryTypeBits = 1u << type;
    return 1;
}

// Replay thread, mirror_lock: the pool's mirror on its first buffer use, or from mirror_retry_pass.
static void mirror_create(PoolRec *r) {
    VkCtx *c = vk_ctx();
    uint64_t n = r->import_hi - r->import_lo;
    __atomic_add_fetch(&mirror_gen, 1, __ATOMIC_RELEASE);
    vk_bind_epoch_bump();
    if (r->kind != POOL_IMPORT || !r->buf || !n) {
        __atomic_store_n(&r->mstate, MS_REFUSED, __ATOMIC_RELEASE);
        return;
    }
    plat_mutex_lock_shared(&pool_lock);
    int i = index_of(r);
    int alone = i >= 0 && (i == 0 || pool_index.maxhi[i - 1] <= pool_index.e[i].lo) &&
                (i + 1 == pool_index.n || pool_index.e[i + 1].lo >= pool_index.e[i].hi);
    plat_mutex_unlock_shared(&pool_lock);
    if (i < 0) {   // finalized meanwhile
        __atomic_store_n(&r->mstate, MS_REFUSED, __ATOMIC_RELEASE);
        return;
    }
    if (!alone) return refuse(r, MR_OVERLAP, "it overlaps another pool");
    if (r->import_hi > RT_ADDRESS_LIMIT) return refuse(r, MR_UNTRACKED, "outside the write-watched address space");
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = n, .usage = pool_usage(c),
                             .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE,
                                  .requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT};
    Room room;
    room_look(&room);
    char why[256];
    int fits = room_judge(&room, n, 0);
    room_reason(&room, fits, n, why, sizeof why);
    if (fits > ROOM_HOLES || (fits == ROOM_HOLES && !only_in_holes(c, &bi, &ai))) return refuse(r, MR_BUDGET, why);
    int watched = pg_look(r->import_lo, r->import_hi, mepoch);
    r->mgen = pg_now();     // before the whole range is copied
    if (!watched) return refuse(r, MR_UNTRACKED, "its range is not write-watched");
    VmaStatistics was, is;
    room_blocks(&was);
    VkResult res = vmaCreateBuffer(c->vma, &bi, &ai, &r->mbuf, &r->malloc_, NULL);
    if (res != VK_SUCCESS) {
        r->mbuf = VK_NULL_HANDLE, r->malloc_ = NULL;
        if (fits == ROOM_HOLES) return refuse(r, MR_BUDGET, why);
        snprintf(why, sizeof why, "device-local allocation of %.1f MiB failed (%d)", n / 1048576.0, (int)res);
        return refuse(r, MR_ALLOC, why);
    }
    // What the commit grew by: a new block or a dedicated allocation, 0 when the mirror fit a block already made.
    // Other threads' blocks made meanwhile count too, which only makes the next mirror more careful.
    room_blocks(&is);
    if (is.blockBytes > was.blockBytes) room_took(is.blockBytes - was.blockBytes);
    if (fits == ROOM_HOLES) plat_inc64(&m_inblock_n), plat_add64(&m_inblock_bytes, (int64_t)n);
    plat_mutex_lock(&pool_lock);
    if (nm == mcap) grow((void **)&mlist, &mcap, sizeof *mlist);
    int at = nm;
    while (at > 0 && mlist[at - 1]->import_lo > r->import_lo) at--;
    memmove(mlist + at + 1, mlist + at, (size_t)(nm - at) * sizeof *mlist);
    mlist[at] = r;
    nm++;
    plat_mutex_unlock(&pool_lock);
    if (mirror_lazy) {   // before MS_ON: vk_mem_use reads gmap without mirror_lock from then on
        free(r->gmap), free(r->gsub), r->gsub = NULL;
        r->ngran = r->gleft = (uint32_t)((n + (1ull << GRAN_SHIFT) - 1) >> GRAN_SHIFT);
        r->gbytes = 0;
        r->gmap = calloc((r->ngran + 63) / 64, sizeof *r->gmap);
        if (mirror_verify && mirror_lazy == 1) r->gsub = calloc(r->ngran, sizeof *r->gsub);
        if (!r->gmap || (mirror_verify && mirror_lazy == 1 && !r->gsub)) rt_fatal("vk: out of memory (mirror granules)");
        if (mirror_poison) {   // sealed with or before the first granule copy it precedes (vk_mem_mirror_seal)
            if (npois == cpois) grow((void **)&pois, &cpois, sizeof *pois);
            pois[npois++] = r;
        }
    }
    if (mirror_lazy != 1) {   // lazy: each granule's copy on its first use (mirror_touch)
        range_add(&pend, &npend, &cpend, pend_seal, r, 0, n);
        shadow_touch(&r->sh);   // the copy reads the shadow: see vk_mem_mirror_seal
        mrep.first_bytes += n;
    }
    __atomic_store_n(&r->acc_sub, msub, __ATOMIC_RELEASE);
    __atomic_store_n(&r->mk_sub, msub, __ATOMIC_RELAXED);   // vk_mem_gpu_pending: published by the MS_ON store
    __atomic_store_n(&r->mstate, MS_ON, __ATOMIC_RELEASE);
    mrep.first_n++;
    plat_add64(&m_mirror_run, (int64_t)n);
    plat_inc64(&m_live_n);
    plat_add64(&m_live_bytes, (int64_t)n);
    if (r->rearmed) {
        r->rearmed = 0;
        if (plat_inc64(&m_retry_made) <= 4)
            rt_log("mem: pool %#llx+%#llx got its %.1f MiB mirror on another try (frame %llu)", (unsigned long long)r->lo,
                   (unsigned long long)r->size, n / 1048576.0, (unsigned long long)mirror_frame);
    }
}

static void mirror_forget(PoolRec *r) {
    __atomic_add_fetch(&mirror_gen, 1, __ATOMIC_RELEASE);
    vk_bind_epoch_bump();
    for (int i = 0; i < nm; i++)
        if (mlist[i] == r) {
            memmove(mlist + i, mlist + i + 1, (size_t)(nm - i - 1) * sizeof *mlist);
            nm--;
            plat_dec64(&m_live_n);
            plat_add64(&m_live_bytes, -(int64_t)(r->import_hi - r->import_lo));
            plat_add64(&m_gran_live, -(int64_t)r->gbytes);
            break;
        }
}

// Finalized pools waiting for pool_retire; vk_mem_shutdown destroys those whose callback never ran.
static PoolRec **retiring;
static int nretiring, cretiring;
static PlatMutex retire_lock = PLAT_MUTEX_INIT;

static void pool_retiring(PoolRec *r) {
    plat_mutex_lock(&retire_lock);
    if (nretiring == cretiring) grow((void **)&retiring, &cretiring, sizeof *retiring);
    retiring[nretiring++] = r;
    plat_mutex_unlock(&retire_lock);
}

static void pool_retire(void *arg) {
    plat_mutex_lock(&retire_lock);
    for (int i = 0; i < nretiring; i++)
        if (retiring[i] == arg) { retiring[i] = retiring[--nretiring]; break; }
    plat_mutex_unlock(&retire_lock);
    destroy_rec(vk_ctx(), arg);
}

// Lazy granules: 1 when every granule of [off, off + n) of r's import range is kept (or r keeps all of them). No lock:
// a bit only turns on, after the granule's copy is queued.
static int gran_all(const PoolRec *r, uint64_t off, uint64_t n) {
    uint64_t lim = r->import_hi - r->import_lo;
    if (!r->gmap || !__atomic_load_n(&r->gleft, __ATOMIC_RELAXED) || off >= lim || !n) return 1;
    uint64_t g0 = off >> GRAN_SHIFT, g1 = ((n > lim - off ? lim : off + n) - 1) >> GRAN_SHIFT;
    for (uint64_t w = g0 >> 6; w <= g1 >> 6; w++) {
        uint64_t m = ~0ull;
        if (w == g0 >> 6) m &= ~0ull << (g0 & 63);
        if (w == g1 >> 6) m &= ~0ull >> (63 - (g1 & 63));
        if ((__atomic_load_n(&r->gmap[w], __ATOMIC_ACQUIRE) & m) != m) return 0;
    }
    return 1;
}

// mirror_lock: whether the granule at offset off of r's import range is kept; always with whole-range mirrors.
static int gran_kept(const PoolRec *r, uint64_t off) {
    if (mirror_lazy != 1 || !r->gleft) return 1;
    uint64_t g = off >> GRAN_SHIFT;
    return (r->gmap[g >> 6] >> (g & 63)) & 1;
}

// mirror_lock: queues [off, off + size) of r for the next prologue, without the granules a lazy mirror does not keep.
// Returns the bytes queued.
static uint64_t sync_add(PoolRec *r, uint64_t off, uint64_t size) {
    if (mirror_lazy != 1 || !r->gleft) {
        range_add(&pend, &npend, &cpend, pend_seal, r, off, size);
        return size;
    }
    uint64_t q = 0;
    for (uint64_t a = off, end = off + size, b; a < end; a = b) {
        b = ((a >> GRAN_SHIFT) + 1) << GRAN_SHIFT;
        if (b > end) b = end;
        if (gran_kept(r, a)) range_add(&pend, &npend, &cpend, pend_seal, r, a, b - a), q += b - a;
    }
    return q;
}

// mirror_lock, r mirrored: [off, off + n) of r is used as a buffer by the submission being recorded. Each granule of it
// not used before gets its bit, and (lazy) a copy of the whole granule queued for the next prologue first, as the
// whole range was on a pool's first use: vk_mem_mirror_prologue orders it after every earlier GPU write into guest
// memory (stage_ranges waits for them), and the bit is set after the copy is queued, so a thread that sees the bit
// without the lock records its use behind that copy.
static void mirror_touch(PoolRec *r, uint64_t off, uint64_t n) {
    uint64_t lim = r->import_hi - r->import_lo;
    if (!r->gmap || !r->gleft || off >= lim || !n) return;
    uint64_t end = n > lim - off ? lim : off + n, added = 0;
    for (uint64_t g = off >> GRAN_SHIFT, g1 = (end - 1) >> GRAN_SHIFT; g <= g1; g++) {
        uint64_t bit = 1ull << (g & 63);
        if (r->gmap[g >> 6] & bit) continue;
        uint64_t a = g << GRAN_SHIFT, b = a + (1ull << GRAN_SHIFT) < lim ? a + (1ull << GRAN_SHIFT) : lim;
        if (mirror_lazy == 1) range_add(&pend, &npend, &cpend, pend_seal, r, a, b - a), mrep.first_bytes += b - a;
        if (r->gsub) __atomic_store_n(&r->gsub[g], msub ? msub : 1, __ATOMIC_RELAXED);
        __atomic_store_n(&r->gmap[g >> 6], r->gmap[g >> 6] | bit, __ATOMIC_RELEASE);
        __atomic_store_n(&r->gleft, r->gleft - 1, __ATOMIC_RELAXED);
        added += b - a;
    }
    if (!added) return;
    r->gbytes += added;
    plat_add64(&m_gran_live, (int64_t)added);
    plat_add64(&m_gran_run, (int64_t)added);
    if (mirror_lazy == 1) shadow_touch(&r->sh);   // the copies read the shadow: see vk_mem_mirror_seal
}

// Replay thread, the first access of this submission: queues the copies of the pages written since the last sync.
static void mirror_sync(PoolRec *r) {
    uint64_t t0 = qpc();
    uint64_t lo = r->import_lo, hi = r->import_hi;
    uint32_t since = r->mgen;
    pg_look(lo, hi, mepoch);
    r->mgen = pg_now();
    for (uint64_t a = lo, end; (a = pg_next(a, hi, since, &end)) < hi; a = end)
        for (; a < end; a += PG_PAGE_SIZE)
            if (gran_kept(r, a - lo)) {
                range_add(&pend, &npend, &cpend, pend_seal, r, a - lo, PG_PAGE_SIZE);
                mrep.page_bytes += PG_PAGE_SIZE;
            }
    if (__atomic_load_n(&r->fl_n, __ATOMIC_ACQUIRE)) {
        FlushRange fl[FLUSH_RANGES + 1];
        plat_mutex_lock(&flush_lock);
        int n = r->fl_n;
        memcpy(fl, r->fl, (size_t)n * sizeof *fl);
        uint64_t calls = r->fl_calls, sum = r->fl_sum;
        r->fl_n = 0, r->fl_calls = r->fl_sum = 0;
        plat_mutex_unlock(&flush_lock);
        mrep.flush_calls += calls, mrep.flush_sum += sum;
        for (int i = 0; i < n; i++) {
            uint64_t a = fl[i].lo > lo ? fl[i].lo : lo, b = fl[i].hi < hi ? fl[i].hi : hi;
            if (a >= b) continue;
            uint64_t q = sync_add(r, a - lo, b - a);
            if (!q) continue;
            mrep.flush_n++, mrep.flush_bytes += q;
            if ((rt_trace & RT_TRACE_PERF) && b - a >= 16u << 20)
                rt_log("mem: mirror frame %llu: flush range %.1f MiB at +%.1f MiB of a %.1f MiB pool (%d ranges from %llu "
                       "flushes of %.3f MiB)", (unsigned long long)mirror_frame, (b - a) / 1048576.0, (a - lo) / 1048576.0,
                       (hi - lo) / 1048576.0, n, (unsigned long long)calls, sum / 1048576.0);
        }
    }
    shadow_touch(&r->sh);   // the copies read the shadow: see vk_mem_mirror_seal
    mrep.syncs++;
    mrep.sync_t += qpc() - t0;
    __atomic_store_n(&r->acc_sub, msub, __ATOMIC_RELEASE);
}

// 1 when r is settled for this submission without mirror_lock: refused, or mirrored and synced (*on).
static int mirror_settled(PoolRec *r, int *on) {
    int st = __atomic_load_n(&r->mstate, __ATOMIC_ACQUIRE);
    *on = st == MS_ON;
    return st == MS_REFUSED || (st == MS_ON && __atomic_load_n(&r->acc_sub, __ATOMIC_ACQUIRE) == msub);
}

void vk_mem_use(VkMemSpan *sp, uint64_t n) {
    PoolRec *r = sp->pool;
    int on;
    if (!mirror_settled(r, &on) || (on && !gran_all(r, sp->offset, n))) {
        plat_mutex_lock(&mirror_lock);
        if (r->mstate == MS_NONE) mirror_create(r);
        on = r->mstate == MS_ON;
        if (on && r->acc_sub != msub) mirror_sync(r);
        if (on) mirror_touch(r, sp->offset, n);
        plat_mutex_unlock(&mirror_lock);
    }
    if (on) sp->buffer = r->mbuf;
}

void vk_mem_pick(VkMemSpan *sp, uint64_t n) {
    PoolRec *r = sp->pool;
    int on;
    if (!r) return;
    if (!mirror_settled(r, &on) || (on && !gran_all(r, sp->offset, n))) {
        plat_mutex_lock(&mirror_lock);
        on = r->mstate == MS_ON;
        if (on && r->acc_sub != msub) mirror_sync(r);
        if (on) mirror_touch(r, sp->offset, n);
        plat_mutex_unlock(&mirror_lock);
    }
    if (on) sp->buffer = r->mbuf;
}

int vk_mem_mirror_probe(uint64_t addr, uint64_t n) {
    VkMemSpan sp;
    if (!vk_mirror_on || !vk_mem_resolve(addr, 1, &sp) || !sp.pool) return 0;
    mepoch = vk_texture_epoch();
    vk_mem_use(&sp, n ? n : sp.avail);
    return ((PoolRec *)sp.pool)->mstate == MS_ON;
}

int vk_mem_mirror_lazy(void) { return vk_mirror_on && mirror_lazy == 1; }

// ---- write-back merge
// A storage buffer a shader writes whole records of does not
// go back to guest memory as a plain copy. The CPU may write fields of the same records while the GPU runs: TotK's
// particle emitters write a new particle's whole record into a free slot of a buffer that the simulation shaders update
// (the waterfall splashes and mist, 2026-11-02), and a plain copy puts the mirror's stale copy of those words back over
// them. Instead:
// - record time (gpu_wrote from vk_mem_gpu_wrote_shader): each distinct range of the submission gets room in a snapshot
//   chunk (snap_add);
// - each part's prologue, after the CPU -> mirror copies: the mirror's words of the ranges the part added are copied
//   into their snapshots (snap_copies), the state before the part's GPU work. Words of an earlier part's writes that a
//   later range overlaps are covered by the earlier range's own snapshot;
// - vk_mem_mirror_end: shaders/wb_merge.comp writes each 32-bit word that differs between the mirror and the snapshot
//   into the pool's imported buffer (wb_merge_record), one dispatch per pool and group of ranges.
// Words the GPU left unchanged keep the CPU's value; a word both changed takes the GPU's, as a plain copy would.
// TOTK_WB_MERGE=0 restores the plain copies; so does a pipeline or allocation failure.
#define SNAP_CHUNK (1u << 20)
#define MERGE_SPAN (64ull << 20)   // the bytes of one pool a merge dispatch binds at most
#define MERGE_WORDS (65535u * 64u) // the words one merge dispatch covers at most
#define MERGE_MAX (4ull << 20)     // larger written ranges stay plain copies
typedef struct { PoolRec *r; uint64_t off, size, soff; int chunk; } SnapRange;
typedef struct { VkBuffer buf; VmaAllocation alloc; uint64_t size, used; int host; } SnapChunk;
typedef struct { int n; SnapChunk c[]; } SnapFree;   // a submission's chunks and range lists, pooled at its fence
static SnapRange *snl;              // replay: this submission's merged ranges; [0, snl_copied) have their snapshot copy
static int nsnl, csnl, snl_copied;
// replay: [0, snl_merged) were merged back at the end of an earlier part (vk_mem_mirror_part_end) and are closed: a
// later write of the same range takes a new one, whose snapshot is the state after that merge. Merged twice against
// one snapshot, a word the later part put back to its old value would keep the earlier part's value.
static int snl_merged;
static int list_k = -1;             // replay: the chunk the merge range lists of this submission go in, -1 none yet
static uint64_t list_used;
static SnapChunk *chunks;           // replay: this submission's snapshot chunks and merge range lists
static int nchunks, cchunks;
// Chunks a finished submission used (snap_free) wait here for chunk_new, so a frame with merges creates no buffer once
// the pool holds the frames in flight: a VMA allocation that needs a new memory block costs 8-11 ms on the replay
// thread. Chunk sizes are powers of two so that one fits the next request; what the pool cannot hold is destroyed.
#define SNAP_LIST_MIN (64u << 10)
#define SNAP_POOL_N 32
#define SNAP_POOL_BYTES (16ull << 20)
static PlatMutex snap_pool_lock = PLAT_MUTEX_INIT;
static SnapChunk snap_pool[SNAP_POOL_N];
static int nsnap_pool;
static uint64_t snap_pool_bytes;
static struct {
    int tried, ok;
    PFN_vkCmdPushDescriptorSetKHR push;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    VkPipeline pipe;
} WM;

// The write-back merge and staged mirror sync share this pipeline. Only destroy
// handles created successfully, then forget the device entry point as well.
static void merge_release(VkCtx *c) {
    if (WM.pipe) vkDestroyPipeline(c->device, WM.pipe, NULL);
    if (WM.layout) vkDestroyPipelineLayout(c->device, WM.layout, NULL);
    if (WM.dsl) vkDestroyDescriptorSetLayout(c->device, WM.dsl, NULL);
    memset(&WM, 0, sizeof WM);
}

static int merge_init(VkCtx *c) {
    WM.tried = 1;
    WM.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    VkDescriptorSetLayoutBinding b[5];
    for (int i = 0; i < 5; i++)
        b[i] = (VkDescriptorSetLayoutBinding){.binding = (uint32_t)i, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                              .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT};
    VkDescriptorSetLayoutCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                           .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                           .bindingCount = 5, .pBindings = b};
    VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 16};
    VkShaderModuleCreateInfo mi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof wb_merge_spv,
                                   .pCode = wb_merge_spv};
    VkShaderModule m = VK_NULL_HANDLE;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    if (!WM.push || vkCreateDescriptorSetLayout(c->device, &dci, NULL, &dsl) != VK_SUCCESS) goto fail;
    WM.dsl = dsl;
    VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                     .pSetLayouts = &WM.dsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    if (vkCreatePipelineLayout(c->device, &li, NULL, &layout) != VK_SUCCESS) goto fail;
    WM.layout = layout;
    if (vkCreateShaderModule(c->device, &mi, NULL, &m) != VK_SUCCESS) goto fail;
    VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                      .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"},
                                      .layout = WM.layout};
    VkPipeline pipe;
    VkResult res = vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &ci, NULL, &pipe);
    vkDestroyShaderModule(c->device, m, NULL);
    if (res != VK_SUCCESS) goto fail;
    WM.pipe = pipe;
    return WM.ok = 1;
fail:
    merge_release(c);
    WM.tried = 1;   // keep the fallback for this device
    rt_log("mem: write-back merge off: its pipeline could not be created");
    return 0;
}

static int merge_wanted(void) {
    static int on = -1;
    if (on < 0) {
        on = cfg_bool("TOTK_WB_MERGE");
        rt_log("mem: write-back merge %s (TOTK_WB_MERGE)", on ? "on" : "off");
    }
    return on;
}

static int merging(void) {
    if (!merge_wanted()) return 0;
    if (!WM.tried) merge_init(vk_ctx());
    return WM.ok;
}

// A chunk of at least size bytes in chunks[]: the smallest fitting one of the pool, else a new buffer; -1 when the
// allocation fails.
static int chunk_new(uint64_t size, int host) {
    uint64_t want = host ? SNAP_LIST_MIN : SNAP_CHUNK;
    while (want < size) want <<= 1;
    if (nchunks == cchunks) grow((void **)&chunks, &cchunks, sizeof *chunks);
    SnapChunk *ch = &chunks[nchunks];
    int best = -1;
    plat_mutex_lock(&snap_pool_lock);
    for (int i = 0; i < nsnap_pool; i++)
        if (snap_pool[i].host == host && snap_pool[i].size >= want && (best < 0 || snap_pool[i].size < snap_pool[best].size))
            best = i;
    if (best >= 0) {
        *ch = snap_pool[best];
        snap_pool[best] = snap_pool[--nsnap_pool];
        snap_pool_bytes -= ch->size;
    }
    plat_mutex_unlock(&snap_pool_lock);
    if (best < 0) {
        VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = want,
                                 .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                 .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
        VmaAllocationCreateInfo ai = {.usage = host ? VMA_MEMORY_USAGE_AUTO_PREFER_HOST : VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE,
                                      .flags = host ? VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                                                          VMA_ALLOCATION_CREATE_MAPPED_BIT : 0};
        if (vmaCreateBuffer(vk_ctx()->vma, &bi, &ai, &ch->buf, &ch->alloc, NULL) != VK_SUCCESS) return -1;
        ch->size = want, ch->host = host;
        mrep.snap_allocs++;
    }
    ch->used = 0;
    return nchunks++;
}

// Record time: room in a snapshot chunk for [off, off+size) of r's mirror, once per submission and part merge (see
// snl_merged). 0: plain copy instead.
static int snap_add(PoolRec *r, uint64_t off, uint64_t size) {
    for (int i = nsnl; i-- > snl_merged;)
        if (snl[i].r == r && snl[i].off == off && snl[i].size == size) return 1;
    int k = -1;
    for (int i = nchunks; i-- > 0;)   // the newest snapshot chunk, if the range fits
        if (chunks[i].used != UINT64_MAX && chunks[i].size - chunks[i].used >= size) { k = i; break; }
    if (k < 0 && (k = chunk_new(size > SNAP_CHUNK ? size : SNAP_CHUNK, 0)) < 0) return 0;
    if (nsnl == csnl) grow((void **)&snl, &csnl, sizeof *snl);
    snl[nsnl++] = (SnapRange){r, off, size, chunks[k].used, k};
    chunks[k].used += (size + 15) & ~15ull;
    return 1;
}

// Prologue: the snapshot copies of the ranges added since the last prologue.
static void snap_copies(VkCommandBuffer cb) {
    for (int i = snl_copied; i < snl_seal; i++) {
        VkBufferCopy cp = {snl[i].off, snl[i].soff, snl[i].size};
        vkCmdCopyBuffer(cb, snl[i].r->mbuf, chunks[snl[i].chunk].buf, 1, &cp);
        mrep.snap_bytes += snl[i].size;
    }
    snl_copied = snl_seal;
}

static int snap_cmp(const void *x, const void *y) {
    const SnapRange *a = x, *b = y;
    if (a->r != b->r) return (uintptr_t)a->r < (uintptr_t)b->r ? -1 : 1;
    if (a->chunk != b->chunk) return a->chunk < b->chunk ? -1 : 1;
    return a->off < b->off ? -1 : a->off > b->off;
}

// One dispatch of shaders/wb_merge.comp over n ranges of total words: bindings Post, Pre, Dst, Ranges, Mask; mode 0
// merge, 1 merge that sets the change mask, 2 staged sync that skips the mask's words; wbase: the pool word at Dst's
// offset (the mask's bit index of x = 0). The pipeline is bound.
static void wm_dispatch(VkCommandBuffer cb, const VkDescriptorBufferInfo bi[5], uint32_t n, uint32_t total,
                        uint32_t mode, uint32_t wbase) {
    VkWriteDescriptorSet w[5];
    for (int i = 0; i < 5; i++)
        w[i] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = (uint32_t)i,
                                      .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                      .pBufferInfo = &bi[i]};
    rec_push(WM.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, WM.layout, 0, 5, w);   // in call order (vk_rec.h)
    uint32_t pc[4] = {n, total, mode, wbase};
    vkCmdPushConstants(cb, WM.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
    vkCmdDispatch(cb, (total + 63) / 64, 1, 1);
}

// ---- change masks (TOTK_SYNC_AHEAD_MASK)
// A staged sync of value V (stage_ranges) copies guest memory on the CPU at submit. A range an earlier value W still
// merges back into held W's GPU words only in the mirror then, so V waited for W's merge to land in guest memory before
// it copied. Instead W's merges (mode 1) set a bit per word they wrote into W's slot of the pool's change mask, and V's
// prologue copies the staged words of such a range with the merge shader (mode 2), skipping the words W's bit marks:
// the mirror already holds those, and guest memory gets them from W's merge. A word the CPU wrote after W's merge landed
// but before V's copy keeps the GPU's value in the mirror while guest memory has the CPU's: those ranges are synced
// again once W completes (rs_add, vk_mem_mirror_begin). The slot of a value is cleared by its first merge into the
// pool, in queue order after every earlier reader of the slot (the prologue ends with a barrier to all commands); V
// reads W's slot only while no later value took it (kstamp). One bit per 4 bytes: a pool's 4 slots cost 1/8 of its
// mirror, made on its first masked merge.
static int mask_wanted(void) { return vk_ahead_g.lag && vk_ahead_g.msync && vk_ahead_g.mask; }

static uint64_t storage_align(void) {
    uint64_t a = vk_ctx()->props.limits.minStorageBufferOffsetAlignment;
    return a < 16 ? 16 : a;
}

// Replay thread: value fence's slot of r's change mask, cleared by a fill recorded into cb if fence did not take it yet
// (before the merge's barrier, which makes the fill visible to the merge). 0: no mask (its allocation failed once).
static int mask_take(VkCommandBuffer cb, PoolRec *r, uint64_t fence) {
    if (r->kfail || !fence) return 0;
    if (!r->kbuf) {
        uint64_t al = storage_align(), words = (r->import_hi - r->import_lo + 3) / 4;
        r->kslot = ((words + 31) / 32 * 4 + al - 1) & ~(al - 1);
        VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = r->kslot * MASK_SLOTS,
                                 .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                 .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
        VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
        if (vmaCreateBuffer(vk_ctx()->vma, &bi, &ai, &r->kbuf, &r->kalloc, NULL) != VK_SUCCESS) {
            r->kbuf = VK_NULL_HANDLE, r->kalloc = NULL, r->kfail = 1;
            plat_mutex_lock(&aw_lock);
            ah_mask_fail++;
            plat_mutex_unlock(&aw_lock);
            return 0;
        }
        memset(r->kstamp, 0, sizeof r->kstamp);
        plat_mutex_lock(&aw_lock);
        ah_mask_pools++, ah_mask_bytes += r->kslot * MASK_SLOTS;
        plat_mutex_unlock(&aw_lock);
    }
    int k = (int)(fence % MASK_SLOTS);
    if (r->kstamp[k] != fence) {
        vkCmdFillBuffer(cb, r->kbuf, r->kslot * (uint64_t)k, r->kslot, 0);
        r->kstamp[k] = fence;
    }
    return 1;
}

static int mask_held(const PoolRec *r, uint64_t fence) {
    return r->kbuf && fence && r->kstamp[fence % MASK_SLOTS] == fence;
}

// --probe-vkmem: modes 1 and 2 of the merge shader on known words in one host-visible buffer. A cleared mask, a merge
// of two ranges that writes the words differing from their snapshot and sets their bits past wbase, then a staged copy
// from another offset that skips the marked words. 0: passed, -1: no merge pipeline, else the failed check.
int vk_mem_merge_selftest(void) {
    VkCtx *c = vk_ctx();
    if (!WM.tried) merge_init(c);
    if (!WM.ok) return -1;
    enum { NW = 256, WB = 40 };                                 // words per section; the pool word at x = 0
    enum { POST, PRE, DST, STG, DST2, R1, R2, MASK, NSEC };     // sections of the buffer
    uint64_t al = storage_align(), sec = (NW * 4 + al - 1) & ~(al - 1), off[NSEC];
    for (int k = 0; k < NSEC; k++) off[k] = (uint64_t)k * sec;
    uint64_t mbytes = (WB + NW + 31) / 32 * 4;
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = off[MASK] + sec,
                             .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                  .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT};
    VkBuffer b;
    VmaAllocation a;
    VmaAllocationInfo info;
    if (vmaCreateBuffer(c->vma, &bi, &ai, &b, &a, &info) != VK_SUCCESS) return 5;
    uint8_t *m = info.pMappedData;
    uint32_t *post = (uint32_t *)(m + off[POST]), *pre = (uint32_t *)(m + off[PRE]), *dst = (uint32_t *)(m + off[DST]);
    uint32_t *stg = (uint32_t *)(m + off[STG]), *dst2 = (uint32_t *)(m + off[DST2]), *mask = (uint32_t *)(m + off[MASK]);
    uint32_t *r1 = (uint32_t *)(m + off[R1]), *r2 = (uint32_t *)(m + off[R2]);
    for (uint32_t i = 0; i < NW; i++) {
        post[i] = 0x1000 + i * 7;
        pre[i] = i % 5 ? post[i] : post[i] ^ 0xff;   // every fifth word changed on the GPU
        dst[i] = 0xaa000000u | i, stg[i] = 0x55000000u | i, dst2[i] = 0x77000000u | i;
    }
    memset(mask, 0xff, mbytes);   // the fill clears it
    const uint32_t l1[8] = {0, 0, 64, 0, 128, 128, 64, 64}, l2[4] = {0, 8, 200, 0};
    memcpy(r1, l1, sizeof l1);
    memcpy(r2, l2, sizeof l2);
    vmaFlushAllocation(c->vma, a, 0, VK_WHOLE_SIZE);
    VkCommandBuffer cb = vk_upload_begin();
    vkCmdFillBuffer(cb, b, off[MASK], sec, 0);
    mbarrier(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
             VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, WM.pipe);
    VkDescriptorBufferInfo d1[5] = {{b, off[POST], NW * 4}, {b, off[PRE], NW * 4}, {b, off[DST], NW * 4},
                                    {b, off[R1], sizeof l1}, {b, off[MASK], sec}};
    wm_dispatch(cb, d1, 2, 128, 1, WB);
    mbarrier(cb, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
             VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    VkDescriptorBufferInfo d2[5] = {{b, off[STG], NW * 4}, {b, off[STG], NW * 4}, {b, off[DST2], NW * 4},
                                    {b, off[R2], sizeof l2}, {b, off[MASK], sec}};
    wm_dispatch(cb, d2, 1, 200, 2, WB);
    mbarrier(cb, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_HOST_BIT,
             VK_ACCESS_2_HOST_READ_BIT);
    vk_upload_end();
    vk_upload_flush(1);
    vmaInvalidateAllocation(c->vma, a, 0, VK_WHOLE_SIZE);
    int bad = 0;
    for (uint32_t i = 0; i < NW && !bad; i++) {
        int in = i < 64 || (i >= 128 && i < 192), changed = in && i % 5 == 0;
        uint32_t bit = (mask[(WB + i) / 32] >> ((WB + i) % 32)) & 1;
        if (dst[i] != (changed ? post[i] : (0xaa000000u | i))) bad = 1;
        else if (bit != (uint32_t)changed) bad = 2;
        else if (dst2[i] != (i < 200 && !changed ? stg[8 + i] : (0x77000000u | i))) bad = 4;
    }
    for (uint32_t i = 0; i < WB && !bad; i++)
        if ((mask[i / 32] >> (i % 32)) & 1) bad = 3;
    vmaDestroyBuffer(c->vma, b, a);
    return bad;
}

// merge_back: the merge dispatches of the ranges snl[from, nsnl). Returns the commands recorded; 0 when the range list
// cannot be allocated (the caller copies them plainly).
static int wb_merge_record(VkCommandBuffer cb, int from, uint64_t fence) {
    VkCtx *c = vk_ctx();
    uint64_t align = storage_align();
    int n = nsnl - from;   // the ranges merged here, in s[]
    SnapRange *s = malloc(sizeof *s * (size_t)(n ? n : 1));
    if (!s) rt_fatal("vk: out of memory");
    memcpy(s, snl + from, sizeof *s * (size_t)n);
    qsort(s, (size_t)n, sizeof *s, snap_cmp);
    // the range lists: at most one 16-byte entry per range, each dispatch's list at an aligned offset; the merges of a
    // submission's parts share one chunk while it has room
    uint64_t need = (uint64_t)n * 16 + (uint64_t)n * align;
    int list = list_k;
    if (list < 0 || chunks[list].size - list_used < need) {
        if ((list = chunk_new(need, 1)) < 0) { free(s); return 0; }
        chunks[list].used = UINT64_MAX;   // not a snapshot chunk
        list_k = list, list_used = 0;
    }
    VmaAllocationInfo li;
    vmaGetAllocationInfo(c->vma, chunks[list].alloc, &li);
    uint32_t *lm = li.pMappedData;
    uint64_t lo = list_used;
    int rec = 0;
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, WM.pipe);
    for (int i = 0; i < n;) {
        uint64_t base = s[i].off & ~(align - 1), end = s[i].off + s[i].size;
        uint32_t total = 0;
        int j = i;
        lo = (lo + align - 1) & ~(align - 1);
        uint64_t l0 = lo;
        for (; j < n && s[j].r == s[i].r && s[j].chunk == s[i].chunk; j++) {
            uint64_t e = s[j].off + s[j].size > end ? s[j].off + s[j].size : end;
            if (j > i && (e - base > MERGE_SPAN || total + s[j].size / 4 > MERGE_WORDS)) break;
            end = e;
            uint32_t *q = lm + lo / 4;
            q[0] = (uint32_t)((s[j].off - base) / 4), q[1] = (uint32_t)(s[j].soff / 4), q[2] = (uint32_t)(s[j].size / 4);
            q[3] = total;
            total += (uint32_t)(s[j].size / 4);
            lo += 16;
            mrep.merge_bytes += s[j].size;
        }
        PoolRec *r = s[i].r;
        int mk = mask_wanted() && mask_held(r, fence);   // merge_back took the masks before its barrier
        VkDescriptorBufferInfo lb = {chunks[list].buf, l0, (uint64_t)(j - i) * 16};
        VkDescriptorBufferInfo bi[5] = {{r->mbuf, base, end - base}, {chunks[s[i].chunk].buf, 0, chunks[s[i].chunk].size},
                                        {r->buf, base, end - base}, lb,
                                        mk ? (VkDescriptorBufferInfo){r->kbuf, r->kslot * (fence % MASK_SLOTS), r->kslot}
                                           : lb};   // mode 0 reads no mask
        wm_dispatch(cb, bi, (uint32_t)(j - i), total, mk ? 1 : 0, (uint32_t)(base / 4));
        mrep.merge_dispatches++;
        rec += 3;
        i = j;
    }
    vmaFlushAllocation(c->vma, chunks[list].alloc, 0, VK_WHOLE_SIZE);
    list_used = lo;
    for (int i = 0; i < n; i++) s[i].r->wb_sub = msub;
    free(s);
    return rec;
}

// The word merge of the open ranges snl[snl_merged, nsnl) into guest memory, noted as landing with part seq (0: the
// value); a range list that cannot be allocated leaves them to the plain copies at the submission's end. Closes them.
static int merge_back(VkCommandBuffer cb, uint64_t fence, uint64_t seq) {
    int masks = mask_wanted();
    for (int i = snl_merged; masks && i < nsnl; i++) mask_take(cb, snl[i].r, fence);
    // the merge reads the mirror the submission's shaders wrote, writes the imported buffers and sets bits in the
    // masks the fills above cleared
    mbarrier(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
             VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    int m = wb_merge_record(cb, snl_merged, fence);
    if (m && vk_ahead_g.lag)
        for (int i = snl_merged; i < nsnl; i++)
            land_put(snl[i].r->import_lo + snl[i].off, snl[i].r->import_lo + snl[i].off + snl[i].size, fence, seq,
                     !(masks && mask_held(snl[i].r, fence)));
    if (m && vk_ahead_on)   // the merge writes guest memory when the GPU runs it
        for (int i = snl_merged; i < nsnl; i++) vk_ahead_read(snl[i].r->import_lo + snl[i].off, snl[i].size, AH_WBM, fence);
    if (!m) {   // no range list: copy them plainly
        for (int i = snl_merged; i < nsnl; i++) range_add(&wbl, &nwbl, &cwbl, 0, snl[i].r, snl[i].off, snl[i].size);
    }
    snl_merged = nsnl;
    mbarrier(cb, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
             VK_PIPELINE_STAGE_2_HOST_BIT | VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
             VK_ACCESS_2_HOST_READ_BIT | VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    return m + 1;
}

static void snap_free(void *arg) {   // completion thread: the submission is done with its chunks
    SnapFree *f = arg;
    plat_mutex_lock(&snap_pool_lock);
    for (int i = 0; i < f->n; i++) {
        SnapChunk *ch = &f->c[i];
        if (nsnap_pool == SNAP_POOL_N || snap_pool_bytes + ch->size > SNAP_POOL_BYTES) continue;
        snap_pool[nsnap_pool++] = *ch;
        snap_pool_bytes += ch->size;
        ch->buf = VK_NULL_HANDLE;
    }
    plat_mutex_unlock(&snap_pool_lock);
    for (int i = 0; i < f->n; i++)
        if (f->c[i].buf) vmaDestroyBuffer(vk_ctx()->vma, f->c[i].buf, f->c[i].alloc);
    free(f);
}

// Record time: the submission being recorded writes [off, off+size) of r's guest range, directly into the imported
// buffer or into the mirror whose bytes go back at its end. Keeps the regions unfrozen until the GPU is past it
// (pg_gpu_writes). Shadow storage needs nothing: the GPU writes the shadow and the CPU copies it back, thawing as it goes.
static void gpu_writes(const PoolRec *r, uint64_t off, uint64_t size) {
    if (r->sh.buffer) return;
    uint64_t f = vk_exec_recording_fence();
    if (!f) f = vk_sync_issued() + 1;
    pg_gpu_writes(r->import_lo + off, r->import_lo + off + size, f);
}

static void gpu_wrote(const VkMemSpan *sp, uint64_t size, int shader) {
    PoolRec *r = sp->pool;
    if (r && size) gpu_writes(r, sp->offset, size);
    if (!r || r->mstate != MS_ON || sp->buffer != r->mbuf || !size) return;
    plat_mutex_lock(&mirror_lock);
    if (!gran_all(r, sp->offset, size)) {   // the caller's VK_MEM_USE / VK_MEM_PICK covered less than it writes
        static volatile int32_t logged;
        plat_inc64(&m_gran_missed);
        if (plat_inc32(&logged) <= 4)
            rt_log("mem: a GPU write at pool %#llx offset %#llx (%llu bytes) reaches mirror granules its binding did not "
                   "mark: marked now", (unsigned long long)r->lo, (unsigned long long)sp->offset, (unsigned long long)size);
        mirror_touch(r, sp->offset, size);
    }
    // A binding to the end of its pool (no size) can span hundreds of MiB: those stay copies. TOTK_SYNC_AHEAD=1 in place
    // (vk_ahead_g.wbmerge): the copies' and updates' writes merge too. A plain copy back lands when the GPU runs it, after
    // the game, told the value is done a frame early, may have written other words of the range for the next frame,
    // and would put the older words back; the merge writes only the words this value changed.
    if ((shader || vk_ahead_g.wbmerge) && !(sp->offset & 3) && !(size & 3) && size <= MERGE_MAX && merging() && snap_add(r, sp->offset, size)) {
        plat_mutex_unlock(&mirror_lock);
        return;
    }
    range_add(&wbl, &nwbl, &cwbl, 0, r, sp->offset, size);
    plat_mutex_unlock(&mirror_lock);
}
void vk_mem_gpu_wrote(const VkMemSpan *sp, uint64_t size) { gpu_wrote(sp, size, 0); }
void vk_mem_gpu_wrote_shader(const VkMemSpan *sp, uint64_t size) { gpu_wrote(sp, size, 1); }

// Adds [a, b) to l, n sorted ranges that do not touch; returns the new count. Above cap ranges (l holds cap + 1) the two
// nearest merge, so a full list copies the fewest bytes that were not flushed; cap 1 keeps one span over all flushes.
static int flush_add(FlushRange *l, int n, uint64_t a, uint64_t b, int cap) {
    int i = 0;
    while (i < n && l[i].hi < a) i++;
    int j = i;
    for (; j < n && l[j].lo <= b; j++) {
        if (l[j].lo < a) a = l[j].lo;
        if (l[j].hi > b) b = l[j].hi;
    }
    memmove(l + i + 1, l + j, (size_t)(n - j) * sizeof *l);
    l[i] = (FlushRange){a, b};
    n += 1 - (j - i);
    if (n > cap) {
        int k = 0;
        for (int x = 1; x + 1 < n; x++)
            if (l[x + 1].lo - l[x].hi < l[k + 1].lo - l[k].hi) k = x;
        l[k].hi = l[k + 1].hi;
        memmove(l + k + 1, l + k + 2, (size_t)(n - k - 2) * sizeof *l);
        n--;
    }
    return n;
}

int vk_mem_flush_add_probe(void) {
    FlushRange l[5];
    int n = 0;
    n = flush_add(l, n, 0x8000, 0x9000, 4);
    n = flush_add(l, n, 0x1000, 0x2000, 4);
    n = flush_add(l, n, 0x4000, 0x5000, 4);
    if (n != 3 || l[0].lo != 0x1000 || l[1].lo != 0x4000 || l[2].hi != 0x9000) return 1;   // kept apart, sorted
    n = flush_add(l, n, 0x2000, 0x3000, 4);
    if (n != 3 || l[0].hi != 0x3000) return 2;                                             // touching ranges join
    n = flush_add(l, n, 0x800, 0x8800, 4);
    if (n != 1 || l[0].lo != 0x800 || l[0].hi != 0x9000) return 3;                         // one covers several
    n = 0;
    n = flush_add(l, n, 0x10000, 0x11000, 2);
    n = flush_add(l, n, 0x40000, 0x41000, 2);
    n = flush_add(l, n, 0x12000, 0x13000, 2);                                              // over the cap: nearest merge
    if (n != 2 || l[0].lo != 0x10000 || l[0].hi != 0x13000 || l[1].lo != 0x40000) return 4;
    n = 0;
    n = flush_add(l, n, 0x10000, 0x11000, 1);
    n = flush_add(l, n, 0x40000, 0x41000, 1);
    if (n != 1 || l[0].lo != 0x10000 || l[0].hi != 0x41000) return 5;                      // TOTK_FLUSH_SPAN=1
    return 0;
}

uint64_t vk_mem_mirror_uploaded(void) {
    plat_mutex_lock(&mirror_stat_lock);
    uint64_t n = macc.upload_bytes;
    plat_mutex_unlock(&mirror_stat_lock);
    return n;
}

void nvn_pool_flushed(const pool_t *p, uint64_t off, uint64_t size) {
    if (!vk_mirror_on || !size || !p->mem) return;
    plat_inc64(&m_flush_calls);
    plat_add64(&m_flush_bytes, (int64_t)size);
    plat_mutex_lock_shared(&pool_lock);
    const pidx_ent *e = pidx_find(&pool_index, (uintptr_t)p->mem, 0);
    PoolRec *r = e && e->key == p ? e->buf : NULL;
    if (r && r->mstate == MS_ON) {
        uint64_t a = ((uintptr_t)p->mem + off) & ~0xfffull, b = ((uintptr_t)p->mem + off + size + 0xfff) & ~0xfffull;
        plat_mutex_lock(&flush_lock);
        __atomic_store_n(&r->fl_n, flush_add(r->fl, r->fl_n, a, b, flush_cap), __ATOMIC_RELEASE);
        r->fl_calls++, r->fl_sum += size;
        plat_mutex_unlock(&flush_lock);
    }
    plat_mutex_unlock_shared(&pool_lock);
}

// Masked staged syncs (change masks): smk[i], the value whose mask compacted range i of a stage_ranges call is copied
// past (0: a plain copy); the ranges to sync again once that value completed (bounded: a full queue makes the range
// wait instead). Replay thread, mirror_lock.
#define RS_MAX 256
#define STG_LIST (64u << 10)   // room for a masked staging buffer's range lists
typedef struct { uint64_t lo, hi, w; } RSync;
static RSync rsq[RS_MAX];
static int nrsq;
static uint64_t *smk;
static int csmk;
typedef struct { MRange m; uint64_t w; } MaskedR;
static MaskedR *mtmp;
static int cmtmp;

static int rs_add(uint64_t lo, uint64_t hi, uint64_t w) {
    if (hi <= lo) return 1;
    for (int i = 0; i < nrsq; i++)
        if (rsq[i].lo == lo && rsq[i].hi == hi) {
            if (w > rsq[i].w) rsq[i].w = w;
            return 1;
        }
    if (nrsq == RS_MAX) return 0;
    rsq[nrsq++] = (RSync){lo, hi, w};
    return 1;
}

// vk_mem_mirror_begin, mirror_lock held: the queued ranges whose writer completed go into this submission's syncs, by
// guest address: the pool may have gone or lost its mirror meanwhile.
static void rs_take(void) {
    if (!nrsq) return;
    uint64_t done = vk_sync_fence_done();
    int k = 0, took = 0;
    plat_mutex_lock_shared(&pool_lock);
    for (int i = 0; i < nrsq; i++) {
        if (rsq[i].w > done) { rsq[k++] = rsq[i]; continue; }
        const pidx_ent *e = pidx_find(&pool_index, rsq[i].lo, rsq[i].hi - rsq[i].lo);
        PoolRec *r = e ? e->buf : NULL;
        if (!r || r->kind != POOL_IMPORT || r->mstate != MS_ON || rsq[i].lo < r->import_lo || rsq[i].hi > r->import_hi)
            continue;
        range_add(&pend, &npend, &cpend, pend_seal, r, rsq[i].lo - r->import_lo, rsq[i].hi - rsq[i].lo);
        shadow_touch(&r->sh);
        took++;
    }
    nrsq = k;
    plat_mutex_unlock_shared(&pool_lock);
    if (!took) return;
    plat_mutex_lock(&aw_lock);
    ah_resync_n += (uint64_t)took;
    plat_mutex_unlock(&aw_lock);
}

// Submission start, before any part of it is recorded (vk_mem_mirror_begin): every RETRY_FRAMES frames, up to
// RETRY_PER_PASS pools of the retry list whose backoff is over and whose mirror fits the room now (one look at the room for
// the pass, the pools let through before it counted) get their mirror here, from mirror_create, which reads the room
// again and may refuse once more. Draws pay nothing: a refused pool is settled without a lock (mirror_settled), and the
// pass runs twice a second at 60 fps, over live records only.
// The switch happens only at this boundary, so a submission records every use of the pool against one buffer: the
// imported one in the submissions before, the mirror from this one on. A GPU write recorded into the imported buffer
// is noted (vk_mem_gpu_pending, at record time) while the pool is still refused, never after the mirror exists.
// The mirror starts from guest memory after every GPU write that landed there while the pool was imported:
// - the whole-range copy into the mirror runs in the prologue of this submission's first part, on the graphics queue
//   after every earlier submission, behind a barrier from all commands' memory writes (vk_mem_mirror_prologue):
//   in-place storage writes, copies and fills into the imported buffer are done and visible when the copy reads it;
// - TOTK_SYNC_AHEAD=1 in place copies the range on the CPU instead (stage_ranges), after waiting for the newest earlier
//   value that writes into it (vk_landing.c, which lists in-place GPU writes into guest memory as well as write-backs);
// - mirror_create stamps mgen after the snapshot of the pool's regions, so CPU writes from then on are synced again;
// - its generation bump drops every binding resolved to the imported buffer (vk_mem_gen); none outlives a submission
//   anyway, as vk_mem_mirror_begin bumps it too.
static void mirror_retry_pass(void) {
    if (!__atomic_load_n(&nrl, __ATOMIC_RELAXED)) return;
    uint64_t frame = mirror_frame;
    if (frame - retry_frame < RETRY_FRAMES) return;
    retry_frame = frame;
    Room room;
    room_look(&room);
    uint64_t taken = 0;
    PoolRec *pick[RETRY_PER_PASS];
    int given = 0;
    plat_mutex_lock(&mirror_lock);
    plat_mutex_lock(&pool_lock);
    for (int i = 0; i < nrl && given < RETRY_PER_PASS;) {
        PoolRec *r = rlist[i];
        uint64_t n = r->import_hi - r->import_lo;
        if (r->dying || frame < r->rafter || (given && taken + n > RETRY_PASS_BYTES) ||
            room_judge(&room, n, taken) > ROOM_HOLES) {
            i++;
            continue;
        }
        retry_forget(r);   // the last entry moves to i
        pick[given++] = r;
        taken += n;
    }
    plat_mutex_unlock(&pool_lock);
    for (int i = 0; i < given; i++) {   // mirror_create takes pool_lock itself
        pick[i]->rearmed = 1;
        __atomic_store_n(&pick[i]->mstate, MS_NONE, __ATOMIC_RELEASE);
        mirror_create(pick[i]);
    }
    plat_mutex_unlock(&mirror_lock);
    if (given && plat_add64(&m_retry_n, given) == given)
        rt_log("mem: frame %llu: %d pools refused a mirror for room get another try (%.1f MiB)", (unsigned long long)frame,
               given, taken / 1048576.0);
}

int vk_mem_mirror_retry_probe(uint64_t addr, int stage) {
    VkMemSpan sp;
    if (!vk_mirror_on || !mirror_retry || !vk_mem_resolve(addr, 1, &sp) || !sp.pool) return 0;
    PoolRec *r = sp.pool;
    if (stage == 0) {
        plat_mutex_lock(&mirror_lock);
        if (r->mstate == MS_NONE) refuse(r, MR_BUDGET, "refused by --probe-vkexec");
        plat_mutex_unlock(&mirror_lock);
    } else {
        r->rafter = 0;
        retry_frame = mirror_frame - RETRY_FRAMES;   // a pass is due
        mirror_retry_pass();
    }
    return r->mstate == MS_REFUSED && r->rlisted ? 1 : stage && r->mstate == MS_ON ? 2 : 0;
}

void vk_mem_mirror_begin(void) {
    part_on = vk_ahead_g.lag && RT_KNOB_ON(vk_ahead_g.parts), part_direct = 0;
    if (!vk_mirror_on) {   // import mode: the texture checks' snapshots still skip frozen regions
        // TOTK_SYNC_AHEAD=check notes in-place bindings where the replay resolves them: a new generation per submission
        // makes it resolve them again in each, as mirror mode does.
        if (vk_ahead_on) __atomic_add_fetch(&mirror_gen, 1, __ATOMIC_RELEASE), vk_bind_epoch_bump();
        pg_submission();
        return;
    }
    uint64_t t0 = qpc();
    if (nrsq) {
        plat_mutex_lock(&mirror_lock);
        rs_take();
        plat_mutex_unlock(&mirror_lock);
    }
    nsnl = snl_seal = snl_copied = snl_merged = nchunks = 0;   // the previous submission handed its chunks to snap_free
    list_k = -1, list_used = 0;
    uint32_t prev = msub;
    msub = msub + 1 ? msub + 1 : 1;
    __atomic_add_fetch(&mirror_gen, 1, __ATOMIC_RELEASE);
    vk_bind_epoch_bump();
    mepoch = vk_texture_epoch();
    pg_submission();
    uint64_t run0 = 0, run1 = 0;
    int have = 0;
    plat_mutex_lock_shared(&pool_lock);
    for (int i = 0; i < nm; i++) {
        const PoolRec *r = mlist[i];
        if (r->acc_sub != prev) continue;
        uint64_t a = r->import_lo >> PG_REGION_BITS, b = (r->import_hi - 1) >> PG_REGION_BITS;
        if (have && a <= run1 + 1 + (uint64_t)mirror_gap) {
            if (b > run1) run1 = b;
            continue;
        }
        if (have) pg_look(run0 << PG_REGION_BITS, (run1 + 1) << PG_REGION_BITS, mepoch);
        run0 = a, run1 = b, have = 1;
    }
    if (have) pg_look(run0 << PG_REGION_BITS, (run1 + 1) << PG_REGION_BITS, mepoch);
    plat_mutex_unlock_shared(&pool_lock);
    if (mirror_retry) mirror_retry_pass();
    mrep.subs++;
    mrep.presnap_t += qpc() - t0;
}

// With shadow storage a mirror copies from the shadow, which vk_mem_shadow_sync brings up to date only for the pools
// touched before it runs; mirror_sync and mirror_create touch theirs after queuing the copies. In a chunked replay the
// recording threads queue copies while the replay thread runs a part's prologue: a copy queued after that prologue's
// shadow sync read the shadow before the CPU's write reached it (with TOTK_SHADOW_DEFER the write is a GPU copy of
// the next prologue, so always), and the mirror, marked synced, kept the old bytes until the CPU wrote the page again.
// In the Depths, terrain loaded with those pages stood as stretched slabs over the ground for the rest of the session.
// So the prologue seals the queues before the shadow sync and copies only what was sealed; the rest waits for the next
// prologue, whose shadow sync comes first.
void vk_mem_mirror_seal(void) {
    plat_mutex_lock(&mirror_lock);
    pend_seal = npend, snl_seal = nsnl, pois_seal = npois;
    plat_mutex_unlock(&mirror_lock);
}

int vk_mem_mirror_pending(void) {
    plat_mutex_lock(&mirror_lock);
    int n = pend_seal || pois_seal || snl_copied < snl_seal;
    plat_mutex_unlock(&mirror_lock);
    return n;
}

// TOTK_SYNC_AHEAD=1 in place (vk_ahead_g.msync): the sealed sync ranges a[0..n) are copied out of guest memory into
// staging now, on the replay thread, and the GPU copies the staging into the mirrors: the frame wait returns only after
// the replay submitted the value (nvn_sync.c gfx_replay_wait_value), so the GPU gets this frame's bytes even when
// it runs the copy after the game wrote the next frame's. A range an earlier value still writes back into (vk_landing.c) would
// lose those GPU words, which a copy on the GPU timeline would have read after them. When that value's writes there are
// all word merges that set its change mask, the range is copied with the merge shader past the words the mask marks
// (mode 2, change masks above); otherwise the part that wrote them back is waited for first (mirror_lock released
// meanwhile; the sealed entries stay, as only the prologue takes them). That part may be an earlier one of this value
// (vk_mem_mirror_part_end), already submitted: waited for too. Staging buffers of at most STAGING_MOST, freed when
// fence completes. Replay thread, mirror_lock held.
static void stage_ranges(VkCommandBuffer cb, MRange *a, int n, uint64_t fence) {
    uint64_t done = vk_sync_fence_done(), w = 0, wseq = 0, self = 0, cur = vk_sync_part_seq();
    qsort(a, (size_t)n, sizeof *a, range_cmp);
    // Several consumers may request the same dirty pages. Stage their union once: two regions of one
    // vkCmdCopyBuffer must not write the same destination bytes. Only the sealed prefix may be compacted.
    int used = 0;
    for (int j = 0; j < n; j++) {
        MRange cur = a[j];
        uint64_t pool_size = cur.r->import_hi - cur.r->import_lo;
        if (cur.off >= pool_size || !cur.size) continue;
        if (cur.size > pool_size - cur.off) cur.size = pool_size - cur.off;
        MRange *prev = used ? &a[used - 1] : NULL;
        if (prev && prev->r == cur.r && cur.off <= prev->off + prev->size) {
            uint64_t end = cur.off + cur.size;
            if (end > prev->off + prev->size) prev->size = end - prev->off;
        } else a[used++] = cur;
    }
    n = used;
    while (csmk < n) grow((void **)&smk, &csmk, sizeof *smk);
    int masks = mask_wanted() && WM.ok, nmask = 0, nolder = 0, pq = 0;
    uint64_t fb[MF_N] = {0}, mwords = 0, wold = 0, pdone = 0, landed = 0;
    for (int i = 0; i < n; i++) {
        smk[i] = 0;
        PoolRec *r = a[i].r;
        uint64_t lo = r->import_lo + a[i].off, hi = lo + a[i].size;
        // A part before the one this prologue belongs to is submitted already.
        uint64_t mine = land_part_before(lo, hi, fence, cur);
        if (mine > self) self = mine;
        Landing l = land_newest(lo, hi, done, fence);
        uint64_t x = l.value, q = l.part;
        if (!x) continue;
        // Every part of x that wrote the range is past on the GPU (its merges landed in guest memory; earlier values
        // finished before x's first part): the copy below reads their words, a plain copy is exact, and the CPU's
        // writes after a merge landed reach the mirror too, which a masked copy would leave to the resync.
        if (q) {
            if (!pq) pdone = vk_sync_part_done(), pq = 1;
            if (q <= pdone) {
                landed++;
                continue;
            }
        }
        // Only the newest writer x's words can be masked. Writes of earlier values are waited for: the whole value x - 1,
        // which the GPU finishes before any part of x, so the copy below reads their words from guest memory.
        int why = -1;
        if (!masks) why = MF_N;   // not counted
        else if (l.plain) why = MF_PLAIN;
        else if (!r->kbuf) why = MF_NOMASK;
        else if (!mask_held(r, x)) why = MF_REUSED;
        else if (((a[i].off | a[i].size) & 3) || a[i].size > MERGE_MAX) why = MF_SIZE;
        else {
            uint64_t plo = lo > r->lo ? lo : r->lo, phi = hi < r->lo + r->size ? hi : r->lo + r->size;
            if (!rs_add(plo, phi, x)) why = MF_FULL;
        }
        if (why < 0) {
            smk[i] = x, nmask++, mwords += a[i].size / 4;
            if (l.older && x - 1 > wold) wold = x - 1;
            nolder += l.older;
            continue;
        }
        if (why < MF_N) fb[why]++;
        if (x > w) w = x, wseq = q;
        else if (x == w) wseq = !wseq || !q ? 0 : wseq > q ? wseq : q;
    }
    plat_mutex_lock(&aw_lock);
    if (nmask) ah_mask_n++, ah_mask_ranges += (uint64_t)nmask, ah_mask_words += mwords, ah_mask_older += (uint64_t)nolder;
    for (int k = 0; k < MF_N; k++) ah_mask_fb[k] += fb[k];
    ah_landed += landed;
    plat_mutex_unlock(&aw_lock);
    if (wold && wold <= done) wold = 0;
    if (w || self || wold) {
        plat_mutex_unlock(&mirror_lock);
        uint64_t t0 = qpc();
        if (self) vk_sync_part_wait(self, 0);   // after every earlier value's part too
        else if (w) vk_sync_part_wait(wseq, w);
        uint64_t dt = qpc() - t0;
        if (self) ah_time(&ah_self_n, &ah_self_ns, NULL, dt);
        else if (w) {
            ah_time(&ah_ov_waits, &ah_ov_ns, &ah_ov_max, dt);
            if (wseq && wseq < vk_sync_last_part(w)) ah_time(&ah_ov_early_n, &ah_ov_early_ns, NULL, dt);
        }
        if (!self && wold && wold > vk_sync_fence_done()) {   // the masked ranges' earlier writers
            t0 = qpc();
            vk_sync_fence_wait(wold, UINT64_MAX);
            ah_time(&ah_older_n, &ah_older_ns, NULL, qpc() - t0);
        }
        plat_mutex_lock(&mirror_lock);
        a = pend;   // the list may have grown meanwhile
        // a masked range whose writer completed during the wait is in guest memory whole: a plain copy is exact
        uint64_t now = vk_sync_fence_done();
        for (int i = 0; i < n; i++)
            if (smk[i] && smk[i] <= now) smk[i] = 0;
    }
    // plain ranges first, masked ones after them, both in their sorted order
    int np = 0;
    if (nmask) {
        int nm2 = 0;
        while (cmtmp < n) grow((void **)&mtmp, &cmtmp, sizeof *mtmp);
        for (int i = 0; i < n; i++)
            if (smk[i]) mtmp[nm2++] = (MaskedR){a[i], smk[i]};
            else a[np] = a[i], smk[np++] = 0;
        for (int k = 0; k < nm2; k++) a[np + k] = mtmp[k].m, smk[np + k] = mtmp[k].w;
        n = np + nm2;
    } else np = n;
    uint64_t t0 = qpc(), bytes = 0;
    const uint64_t lim = STAGING_MOST;
    int i = 0;
    uint64_t at_i = 0;   // bytes of a[i] already staged
    while (i < np) {
        uint64_t total = 0, jo = at_i;
        for (int j = i; j < np && total < lim;) {
            uint64_t sz = a[j].size;
            uint64_t left = sz - jo, take = left < lim - total ? left : lim - total;
            total += take;
            if (take == left) j++, jo = 0;
            else jo += take;
        }
        if (!total) break;
        VkBuffer sb;
        VmaAllocation sa;
        uint8_t *p = vk_staging(total, &sb, &sa);
        int k = 0;
        PoolRec *kr = NULL;
        for (uint64_t at = 0; at < total;) {
            PoolRec *r = a[i].r;
            uint64_t sz = a[i].size;
            uint64_t left = sz - at_i, take = left < total - at ? left : total - at;
            if (take) {
                if (kr != r && k) vkCmdCopyBuffer(cb, sb, kr->mbuf, (uint32_t)k, mregions), k = 0;
                kr = r;
                memcpy(p + at, (const void *)(uintptr_t)(r->import_lo + a[i].off + at_i), take);
                if (k == cregions) grow((void **)&mregions, &cregions, sizeof *mregions);
                mregions[k++] = (VkBufferCopy){at, a[i].off + at_i, take};
            }
            at += take, at_i += take;
            if (at_i == sz) i++, at_i = 0;
        }
        if (k) vkCmdCopyBuffer(cb, sb, kr->mbuf, (uint32_t)k, mregions);
        vmaFlushAllocation(vk_ctx()->vma, sa, 0, VK_WHOLE_SIZE);
        vk_defer_buffer_until(sb, sa, fence);
        bytes += total;
        mrep.upload_copies += (uint64_t)k;
    }
    // Masked ranges (4-byte aligned, at most MERGE_MAX each): a staging buffer holds whole ranges and, after them, the
    // range lists of its dispatches, one per pool and value, each list at an aligned offset.
    const uint64_t al = storage_align();
    int bound = 0;
    for (i = np; i < n;) {
        uint64_t total = 0;
        int j = i;
        while (j < n && (j == i || (total + a[j].size <= lim - STG_LIST &&
                                    (uint64_t)(j - i + 1) * (16 + al) + al <= STG_LIST)))
            total += a[j].size, j++;
        uint64_t lofs = (total + al - 1) & ~(al - 1);
        VkBuffer sb;
        VmaAllocation sa;
        uint8_t *p = vk_staging(lofs + (uint64_t)(j - i) * (16 + al), &sb, &sa);
        uint64_t so = 0;
        for (int k = i; k < j; k++) {
            memcpy(p + so, (const void *)(uintptr_t)(a[k].r->import_lo + a[k].off), a[k].size);
            so += a[k].size;
        }
        if (!bound) vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, WM.pipe), bound = 1;
        so = 0;
        for (int g = i; g < j;) {
            PoolRec *r = a[g].r;
            uint64_t wv = smk[g], base = a[g].off & ~(al - 1), end = a[g].off + a[g].size;
            lofs = (lofs + al - 1) & ~(al - 1);
            uint64_t l0 = lofs;
            uint32_t tot = 0;
            int h = g;
            for (; h < j && a[h].r == r && smk[h] == wv; h++) {
                uint64_t e = a[h].off + a[h].size > end ? a[h].off + a[h].size : end;
                if (h > g && (e - base > MERGE_SPAN || tot + a[h].size / 4 > MERGE_WORDS)) break;
                end = e;
                uint32_t *q = (uint32_t *)(p + lofs);
                q[0] = (uint32_t)((a[h].off - base) / 4), q[1] = (uint32_t)(so / 4), q[2] = (uint32_t)(a[h].size / 4);
                q[3] = tot;
                tot += (uint32_t)(a[h].size / 4);
                so += a[h].size, lofs += 16;
            }
            VkDescriptorBufferInfo bi[5] = {{sb, 0, total}, {sb, 0, total}, {r->mbuf, base, end - base},
                                            {sb, l0, (uint64_t)(h - g) * 16},
                                            {r->kbuf, r->kslot * (wv % MASK_SLOTS), r->kslot}};
            wm_dispatch(cb, bi, (uint32_t)(h - g), tot, 2, (uint32_t)(base / 4));
            g = h;
        }
        vmaFlushAllocation(vk_ctx()->vma, sa, 0, VK_WHOLE_SIZE);
        vk_defer_buffer_until(sb, sa, fence);
        bytes += total;
        i = j;
    }
    mrep.upload_bytes += bytes;
    uint64_t dt = qpc() - t0;
    plat_mutex_lock(&aw_lock);
    ah_stage_bytes += bytes, ah_stage_n++, ah_stage_ns += dt;
    plat_mutex_unlock(&aw_lock);
}

void vk_mem_mirror_prologue(VkCommandBuffer cb, uint64_t fence) {
    plat_mutex_lock(&mirror_lock);
    if (!pend_seal && !pois_seal && snl_copied == snl_seal) {
        plat_mutex_unlock(&mirror_lock);
        return;
    }
    int staged = vk_ahead_g.msync && pend_seal;
    if (vk_ahead_on && !staged)   // the copies read guest memory when the GPU runs them
        for (int i = 0; i < pend_seal; i++) vk_ahead_read(pend[i].r->import_lo + pend[i].off, pend[i].size, AH_MSYNC, fence);
    // staged: the masked copies are compute dispatches (stage_ranges) that read the masks earlier merges wrote
    VkPipelineStageFlags2 st = VK_PIPELINE_STAGE_2_COPY_BIT | (staged ? VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT : 0);
    VkAccessFlags2 sw = VK_ACCESS_2_TRANSFER_WRITE_BIT | (staged ? VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT : 0);
    mbarrier(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT, st,
             VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT |
                 (staged ? VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT : 0));
    // TOTK_MIRROR_LAZY=poison: the fills go before every copy into these mirrors, which are sealed with them or later
    if (pois_seal) {
        for (int i = 0; i < pois_seal; i++) vkCmdFillBuffer(cb, pois[i]->mbuf, 0, VK_WHOLE_SIZE, MIRROR_POISON);
        mbarrier(cb, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                 VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
        memmove(pois, pois + pois_seal, sizeof *pois * (size_t)(npois - pois_seal));
        npois -= pois_seal, pois_seal = 0;
    }
    if (staged) stage_ranges(cb, pend, pend_seal, fence);
    else {
        uint64_t b0 = mrep.upload_bytes;
        copy_ranges(cb, pend, pend_seal, 1, &mrep.upload_bytes, &mrep.upload_copies);
        if (vk_ahead_g.lag) {
            plat_mutex_lock(&aw_lock);
            ah_inplace_bytes += mrep.upload_bytes - b0;
            plat_mutex_unlock(&aw_lock);
        }
    }
    if (snl_copied < snl_seal) {   // the snapshots read what the uploads above wrote
        if (pend_seal) mbarrier(cb, st, sw, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        snap_copies(cb);
    }
    // to every later command: also orders a later value's clear of a mask slot after the reads above
    mbarrier(cb, st, sw, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    memmove(pend, pend + pend_seal, sizeof *pend * (size_t)(npend - pend_seal));
    npend -= pend_seal, pend_seal = 0;
    mrep.prologues++;
    plat_mutex_unlock(&mirror_lock);
}

// ---- verify mode
typedef struct { PoolRec *r; uint64_t off, len, dst; uint32_t mgen; } VSample;
static volatile int64_t vt_unkept;   // verify: pages skipped as their granule was not kept yet (lazy), over the run
typedef struct { uint32_t sub; int n; VkBuffer buf; VmaAllocation alloc; const uint8_t *map; VSample s[VERIFY_SAMPLES]; } VJob;
static int ver_i;
static uint64_t ver_off;

static int later_wb(const PoolRec *r, uint32_t sub) {   // a later submission's write-back merge landed in the pool
    uint32_t wb = __atomic_load_n(&r->wb_sub, __ATOMIC_RELAXED);
    return wb != sub && wb - sub < 0x80000000u;
}

static void verify_cb(void *arg) {   // completion thread
    VJob *j = arg;
    static volatile int32_t logged;
    uint64_t pages = 0, skipped = 0, bad = 0, late = 0, unkept = 0;
    for (int i = 0; i < j->n; i++) {
        const VSample *s = &j->s[i];
        PoolRec *r = s->r;
        if (later_wb(r, j->sub)) {
            skipped += s->len >> PG_PAGE_BITS;
            continue;
        }
        for (uint64_t o = 0; o < s->len; o += PG_PAGE_SIZE) {
            uint64_t a = r->import_lo + s->off + o;
            if (r->gsub) {   // a lazy mirror holds a granule from the submission of its first use on
                uint32_t gs = __atomic_load_n(&r->gsub[(s->off + o) >> GRAN_SHIFT], __ATOMIC_RELAXED);
                if (!gs || (int32_t)(gs - j->sub) > 0) { skipped++, unkept++; continue; }
            }
            const uint8_t *m = j->map + s->dst + o, *g = (const uint8_t *)(uintptr_t)a;
            pages++;
            if (!memcmp(m, g, PG_PAGE_SIZE)) continue;
            if (pg_page_written(a, s->mgen)) { skipped++; continue; }
            // A later submission may have finished recording after the check above and merged its write-back into
            // guest memory during this loop; a GPU write sets no write-watch bit.
            if (later_wb(r, j->sub)) { skipped++, late++; continue; }
            bad++;
            if (plat_inc32(&logged) <= VERIFY_LOG) {
                int k = 0, e = (int)PG_PAGE_SIZE - 1;
                while (k < e && m[k] == g[k]) k++;
                while (e > k && m[e] == g[e]) e--;
                char f[160];
                flag_names(r->flags, f, sizeof f);
                rt_log("mem: verify mismatch: pool %#llx+%#llx (%s) offset %#llx: bytes %#x..%#x of the page differ, "
                       "mirror %02x guest %02x at the first (submission %u)", (unsigned long long)r->lo,
                       (unsigned long long)r->size, f, (unsigned long long)(a - r->lo), k, e, m[k], g[k], j->sub);
            }
        }
    }
    plat_add64(&v_pages, (int64_t)pages);
    plat_add64(&v_skipped, (int64_t)skipped);
    plat_add64(&v_mismatch, (int64_t)bad);
    plat_add64(&vt_pages, (int64_t)pages);
    plat_add64(&vt_skipped, (int64_t)skipped);
    plat_add64(&vt_mismatch, (int64_t)bad);
    plat_add64(&vt_late_wb, (int64_t)late);
    plat_add64(&vt_unkept, (int64_t)unkept);
    vmaDestroyBuffer(vk_ctx()->vma, j->buf, j->alloc);
    free(j);
}

// The run total of the verify counts, once at exit: the mirror frame lines come at frames 600 and 1800 only.
// Also the lazy granule totals, verify mode or not.
void vk_mem_verify_log(void) {
    static int32_t done;
    if (!vk_mirror_on || plat_xchg32(&done, 1)) return;
    if (mirror_lazy)
        rt_log("mem: mirror granules over the run (TOTK_MIRROR_LAZY=%s): kept %.1f of %.1f MiB of mirrors made (%.1f%%); "
               "live %.1f of %.1f MiB; GPU writes past their binding's granules %lld",
               mirror_lazy == 2 ? "count" : mirror_poison ? "poison" : "1", m_gran_run / 1048576.0, m_mirror_run / 1048576.0,
               m_mirror_run ? 100.0 * (double)m_gran_run / (double)m_mirror_run : 0.0, m_gran_live / 1048576.0,
               m_live_bytes / 1048576.0, (long long)m_gran_missed);
    if (!mirror_verify) return;
    rt_log("mem: verify over the run: pages compared %lld, skipped %lld (written since; %lld of them written "
           "back by a later submission, %lld in granules not kept yet), mismatches %lld",
           (long long)vt_pages, (long long)vt_skipped, (long long)vt_late_wb, (long long)vt_unkept,
           (long long)vt_mismatch);
}

static int verify_record(VkCommandBuffer cb, uint64_t fence) {
    VJob *j = calloc(1, sizeof *j);
    if (!j) rt_fatal("vk: out of memory");
    uint64_t left = VERIFY_BYTES, dst = 0;
    plat_mutex_lock_shared(&pool_lock);
    for (int tries = 0; nm && left && j->n < VERIFY_SAMPLES && tries <= nm; tries++) {
        if (ver_i >= nm) ver_i = 0, ver_off = 0;
        PoolRec *r = mlist[ver_i];
        uint64_t size = r->import_hi - r->import_lo;
        if (ver_off >= size) { ver_i++, ver_off = 0; continue; }
        uint64_t len = size - ver_off < left ? size - ver_off : left;
        j->s[j->n++] = (VSample){r, ver_off, len, dst, r->mgen};
        dst += len, left -= len, ver_off += len;
        if (ver_off >= size) ver_i++, ver_off = 0;
    }
    plat_mutex_unlock_shared(&pool_lock);
    if (!j->n) { free(j); return 0; }
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = dst,
                             .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                  .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT};
    VmaAllocationInfo info;
    if (vmaCreateBuffer(vk_ctx()->vma, &bi, &ai, &j->buf, &j->alloc, &info) != VK_SUCCESS) { free(j); return 0; }
    j->map = info.pMappedData;
    j->sub = msub;
    mbarrier(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_COPY_BIT,
             VK_ACCESS_2_TRANSFER_READ_BIT);
    for (int i = 0; i < j->n; i++) {
        VkBufferCopy c = {j->s[i].off, j->s[i].dst, j->s[i].len};
        vkCmdCopyBuffer(cb, j->s[i].r->mbuf, j->buf, 1, &c);
    }
    mbarrier(cb, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_HOST_BIT,
             VK_ACCESS_2_HOST_READ_BIT);
    vk_completion_add(fence, verify_cb, j);
    return j->n + 2;
}

int vk_mem_mirror_end(VkCommandBuffer cb, uint64_t fence) {
    if (!vk_mirror_on) return 0;
    int rec = 0;
    uint64_t seq = part_seq_now();   // the last part's: its signal is the value's
    if (snl_merged < nsnl) rec += merge_back(cb, fence, seq);
    if (nchunks) {   // the last part's prologue still records snapshot copies into them; back to the pool at the fence
        SnapFree *f = malloc(sizeof *f + sizeof(SnapChunk) * (size_t)nchunks);
        if (!f) rt_fatal("vk: out of memory");
        f->n = nchunks;
        memcpy(f->c, chunks, sizeof(SnapChunk) * (size_t)nchunks);
        vk_completion_add_free(fence, snap_free, f);
    }
    if (nwbl) {
        mbarrier(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_COPY_BIT,
                 VK_ACCESS_2_TRANSFER_READ_BIT);
        for (int i = 0; i < nwbl; i++) wbl[i].r->wb_sub = msub;
        if (vk_ahead_g.lag)
            for (int i = 0; i < nwbl; i++)
                land_put(wbl[i].r->import_lo + wbl[i].off, wbl[i].r->import_lo + wbl[i].off + wbl[i].size, fence, seq, 1);
        if (vk_ahead_on)
            for (int i = 0; i < nwbl; i++) vk_ahead_read(wbl[i].r->import_lo + wbl[i].off, wbl[i].size, AH_WB, fence);
        mrep.wb_ranges += (uint64_t)nwbl;
        rec += copy_ranges(cb, wbl, nwbl, 0, &mrep.wb_bytes, &mrep.wb_copies) + 2;
        mbarrier(cb, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                 VK_PIPELINE_STAGE_2_HOST_BIT | VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                 VK_ACCESS_2_HOST_READ_BIT | VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
        nwbl = 0;
    }
    if (mirror_verify) rec += verify_record(cb, fence);
    plat_mutex_lock(&mirror_stat_lock);
    uint64_t *d = (uint64_t *)&macc, *s = (uint64_t *)&mrep;
    for (size_t i = 0; i < sizeof macc / sizeof(uint64_t); i++) d[i] += s[i];
    plat_mutex_unlock(&mirror_stat_lock);
    memset(&mrep, 0, sizeof mrep);
    return rec;
}

// TOTK_SYNC_AHEAD in place, at a split: the game reads a GPU result after its frame wait, which returns a frame early,
// and the CPU copies a mirror sync out of guest memory at submit (stage_ranges); both wait for the GPU write to be in
// guest memory. A mirror's merge at the submission's end made them wait for all of the value's GPU work: the reads in
// a 4K fight came 4.4 parts after their write, on average. So the ranges this part's shaders wrote are merged back at
// its end (merge_back: one barrier, the merge dispatches, a barrier to the host), and a part with a GPU write into an
// imported pool ends with a barrier that makes those writes visible to the host; the waits then wait for this part's
// signal (vk_sync_part_wait). Each merged range closes (snl_merged): a later write of it, in a later part, takes a new
// snapshot, so the next merge writes only what changed after this one. The CPU's words keep their place as before: the
// merge writes only words the GPU changed. TOTK_SYNC_AHEAD_PARTS=0: no part merges, waits for the whole value.
int vk_mem_mirror_part_end(VkCommandBuffer cb, uint64_t fence) {
    uint64_t seq = part_seq_now();
    int rec = 0, merged = 0;
    if (seq && vk_mirror_on) {
        plat_mutex_lock(&mirror_lock);
        if (snl_merged < nsnl) rec += merge_back(cb, fence, seq), merged = 1;
        plat_mutex_unlock(&mirror_lock);
    }
    if (seq && part_direct && !merged) {
        mbarrier(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_HOST_BIT,
                 VK_ACCESS_2_HOST_READ_BIT);
        rec++;
    }
    if (merged || (seq && part_direct)) {
        plat_mutex_lock(&aw_lock);
        if (merged) ah_part_merges++;
        else ah_part_barriers++;
        plat_mutex_unlock(&aw_lock);
    }
    part_direct = 0;
    part_on = vk_ahead_g.lag && RT_KNOB_ON(vk_ahead_g.parts);   // for the next part
    return rec;
}

// One summary line: with TOTK_TRACE=perf every 60 frames, else at frames 600 and 1800.
static void mirror_log(uint64_t frame) {
    static uint64_t last, watch_last;
    PgStats w;
    pg_stats(&w);
    double wf = frame > watch_last ? (double)(frame - watch_last) : 1.0;
    watch_last = frame;
    uint64_t fz, ff, ft, fo;
    mem_freeze_stats(&fz, &ff, &ft, &fo);
    if (rt_trace & RT_TRACE_PERF)
        rt_log("mem: write-watch frame %llu: per frame, every consumer: %.1f queries over %.1f MiB, %.3f ms (%.1f found "
               "%.0f written pages, %.3f ms); frozen %.0f MiB; since the last line: freezes %llu, thaws by a write %llu, by a file read "
               "or mapping change %llu, refused %llu",
               (unsigned long long)frame, w.asked / wf, w.bytes / wf / 1048576.0, qpc_ms(w.ns) / wf, w.dirty_asked / wf,
               w.pages / wf, qpc_ms(w.dirty_ns) / wf, fz * 2.0, (unsigned long long)ff, (unsigned long long)ft,
               (unsigned long long)fo, (unsigned long long)w.refused);
    if (w.kept || w.thawed)
        rt_log("mem: frame %llu: regions the GPU writes, since the last line: %llu kept from freezing, %llu frozen ones "
               "thawed", (unsigned long long)frame, (unsigned long long)w.kept, (unsigned long long)w.thawed);
    if (!vk_mirror_on) return;
    plat_mutex_lock(&mirror_stat_lock);
    MirrorAcc a = macc;
    memset(&macc, 0, sizeof macc);
    plat_mutex_unlock(&mirror_stat_lock);
    double f = frame > last ? (double)(frame - last) : 1.0, M = 1048576.0;
    last = frame;
    uint64_t fc = (uint64_t)plat_xchg64(&m_flush_calls, 0), fb = (uint64_t)plat_xchg64(&m_flush_bytes, 0);
    char ver[320] = "";
    int vn = 0;
    if (mirror_lazy)
        vn = snprintf(ver, sizeof ver, "; granules kept %.1f of %.1f MiB live, %.1f of %.1f MiB over the run",
                      m_gran_live / M, m_live_bytes / M, m_gran_run / M, m_mirror_run / M);
    if (mirror_verify)
        snprintf(ver + vn, sizeof ver - (size_t)vn,
                 "; verify: pages compared %lld, skipped %lld (written since, or a granule not kept yet), mismatches %lld",
                 (long long)plat_xchg64(&v_pages, 0), (long long)plat_xchg64(&v_skipped, 0),
                 (long long)plat_xchg64(&v_mismatch, 0));
    // The mirrors let into free space of VMA's blocks past a VRAM test the whole blocks failed (room_judge), and the
    // free space inside VMA's device-local blocks now, which the VRAM budget's use counts as taken.
    char inblock[192];
    VmaStatistics held;
    room_blocks(&held);
    snprintf(inblock, sizeof inblock, "; in free block space past the VRAM test %lld (%.1f MiB); %.0f MiB free inside "
             "VMA's device-local blocks, %.0f of it in the texture pool's", (long long)m_inblock_n, m_inblock_bytes / M,
             (held.blockBytes - held.allocationBytes) / M, blocks_texture_room() / M);
    rt_log("mem: mirror frame %llu: pools %lld, %.1f MiB device-local; stay imported: budget %lld (%.1f MiB), untracked "
           "%lld, overlapping %lld, failed %lld, retried %lld, made %lld; per frame: submits %.2f, syncs %.1f, upload %.3f MiB in %.1f ranges, "
           "first use %.2f pools %.3f MiB, write-back %.3f MiB in %.1f ranges, merge %.3f MiB in %.1f dispatches "
           "(snapshots %.3f MiB, new buffers %.2f), flush calls %.1f (%.3f MiB), "
           "prologues %.2f, tracking cpu %.3f ms (pre-snap %.3f, syncs %.3f)%s%s",
           (unsigned long long)frame, (long long)m_live_n, m_live_bytes / M, (long long)m_refused_n[MR_BUDGET],
           m_refused_bytes[MR_BUDGET] / M, (long long)m_refused_n[MR_UNTRACKED], (long long)m_refused_n[MR_OVERLAP],
           (long long)m_refused_n[MR_ALLOC], (long long)m_retry_n, (long long)m_retry_made, a.subs / f, a.syncs / f, a.upload_bytes / f / M, a.upload_copies / f,
           a.first_n / f, a.first_bytes / f / M, a.wb_bytes / f / M, a.wb_copies / f, a.merge_bytes / f / M,
           a.merge_dispatches / f, a.snap_bytes / f / M, a.snap_allocs / f, fc / f, fb / f / M,
           a.prologues / f, qpc_ms(a.presnap_t + a.sync_t) / f,
           qpc_ms(a.presnap_t) / f, qpc_ms(a.sync_t) / f, ver, inblock);
    rt_log("mem: mirror frame %llu: upload sources per frame, overlaps counted twice: written pages %.3f MiB; flush ranges "
           "%.2f, %.3f MiB, from %.1f flushes of %.3f MiB", (unsigned long long)frame, a.page_bytes / f / M, a.flush_n / f,
           a.flush_bytes / f / M, a.flush_calls / f, a.flush_sum / f / M);
}

// With TOTK_TRACE=perf every 600 frames: what holds device-local memory, to see what grows over a long session.
// VMA's blocks and allocations on the device-local heaps, texture entries with their own memory, the VRAM mirrors and
// the objects waiting for their last submission to retire.
static void vram_log(uint64_t frame) {
    VkCtx *c = vk_ctx();
    if (!c) return;
    VmaStatistics held;
    room_blocks(&held);
    VkTexCensus t;
    vk_texture_census(&t);
    const double M = 1048576.0;
    rt_log("mem: vram frame %llu: vma %llu blocks %.0f MiB, %llu allocations %.0f MiB; textures live %llu (own memory %llu, "
           "%.0f MiB), released %llu (own memory %llu, %.0f MiB); mirrors %lld %.0f MiB; releases pending %d",
           (unsigned long long)frame, (unsigned long long)held.blockCount, held.blockBytes / M,
           (unsigned long long)held.allocationCount, held.allocationBytes / M, (unsigned long long)t.live, (unsigned long long)t.own_live, t.bytes_live / M,
           (unsigned long long)t.released, (unsigned long long)t.own_released, t.bytes_released / M, (long long)m_live_n,
           m_live_bytes / M, bury_count());
    vk_texture_released_log(frame);
}

void vk_mem_class_log(const VkPhysicalDeviceProperties *p, const VkPhysicalDeviceMemoryProperties *m, int host_import) {
    mirror_mode(room_setup(p, m), host_import);
}

// ---------------------------------------------------------------- end
void vk_mem_stats(VkMemStats *s) {
    memset(s, 0, sizeof *s);
    plat_mutex_lock_shared(&pool_lock);
    for (int i = 0; i < pool_index.n; i++) {
        const PoolRec *r = pool_index.e[i].buf;
        if (r->kind == POOL_IMPORT) s->imported_pools++;
        else if (r->kind == POOL_PHYS) s->physical_pools++;
        else s->virtual_pools++;
    }
    plat_mutex_unlock_shared(&pool_lock);
    s->import_failures = (uint64_t)n_import_failures;
    s->upload_batches = upload_newest();
}

void vk_mem_shutdown(void) {
    VkCtx *c = vk_ctx();
    if (!c) return;
    vk_upload_flush(1);
    vk_queue_lock();
    vkDeviceWaitIdle(c->device);
    vk_queue_unlock();
    merge_release(c);
    vk_texture_shutdown();
    bury_shutdown();
    upload_shutdown();
    shadow_shutdown();
    blocks_shutdown();
    plat_mutex_lock(&pool_lock);
    for (int i = 0; i < pool_index.n; i++) destroy_rec(c, pool_index.e[i].buf);
    pool_index.n = 0;
    // mirrors went with their pools
    nm = npend = pend_seal = nwbl = nsnl = snl_seal = snl_copied = npois = pois_seal = 0;
    plat_mutex_lock(&snap_pool_lock);
    for (int i = 0; i < nsnap_pool; i++) vmaDestroyBuffer(c->vma, snap_pool[i].buf, snap_pool[i].alloc);
    nsnap_pool = 0, snap_pool_bytes = 0;
    plat_mutex_unlock(&snap_pool_lock);
    for (int i = 0; i < nretiring; i++) destroy_rec(c, retiring[i]);   // finalized ones whose callback never ran
    nretiring = 0;
    vk_bind_epoch_bump();
    pm_reset();
    nphys = 0;
    plat_mutex_unlock(&pool_lock);
    pg_shutdown();
    land_reset();
}
