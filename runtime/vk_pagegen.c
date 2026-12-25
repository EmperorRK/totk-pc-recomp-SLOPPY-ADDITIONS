#include "vk_pagegen.h"
#include <stdlib.h>
#include <string.h>
#include "host.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include "vk.h"

// ---- generations
//
// `open` is the generation being handed to writers. A reader that wants to know "from now on" closes it, so all writes
// between two readers share one generation and the 32 bits last for days.
//
// The danger is a writer that took its generation but has not stamped its pages when a reader comes by: the reader would
// go on with a generation that already includes a write it did not see. So a writer first announces itself in `busy`,
// with a generation no newer than the one it will take, and a reader answers with a generation older than that.
enum { PAGES = 1 << (PG_REGION_BITS - PG_PAGE_BITS), REGIONS = RT_ADDRESS_LIMIT >> PG_REGION_BITS, WRITERS = 16 };

typedef struct {
    uint32_t *page;             // PAGES generations, NULL before the first stamp
    uint64_t gpu;               // the newest submission that writes here
    uint32_t newest;            // of its pages
    uint32_t looked;            // epoch of the last question to the write watch, times two, plus one when not watched
    uint32_t wrote, tried;      // submission of the last stamp, and of the last try to freeze it
} Region;
_Static_assert(sizeof(Region) == 32, "two regions to a cache line");

static Region region[REGIONS];
static uint32_t open_gen = 1, used_gen;
static struct { _Alignas(64) uint32_t gen[WRITERS]; } busy;
static uint32_t submission = 1;

static void raise32(uint32_t *p, uint32_t v) {
    uint32_t old = __atomic_load_n(p, __ATOMIC_RELAXED);
    while (old < v && !__atomic_compare_exchange_n(p, &old, v, 1, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED)) {}
}

typedef struct { uint32_t gen; int slot; } Writer;

static Writer writer_begin(void) {
    for (int i = 0;; i = (i + 1) % WRITERS) {
        uint32_t none = 0, floor = __atomic_load_n(&open_gen, __ATOMIC_SEQ_CST);
        if (__atomic_load_n(&busy.gen[i], __ATOMIC_RELAXED) ||
            !__atomic_compare_exchange_n(&busy.gen[i], &none, floor, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED)) continue;
        Writer w = {__atomic_load_n(&open_gen, __ATOMIC_SEQ_CST), i};
        return w;
    }
}

static void writer_end(Writer w) { __atomic_store_n(&busy.gen[w.slot], 0, __ATOMIC_RELEASE); }

uint32_t pg_now(void) {
    uint32_t gen = __atomic_load_n(&open_gen, __ATOMIC_SEQ_CST);
    if (__atomic_load_n(&used_gen, __ATOMIC_SEQ_CST) >= gen) {
        uint32_t was = gen;
        __atomic_compare_exchange_n(&open_gen, &was, gen + 1, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED);
    } else {
        gen--;      // nobody has written in the open one yet
    }
    for (int i = 0; i < WRITERS; i++) {
        uint32_t floor = __atomic_load_n(&busy.gen[i], __ATOMIC_SEQ_CST);
        if (floor && floor <= gen) gen = floor - 1;
    }
    return gen;
}

