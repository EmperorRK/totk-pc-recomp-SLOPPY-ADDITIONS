// Memory pools, and the buffers and events that are places inside them.
//
// Most pools are the game's own memory: the GPU address of a byte is its address. A pool the CPU may not touch has no
// use for that memory. It gets a range of the GPU window instead (gfx.h RT_GPU_VA_BASE), addresses without any memory
// behind them, and the back end keeps its contents in video memory. Virtual pools are the same with pages of physical
// pools mapped into them.
#include <stdlib.h>
#include <string.h>

#include "nvn_call.h"
#include "nvn_pool_index.h"
#include "platform/platform.h"

#define BUFFER_MAGIC MAGIC('B', 'U', 'F', 0)
#define EVENT_MAGIC MAGIC('E', 'V', 'N', 'T')

// ---- the GPU window: its unused parts, by address. Pools take from the first part with room.
static PlatMutex lock = PLAT_MUTEX_INIT;   // the window and the index below
typedef struct { uint64_t at, size; } Hole;
static Hole *holes;
static int nholes, cap_holes;

static int hole_insert(int i, Hole h) {   // lock held
    if (nholes == cap_holes) {
        int cap = cap_holes ? 2 * cap_holes : 32;
        Hole *more = realloc(holes, sizeof *more * (size_t)cap);
        if (!more) return 0;
        holes = more;
        cap_holes = cap;
    }
    memmove(&holes[i + 1], &holes[i], sizeof *holes * (size_t)(nholes++ - i));
    holes[i] = h;
    return 1;
}
static void hole_remove(int i) { memmove(&holes[i], &holes[i + 1], sizeof *holes * (size_t)(--nholes - i)); }

static uint64_t window_take(uint64_t size) {   // the address, or 0 when no part is large enough
    uint64_t at = 0;
    plat_mutex_lock(&lock);
    if (!cap_holes) hole_insert(0, (Hole){RT_GPU_VA_BASE, RT_GPU_VA_SIZE});
    for (int i = 0; i < nholes && !at; i++) {
        if (holes[i].size < size) continue;
        at = holes[i].at;
        holes[i].at += size;
        holes[i].size -= size;
        if (!holes[i].size) hole_remove(i);
    }
    plat_mutex_unlock(&lock);
    return at;
}

static void window_give(uint64_t at, uint64_t size) {
    plat_mutex_lock(&lock);
    int i = 0;
    while (i < nholes && holes[i].at + holes[i].size < at) i++;   // the first part that touches or follows the range
    int joins = i < nholes && holes[i].at + holes[i].size == at;
    int next = i + joins;
    if (next < nholes && holes[next].at < at + size) {
        rt_log("nvn: a pool gave back GPU addresses %#llx+%#llx that were free already", (unsigned long long)at,
               (unsigned long long)size);
    } else {
        int follows = next < nholes && holes[next].at == at + size;
        if (joins) {
            holes[i].size += size;
            if (follows) holes[i].size += holes[next].size, hole_remove(next);
        } else if (follows) {
            holes[next].at = at;
            holes[next].size += size;
        } else {
            hole_insert(i, (Hole){at, size});   // without memory for the entry the range stays unused
        }
    }
    plat_mutex_unlock(&lock);
}

// ---- which pool an address belongs to
static pidx by_address;   // the pools the GPU may use

static void list_pool(const pool_t *p) {
    uintptr_t at = (uintptr_t)p->mem;
    pidx_ent e = {.lo = at, .hi = at + p->size, .base = at, .gpu = at, .key = p};
    plat_mutex_lock(&lock);
    pidx_remove(&by_address, p, NULL);   // the game may initialize a pool object again without finalizing it
    int ok = pidx_insert(&by_address, &e);
    plat_mutex_unlock(&lock);
    if (!ok) rt_fatal("nvn: out of memory for the pool index");
}
static void unlist_pool(const pool_t *p) {
    plat_mutex_lock(&lock);
    pidx_remove(&by_address, p, NULL);
    plat_mutex_unlock(&lock);
}
const pool_t *nvn_pool_find(uint64_t addr, uint64_t len) {
    plat_mutex_lock_shared(&lock);
    const pidx_ent *e = pidx_find(&by_address, (uintptr_t)addr, len);
    const pool_t *found = e ? e->key : NULL;   // read under the lock: entries move
    plat_mutex_unlock_shared(&lock);
    return found;
}

