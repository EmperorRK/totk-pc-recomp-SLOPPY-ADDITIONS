// The host's side of guest memory: pages that come and go, blocks frozen for the renderer (mem_freeze), and a heap whose pages
// come on first use (TOTK_HEAP_LAZY).
//
// Two locks. pages_lock is held while pages change and while a block freezes or thaws, so that neither sees the other half done.
// Nothing touches guest memory under it: that could cause a fault, which takes it as well. heap_lock is for the map of the lazy
// heap and is taken first, because a commit under it may wait for memory while others go on.
#include <stdio.h>
#include <stdlib.h>

#include "cfg.h"
#include "host.h"
#include "mem_pages.h"
#include "platform/platform.h"

static RtRange watched[2];
static PlatMutex pages_lock = PLAT_MUTEX_INIT;

static int inside(uint64_t a, uint64_t n, RtRange r) { return a >= r.base && n <= r.size && a - r.base <= r.size - n; }
static int is_watched(uint64_t a, uint64_t n) { return inside(a, n, watched[0]) || inside(a, n, watched[1]); }

uint64_t mem_written_pages(uint64_t addr, uint64_t size, uint64_t *pages, uint64_t max) {
    if (!size || !max) return 0;
    return is_watched(addr, size) ? plat_mem_written(addr, size, pages, max, 1) : UINT64_MAX;
}
uint64_t mem_written_peek(uint64_t addr, uint64_t size, uint64_t *pages, uint64_t max) {
    if (!size || !max) return 0;
    return is_watched(addr, size) ? plat_mem_written(addr, size, pages, max, 0) : UINT64_MAX;
}

// ---------------------------------------------------------------- frozen blocks

// A frozen block is read-only, so a write to it is a fault and wakes it. What the operating system writes on our behalf, as
// for reading a file, fails instead. Such writers call mem_thaw first, and because theirs may come later, the block is kept
// from freezing for some seconds.
enum { BLOCK_SHIFT = 21, KEEP_MS = 5000 };
#define BLOCK (1ull << BLOCK_SHIFT)
enum { AWAKE = 0, FROZEN = 1 };                // or the time of the last mem_thaw, which is even and not 0
static uint32_t blocks[RT_ADDRESS_LIMIT >> BLOCK_SHIFT];   // written under pages_lock
static uint64_t frozen_now, freezes, fault_thaws, other_thaws;

static uint32_t time_mark(void) {
    uint32_t t = (uint32_t)plat_now_ms() * 2;
    return t ? t : 2;
}
static uint32_t block_state(uint64_t i) { return __atomic_load_n(&blocks[i], __ATOMIC_ACQUIRE); }

// Read-write pages become read-only, or the other way round. A block may have holes, where heap pages were given back. 0 if it
// was not possible, for a page of another kind for instance; then nothing has changed.
static int turn_pages(uint64_t block, int from, int to) {
    enum { MOST_RUNS = 16 };
    struct { uint64_t at, size; } run[MOST_RUNS];
    int n = 0, done = 0;
    for (uint64_t at = block, end; at < block + BLOCK; at = end) {
        int state = plat_mem_state(at, block + BLOCK, &end);
        if (state == PLAT_MEM_RESERVED || (state == to && to == PLAT_PROT_RW)) continue;
        if (state != from || n == MOST_RUNS) return 0;
        run[n].at = at;
        run[n++].size = end - at;
    }
    while (done < n && plat_mem_protect(run[done].at, run[done].size, to)) done++;
    if (done == n) return n || to == PLAT_PROT_RW;   // nothing to freeze is no success
    while (done--) plat_mem_protect(run[done].at, run[done].size, from);
    return 0;
}

// Under pages_lock: block i becomes writable if it was frozen, and gets the state next
static void thaw(uint64_t i, uint32_t next, uint64_t *counter) {
    if (blocks[i] == FROZEN) {
        // Its pages were all read-write when it froze, and whoever changes them thaws it first
        if (!turn_pages(i << BLOCK_SHIFT, PLAT_PROT_READ, PLAT_PROT_RW))
            rt_fatal("memory: cannot thaw %#llx", (unsigned long long)(i << BLOCK_SHIFT));
        __atomic_sub_fetch(&frozen_now, 1, __ATOMIC_RELAXED);
        __atomic_add_fetch(counter, 1, __ATOMIC_RELAXED);
        __atomic_store_n(&blocks[i], next, __ATOMIC_RELEASE);
    } else if (next != AWAKE) {
        __atomic_store_n(&blocks[i], next, __ATOMIC_RELEASE);
    }
}

static void thaw_range(uint64_t a, uint64_t n, uint32_t next) {
    if (!n || a >= RT_ADDRESS_LIMIT) return;
    uint64_t last = n > RT_ADDRESS_LIMIT - a ? RT_ADDRESS_LIMIT - 1 : a + n - 1;
    for (uint64_t i = a >> BLOCK_SHIFT; i <= last >> BLOCK_SHIFT; i++) thaw(i, next, &other_thaws);
}

