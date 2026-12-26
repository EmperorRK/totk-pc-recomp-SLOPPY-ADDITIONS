// The game's memory pools (vk_pools.h).
#include "vk_pools.h"

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "gfx.h"
#include "host.h"
#include "nvn_pool_index.h"
#include "platform/platform.h"
#include "vk_bury.h"
#include "vk_poolmap.h"
#include "vk_upload.h"

// All pools by address, and the pages of the virtual ones. Changes also stop the quick lookup (vk_poolmap.h) while they last.
static PlatMutex lock = PLAT_MUTEX_INIT;
static pidx all;
static PlatMutex gone_lock = PLAT_MUTEX_INIT;
static Pool *gone;
int pools_shadows;
static int not_imported;
static int64_t late_lookups;            // of pools on their way out

void pools_setup(int shadows) { pools_shadows = shadows; }
int pools_not_imported(void) { return __atomic_load_n(&not_imported, __ATOMIC_RELAXED); }

static void change(void) { pm_begin(), vk_bind_epoch_bump(); }  // lock; pm_end after it. What draws remember of addresses goes, too

static Pool *by_key(const void *key) {  // lock
    for (int i = 0; i < all.n; i++) if (all.e[i].key == key) return all.e[i].buf;
    return NULL;
}

static int class_of(const Pool *p) {
    if (p->kind != POOL_CPU) return VK_MCLS_DEVICE;
    if (p->flags & NVN_MEMORY_POOL_FLAGS_CPU_NO_ACCESS) return VK_MCLS_HOST_NOACC;
    return p->flags & NVN_MEMORY_POOL_FLAGS_CPU_CACHED ? VK_MCLS_HOST_CACHED : VK_MCLS_HOST_UNC;
}

// ---- looking up
// The span of off in this pool's buffer.
static void span_in(Pool *p, uint64_t off, VkMemSpan *out) {
    *out = (VkMemSpan){.buffer = p->mem.buffer, .offset = off, .avail = p->size - off, .alloc = p->mem.video, .alloc_offset = off, .cls = class_of(p)};
    if (p->kind == POOL_CPU) {
        out->offset += p->lo - p->mem.lo, out->avail += p->mem.hi - (p->lo + p->size);
        out->alloc_offset = 0, out->pool = p;
        shadow_touch(&p->shadow);
    }
    if (!__atomic_load_n(&p->used, __ATOMIC_RELAXED)) __atomic_store_n(&p->used, 1, __ATOMIC_RELAXED);
    if (p->leaving) __atomic_fetch_add(&late_lookups, 1, __ATOMIC_RELAXED);
}

// By the index: what vk_poolmap.c gives no answer for. Virtual pools, pools without a buffer or on their way out, addresses
// outside of all pools, and anything while the pools change.
static int look_up(uint64_t addr, uint64_t size, VkMemSpan *out) {
    int ok = 0;
    *out = (VkMemSpan){0};
    plat_mutex_lock_shared(&lock);
    const pidx_ent *e = pidx_find(&all, addr, size);
    Pool *p = e ? e->buf : NULL;
    if (p && p->mem.buffer) span_in(p, addr - p->lo, out), ok = 1;
    else if (p && p->kind == POOL_VIRTUAL) {            // the page behind its last whole one is there, and empty
        const PoolPage *at = &p->page[(addr - p->lo) / NVN_VPOOL_PAGE];
        uint64_t within = (addr - p->lo) % NVN_VPOOL_PAGE, there = at->run * NVN_VPOOL_PAGE - within;
        if (at->physical && there >= size) span_in(at->physical, at->off + within, out), out->avail = there, ok = 1;
    }
    plat_mutex_unlock_shared(&lock);
    return ok;
}

