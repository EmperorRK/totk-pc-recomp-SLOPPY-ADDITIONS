#include "vk_shadow.h"
#include <stdlib.h>
#include <string.h>
#include "cfg.h"
#include "host.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include "vk_landing.h"
#include "vk_pagegen.h"

// Everything here, but for what one thread alone uses. Taken after the locks of the mirrors and the pools. No wait for
// the GPU while it is held: the completion thread needs it to get there.
static PlatMutex lock = PLAT_MUTEX_INIT;
static int on, defer;           // defer: copies that would have to wait for the GPU are left to the GPU

static ShadowPool **touched;
static int ntouched, ctouched;

static struct {
    int64_t pools, bytes;                                           // now
    uint64_t syncs, in, untracked, out, sync_ns;                    // since the last log line
    uint64_t late_pools, late_bytes, late_copies, waits, wait_ns, reads, read_ns;
    uint64_t run_reads, run_read_ns, run_read_most;                 // the whole run
} n;

static void *more(void *p, int *cap, size_t size) {
    *cap = *cap ? *cap * 2 : 64;
    p = realloc(p, (size_t)*cap * size);
    if (!p) rt_fatal("vk: out of memory for shadow storage");
    return p;
}

int shadow_setup(int host_import) {
    const char *v = cfg_get("TOTK_SHADOW"), *ahead = cfg_value("TOTK_SYNC_AHEAD");
    int chosen = v && *v;
#ifdef _WIN32
    on = chosen ? strcmp(v, "0") != 0 : plat_is_wine();
#else
    on = chosen ? strcmp(v, "0") != 0 : 1;
#endif
    if (!on && !host_import) {      // Adreno on Windows, some mobile and older drivers, TOTK_VK_NO_HOST_IMPORT=1
        rt_log("mem: no host import (VK_EXT_external_memory_host): shadow storage%s", chosen ? ", TOTK_SHADOW=0 overridden" : "");
        on = 1;
    }
    // With sync_ahead = check the game waits as it always did, and there is nothing to defer
    defer = on && cfg_bool("TOTK_SYNC_AHEAD") && strcmp(ahead, "check") && cfg_bool("TOTK_SHADOW_DEFER");
    if (defer) rt_log("mem: TOTK_SHADOW_DEFER: shadow updates that wait for a reader are queued for the GPU instead");
    if (on) rt_log("mem: shadow storage: CPU-visible pools are host-visible copies of guest memory, not imports%s",
                   chosen ? " (TOTK_SHADOW)" : "");
    return on;
}

int vk_mem_shadow_on(void) { return on; }

int shadow_make(VkCtx *c, ShadowPool *p, uint64_t lo, uint64_t hi, VkBufferUsageFlags usage) {
    lo &= ~(PG_PAGE_SIZE - 1), hi = (hi + PG_PAGE_SIZE - 1) & ~(PG_PAGE_SIZE - 1);
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = hi - lo, .usage = usage,
                             .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
    // Coherent, as nobody flushes it, and cached if there is such memory, as the CPU compares all of what the GPU wrote.
    VmaAllocationCreateInfo ai = {.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT,
                                  .requiredFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                  .preferredFlags = VK_MEMORY_PROPERTY_HOST_CACHED_BIT};
    VmaAllocationInfo info;
    *p = (ShadowPool){0};
    VkResult r = vmaCreateBuffer(c->vma, &bi, &ai, &p->buffer, &p->alloc, &info);
    if (r != VK_SUCCESS) {
        rt_log("vk: pool %#llx+%#llx: shadow allocation failed (%d)", (unsigned long long)lo, (unsigned long long)(hi - lo), (int)r);
        *p = (ShadowPool){0};
        return 0;
    }
    p->seen = pg_now();         // before the copy: what is written meanwhile is copied again
    memcpy(info.pMappedData, (const void *)(uintptr_t)lo, hi - lo);
    plat_mutex_lock(&lock);
    p->m = (SmPool){info.pMappedData, lo, hi, sm_pool_id()};
    n.pools++, n.bytes += (int64_t)(hi - lo);
    plat_mutex_unlock(&lock);
    return 1;
}