int mem_frozen(uint64_t a) { return a < RT_ADDRESS_LIMIT && block_state(a >> BLOCK_SHIFT) == FROZEN; }

int mem_freeze(uint64_t a) {
    if (a % BLOCK || !is_watched(a, BLOCK)) return 0;
    uint64_t i = a >> BLOCK_SHIFT;
    plat_mutex_lock(&pages_lock);
    uint32_t state = blocks[i];
    int kept_awake = state != AWAKE && state != FROZEN && time_mark() - state < 2 * KEEP_MS;
    if (state != FROZEN && !kept_awake && turn_pages(a, PLAT_PROT_RW, PLAT_PROT_READ)) {
        __atomic_store_n(&blocks[i], state = FROZEN, __ATOMIC_RELEASE);
        __atomic_add_fetch(&frozen_now, 1, __ATOMIC_RELAXED);
        __atomic_add_fetch(&freezes, 1, __ATOMIC_RELAXED);
    }
    plat_mutex_unlock(&pages_lock);
    return state == FROZEN;
}

void mem_freeze_stats(uint64_t *frozen, uint64_t *froze, uint64_t *by_fault, uint64_t *by_others) {
    *frozen = __atomic_load_n(&frozen_now, __ATOMIC_RELAXED);
    *froze = __atomic_exchange_n(&freezes, 0, __ATOMIC_RELAXED);
    *by_fault = __atomic_exchange_n(&fault_thaws, 0, __ATOMIC_RELAXED);
    *by_others = __atomic_exchange_n(&other_thaws, 0, __ATOMIC_RELAXED);
}

// ---------------------------------------------------------------- pages

typedef struct { uint64_t a, n; } Range;
static int try_commit(void *argument) {
    const Range *r = argument;
    if (rt_oom_forced(RT_OOM_COMMIT)) return 0;
    plat_mutex_lock(&pages_lock);
    thaw_range(r->a, r->n, AWAKE);
    int done = plat_mem_commit(r->a, r->n);
    plat_mutex_unlock(&pages_lock);
    return done;
}

void pages_commit(uint64_t a, uint64_t n, const char *what) {
    Range r = {a, n};
    if (!n || try_commit(&r)) return;
    // The page file may be growing, and the renderer gives memory back at its next submit. Faults go on meanwhile.
    char text[80];
    snprintf(text, sizeof text, "memory: commit of %s at %#llx", what, (unsigned long long)a);
    if (!rt_oom_wait(text, n, try_commit, &r))
        rt_fatal("memory: no memory for %s, %#llx+%#llx", what, (unsigned long long)a, (unsigned long long)n);
}

void pages_decommit(uint64_t a, uint64_t n, const char *what) {
    plat_mutex_lock(&pages_lock);
    thaw_range(a, n, AWAKE);
    int done = !n || plat_mem_decommit(a, n);
    plat_mutex_unlock(&pages_lock);
    if (!done) rt_fatal("memory: cannot give back %s, %#llx+%#llx", what, (unsigned long long)a, (unsigned long long)n);
}

void pages_protect(uint64_t a, uint64_t n, int prot, const char *what) {
    plat_mutex_lock(&pages_lock);
    thaw_range(a, n, AWAKE);
    int done = !n || plat_mem_protect(a, n, prot);
    plat_mutex_unlock(&pages_lock);
    if (!done) rt_fatal("memory: cannot protect %s, %#llx+%#llx", what, (unsigned long long)a, (unsigned long long)n);
}

// ---------------------------------------------------------------- a heap that comes on first use

// The game asks for its whole heap at once, 2 GiB and more. Windows sets that much memory aside, though the game uses only a
// part of it. In lazy mode the pages stay reserved: the first access to one is a fault, which commits a chunk. Linux does so
// for all memory by itself. has_chunk tells which chunks are there without asking Windows, for that takes long; and committing
// a page twice would make a frozen one writable.
enum { CHUNK = 0x100000 };
static int lazy;
static RtRange heap;
static uint64_t heap_size, heap_committed;   // heap_size: what the game asked for, lazy or not
static uint8_t *has_chunk;                   // written under heap_lock
static PlatMutex heap_lock = PLAT_MUTEX_INIT;
static uint64_t first_uses, first_use_ns;

int mem_heap_lazy(void) { return lazy; }

// Commits what is missing of the chunks from first to before end
static void commit_chunks(uint64_t first, uint64_t end, const char *what) {
    while (first < end && __atomic_load_n(&has_chunk[first], __ATOMIC_ACQUIRE)) first++;   // mostly all of them
    if (first == end) return;
    plat_mutex_lock(&heap_lock);
    if (end > heap_size / CHUNK) end = heap_size / CHUNK;   // it may have shrunk
    while (first < end) {
        uint64_t n = 0;
        while (first + n < end && !has_chunk[first + n]) n++;
        if (n) {
            pages_commit(heap.base + first * CHUNK, n * CHUNK, what);
            __atomic_add_fetch(&heap_committed, n * CHUNK, __ATOMIC_RELAXED);
            for (uint64_t i = 0; i < n; i++) __atomic_store_n(&has_chunk[first + i], 1, __ATOMIC_RELEASE);
        }
        first += n + 1;
    }
    plat_mutex_unlock(&heap_lock);
}