// TOTK_RESOLVE_CHECK=1: every quick answer against the index.
static void check(uint64_t addr, uint64_t size, const VkMemSpan *quick, uint64_t gen) {
    static int on = -1;
    if (on < 0) on = rt_knob("RESOLVE_CHECK", "0"), on ? rt_log("mem: quick pool lookups are compared with the index (TOTK_RESOLVE_CHECK)") : (void)0;
    if (!on) return;
    VkMemSpan s;
    look_up(addr, size, &s);
    int same = s.buffer == quick->buffer && s.offset == quick->offset && s.avail == quick->avail && s.alloc == quick->alloc &&
               s.alloc_offset == quick->alloc_offset && s.cls == quick->cls && s.pool == quick->pool;
    if (!same && pm_gen() == gen) rt_fatal("vk: quick lookup of 0x%llx differs from the pool index", (unsigned long long)addr);
}

int vk_mem_resolve(uint64_t addr, uint64_t size, VkMemSpan *out) {
    uint64_t gen = pm_gen();
    if (!pm_find(addr, size, out)) return look_up(addr, size, out);
    if (pools_shadows && out->pool) shadow_touch(&((Pool *)out->pool)->shadow);
    check(addr, size, out, gen);
    return 1;
}

uint64_t vk_mem_pool_gen(void) { return pm_gen(); }
uint64_t vk_mem_gen(void) { return pm_gen() + mirror_gen(); }
uint64_t vk_mem_dying_resolves(void) { return (uint64_t)__atomic_load_n(&late_lookups, __ATOMIC_RELAXED); }

int vk_mem_span_live(const VkMemSpan *sp) { return sp->buffer && sp->pool && !pools_shadows; }
int vk_mem_span_inplace(const VkMemSpan *sp) {
    const Pool *p = sp->pool;
    if (!p || p->shadow.buffer) return 0;
    return sp->buffer == p->mem.buffer ? 1 : p->mirror.buffer && sp->buffer == p->mirror.buffer ? 2 : 0;
}

void pool_at(uint64_t addr, uint64_t size, void (*look)(Pool *p, uint64_t addr, uint64_t size, void *arg), void *arg) {
    plat_mutex_lock_shared(&lock);
    const pidx_ent *e = pidx_find(&all, addr, size);
    look(e ? e->buf : NULL, addr, size, arg);
    plat_mutex_unlock_shared(&lock);
}
void pools_each(void (*look)(Pool *p, uint64_t addr, uint64_t size, void *arg), void *arg) {
    plat_mutex_lock_shared(&lock);
    for (int i = 0; i < all.n; i++) { Pool *p = all.e[i].buf; look(p, p->lo, p->size, arg); }
    plat_mutex_unlock_shared(&lock);
}

// For vk_mirror.c: 1: no other pool shares memory with this one, 0: one does, -1: it is on its way out.
int vk_pool_alone(const Mirror *m) {
    const Pool *p = (const Pool *)((const char *)m - offsetof(Pool, mirror));
    int alone = -1;
    plat_mutex_lock_shared(&lock);
    for (int i = pidx_upper(&all, p->lo) - 1; i >= 0 && alone < 0; i--)
        if (all.e[i].buf == p) alone = (!i || all.maxhi[i - 1] <= p->lo) && (i + 1 == all.n || all.e[i + 1].lo >= p->lo + p->size);
    plat_mutex_unlock_shared(&lock);
    return alone;
}

// ---- making
static void tear_down(const pool_t *key, int in_order);

static void make_mem(VkCtx *c, Pool *p) {
    if (p->kind == POOL_PHYSICAL) { poolmem_video(c, &p->mem, p->size); return; }
    mem_thaw(p->lo, p->size);           // the driver may ask for pages that can be written
    if (!pools_shadows) poolmem_import(c, &p->mem, p->lo, p->size);
    else if (shadow_make(c, &p->shadow, p->lo, p->lo + p->size, vk_pool_usage(c)))
        p->mem.lo = p->shadow.m.lo, p->mem.hi = p->shadow.m.hi, p->mem.buffer = p->shadow.buffer;
    if (p->mem.buffer) { mirror_offer(&p->mirror, p->mem.lo, p->mem.hi, p->mem.buffer, p->shadow.buffer ? &p->shadow : NULL); return; }
    // The game can go on: the CPU has its memory, and lookups of it say that there is nothing
    int n = __atomic_add_fetch(&not_imported, 1, __ATOMIC_RELAXED);
    if (n <= 8) rt_log("vk: pool %#llx+%#llx (flags %#x) has no GPU buffer (%d so far)", (unsigned long long)p->lo, (unsigned long long)p->size, p->flags, n);
}

