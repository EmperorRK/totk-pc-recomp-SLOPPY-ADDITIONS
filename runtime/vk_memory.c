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
#include <stddef.h>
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
#include "vk_ahead.h"
#include "vk_landing.h"
#include "vk_mirror.h"
#include "vk_mverify.h"
#include "vk_pagegen.h"
#include "vk_poolmap.h"
#include "vk_room.h"
#include "vk_shadow.h"
#include "vk_upload.h"
#include "vk_wback.h"
#include "vk_exec.h"
#include "platform/platform.h"

// ---------------------------------------------------------------- pools
enum { POOL_IMPORT = 1, POOL_PHYS, POOL_VIRT };

typedef struct { struct PoolRec *phys; uint64_t off; } VPage;   // virtual page -> physical pool and offset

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
    Mirror mirror;                     // POOL_IMPORT: its copy in video memory
    ShadowPool sh;                     // POOL_IMPORT with shadow storage: buf is sh.buffer
} PoolRec;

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
static pidx pool_index;                // POOL_IMPORT, POOL_PHYS and POOL_VIRT records by GPU address
static volatile int64_t n_dying_resolves;   // lookups that found a record whose teardown is queued (vk_mem_dying_resolves)
static PoolRec **phys_list;            // physical pools by key, for MapVirtual requests
static int nphys, cap_phys;
static int32_t n_imports, n_import_failures;
static PFN_vkGetMemoryHostPointerPropertiesEXT p_host_props;