// ---- pools
static int has(const pool_t *p, uint32_t flag) { return (p->flags & flag) != 0; }

// Settles where the pool lives; NULL when that is fine, else what is wrong with it.
static const char *place(pool_t *p) {
    int physical = has(p, NVN_MEMORY_POOL_FLAGS_PHYSICAL), virtual = has(p, NVN_MEMORY_POOL_FLAGS_VIRTUAL);
    int hidden = has(p, NVN_MEMORY_POOL_FLAGS_CPU_NO_ACCESS);
    if (!physical && !virtual) return p->mem ? NULL : "no storage";
    if (physical && virtual) return "both physical and virtual";
    if (!p->size || p->size % NVN_VPOOL_PAGE) return "a physical or virtual pool's size is not a multiple of 64 KiB";
    if (virtual && p->mem) return "a virtual pool has storage of its own";
    if (physical && !p->mem) return "a physical pool has no storage";
    if (virtual && !hidden) return "a virtual pool the CPU can see";
    if (!hidden) {   // 1.4.3 has these: the CPU keeps using the storage, the GPU goes through virtual pools
        rt_log("nvn: CPU-visible physical pool %p (flags %#x, size %#llx) keeps the game's storage", (void *)p->mem, p->flags,
               (unsigned long long)p->size);
        return NULL;
    }
    uint64_t at = window_take(p->size);
    if (!at) return "the GPU address window is full";
    p->mem = (uint8_t *)(uintptr_t)at;
    p->span = p->size;
    return NULL;
}

NVN_CLEAR(nvnMemoryPoolBuilderSetDefaults, pool_builder_t)
NVN_SETP(nvnMemoryPoolBuilderSetDevice, pool_builder_t, dev)
NVN_SET(nvnMemoryPoolBuilderSetFlags, pool_builder_t, flags)
NVN_PROC(nvnMemoryPoolBuilderSetStorage) {
    ARG_OBJ(pool_builder_t)->mem = arg_p(c, 1);
    ARG_OBJ(pool_builder_t)->size = arg_x(c, 2);
}
NVN_GETP(nvnMemoryPoolBuilderGetDevice, pool_builder_t, dev)
NVN_GET(nvnMemoryPoolBuilderGetFlags, pool_builder_t, flags)
NVN_GETP(nvnMemoryPoolBuilderGetMemory, pool_builder_t, mem)
NVN_GET64(nvnMemoryPoolBuilderGetSize, pool_builder_t, size)

// NVNboolean nvnMemoryPoolInitialize(NVNmemoryPool *pool, const NVNmemoryPoolBuilder *builder). The back end imports,
// mirrors or maps the memory, which can take 20 ms: the loader thread gives its core up, here and in the two procs that
// undo or change that.
NVN_PROC(nvnMemoryPoolInitialize) {
    NVN_BLOCKING();
    pool_t *p = ARG_OBJ(pool_t);
    const pool_builder_t *b = arg_p(c, 1);
    *p = (pool_t){.magic = NVN_POOL_MAGIC, .flags = b->flags, .mem = b->mem, .size = b->size, .game_mem = b->mem};
    const char *wrong = place(p);
    if (!wrong && !gfx_backend()->pool_init(p)) wrong = "refused by the back end";
    NVN_LOG("MemoryPool %p at %p size %#llx flags %#x storage %p", (void *)p, (void *)p->mem, (unsigned long long)p->size,
            p->flags, (void *)p->game_mem);
    if (wrong) {
        rt_log("nvn: MemoryPoolInitialize (flags %#x, size %#llx, storage %p) failed: %s", p->flags,
               (unsigned long long)p->size, (void *)p->game_mem, wrong);
        if (p->span) window_give((uintptr_t)p->mem, p->span);
        p->magic = 0;
    } else if (!has(p, NVN_MEMORY_POOL_FLAGS_GPU_NO_ACCESS)) {
        list_pool(p);
    }
    ret_x(c, !wrong);
}
NVN_PROC(nvnMemoryPoolFinalize) {
    NVN_BLOCKING();
    pool_t *p = ARG_OBJ(pool_t);
    if (p->magic != NVN_POOL_MAGIC) return;
    if (!has(p, NVN_MEMORY_POOL_FLAGS_GPU_NO_ACCESS)) unlist_pool(p);
    gfx_backend()->pool_fini(p);
    if (p->span) window_give((uintptr_t)p->mem, p->span);
    p->magic = 0;
    p->mem = p->game_mem;
    p->span = 0;
}
NVN_GET(nvnMemoryPoolGetFlags, pool_t, flags)
NVN_GET64(nvnMemoryPoolGetSize, pool_t, size)
NVN_GETP(nvnMemoryPoolGetBufferAddress, pool_t, mem)
NVN_PROC(nvnMemoryPoolMap) {
    const pool_t *p = ARG_OBJ(pool_t);
    ret_x(c, p->magic == NVN_POOL_MAGIC && !has(p, NVN_MEMORY_POOL_FLAGS_CPU_NO_ACCESS) ? (uintptr_t)p->mem : 0);
}