int vk_pool_init(pool_t *key) {
    VkCtx *c = vk_ctx();
    if (!c) { rt_log("vk: MemoryPoolInitialize before vk_init"); return 0; }
    int physical = (key->flags & NVN_MEMORY_POOL_FLAGS_PHYSICAL) != 0, virtual = (key->flags & NVN_MEMORY_POOL_FLAGS_VIRTUAL) != 0;
    // Pools the GPU has no part in, but for physical ones, which it reaches through virtual ones. TotK 1.4.3 has a physical
    // pool that the CPU may see (flags 0x18c), and never writes to it: video memory will do.
    if (!physical && key->flags & NVN_MEMORY_POOL_FLAGS_GPU_NO_ACCESS) return 1;
    // And empty ones, which TotK makes at times. They hold no address, and would hide the pool that starts there.
    if (!key->size) return 1;
    plat_mutex_lock_shared(&lock);
    int again = by_key(key) != NULL;
    plat_mutex_unlock_shared(&lock);
    if (again) tear_down(key, 0);       // made anew without being given up

    Pool *p = calloc(1, sizeof *p);
    if (!p) rt_fatal("vk: out of memory for a pool");
    p->key = key, p->flags = key->flags, p->lo = (uintptr_t)key->mem, p->size = key->size;
    p->kind = virtual ? POOL_VIRTUAL : physical ? POOL_PHYSICAL : POOL_CPU;
    if (virtual) {
        p->pages = p->size / NVN_VPOOL_PAGE, p->page = calloc(p->pages + 1, sizeof *p->page);
        if (!p->page) { free(p); return 0; }
    } else {
        make_mem(c, p);
        if (physical && !p->mem.buffer) { free(p); return 0; }
    }
    pidx_ent e = {.lo = p->lo, .hi = p->lo + p->size, .base = p->lo, .buf = p, .gpu = p->lo, .key = key};
    PmPool quick = {.lo = e.lo, .hi = e.hi, .base = e.lo, .end = e.hi, .buffer = p->mem.buffer, .alloc = p->mem.video, .cls = class_of(p),
                    .ask = !p->mem.buffer};
    if (p->kind == POOL_CPU) quick.pool = p, quick.base = p->mem.lo, quick.end = p->mem.hi;
    plat_mutex_lock(&lock);
    change();
    if (!pidx_insert(&all, &e)) rt_fatal("vk: out of memory for the pool index");
    p->number = pm_add(&quick);
    pm_end();
    plat_mutex_unlock(&lock);
    return 1;
}

// lock: pages [first, end) are new. From behind, how far each goes on; and those in front of them, as far as they run into
// these. The last page of the table is behind the pool, and nothing.
static void count_runs(Pool *p, uint64_t first, uint64_t end) {
    for (uint64_t k = end; k-- > 0;) {
        PoolPage *a = &p->page[k], *b = a + 1;
        int on = a->physical && a->physical == b->physical && a->off + NVN_VPOOL_PAGE == b->off;
        uint32_t run = a->physical ? on ? b->run + 1 : 1 : 0;
        if (k < first && a->run == run) return;
        a->run = run;
    }
}