VkBufferUsageFlags vk_pool_usage(const VkCtx *c) {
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
        if (!shadow_make(c, &r->sh, addr, addr + size, vk_pool_usage(c))) return 0;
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
                             .usage = vk_pool_usage(c), .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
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
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = r->size, .usage = vk_pool_usage(c),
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
    mirror_free(c, &r->mirror);
    if (r->sh.buffer) shadow_free(c, &r->sh), r->buf = VK_NULL_HANDLE;
    if (r->buf) vkDestroyBuffer(c->device, r->buf, NULL);
    if (r->mem) vkFreeMemory(c->device, r->mem, NULL);
    if (r->alloc) vmaFreeMemory(c->vma, r->alloc);
    free(r->pt);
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
        if (r->buf) mirror_offer(&r->mirror, r->import_lo, r->import_hi, r->buf, r->sh.buffer ? &r->sh : NULL);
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

// queued: the replay thread's half of a teardown vk_pool_fini_begin queued (vk_backend.c vk_be_pool_fini).
static void pool_fini(const pool_t *p, int queued) {
    VkCtx *c = vk_ctx();
    if (!c) return;
    pidx_ent e;
    plat_mutex_lock(&pool_lock);
    pools_begin();
    PoolRec *r = pidx_remove(&pool_index, p, &e) ? e.buf : NULL;
    if (r && pm_remove(r->quick)) r->used = 1;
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
    int mirrored = r->mirror.state == MIRROR_ON;
    uint64_t mirror_used = mirror_sub - r->mirror.current;
    mirror_leave(&r->mirror);
    const char *store = mirrored ? "VRAM mirror" : r->sh.buffer ? "shadow" : "no copy";   // the slow-drain line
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
            rt_log("mem: pool teardown drain %.2f ms: %s pool %#llx bytes, %s; submitted %llu, done %llu at the start%s%llu",
                   dt / 1e6, r->kind == POOL_IMPORT ? "import" : "physical", (unsigned long long)r->size,
                   store, (unsigned long long)iss0,
                   (unsigned long long)done0, mirrored ? "; mirror last synced submissions ago: " : "; -",
                   mirrored ? (unsigned long long)mirror_used : 0ull);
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
    if (import) mirror_no_wait(&r->mirror);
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
    return pm_gen() + mirror_gen();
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

static void watch_log(uint64_t frame);

static void vram_log(uint64_t frame);

void vk_mem_census(uint64_t frame) {
    mirror_frame(frame);
    room_frame(frame);
    heap_meter_frame();
    static uint64_t window_start;
    if ((rt_trace & RT_TRACE_PERF) && frame % 600 == 0) vram_log(frame);
    if ((rt_trace & RT_TRACE_PERF) ? frame % 60 == 0 : frame == 600 || frame == 1800)
        watch_log(frame), vk_mirror_on ? mirror_log(frame) : (void)0, shadow_log(frame);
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
    return sp->buffer == r->buf ? 1 : r->mirror.buffer && sp->buffer == r->mirror.buffer ? 2 : 0;
}

int vk_mem_pool_info(uint64_t addr, uint64_t *lo, uint64_t *size, uint32_t *flags, int *mirrored) {
    plat_mutex_lock_shared(&pool_lock);
    const pidx_ent *e = pidx_find(&pool_index, (uintptr_t)addr, 1);
    const PoolRec *r = e ? e->buf : NULL;
    if (r) *lo = r->lo, *size = r->size, *flags = r->flags, *mirrored = r->mirror.state == MIRROR_ON;
    plat_mutex_unlock_shared(&pool_lock);
    return r != NULL;
}

// ---------------------------------------------------------------- the CPU and the GPU on the same memory
// When the frame wait returns a frame early (TOTK_SYNC_AHEAD=1), what the GPU writes into the game's memory may still be on
// its way when the game reads it. vk_landing.c knows the writes, by submission and by part: the replay numbers the parts
// of a submission, unless several threads record it, and each part ends with its writes visible to the CPU.
static int parts_on, part_wrote;        // replay thread: this part counts, and writes into memory the CPU sees
static uint64_t part_now(void) { return parts_on ? vk_sync_part_seq() : 0; }
int vk_mem_parts_on(void) { return part_now() != 0; }
static void part_starts(void) { parts_on = vk_ahead_g.lag && RT_KNOB_ON(vk_ahead_g.parts), part_wrote = 0; }

static uint64_t game_waits, game_wait_ns, game_wait_most;

// The game is about to read this. If it was told that a submission is done and that submission still writes here, it has to
// wait after all. What it reads every frame it does not wait for: it gets the last frame's value, as it would on a slower
// GPU. shadow_read (vk_shadow.c) does the same for shadow storage.
static void game_reads(uint64_t addr, uint64_t size) {
    uint64_t told = nvn_sync_ahead_guard();
    if (!told) return;
    uint64_t over = vk_sync_fence_done(), now = vk_sync_issued();
    int known = land_read_known(addr, size, now);
    Landing l = {0};
    if (!known) l = land_newest(addr, addr + size, over, told + 1);
    // Noted unless a write is coming that the game was not told about: the read after that one has to be exact
    if (known || l.value || !land_newest(addr, addr + size, over, UINT64_MAX).value) land_read_note(addr, size, now);
    if (!l.value) return;
    uint64_t t0 = plat_now_ns();
    {
        NVN_BLOCKING();
        vk_sync_part_wait(l.part, l.value);
    }
    uint64_t t = plat_now_ns() - t0;
    __atomic_fetch_add(&game_waits, 1, __ATOMIC_RELAXED), __atomic_fetch_add(&game_wait_ns, t, __ATOMIC_RELAXED);
    if (t > __atomic_load_n(&game_wait_most, __ATOMIC_RELAXED)) __atomic_store_n(&game_wait_most, t, __ATOMIC_RELAXED);
}

void vk_mem_shadow_read(uint64_t addr, uint64_t size) {
    if (vk_ahead_g.reads && size) game_reads(addr, size);
    if (vk_ahead_on) vk_ahead_invalidate(addr, size);
    if (shadow_on && size) shadow_read(addr, size);
}

void vk_mem_ahead_log(void) {
    int most;
    uint64_t joined;
    land_stats(&most, &joined);
    rt_log("mem: sync-ahead in place: the game waited for a GPU write it reads %llu times, %.1f ms in all, longest %.2f ms; pending writes at "
           "most %d, joined %llu times", (unsigned long long)game_waits, game_wait_ns / 1e6, game_wait_most / 1e6, most, (unsigned long long)joined);
    if (vk_mirror_on) mirror_ahead_log(), wb_ahead_log();
}

// The pool around a range, for one look at it.
static void with_pool(uint64_t addr, uint64_t size, void (*look)(const PoolRec *r, uint64_t addr, uint64_t size, void *arg), void *arg) {
    plat_mutex_lock_shared(&pool_lock);
    const pidx_ent *e = pidx_find(&pool_index, addr, size);
    look(e ? e->buf : NULL, addr, size, arg);
    plat_mutex_unlock_shared(&pool_lock);
}
static void shadow_begins(const PoolRec *r, uint64_t addr, uint64_t size, void *arg) { (void)arg, shadow_gpu_begin(r && r->sh.buffer ? &r->sh : NULL, addr, size); }
static void shadow_ends(const PoolRec *r, uint64_t addr, uint64_t size, void *arg) { (void)arg, shadow_gpu_end(r && r->sh.buffer ? &r->sh : NULL, addr, size); }
// A write into a mirror is no write into the game's memory yet; vk_wback.c notes that one. In the submission that made the
// mirror it may be: another recording thread may have named the game's memory before there was one.
static void in_mirror(const PoolRec *r, uint64_t addr, uint64_t size, void *arg) {
    (void)addr, (void)size;
    *(int *)arg = r && r->kind == POOL_IMPORT && __atomic_load_n(&r->mirror.state, __ATOMIC_ACQUIRE) == MIRROR_ON &&
                  __atomic_load_n(&r->mirror.made, __ATOMIC_RELAXED) != mirror_sub;
}

void vk_mem_gpu_pending(uint64_t addr, uint64_t size) {
    if (vk_ahead_on) vk_ahead_gpu_write(addr, size, AHW_WRITE, 0);
    if (!size) return;
    if (vk_ahead_g.lag) {
        uint64_t value = vk_exec_recording_fence(), part = value ? part_now() : 0;
        int mirrored = 0;
        if (part) part_wrote = 1;
        if (wb_masks()) with_pool(addr, size, in_mirror, &mirrored);
        land_put(addr, addr + size, value ? value : vk_sync_issued() + 1, part, !mirrored);
    }
    if (shadow_on) with_pool(addr, size, shadow_begins, NULL);
}

void vk_gpu_written(uint64_t addr, uint64_t size) {
    if (shadow_on && size) with_pool(addr, size, shadow_ends, NULL);
    vk_guest_written(addr, size);
}

// ---------------------------------------------------------------- mirrors (vk_mirror.h, vk_wback.h)
int vk_mirror_on;
static int verify_on;
int vk_mem_mirror_on(void) { return vk_mirror_on; }

// TOTK_MEMORY: import leaves the pools where they are, right for a GPU without memory of its own.
static void memory_mode(int discrete, int host_import) {
    static const char *const names[] = {"import", "mirror", "verify"};
    const char *s = cfg_value("TOTK_MEMORY");
    int mode = discrete, chosen = 0;
    for (int i = 0; i < 3; i++) if (!strcmp(s, names[i])) mode = i, chosen = 1;
    if (!chosen && strcmp(s, "auto")) rt_log("mem: TOTK_MEMORY=%s is not import, mirror, verify or auto: auto", s);
    vk_mirror_on = mode > 0, verify_on = mode == 2;
    rt_log("mem: mode %s (%s%s): %s", names[mode], chosen ? "TOTK_MEMORY=" : "auto, ", chosen ? names[mode] : discrete ? "discrete gpu" : "uma",
           mode ? "pools used as buffers get a device-local mirror" : "every CPU-visible pool is imported host memory");
    if (!mode && discrete)
        rt_log("mem: warning: import on a discrete GPU: the GPU reads the game's pools over PCIe on every draw, far slower than mirror (the "
               "auto default on a discrete GPU); use memory = auto unless testing");
    if (mode) mirror_setup();
    // 60 submissions without a write: with 300, 100 of the 257 MiB that were asked about in a fight's frame lay still.
    const char *idle = cfg_get("TOTK_FREEZE_IDLE");
    int set = idle && *idle;
    pg_init(set ? atoi(idle) : 60, set);
    shadow_on = shadow_setup(host_import);
    vk_ahead_init();
}

int vk_pool_alone(const Mirror *m) {
    int alone = -1;
    plat_mutex_lock_shared(&pool_lock);
    for (int i = pidx_upper(&pool_index, ((const PoolRec *)((const char *)m - offsetof(PoolRec, mirror)))->lo) - 1; i >= 0; i--) {
        const pidx_ent *e = &pool_index.e[i];
        if (&((const PoolRec *)e->buf)->mirror != m) continue;
        alone = (!i || pool_index.maxhi[i - 1] <= e->lo) && (i + 1 == pool_index.n || e[1].lo >= e->hi);
        break;
    }
    plat_mutex_unlock_shared(&pool_lock);
    return alone;
}

void vk_mem_use(VkMemSpan *sp, uint64_t n) {
    Mirror *m = &((PoolRec *)sp->pool)->mirror;
    if (mirror_use(m, sp->offset, n, 1)) sp->buffer = m->buffer;
}
void vk_mem_pick(VkMemSpan *sp, uint64_t n) {
    Mirror *m = &((PoolRec *)sp->pool)->mirror;
    if (mirror_use(m, sp->offset, n, 0)) sp->buffer = m->buffer;
}

static void gpu_wrote(const VkMemSpan *sp, uint64_t size, int shader) {
    PoolRec *r = sp->pool;
    if (!r || !size) return;
    if (!r->sh.buffer) {                // the game's own pages: they must stay writable until the GPU is done
        uint64_t value = vk_exec_recording_fence(), lo = r->import_lo + sp->offset;
        pg_gpu_writes(lo, lo + size, value ? value : vk_sync_issued() + 1);
    }
    if (r->mirror.state == MIRROR_ON && sp->buffer == r->mirror.buffer) wb_note(&r->mirror, sp->offset, size, shader);
}
void vk_mem_gpu_wrote(const VkMemSpan *sp, uint64_t size) { gpu_wrote(sp, size, 0); }
void vk_mem_gpu_wrote_shader(const VkMemSpan *sp, uint64_t size) { gpu_wrote(sp, size, 1); }

void nvn_pool_flushed(const pool_t *p, uint64_t off, uint64_t size) {
    if (!vk_mirror_on || !size || !p->mem) return;
    uint64_t lo = (uintptr_t)p->mem + off;
    plat_mutex_lock_shared(&pool_lock);
    const pidx_ent *e = pidx_find(&pool_index, (uintptr_t)p->mem, 0);
    if (e && e->key == p) mirror_flushed(&((PoolRec *)e->buf)->mirror, lo, lo + size);
    plat_mutex_unlock_shared(&pool_lock);
}

void vk_mem_mirror_begin(void) {
    part_starts();
    if (vk_mirror_on) wb_begin(), mirror_begin();
    else if (vk_ahead_on) mirror_changed();     // TOTK_SYNC_AHEAD=check notes a binding when the replay looks it up: again in each
    pg_submission();
}

// Between two parts, on the replay thread: seal, then vk_sync.c brings the shadows up to date, then the copies.
static int up_sealed, back_sealed;
void vk_mem_mirror_seal(void) { if (vk_mirror_on) back_sealed = wb_seal(), up_sealed = mirror_seal(); }
int vk_mem_mirror_pending(void) { return up_sealed || back_sealed; }

static void stages(VkCommandBuffer cb, VkPipelineStageFlags2 after, VkAccessFlags2 written, VkPipelineStageFlags2 before, VkAccessFlags2 used) {
    VkMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = after, .srcAccessMask = written, .dstStageMask = before,
                          .dstAccessMask = used};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &d);
}