// What is wrong with one request to map physical pages into v, NULL when nothing is.
static const char *mapping_fault(const pool_t *v, const nvn_mapping_t *m) {
    uint64_t to = (uint64_t)m->virtual_offset, from = (uint64_t)m->physical_offset, end;
    if (m->virtual_offset < 0 || m->physical_offset < 0 || !m->size) return "a negative or empty range";
    if ((to | from | m->size) % NVN_VPOOL_PAGE) return "not in 64 KiB pages";
    if (__builtin_add_overflow(to, m->size, &end) || end > v->size) return "past the end of the virtual pool";
    if (!m->physical_pool) return NULL;
    const pool_t *p = (const void *)m->physical_pool;
    if (p->magic != NVN_POOL_MAGIC || !has(p, NVN_MEMORY_POOL_FLAGS_PHYSICAL)) return "the source is not a physical pool";
    if (__builtin_add_overflow(from, m->size, &end) || end > p->size) return "past the end of the physical pool";
    return NULL;
}
// NVNboolean nvnMemoryPoolMapVirtual(NVNmemoryPool *pool, int count, const NVNmappingRequest *requests): all or nothing
NVN_PROC(nvnMemoryPoolMapVirtual) {
    NVN_BLOCKING();
    pool_t *v = ARG_OBJ(pool_t);
    int n = ARG_I(1), i = 0;
    const nvn_mapping_t *m = arg_p(c, 2);
    const char *wrong = NULL;
    if (v->magic != NVN_POOL_MAGIC || !has(v, NVN_MEMORY_POOL_FLAGS_VIRTUAL) || !v->mem) wrong = "not a virtual pool";
    else if (n < 0 || (n && !m)) wrong = "no requests";
    else while (i < n && !(wrong = mapping_fault(v, &m[i]))) i++;
    if (wrong) {
        rt_log("nvn: MapVirtual into pool %p: request %d of %d: %s", (void *)v, i, n, wrong);
        if (i < n && m)
            rt_log("nvn: MapVirtual: virtual %#llx, physical %#llx, size %#llx, source %p", (unsigned long long)m[i].virtual_offset,
                   (unsigned long long)m[i].physical_offset, (unsigned long long)m[i].size, (const void *)m[i].physical_pool);
    } else if (!gfx_backend()->pool_map_virtual(v, n, m)) {
        rt_fatal("nvn: MapVirtual of %d requests failed half way; virtual pool %p is unusable", n, (void *)v);
    } else {
        NVN_LOG("MapVirtual pool %p, %d requests", (void *)v->mem, n);
    }
    ret_x(c, !wrong);
}