void shadow_touch_first(ShadowPool *p) {
    plat_mutex_lock(&lock);
    if (!p->touched && p->m.id) {
        if (ntouched == ctouched) touched = more(touched, &ctouched, sizeof *touched);
        touched[ntouched++] = p;
        __atomic_store_n(&p->touched, 1, __ATOMIC_RELEASE);
    }
    plat_mutex_unlock(&lock);
}

uint64_t shadow_leave(ShadowPool *p, int *was_touched) {
    plat_mutex_lock(&lock);
    *was_touched = p->touched || p->syncing;
    for (int i = 0; p->touched && i < ntouched; i++)
        if (touched[i] == p) { touched[i] = touched[--ntouched]; break; }
    sm_pool_gone(p->m.id);
    p->m.id = 0;                // shadow_sync may have it in hand
    n.pools--, n.bytes -= (int64_t)(p->m.hi - p->m.lo);
    uint64_t last = p->used > p->late ? p->used : p->late;
    plat_mutex_unlock(&lock);
    return last;
}

void shadow_free(VkCtx *c, ShadowPool *p) {
    if (p->alloc) vmaDestroyBuffer(c->vma, p->buffer, p->alloc);
    *p = (ShadowPool){0};
}

void shadow_gpu_begin(const ShadowPool *p, uint64_t addr, uint64_t size) {
    plat_mutex_lock(&lock);
    sm_begin(p ? &p->m : NULL, addr, addr + size);
    plat_mutex_unlock(&lock);
}

void shadow_gpu_end(const ShadowPool *p, uint64_t addr, uint64_t size) {
    // Called before the submission counts as done. Its own late copies have to be over for sm_end, though, or a word that
    // it copied and the GPU then wrote would be taken for the CPU's.
    uint64_t reached = vk_sync_fence_reached();
    plat_mutex_lock(&lock);
    n.out += sm_end(p ? &p->m : NULL, addr, addr + size, reached);
    plat_mutex_unlock(&lock);
}

// ---- before a part is submitted: the CPU's writes go into the shadows the part uses
//
// With TOTK_SYNC_AHEAD the game was told that a submission is done, the guard, while the GPU still runs it, and goes on
// writing memory that submission reads. So a shadow with a reader in flight stays as it is until the guard is done. The
// copy is left to the GPU, which makes it in queue order, behind those readers (shadow_defer), or this thread waits. Any
// reader counts, not only the guard: the parts of a submission share its number, and only the newest is remembered.
//
// The copies for the GPU go into staging buffers. Getting one can wait for the GPU, so it is done without the lock, for
// all pages that may be needed.

enum { AT_MOST = 32 << 20 };    // a staging buffer, half a block of their pool

typedef struct { VkBuffer buffer; VmaAllocation alloc; uint8_t *map; uint64_t size, used; } Staging;
typedef struct { VkBuffer to; int staging, first; } Copy;    // the regions from `first` up to the next one's
typedef struct { uint64_t lo, hi; } Run;
typedef struct { ShadowPool *p; int run, runs; uint64_t bytes; } Work;

// The replay thread's.
static Work *work;
static Run *runs;
static Staging *staging;        // and the copies out of them, for the prologue
static Copy *copies;
static VkBufferCopy *regions;
static int nwork, cwork, nruns, cruns, nstaging, cstaging, ncopies, ccopies, nregions, cregions, filling;

static int shares_looks(void) {
    static int snap = -1;
    if (snap < 0) {
        // A look at the write watch per submission and 2 MiB region, shared by all pools in it and with the textures. Cut
        // the time at Lookout Landing on a Steam Deck from 4.8 to 1.7 ms a frame. Not measured under Wine.
        snap = rt_knob("SHADOW_SNAP", plat_is_wine() ? "0" : "1");
        rt_log("mem: shadow sync: %s (TOTK_SHADOW_SNAP%s)", snap ? "per-submission region snapshots" : "a query per pool at every part",
               plat_is_wine() ? "; off by default under Wine" : "");
    }
    return snap;
}