// The front end has checked the requests (nvn_pool.c nvnMemoryPoolMapVirtual). In their order; a later one may map over an
// earlier one.
int vk_pool_map_virtual(pool_t *key, int n, const void *requests) {
    const nvn_mapping_t *r = requests;
    Pool *from = NULL;
    uint64_t lo = 0, hi = 0;            // pages whose runs are still to be counted: requests often follow one another
    int i = 0;
    plat_mutex_lock(&lock);
    Pool *p = by_key(key);
    if (p && p->kind == POOL_VIRTUAL) {
        change();
        for (; i < n; i++) {
            const void *want = r[i].physical_pool;
            uint64_t first = (uint64_t)r[i].virtual_offset / NVN_VPOOL_PAGE, end = first + r[i].size / NVN_VPOOL_PAGE;
            if (want && (!from || from->key != want)) from = by_key(want);
            if ((want && (!from || from->kind != POOL_PHYSICAL)) || end > p->pages) break;
            for (uint64_t k = first; k < end; k++)
                p->page[k] = want ? (PoolPage){from, (uint64_t)r[i].physical_offset + (k - first) * NVN_VPOOL_PAGE, 0} : (PoolPage){0};
            if (first != hi) count_runs(p, lo, hi), lo = first;
            hi = end;
        }
        count_runs(p, lo, hi);
        pm_end();
    }
    plat_mutex_unlock(&lock);
    if (i != n || !p) rt_log("vk: MapVirtual on pool %p failed at request %d of %d", (void *)key->mem, i, n);
    return i == n && p;
}

// ---- the end of a pool
static void destroy(VkCtx *c, Pool *p) {
    mirror_free(c, &p->mirror);
    if (p->shadow.buffer) shadow_free(c, &p->shadow), p->mem.buffer = VK_NULL_HANDLE;
    poolmem_free(c, &p->mem);
    free(p->page), free(p);
}

static void gone_free(void *pool) {     // completion thread
    Pool *p = pool;
    plat_mutex_lock(&gone_lock);
    *p->link = p->next;
    if (p->next) p->next->link = p->link;
    plat_mutex_unlock(&gone_lock);
    destroy(vk_ctx(), p);
}

// What was submitted may use the pool, and the game gets its memory back when this returns.
static void wait_for_gpu(const Pool *p, uint64_t shadow_last, int shadow_touched) {
    uint64_t t0 = plat_now_ns(), issued = vk_sync_issued(), done = vk_sync_fence_done();
    if (p->shadow.buffer && !shadow_touched && shadow_last <= issued) {
        // The GPU has only ever seen the copy. Mostly its last reader is over: waiting for all that is in the queue took
        // integrated GPUs 4 to 8 ms a pool.
        if (shadow_last > done) vk_sync_fence_wait(shadow_last, UINT64_MAX);
    } else {
        // Uploads too may read from the pool. The marker is waited for without the lock of the queue, others go on.
        vk_upload_flush(0);
        vk_queue_marker_wait();
    }
    uint64_t t = plat_now_ns() - t0;
    vk_wait_note(VKW_FINI, t);
    static int told;
    if (t >= 2000000 && __atomic_fetch_add(&told, 1, __ATOMIC_RELAXED) < 32)
        rt_log("mem: waited %.2f ms for the GPU to give up a pool of %#llx bytes (%s; submitted %llu, done %llu)", (double)t / 1e6, (unsigned long long)p->size,
               p->kind == POOL_PHYSICAL ? "video memory" : p->shadow.buffer ? "shadow" : p->mirror.buffer ? "mirrored" : "imported",
               (unsigned long long)issued, (unsigned long long)done);
}