void vk_mem_mirror_prologue(VkCommandBuffer cb, uint64_t value) {
    if (!vk_mem_mirror_pending()) return;
    const VkPipelineStageFlags2 all = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, copy = VK_PIPELINE_STAGE_2_COPY_BIT,
                                work = copy | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;   // copies past a mask are compute work
    const VkAccessFlags2 rw = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    stages(cb, all, VK_ACCESS_2_MEMORY_WRITE_BIT, work, rw);
    if (up_sealed) mirror_copies(cb, value);
    if (up_sealed && back_sealed) stages(cb, work, VK_ACCESS_2_MEMORY_WRITE_BIT, copy, VK_ACCESS_2_TRANSFER_READ_BIT);
    if (back_sealed) wb_keep(cb);
    stages(cb, work, VK_ACCESS_2_MEMORY_WRITE_BIT, all, rw);    // a mask's slot is emptied behind this, too
    up_sealed = back_sealed = 0;
}

int vk_mem_mirror_part_end(VkCommandBuffer cb, uint64_t value) {
    uint64_t part = part_now();
    int commands = part && vk_mirror_on ? wb_part(cb, value, part) : 0;
    if (part && part_wrote && !commands) {      // straight into the game's memory
        stages(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
        commands = 1;
    }
    part_starts();
    return commands;
}

int vk_mem_mirror_end(VkCommandBuffer cb, uint64_t value) {
    if (!vk_mirror_on) return 0;
    int commands = wb_end(cb, value, part_now());
    return commands + (verify_on ? mverify_record(cb, value) : 0);
}

void vk_mem_verify_log(void) { if (verify_on) verify_on = 0, mverify_log(); }

// --probe-vkexec
uint64_t vk_mem_mirror_uploaded(void) { return mirror_copied(); }
int vk_mem_mirror_lazy(void) { return vk_mirror_on && mirror_lazy(); }
int vk_mem_mirror_probe(uint64_t addr, uint64_t n) {
    VkMemSpan sp;
    if (!vk_mirror_on || !vk_mem_resolve(addr, 1, &sp) || !sp.pool) return 0;
    mirror_begin();
    vk_mem_use(&sp, n ? n : sp.avail);
    return ((PoolRec *)sp.pool)->mirror.state == MIRROR_ON;
}
int vk_mem_mirror_retry_probe(uint64_t addr, int stage) {
    VkMemSpan sp;
    if (!vk_mirror_on || !vk_mem_resolve(addr, 1, &sp) || !sp.pool) return 0;
    Mirror *m = &((PoolRec *)sp.pool)->mirror;
    return stage ? mirror_probe_retry(m) * 2 : mirror_probe_refuse(m);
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

static void watch_log(uint64_t frame) {
    static uint64_t last;
    double f = frame > last ? (double)(frame - last) : 1.0;
    PgStats w;
    uint64_t frozen, freezes, by_write, by_other;
    last = frame;
    pg_stats(&w);
    mem_freeze_stats(&frozen, &freezes, &by_write, &by_other);
    if (rt_trace & RT_TRACE_PERF)
        rt_log("mem: write-watch frame %llu: per frame, every consumer: %.1f queries over %.1f MiB, %.3f ms (%.1f found %.0f written pages, "
               "%.3f ms); frozen %.0f MiB; since the last line: freezes %llu, thaws by a write %llu, by a file read or mapping change %llu, "
               "refused %llu", (unsigned long long)frame, w.asked / f, w.bytes / f / 1048576.0, w.ns / f / 1e6, w.dirty_asked / f, w.pages / f,
               w.dirty_ns / f / 1e6, frozen * 2.0, (unsigned long long)freezes, (unsigned long long)by_write, (unsigned long long)by_other,
               (unsigned long long)w.refused);
    if (w.kept || w.thawed)
        rt_log("mem: frame %llu: regions the GPU writes, since the last line: %llu kept from freezing, %llu frozen ones thawed",
               (unsigned long long)frame, (unsigned long long)w.kept, (unsigned long long)w.thawed);
}

// With TOTK_TRACE=perf every 600 frames: what holds device-local memory, to see what grows over a long session.
// VMA's blocks and allocations on the device-local heaps, texture entries with their own memory, the VRAM mirrors and
// the objects waiting for their last submission to retire.
static void vram_log(uint64_t frame) {
    VkCtx *c = vk_ctx();
    if (!c) return;
    VmaStatistics held;
    room_blocks(&held);
    uint64_t mirrors, mirror_bytes;
    mirror_count(&mirrors, &mirror_bytes);
    VkTexCensus t;
    vk_texture_census(&t);
    const double M = 1048576.0;
    rt_log("mem: vram frame %llu: vma %llu blocks %.0f MiB, %llu allocations %.0f MiB; textures live %llu (own memory %llu, "
           "%.0f MiB), released %llu (own memory %llu, %.0f MiB); mirrors %llu %.0f MiB; releases pending %d",
           (unsigned long long)frame, (unsigned long long)held.blockCount, held.blockBytes / M,
           (unsigned long long)held.allocationCount, held.allocationBytes / M, (unsigned long long)t.live, (unsigned long long)t.own_live, t.bytes_live / M,
           (unsigned long long)t.released, (unsigned long long)t.own_released, t.bytes_released / M, (unsigned long long)mirrors,
           mirror_bytes / M, bury_count());
    vk_texture_released_log(frame);
}

void vk_mem_class_log(const VkPhysicalDeviceProperties *p, const VkPhysicalDeviceMemoryProperties *m, int host_import) {
    memory_mode(room_setup(p, m), host_import);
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
    vk_texture_shutdown();
    bury_shutdown();
    upload_shutdown();
    shadow_shutdown();
    blocks_shutdown();
    plat_mutex_lock(&pool_lock);
    for (int i = 0; i < pool_index.n; i++) destroy_rec(c, pool_index.e[i].buf);
    pool_index.n = 0;
    for (int i = 0; i < nretiring; i++) destroy_rec(c, retiring[i]);   // finalized ones whose callback never ran
    nretiring = 0;
    vk_bind_epoch_bump();
    pm_reset();
    nphys = 0;
    plat_mutex_unlock(&pool_lock);
    mirror_shutdown(), wb_shutdown(c);
    pg_shutdown();
    land_reset();
}