// Which pages of the touched pools the CPU wrote.
static void find_work(void) {
    uint32_t epoch = shares_looks() ? vk_texture_epoch() : 0;
    nwork = nruns = 0;
    plat_mutex_lock(&lock);
    for (; nwork < ntouched; nwork++) {
        ShadowPool *p = touched[nwork];
        if (nwork == cwork) work = more(work, &cwork, sizeof *work);
        work[nwork] = (Work){.p = p};
        p->syncing = 1;
        __atomic_store_n(&p->touched, 0, __ATOMIC_RELEASE);     // who records the next part meanwhile touches it anew
    }
    ntouched = 0;
    n.syncs += (uint64_t)nwork;
    plat_mutex_unlock(&lock);
    for (int i = 0; i < nwork; i++) {
        Work *w = &work[i];
        ShadowPool *p = w->p;       // stays allocated, even if it is given up now: this submission is not over
        uint32_t since = p->seen;
        int found = vk_mem_changed_snap(p->m.lo, p->m.hi - p->m.lo, since, epoch, &p->seen);
        w->run = nruns;
        for (uint64_t at = p->m.lo, end; at < p->m.hi; at = end) {
            if (found < 0) end = p->m.hi, n.untracked++;        // nobody knows which: all of them
            else if (!found || (at = pg_next(at, p->m.hi, since, &end)) >= p->m.hi) break;
            if (nruns == cruns) runs = more(runs, &cruns, sizeof *runs);
            runs[nruns++] = (Run){at, end}, w->runs++, w->bytes += end - at;
        }
    }
}

static void get_staging(uint64_t size) {
    if (nstaging == cstaging) staging = more(staging, &cstaging, sizeof *staging);
    Staging *s = &staging[nstaging];
    *s = (Staging){.size = size < AT_MOST ? size : AT_MOST};
    s->map = vk_staging(s->size, &s->buffer, &s->alloc);
    nstaging++;
}

// Buffers of so many whole pages always do for as many pages, though a piece of a page may not fit into the rest of one:
// that rest is less than what the pieces before it left out of their pages.
static uint64_t staging_got(void) {
    uint64_t size = 0;
    for (int i = 0; i < nstaging; i++) size += staging[i].size;
    return size;
}

static const uint8_t *stage(void *arg, uint64_t at, const uint8_t *bytes, uint64_t size) {
    const ShadowPool *p = arg;
    while (staging[filling].size - staging[filling].used < size) filling++;
    Staging *s = &staging[filling];
    uint8_t *to = s->map + s->used;
    memcpy(to, bytes, size);
    const Copy *c = ncopies ? &copies[ncopies - 1] : NULL;
    VkBufferCopy r = {s->used, at - p->m.lo, size}, *last = nregions ? &regions[nregions - 1] : NULL;
    int same = c && c->to == p->buffer && c->staging == filling;
    if (same && last->dstOffset + last->size == r.dstOffset) {
        last->size += size;
    } else {
        if (!same) {
            if (ncopies == ccopies) copies = more(copies, &ccopies, sizeof *copies);
            copies[ncopies++] = (Copy){p->buffer, filling, nregions};
        }
        if (nregions == cregions) regions = more(regions, &cregions, sizeof *regions);
        regions[nregions++] = r;
    }
    s->used += size;
    return to;
}

// lock held. Whether its update has to be made by the GPU: a reader is in flight, or an earlier copy of the GPU's, which
// would put older bytes over what is written here.
static int must_defer(const ShadowPool *p, uint64_t guard, uint64_t done) {
    return p->late > done || (guard > done && p->used > done);
}

static int any_in_use(uint64_t done) {
    for (int i = 0; i < nwork; i++) if (work[i].p->used > done) return 1;
    return 0;
}