// ---- the CPU and the GPU seeing each other's writes
// The memory is one and the same for both, so the game's flushes matter only for what the back end keeps apart from it.
static uint64_t flushes[2][3][2];   // as nvn_flush_stats gives them
static void count_flush(int buffer, const pool_t *p, uint64_t size) {
    if (!(rt_trace & RT_TRACE_PERF)) return;
    int access = !p || has(p, NVN_MEMORY_POOL_FLAGS_CPU_NO_ACCESS) ? 2 : has(p, NVN_MEMORY_POOL_FLAGS_CPU_CACHED) ? 0
               : has(p, NVN_MEMORY_POOL_FLAGS_CPU_UNCACHED) ? 1 : 2;
    __atomic_fetch_add(&flushes[buffer][access][0], 1, __ATOMIC_RELAXED);
    __atomic_fetch_add(&flushes[buffer][access][1], size, __ATOMIC_RELAXED);
}
void nvn_flush_stats(uint64_t out[2][3][2]) {
    for (int i = 0; i < 2 * 3 * 2; i++) out[i / 6][i / 2 % 3][i % 2] = __atomic_exchange_n(&flushes[i / 6][i / 2 % 3][i % 2], 0, __ATOMIC_RELAXED);
}

void nvn_guest_written(uint64_t addr, uint64_t size) {
    if (size) gfx_backend()->guest_written(addr, size);
}

// The part of [off, off + size) inside the pool, in bytes from off.
static uint64_t inside(const pool_t *p, uint64_t off, uint64_t size) {
    uint64_t room = off < p->size ? p->size - off : 0;
    return size < room ? size : room;
}
// TotK reads its generated grass maps and the pixel under a cursor this way. The back end holds what the GPU drew in
// images of its own and writes it back to the pool here.
void nvn_pool_invalidate(const pool_t *p, uint64_t off, uint64_t size) {
    uint64_t at = (uintptr_t)p->mem + off;
    size = inside(p, off, size);
    if (!size || !p->mem || nvn_gpu_only((uintptr_t)p->mem)) return;
    vk_mem_shadow_read(at, size);
    gfx_backend()->guest_read(at, size);
}
// void nvnMemoryPool{Flush,Invalidate}MappedRange(const NVNmemoryPool *pool, ptrdiff_t offset, size_t size)
NVN_PROC(nvnMemoryPoolFlushMappedRange) {
    const pool_t *p = ARG_OBJ(pool_t);
    uint64_t off = arg_x(c, 1), size = arg_x(c, 2);   // a negative offset is far outside too
    count_flush(0, p, size);
    if (p && off < p->size) nvn_pool_flushed(p, off, inside(p, off, size));
}
NVN_PROC(nvnMemoryPoolInvalidateMappedRange) { nvn_pool_invalidate(ARG_OBJ(pool_t), arg_x(c, 1), arg_x(c, 2)); }

// The game also moves textures the GPU drew from pool to pool with a plain memcpy, so a copy of some size asks for the
// write-back as well. memmove, as nothing promises the ranges are apart. A copy of 64 bytes may be a camera matrix on
// 1.4.3, where the DLSS jitter goes in; x8 has the matrix's offset in its block then (vk_dlaa.c vk_dlaa_camera_copied).
void vk_dlaa_camera_copied(uint64_t lr, uint64_t dst, uint64_t off);
static void ov_memcpy(Cpu *c) {
    uint64_t n = arg_x(c, 2);
    if (n >= 1024) gfx_backend()->guest_read(arg_x(c, 1), n);
    memmove(arg_p(c, 0), arg_p(c, 1), n);        // returns its first argument, which x0 still holds
    if (n == 64) vk_dlaa_camera_copied(c->x[30], arg_x(c, 0), c->x[8]);
}
HOST_OVERRIDE("memcpy", ov_memcpy);

// ---- buffers
NVN_PROC(nvnBufferBuilderSetDefaults) {
    buf_builder_t *b = ARG_OBJ(buf_builder_t);
    *b = (buf_builder_t){.dev = b->dev};
}
NVN_SETP(nvnBufferBuilderSetDevice, buf_builder_t, dev)
NVN_PROC(nvnBufferBuilderSetStorage) {
    buf_builder_t *b = ARG_OBJ(buf_builder_t);
    *b = (buf_builder_t){b->dev, arg_p(c, 1), (int64_t)arg_x(c, 2), arg_x(c, 3)};
}
NVN_GETP(nvnBufferBuilderGetDevice, buf_builder_t, dev)
NVN_GETP(nvnBufferBuilderGetMemoryPool, buf_builder_t, pool)
NVN_GET64(nvnBufferBuilderGetMemoryOffset, buf_builder_t, off)
NVN_GET64(nvnBufferBuilderGetSize, buf_builder_t, size)