void mem_heap_commit(uint64_t a, uint64_t n) {
    if (!lazy) return;
    uint64_t top = heap.base + pages_heap_size(), end = n > top || a > top - n ? top : a + n;
    if (a < heap.base) a = heap.base;
    if (a < end) commit_chunks((a - heap.base) / CHUNK, (end - heap.base + CHUNK - 1) / CHUNK, "heap pages for a file or the driver");
}

void mem_thaw(uint64_t a, uint64_t n) {
    plat_mutex_lock(&pages_lock);
    thaw_range(a, n, time_mark());
    plat_mutex_unlock(&pages_lock);
    mem_heap_commit(a, n);
}

uint64_t pages_heap_size(void) { return __atomic_load_n(&heap_size, __ATOMIC_ACQUIRE); }

void pages_resize_heap(uint64_t to) {
    uint64_t from = pages_heap_size();
    if (!lazy) {
        if (to > from) pages_commit(heap.base + from, to - from, "the heap");
        __atomic_store_n(&heap_size, to, __ATOMIC_RELEASE);   // never more than is there
        if (to < from) pages_decommit(heap.base + to, from - to, "the heap");
        return;
    }
    plat_mutex_lock(&heap_lock);
    __atomic_store_n(&heap_size, to, __ATOMIC_RELEASE);
    for (uint64_t i = to / CHUNK; i < from / CHUNK; i++) {
        if (!has_chunk[i]) continue;
        pages_decommit(heap.base + i * CHUNK, CHUNK, "the heap");
        __atomic_sub_fetch(&heap_committed, CHUNK, __ATOMIC_RELAXED);
        __atomic_store_n(&has_chunk[i], 0, __ATOMIC_RELEASE);
    }
    plat_mutex_unlock(&heap_lock);
}

void mem_heap_lazy_stats(uint64_t *faults, uint64_t *ns, uint64_t *committed, uint64_t *size) {
    *faults = __atomic_load_n(&first_uses, __ATOMIC_RELAXED);
    *ns = __atomic_load_n(&first_use_ns, __ATOMIC_RELAXED);
    *committed = __atomic_load_n(&heap_committed, __ATOMIC_RELAXED);
    *size = pages_heap_size();
}

uint64_t mem_heap_uncommitted(void) {
    uint64_t faults, ns, committed, size;
    mem_heap_lazy_stats(&faults, &ns, &committed, &size);
    return lazy && size > committed ? size - committed : 0;
}

static int first_use(uint64_t a) {
    if (!lazy || a - heap.base >= pages_heap_size()) return 0;
    uint64_t i = (a - heap.base) / CHUNK;
    if (__atomic_load_n(&has_chunk[i], __ATOMIC_ACQUIRE)) return 0;
    uint64_t start = plat_now_ns();
    commit_chunks(i, i + 1, "the heap on first use");
    uint64_t ns = __atomic_add_fetch(&first_use_ns, plat_now_ns() - start, __ATOMIC_RELAXED);
    uint64_t n = __atomic_add_fetch(&first_uses, 1, __ATOMIC_RELAXED);
    if (n % 512 == 0)
        rt_log("memory: %llu chunks of the heap came on first use, %.1f us each; %llu of %llu MiB are there", (unsigned long long)n,
               (double)ns / 1e3 / (double)n, (unsigned long long)(__atomic_load_n(&heap_committed, __ATOMIC_RELAXED) >> 20),
               (unsigned long long)(heap_size >> 20));
    return 1;
}

// ---------------------------------------------------------------- faults

// A thread touched a page that does not allow it (platform.h plat_mem_fault_hook). 1: try again
static int on_fault(uint64_t a) {
    if (first_use(a)) return 1;
    if (!is_watched(a, 1)) return 0;
    uint64_t i = a >> BLOCK_SHIFT, page = a & ~(PAGE - 1), end;
    plat_mutex_lock(&pages_lock);
    // If the block is not frozen, another thread may have thawed it, or committed the page, since the fault. Asked under the
    // lock, or the block may freeze again before the answer. The access was wrong if the page still does not allow it.
    int again = blocks[i] == FROZEN || plat_mem_state(page, page + PAGE, &end) == PLAT_PROT_RW;
    thaw(i, AWAKE, &fault_thaws);
    plat_mutex_unlock(&pages_lock);
    return again;
}

void pages_init(RtRange low, RtRange alias, RtRange heap_region) {
    watched[0] = low;
    watched[1] = alias;
    heap = heap_region;
#ifdef _WIN32
    const char *setting = cfg_get("TOTK_HEAP_LAZY");
    lazy = setting && atoi(setting);
    plat_mem_fault_reads(lazy);
#endif
    if (lazy && !(has_chunk = calloc(heap.size / CHUNK + 1, 1))) rt_fatal("memory: out of memory at the start");
    plat_mem_fault_hook(on_fault);
}