void vk_mem_shadow_sync(uint64_t fence) {
    if (!on) return;
    uint64_t t0 = plat_now_ns(), waited = 0, guard, done;
    find_work();
    // The guard is read under the lock, and the copies are made under it: see vk_mem_shadow_fence.
    plat_mutex_lock(&lock);
    for (;;) {
        guard = nvn_sync_ahead_guard(), done = vk_sync_fence_done();
        uint64_t need = 0, w0;
        int wait = !defer && guard > done && (!fence || guard < fence) && any_in_use(done);
        for (int i = 0; defer && fence && i < nwork; i++) if (must_defer(work[i].p, guard, done)) need += work[i].bytes;
        uint64_t have = staging_got();
        if (!wait && need <= have) break;
        plat_mutex_unlock(&lock);
        w0 = plat_now_ns();
        if (wait) vk_sync_fence_wait(guard, UINT64_MAX), w0 = plat_now_ns() - w0, waited += w0;
        else get_staging(need - have);
        plat_mutex_lock(&lock);
        if (wait) n.waits++, n.wait_ns += w0;
    }
    for (int i = 0; i < nwork; i++) {
        const Work *w = &work[i];
        ShadowPool *p = w->p;
        p->syncing = 0;
        if (!p->m.id) continue;
        int late = defer && fence && must_defer(p, guard, done);
        uint64_t moved = 0;
        for (int k = w->run; k < w->run + w->runs; k++)
            moved += sm_from_cpu(&p->m, runs[k].lo, runs[k].hi, late ? fence : 0, done, stage, p);
        if (late && moved) p->late = fence, n.late_pools++, n.late_bytes += moved;
        else if (!late) n.in += moved;
        if (fence > p->used) p->used = fence;
    }
    n.sync_ns += plat_now_ns() - t0 - waited;
    plat_mutex_unlock(&lock);
}

int vk_mem_shadow_deferred(void) { return ncopies; }

typedef struct { uint64_t fence; int count; Staging s[]; } Used;

static void staging_over(void *arg) {   // completion thread
    Used *u = arg;
    plat_mutex_lock(&lock);
    sm_over(u->fence);          // nobody reads the bytes in them from here on
    plat_mutex_unlock(&lock);
    for (int i = 0; i < u->count; i++) vmaDestroyBuffer(vk_ctx()->vma, u->s[i].buffer, u->s[i].alloc);
    free(u);
}

// The first commands of the prologue, as the mirror's copies that follow read the shadows. Everything before is over by
// then, reads too, and everything behind sees the copies.
void vk_mem_shadow_prologue(VkCommandBuffer cb, uint64_t fence) {
    if (!ncopies) return;       // staging that was not needed after all stays for the next time
    VkMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                          .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                          .srcAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                          .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
                          .dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &d);
    for (int i = 0; i < nstaging; i++) vmaFlushAllocation(vk_ctx()->vma, staging[i].alloc, 0, VK_WHOLE_SIZE);
    for (int i = 0; i < ncopies; i++) {
        const Copy *k = &copies[i];
        int end = i + 1 < ncopies ? k[1].first : nregions;
        vkCmdCopyBuffer(cb, staging[k->staging].buffer, k->to, (uint32_t)(end - k->first), &regions[k->first]);
    }
    b.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT, b.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    vkCmdPipelineBarrier2(cb, &d);

    Used *u = malloc(sizeof *u + sizeof(Staging) * (size_t)nstaging);
    if (!u) rt_fatal("vk: out of memory for shadow storage");
    u->fence = fence, u->count = nstaging;
    memcpy(u->s, staging, sizeof(Staging) * (size_t)nstaging);
    plat_mutex_lock(&lock);
    n.late_copies += (uint64_t)nregions;
    plat_mutex_unlock(&lock);
    nstaging = ncopies = nregions = filling = 0;
    vk_completion_add_free(fence, staging_over, u);
}

// The guard was raised. A sync that still goes by the old one holds the lock until its copies are made, so once the lock
// was free the game may write again.
void vk_mem_shadow_fence(void) {
    plat_mutex_lock(&lock);
    plat_mutex_unlock(&lock);
}