static uint32_t *pages_of(Region *r) {
    uint32_t *p = __atomic_load_n(&r->page, __ATOMIC_ACQUIRE);
    if (p) return p;
    uint32_t *made = calloc(PAGES, sizeof *made);
    if (!made) rt_fatal("vk: out of memory for page generations");
    if (__atomic_compare_exchange_n(&r->page, &p, made, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return made;
    free(made);
    return p;
}

// Pages lo to hi (not included), numbered from the start of memory.
static void stamp(uint64_t lo, uint64_t hi, uint32_t gen) {
    raise32(&used_gen, gen);
    while (lo < hi) {
        Region *r = &region[lo / PAGES];
        uint32_t *p = pages_of(r);
        uint64_t end = (lo / PAGES + 1) * PAGES;
        if (end > hi) end = hi;
        for (; lo < end; lo++) raise32(&p[lo % PAGES], gen);
        raise32(&r->newest, gen);       // after the pages: a reader looks here first
        __atomic_store_n(&r->wrote, __atomic_load_n(&submission, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
    }
}

typedef struct { uint64_t lo, hi; } Pages;

static Pages pages_over(uint64_t lo, uint64_t hi) {
    if (hi > RT_ADDRESS_LIMIT) hi = RT_ADDRESS_LIMIT;
    if (lo >= hi) return (Pages){0, 0};
    return (Pages){lo >> PG_PAGE_BITS, (hi + PG_PAGE_SIZE - 1) >> PG_PAGE_BITS};
}

void vk_guest_written(uint64_t addr, uint64_t size) {
    if (!size || nvn_gpu_only(addr)) return;
    Pages p = pages_over(addr, addr + size);
    Writer w = writer_begin();
    stamp(p.lo, p.hi, w.gen);
    writer_end(w);
}

uint64_t pg_next(uint64_t at, uint64_t hi, uint32_t since, uint64_t *end) {
    Pages p = pages_over(at, hi);
    uint64_t from = p.hi, x = p.lo;     // from: the start of the run, once there is one
    while (x < p.hi) {
        const Region *r = &region[x / PAGES];
        uint64_t stop = (x / PAGES + 1) * PAGES;
        if (stop > p.hi) stop = p.hi;
        const uint32_t *page = NULL;
        if (__atomic_load_n(&r->newest, __ATOMIC_ACQUIRE) > since) page = __atomic_load_n(&r->page, __ATOMIC_ACQUIRE);
        if (!page) {
            if (from < p.hi) break;
            x = stop;
            continue;
        }
        if (from == p.hi) {
            while (x < stop && __atomic_load_n(&page[x % PAGES], __ATOMIC_RELAXED) <= since) x++;
            if (x == stop) continue;
            from = x;
        }
        while (x < stop && __atomic_load_n(&page[x % PAGES], __ATOMIC_RELAXED) > since) x++;
        if (x < stop) break;
    }
    if (from >= p.hi) return hi;
    *end = x << PG_PAGE_BITS < hi ? x << PG_PAGE_BITS : hi;
    return from << PG_PAGE_BITS > at ? from << PG_PAGE_BITS : at;
}

static int any_written(uint64_t lo, uint64_t hi, uint32_t since) {
    uint64_t end;
    return pg_next(lo, hi, since, &end) < hi;
}

uint32_t vk_mem_newest(uint64_t addr, uint64_t size) {
    Pages p = pages_over(addr, addr + size);
    uint32_t newest = 0;
    for (uint64_t x = p.lo; x < p.hi; x++) {
        const uint32_t *page = __atomic_load_n(&region[x / PAGES].page, __ATOMIC_ACQUIRE);
        uint32_t gen = page ? __atomic_load_n(&page[x % PAGES], __ATOMIC_RELAXED) : 0;
        if (gen > newest) newest = gen;
    }
    return newest;
}

uint32_t vk_mem_gen_now(void) { return pg_now(); }

// ---- the write watch
//
// Asking it also resets it: the pages it lists are known here only from then on. So one thread at a time asks, stamps
// what it learned and marks the regions as looked at, and whoever finds a region marked can rely on the stamps.
static PlatMutex watch = PLAT_MUTEX_INIT;
static PgStats stats;           // watch, except kept and thawed (atomic)

// watch held. 0: not watched.
static int ask(uint64_t lo, uint64_t hi, uint32_t gen) {
    static uint64_t found[1024];
    enum { MOST = sizeof found / sizeof *found };
    uint64_t n;
    do {
        uint64_t t0 = plat_now_ns();
        n = mem_written_pages(lo, hi - lo, found, MOST);
        uint64_t ns = plat_now_ns() - t0;
        stats.asked++, stats.bytes += hi - lo, stats.ns += ns;
        if (n == UINT64_MAX) return 0;
        if (!n) break;
        stats.dirty_asked++, stats.dirty_ns += ns, stats.pages += n;
        for (uint64_t i = 0, k; i < n; i = k) {
            for (k = i + 1; k < n && found[k] == found[k - 1] + PG_PAGE_SIZE; k++) {}
            stamp(found[i] >> PG_PAGE_BITS, (found[k - 1] >> PG_PAGE_BITS) + 1, gen);
        }
        // A full list may not be all of it. The rest lies behind its last page, as the list is in order.
        lo = found[n - 1] + PG_PAGE_SIZE;
    } while (n == MOST && lo < hi);
    return 1;
}

static uint64_t region_start(uint64_t r) { return r << PG_REGION_BITS; }

// watch held. Asks about the parts of [lo, hi) that are not frozen; nothing in a frozen region has changed.
static int ask_unfrozen(uint64_t lo, uint64_t hi, uint32_t gen) {
    int watched = 1;
    while (lo < hi) {
        uint64_t end = lo;
        int frozen = mem_frozen(lo);
        do end = region_start((end >> PG_REGION_BITS) + 1); while (end < hi && !!mem_frozen(end) == !!frozen);
        if (end > hi) end = hi;
        if (!frozen) watched &= ask(lo, end, gen);
        lo = end;
    }
    return watched;
}

static struct { uint64_t checks, asked, unwatched; } snaps;     // atomic, for the perf line

static void maybe_freeze_later(uint64_t r);

static uint32_t mark(uint32_t epoch, int unwatched) { return epoch << 1 | (uint32_t)unwatched; }
static int looked_at(uint64_t r, uint32_t epoch) {
    return __atomic_load_n(&region[r].looked, __ATOMIC_ACQUIRE) >> 1 == (epoch & 0x7fffffff);
}

static void look_locked(uint64_t r0, uint64_t r1, uint32_t epoch, uint32_t gen) {
    while (r0 <= r1) {
        if (looked_at(r0, epoch)) { r0++; continue; }
        uint64_t end = r0 + 1;
        while (end <= r1 && !looked_at(end, epoch)) end++;
        // One question for the whole run. If part of it is not watched, every region answers for itself.
        __atomic_fetch_add(&snaps.asked, 1, __ATOMIC_RELAXED);
        int together = ask_unfrozen(region_start(r0), region_start(end), gen);
        for (; r0 < end; r0++) {
            int watched = together || ask_unfrozen(region_start(r0), region_start(r0 + 1), gen);
            if (watched && !mem_frozen(region_start(r0))) maybe_freeze_later(r0);
            __atomic_store_n(&region[r0].looked, mark(epoch, !watched), __ATOMIC_RELEASE);   // after the stamps
        }
    }
}

int pg_look(uint64_t lo, uint64_t hi, uint32_t epoch) {
    if (lo >= hi) return 1;
    if (hi > RT_ADDRESS_LIMIT) return 0;
    uint64_t r0 = lo >> PG_REGION_BITS, r1 = (hi - 1) >> PG_REGION_BITS, r = r0;
    while (r <= r1 && looked_at(r, epoch)) r++;
    if (r <= r1) {
        plat_mutex_lock(&watch);
        Writer w = writer_begin();
        look_locked(r, r1, epoch, w.gen);
        writer_end(w);
        plat_mutex_unlock(&watch);
    }
    uint32_t unwatched = 0;
    for (r = r0; r <= r1; r++) unwatched |= __atomic_load_n(&region[r].looked, __ATOMIC_ACQUIRE) & 1;
    return !unwatched;
}

int vk_mem_changed(uint64_t addr, uint64_t size, uint32_t since, uint32_t *now) {
    *now = since;
    if (!size) return 0;
    uint64_t lo = addr & ~(PG_PAGE_SIZE - 1), hi = (addr + size + PG_PAGE_SIZE - 1) & ~(PG_PAGE_SIZE - 1);
    int watched = 0;
    if (hi > lo && hi <= RT_ADDRESS_LIMIT) {
        plat_mutex_lock(&watch);
        Writer w = writer_begin();
        watched = ask_unfrozen(lo, hi, w.gen);
        writer_end(w);
        plat_mutex_unlock(&watch);
    }
    *now = pg_now();
    return watched ? any_written(lo, hi, since) : -1;
}

int vk_mem_changed_snap(uint64_t addr, uint64_t size, uint32_t since, uint32_t epoch, uint32_t *now) {
    if (!size) { *now = since; return 0; }
    if (!epoch || addr + size > RT_ADDRESS_LIMIT) return vk_mem_changed(addr, size, since, now);
    __atomic_fetch_add(&snaps.checks, 1, __ATOMIC_RELAXED);
    int watched = pg_look(addr, addr + size, epoch);
    *now = pg_now();
    if (!watched) __atomic_fetch_add(&snaps.unwatched, 1, __ATOMIC_RELAXED);
    return watched ? any_written(addr, addr + size, since) : -1;
}

void vk_mem_snap_stats(uint64_t *checks, uint64_t *calls, uint64_t *untracked) {
    *checks = __atomic_exchange_n(&snaps.checks, 0, __ATOMIC_RELAXED);
    *calls = __atomic_exchange_n(&snaps.asked, 0, __ATOMIC_RELAXED);
    *untracked = __atomic_exchange_n(&snaps.unwatched, 0, __ATOMIC_RELAXED);
}

int vk_mem_snap_clean(uint32_t r0, uint32_t n, uint32_t since, uint32_t epoch) {
    if ((uint64_t)r0 + n > REGIONS) return VK_SNAP_UNSNAPPED;
    for (uint32_t r = r0; r < r0 + n; r++) {
        uint32_t looked = __atomic_load_n(&region[r].looked, __ATOMIC_ACQUIRE);
        if (looked >> 1 != (epoch & 0x7fffffff)) return VK_SNAP_UNSNAPPED;
        if (looked & 1) return VK_SNAP_UNTRACKED;
        if (__atomic_load_n(&region[r].newest, __ATOMIC_ACQUIRE) > since) return VK_SNAP_WRITTEN;
    }
    return VK_SNAP_CLEAN;
}

int pg_page_written(uint64_t addr, uint32_t since) {
    uint64_t page;
    plat_mutex_lock(&watch);        // between a question and its stamps a written page looks clean
    int is = any_written(addr & ~(PG_PAGE_SIZE - 1), (addr & ~(PG_PAGE_SIZE - 1)) + PG_PAGE_SIZE, since) ||
             mem_written_peek(addr & ~(PG_PAGE_SIZE - 1), PG_PAGE_SIZE, &page, 1) != 0;     // also when not watched
    plat_mutex_unlock(&watch);
    return is;
}

// ---- freezing (all under watch)
//
// Most of what the renderer watches never changes, and asking costs about 1 us per MiB, several times that on an older
// CPU. A region need not belong to the game's memory pools as a whole: any write into it thaws it, and file reads thaw
// their buffer first.
enum { WAITING = 1024, PER_SUBMISSION = 32 };
static uint32_t waiting[WAITING];           // regions to freeze, a ring; what does not fit asks again later
static uint32_t nwaiting, first_waiting;
static uint32_t idle_for;
static int may_stop, stopped;
static uint32_t freezing;                   // the region in work, plus one

void pg_init(int freeze_idle, int never_stop) {
    idle_for = freeze_idle > 0 ? (uint32_t)freeze_idle : 0;
    may_stop = !never_stop, stopped = 0;
}

static void maybe_freeze_later(uint64_t r) {
    uint32_t now = __atomic_load_n(&submission, __ATOMIC_RELAXED);
    if (!idle_for || stopped || nwaiting == WAITING) return;
    if (now - __atomic_load_n(&region[r].wrote, __ATOMIC_RELAXED) < idle_for || now - region[r].tried < idle_for) return;
    region[r].tried = now;
    waiting[(first_waiting + nwaiting++) % WAITING] = (uint32_t)r;
}

// 1: tried to change the protection.
static int freeze(uint64_t r, uint64_t gpu_done) {
    uint64_t a = region_start(r);
    if (submission - __atomic_load_n(&region[r].wrote, __ATOMIC_RELAXED) < idle_for || mem_frozen(a)) return 0;
    // First this, then the look at the mark: pg_gpu_writes does the reverse, so one of the two sees the other.
    __atomic_store_n(&freezing, (uint32_t)r + 1, __ATOMIC_SEQ_CST);
    int tried = 0;
    if (__atomic_load_n(&region[r].gpu, __ATOMIC_SEQ_CST) > gpu_done) {
        __atomic_fetch_add(&stats.kept, 1, __ATOMIC_RELAXED);
    } else if (tried = 1, !mem_freeze(a)) {
        stats.refused++;
    } else {
        Writer w = writer_begin();
        ask(a, a + region_start(1), w.gen);     // what was written up to the moment it became read-only
        writer_end(w);
    }
    __atomic_store_n(&freezing, 0, __ATOMIC_SEQ_CST);
    return tried;
}

void pg_submission(void) {
    if (!idle_for) return;
    plat_mutex_lock(&watch);
    __atomic_store_n(&submission, submission + 1, __ATOMIC_RELAXED);
    uint64_t t0 = nwaiting ? plat_now_ns() : 0, gpu_done = nwaiting ? vk_sync_fence_done() : 0;
    for (int n = 0; nwaiting && n < PER_SUBMISSION && !stopped;) {
        uint32_t r = waiting[first_waiting];
        first_waiting = (first_waiting + 1) % WAITING, nwaiting--;
        if (!freeze(r, gpu_done)) continue;
        n++;
        if (!may_stop) continue;
        // On memory the driver has imported this can take tens of milliseconds. What is frozen stays frozen.
        uint64_t ns = plat_now_ns() - t0;
        if (ns >= 4000000) {
            stopped = 1, nwaiting = 0;
            rt_log("mem: stopped freezing regions after %.2f ms in one submission; the write watch goes on", ns / 1e6);
        } else if (ns >= 1000000) {
            break;
        }
    }
    plat_mutex_unlock(&watch);
}

void pg_gpu_writes(uint64_t lo, uint64_t hi, uint64_t value) {
    if (!idle_for || lo >= hi || hi > RT_ADDRESS_LIMIT) return;
    int frozen = 0;
    for (uint64_t r = lo >> PG_REGION_BITS; r <= (hi - 1) >> PG_REGION_BITS; r++) {
        uint64_t old = __atomic_load_n(&region[r].gpu, __ATOMIC_RELAXED);
        while (old < value && !__atomic_compare_exchange_n(&region[r].gpu, &old, value, 1, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED)) {}
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        if (__atomic_load_n(&freezing, __ATOMIC_SEQ_CST) == r + 1) {    // it may have missed the mark: let it finish
            plat_mutex_lock(&watch);
            plat_mutex_unlock(&watch);
        }
        frozen |= mem_frozen(region_start(r));
    }
    if (!frozen) return;
    mem_thaw(lo, hi - lo);
    __atomic_fetch_add(&stats.thawed, 1, __ATOMIC_RELAXED);
}

// ---- the frame-ahead check (vk_ahead.c)
uint32_t vk_mem_ahead_observe(const uint64_t (*iv)[2], int n, uint8_t *untracked) {
    plat_mutex_lock(&watch);
    Writer w = writer_begin();
    for (int i = 0; i < n; i++) {
        uint64_t lo = iv[i][0] & ~(PG_PAGE_SIZE - 1), hi = (iv[i][1] + PG_PAGE_SIZE - 1) & ~(PG_PAGE_SIZE - 1);
        untracked[i] = hi <= lo || hi > RT_ADDRESS_LIMIT || !ask_unfrozen(lo, hi, w.gen);
    }
    writer_end(w);
    plat_mutex_unlock(&watch);
    return pg_now();
}

uint64_t vk_mem_ahead_written(uint64_t lo, uint64_t hi, uint32_t since, void (*fn)(uint64_t, uint64_t, void *), void *arg) {
    uint64_t bytes = 0;
    if (hi > RT_ADDRESS_LIMIT) return 0;
    for (uint64_t a = lo, end; (a = pg_next(a, hi, since, &end)) < hi; a = end)
        for (uint64_t b; a < end; a = b) {      // page by page
            b = (a | (PG_PAGE_SIZE - 1)) + 1;
            if (b > end) b = end;
            if (fn) fn(a, b, arg);
            bytes += b - a;
        }
    return bytes;
}

// ---- the rest
void pg_stats(PgStats *s) {
    plat_mutex_lock(&watch);
    uint64_t kept = __atomic_exchange_n(&stats.kept, 0, __ATOMIC_RELAXED);
    uint64_t thawed = __atomic_exchange_n(&stats.thawed, 0, __ATOMIC_RELAXED);
    *s = stats, s->kept = kept, s->thawed = thawed;
    stats.asked = stats.bytes = stats.ns = stats.dirty_asked = stats.dirty_ns = stats.pages = stats.refused = 0;
    plat_mutex_unlock(&watch);
}

// The generations go on counting: a texture that outlives this must not find an old number again.
void pg_shutdown(void) {
    plat_mutex_lock(&watch);
    for (uint64_t r = 0; r < REGIONS; r++) {
        free(region[r].page);
        region[r].page = NULL, region[r].newest = 0, region[r].looked = 0;
    }
    nwaiting = 0;
    plat_mutex_unlock(&watch);
}