static uint64_t buffer_at(const buf_t *b) { return b->pool && b->pool->mem ? (uintptr_t)b->pool->mem + (uint64_t)b->off : 0; }
NVN_PROC(nvnBufferInitialize) {
    const buf_builder_t *b = arg_p(c, 1);
    int ok = b->pool && b->pool->magic == NVN_POOL_MAGIC && (uint64_t)b->off <= b->pool->size &&
             b->size <= b->pool->size - (uint64_t)b->off;
    if (ok) *ARG_OBJ(buf_t) = (buf_t){BUFFER_MAGIC, b->pool, b->off, b->size};
    ret_x(c, ok);
}
NVN_CLEAR(nvnBufferFinalize, buf_t)
NVN_PROC(nvnBufferGetAddress) { ret_x(c, buffer_at(ARG_OBJ(buf_t))); }
NVN_PROC(nvnBufferMap) {
    uint64_t at = buffer_at(ARG_OBJ(buf_t));
    ret_x(c, nvn_gpu_only(at) ? 0 : at);
}
NVN_GETP(nvnBufferGetMemoryPool, buf_t, pool)
NVN_GET64(nvnBufferGetMemoryOffset, buf_t, off)
NVN_GET64(nvnBufferGetSize, buf_t, size)
NVN_PROC(nvnBufferFlushMappedRange) {
    const buf_t *b = ARG_OBJ(buf_t);
    uint64_t off = arg_x(c, 1), size = arg_x(c, 2), at = buffer_at(b);
    if (off > b->size || size > b->size - off)
        rt_fatal("nvn: BufferFlushMappedRange %#llx+%#llx outside the buffer (%#llx bytes)", (unsigned long long)off,
                 (unsigned long long)size, (unsigned long long)b->size);
    count_flush(1, b->pool, size);
    if (at && !nvn_gpu_only(at)) nvn_guest_written(at + off, size);
}
NVN_NOP(nvnBufferInvalidateMappedRange)   // what the GPU writes into a buffer lands in the pool itself

// ---- events: a 32-bit value in a pool, set from either side
NVN_CLEAR(nvnEventBuilderSetDefaults, ev_builder_t)
NVN_PROC(nvnEventBuilderSetStorage) { *ARG_OBJ(ev_builder_t) = (ev_builder_t){arg_p(c, 1), (int64_t)arg_x(c, 2)}; }
NVN_GETP(nvnEventBuilderGetMemoryPool, ev_builder_t, pool)
NVN_GET64(nvnEventBuilderGetMemoryOffset, ev_builder_t, off)
NVN_PROC(nvnEventInitialize) {
    const ev_builder_t *b = arg_p(c, 1);
    int ok = b->pool && b->pool->mem && !nvn_gpu_only((uintptr_t)b->pool->mem);
    if (ok) *ARG_OBJ(ev_t) = (ev_t){EVENT_MAGIC, (volatile uint32_t *)(void *)(b->pool->mem + b->off)};
    else rt_log("nvn: EventInitialize without CPU-visible storage (pool %p)", (const void *)b->pool);
    ret_x(c, ok);
}
NVN_PROC(nvnEventFinalize) { ARG_OBJ(ev_t)->magic = 0; }
NVN_PROC(nvnEventGetValue) { ret_x(c, *ARG_OBJ(ev_t)->val); }
// void nvnEventSignal(NVNevent *event, NVNeventSignalMode mode, uint32_t value)
NVN_PROC(nvnEventSignal) {
    volatile uint32_t *val = ARG_OBJ(ev_t)->val;
    *val = ARG_U(2) + (ARG_U(1) == NVN_EVENT_SIGNAL_MODE_ADD ? *val : 0);
}