// ---- the game reads what the GPU wrote (nvnMemoryPoolInvalidateMappedRange)
//
// While the guard is not done, a write into the range may belong to a submission the game was told is done, and its bytes
// are not back yet. A range the game reads all the time (depth queries, visibility) then holds the result before, and the
// game gets that, one sample late: the price of the frame in flight. A range not read lately holds nothing of use. The
// game asks for the pixel under a point in buffers of 64 bytes that it takes in turn from rings of up to 256: the answer
// would be zeros, or half a minute old, and zeros put Link in gloom in the Depths. So such a read waits.
void shadow_read(uint64_t addr, uint64_t size) {
    uint64_t guard = nvn_sync_ahead_guard();
    if (!guard) return;
    uint64_t now = vk_sync_issued();
    plat_mutex_lock(&lock);
    int known = land_read_known(addr, size, now), pending = sm_writing(addr, addr + size);
    plat_mutex_unlock(&lock);
    int wait = pending && !known && guard > vk_sync_fence_done();
    // Neither known nor told done: the game reads before its own wait, which does not make the range a known one.
    if (known || !pending || wait) land_read_note(addr, size, now);
    if (!wait) return;
    uint64_t t0 = plat_now_ns();
    {
        NVN_BLOCKING();
        vk_sync_fence_wait(guard, UINT64_MAX);
    }
    t0 = plat_now_ns() - t0;
    plat_mutex_lock(&lock);
    n.reads++, n.read_ns += t0, n.run_reads++, n.run_read_ns += t0;
    if (t0 > n.run_read_most) n.run_read_most = t0;
    plat_mutex_unlock(&lock);
}

// ---- log

static double ms(uint64_t ns) { return (double)ns / 1e6; }

void vk_mem_shadow_read_log(void) {
    static int32_t once;
    if (!on || !nvn_sync_ahead_on() || plat_xchg32(&once, 1)) return;
    plat_mutex_lock(&lock);
    rt_log("mem: the game waited for a GPU write it reads %llu times, %.1f ms in all, longest %.2f ms",
           (unsigned long long)n.run_reads, ms(n.run_read_ns), ms(n.run_read_most));
    plat_mutex_unlock(&lock);
}

void shadow_log(uint64_t frame) {
    if (!on) return;
    plat_mutex_lock(&lock);
    rt_log("mem: shadow at frame %llu: %lld pools %.1f MiB; since the last: %llu pool syncs, %.1f MiB copied in (%llu untracked), "
           "%.1f MiB written back, %.2f ms, %d GPU writes pending", (unsigned long long)frame, (long long)n.pools, n.bytes / 1048576.0,
           (unsigned long long)n.syncs, n.in / 1048576.0, (unsigned long long)n.untracked, n.out / 1048576.0, ms(n.sync_ns), sm_writes());
    if (defer || n.waits)
        rt_log("mem: shadow deferred (%s): %llu pools, %.1f MiB in %llu copies; replay waited for a reader %llu times, %.2f ms; the game "
               "waited for a GPU write it reads %llu times, %.2f ms", defer ? "on" : "off", (unsigned long long)n.late_pools,
               n.late_bytes / 1048576.0, (unsigned long long)n.late_copies, (unsigned long long)n.waits, ms(n.wait_ns),
               (unsigned long long)n.reads, ms(n.read_ns));
    n.syncs = n.in = n.untracked = n.out = n.sync_ns = 0;
    n.late_pools = n.late_bytes = n.late_copies = n.waits = n.wait_ns = n.reads = n.read_ns = 0;
    plat_mutex_unlock(&lock);
}

// The device is idle, and no thread is left that uses this.
void shadow_shutdown(void) {
    plat_mutex_lock(&lock);
    sm_reset();
    for (int i = 0; i < nstaging; i++) vmaDestroyBuffer(vk_ctx()->vma, staging[i].buffer, staging[i].alloc);
    ntouched = nstaging = ncopies = nregions = filling = 0;
    n.pools = n.bytes = 0;
    plat_mutex_unlock(&lock);
}