// in_order: on the replay thread, after everything the game submitted before it gave up the pool. The game has its memory
// back already, so a wait would protect nothing and hold up the replay.
static void tear_down(const pool_t *key, int in_order) {
    VkCtx *c = vk_ctx();
    if (!c) return;
    plat_mutex_lock(&lock);
    Pool *p = by_key(key);
    if (p) {
        change();
        pidx_remove(&all, key, NULL);
        if (pm_remove(p->number)) p->used = 1;
        for (int i = 0; p->kind == POOL_PHYSICAL && i < all.n; i++) {           // what is behind virtual pages goes with it
            Pool *v = all.e[i].buf;
            for (uint64_t k = 0; k < v->pages; k++) if (v->page[k].physical == p) v->page[k] = (PoolPage){0};
        }
        pm_end();
    }
    plat_mutex_unlock(&lock);
    if (!p) return;
    int touched = 0;
    uint64_t last = 0;
    if (p->mem.buffer && p->kind == POOL_CPU) mirror_leave(&p->mirror);
    if (p->shadow.buffer) last = shadow_leave(&p->shadow, &touched);
    if (p->kind == POOL_CPU) mem_thaw(p->lo, p->size);          // the game may write to it again
    vk_texture_range_gone(p->lo, p->size, p->mem.video);        // images in its memory: before that goes
    if (in_order) vk_upload_flush(0);                           // so that uploads that read it come before the value below
    else if (p->used && p->kind != POOL_VIRTUAL) wait_for_gpu(p, last, touched);
    vk_mem_collect();
    // The pool itself stays until the submission being recorded is over, too. Another thread may be recording right now, with
    // the pool in its commands: copies into and out of the mirror, uploads from it, images just given up. The game only
    // promises that its own commands are done with it.
    plat_mutex_lock(&gone_lock);
    p->next = gone, p->link = &gone, gone = p;
    if (p->next) p->next->link = &p->next;
    plat_mutex_unlock(&gone_lock);
    vk_completion_add_free(bury_value(), gone_free, p);
}

void vk_pool_fini(pool_t *key) { tear_down(key, 0); }
void vk_pool_fini_queued(const pool_t *key) { tear_down(key, 1); }

// On the game's thread; vk_pool_fini_queued follows on the replay thread, behind all that was submitted before. Until then
// the pool can be looked up, by the index, which counts it.
int vk_pool_fini_begin(const pool_t *key, uint64_t *lo, uint64_t *size, int *physical) {
    if (!vk_ctx()) return 0;
    plat_mutex_lock(&lock);
    Pool *p = by_key(key);
    if (p) {
        change(), p->leaving = 1, pm_ask(p->number), pm_end();
        *lo = p->lo, *size = p->size, *physical = p->kind == POOL_PHYSICAL;
    }
    plat_mutex_unlock(&lock);
    if (p && p->kind == POOL_CPU) mirror_no_wait(&p->mirror), mem_thaw(p->lo, p->size);
    return p != NULL;
}

void pools_shutdown(VkCtx *c) {
    plat_mutex_lock(&lock);
    change(), pm_end();
    for (int i = 0; i < all.n; i++) destroy(c, all.e[i].buf);
    for (Pool *p = gone, *next; p; p = next) next = p->next, destroy(c, p);     // nobody came to say that they are over
    all.n = 0, gone = NULL;
    pm_reset();
    plat_mutex_unlock(&lock);
}

// ---- for others
static void info(Pool *p, uint64_t addr, uint64_t size, void *arg) { (void)addr, (void)size, p ? *(Pool *)arg = *p : (Pool){0}; }
int vk_mem_pool_info(uint64_t addr, uint64_t *lo, uint64_t *size, uint32_t *flags, int *mirrored) {
    Pool p = {.kind = -1};
    pool_at(addr, 1, info, &p);
    if (p.kind < 0) return 0;
    *lo = p.lo, *size = p.size, *flags = p.flags, *mirrored = p.mirror.state == MIRROR_ON;
    return 1;
}

static void count(Pool *p, uint64_t addr, uint64_t size, void *arg) {
    VkMemStats *s = arg;
    (void)addr, (void)size;
    ++*(p->kind == POOL_CPU ? &s->imported_pools : p->kind == POOL_PHYSICAL ? &s->physical_pools : &s->virtual_pools);
}
void vk_mem_stats(VkMemStats *s) {
    *s = (VkMemStats){.import_failures = (uint64_t)pools_not_imported(), .upload_batches = upload_newest()};
    pools_each(count, s);
}
