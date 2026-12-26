// Runs runtime/vk_pagegen.c against memory that several threads write while others copy from it. The write watch and the
// protection of the operating system are imitated here. What must hold:
//   a write that was over when a reader asked is in the bytes the reader copies after it was told "written"
//   a reader is not told "written" again for nothing
//   a region is never read-only while the GPU may write it
// Compile with a runtime file's flags: clang <flags> tests/pagegen_test.c runtime/vk_pagegen.c <platform> -o t && ./t
#include "vk_pagegen.h"
#include "host.h"
#include "platform/platform.h"
#include "vk.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { printf("line %d: %s\n", __LINE__, #c); fflush(stdout); _Exit(1); } } while (0)
void rt_fatal(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); puts(" (fatal)"); fflush(stdout); _Exit(2); }
static int stop_lines;
void rt_log(const char *f, ...) { stop_lines += strstr(f, "stopped freezing") != NULL; }

// ---- memory: 24 regions, the last two not watched. A page's bytes are one counter.
enum { REGIONS = 24, WATCHED = 22, PAGES = 512, ALL = REGIONS * PAGES };
#define BASE (7ull << 30)
static uint64_t bytes_[ALL], written[ALL];     // written: the counter as of the last write that is over and reported
static uint8_t dirty[ALL];
static struct { PlatMutex lock; int frozen, gpu; } reg[REGIONS];   // gpu: writes of the GPU on their way
static int freeze_ns, freezes, refuse;
static uint64_t done_value, asked_pages;

static uint32_t page_of(uint64_t a) { CHECK(a >= BASE && a < BASE + ((uint64_t)ALL << 12)); return (uint32_t)((a - BASE) >> 12); }

uint64_t mem_written_pages(uint64_t addr, uint64_t size, uint64_t *pages, uint64_t max) {
    uint32_t p0 = page_of(addr), p1 = page_of(addr + size - 1);
    __atomic_fetch_add(&asked_pages, p1 - p0 + 1, __ATOMIC_RELAXED);
    if (p1 >= WATCHED * PAGES) return UINT64_MAX;
    uint64_t n = 0;
    for (uint32_t p = p0; p <= p1 && n < max; p++)
        if (__atomic_exchange_n(&dirty[p], 0, __ATOMIC_SEQ_CST)) pages[n++] = BASE + ((uint64_t)p << 12);
    return n;
}
uint64_t mem_written_peek(uint64_t addr, uint64_t size, uint64_t *pages, uint64_t max) {
    (void)size, (void)pages, (void)max;
    uint32_t p = page_of(addr);
    return p >= WATCHED * PAGES ? UINT64_MAX : __atomic_load_n(&dirty[p], __ATOMIC_SEQ_CST);
}
int mem_frozen(uint64_t a) { return __atomic_load_n(&reg[page_of(a) / PAGES].frozen, __ATOMIC_SEQ_CST); }
int mem_freeze(uint64_t a) {
    uint32_t r = page_of(a) / PAGES;
    if (r >= WATCHED || refuse) return 0;
    if (freeze_ns) plat_sleep_ms((uint32_t)(freeze_ns / 1000000));
    plat_mutex_lock(&reg[r].lock);
    __atomic_store_n(&reg[r].frozen, 1, __ATOMIC_SEQ_CST);
    freezes++;
    plat_mutex_unlock(&reg[r].lock);
    return 1;
}
void mem_thaw(uint64_t a, uint64_t n) {
    for (uint32_t r = page_of(a) / PAGES; r <= page_of(a + n - 1) / PAGES; r++) {
        plat_mutex_lock(&reg[r].lock);
        __atomic_store_n(&reg[r].frozen, 0, __ATOMIC_SEQ_CST);
        plat_mutex_unlock(&reg[r].lock);
    }
}
uint64_t vk_sync_fence_done(void) { return __atomic_load_n(&done_value, __ATOMIC_SEQ_CST); }

static _Thread_local uint64_t x = 88172645463325252ull;
static uint32_t rnd(uint32_t n) { x ^= x << 13, x ^= x >> 7, x ^= x << 17; return (uint32_t)(x >> 24) % n; }

static void max64(uint64_t *p, uint64_t v) {
    uint64_t o = __atomic_load_n(p, __ATOMIC_RELAXED);
    while (o < v && !__atomic_compare_exchange_n(p, &o, v, 1, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED)) {}
}

// A program writes: a frozen region is thawed by the fault, and the watch sees the page.
static void cpu_write(uint32_t p) {
    uint32_t r = p / PAGES;
    plat_mutex_lock_shared(&reg[r].lock);
    while (reg[r].frozen) {
        plat_mutex_unlock_shared(&reg[r].lock);
        mem_thaw(BASE + ((uint64_t)p << 12), 1);
        plat_mutex_lock_shared(&reg[r].lock);
    }
    uint64_t v = __atomic_add_fetch(&bytes_[p], 1, __ATOMIC_SEQ_CST);
    __atomic_store_n(&dirty[p], 1, __ATOMIC_SEQ_CST);
    plat_mutex_unlock_shared(&reg[r].lock);
    max64(&written[p], v);
}
// Something the watch does not see writes, and says so.
static void other_write(uint32_t p, uint32_t n) {
    uint64_t v[64];
    for (uint32_t i = 0; i < n; i++) v[i] = __atomic_add_fetch(&bytes_[p + i], 1, __ATOMIC_SEQ_CST);
    vk_guest_written(BASE + ((uint64_t)p << 12) + 5, ((uint64_t)n << 12) - 9);
    for (uint32_t i = 0; i < n; i++) max64(&written[p + i], v[i]);
}

// ---- one thread: every answer against a plain model
static void alone(void) {
    static uint32_t copied[ALL];        // model: the bytes seen at `since`
    static uint64_t seen[ALL];
    uint32_t since = 0, now, epoch = 1;
    pg_init(3, 1);
    for (int step = 0; step < 60000; step++) {
        uint32_t p = rnd(4) ? rnd(3000) : rnd(ALL), n = 1 + rnd(rnd(8) ? 8 : 60);
        if (p + n > ALL) n = ALL - p;
        switch (rnd(6)) {
        case 0: case 1: for (uint32_t i = 0; i < n; i++) cpu_write(p + i); break;
        case 2: other_write(p, n); break;
        case 3: epoch++, pg_submission(); break;
        case 4: {   // all of it, by runs
            uint64_t lo = BASE + 100, hi = BASE + ((uint64_t)WATCHED * PAGES << 12) - 77, end;
            epoch++;
            CHECK(pg_look(lo, hi, epoch));
            uint32_t next = pg_now(), at = 0;
            for (uint64_t a = lo; (a = pg_next(a, hi, since, &end)) < hi; a = end) {
                uint32_t q0 = page_of(a), q1 = page_of(end - 1);
                CHECK(a >= lo && end > a && (a == lo || !(a & 4095)) && (end == hi || !(end & 4095)));
                for (; at < q0; at++) CHECK(seen[at] == bytes_[at]);
                for (; at <= q1; at++) { CHECK(seen[at] != bytes_[at]); seen[at] = bytes_[at]; }
                CHECK(at == WATCHED * PAGES || seen[at] == bytes_[at]);      // runs are as long as they can be
            }
            for (; at < WATCHED * PAGES; at++) CHECK(seen[at] == bytes_[at]);
            since = next;
            break;
        }
        case 5: {   // one range, exact or by epoch
            uint64_t a = BASE + ((uint64_t)p << 12) + rnd(4096), len = (uint64_t)n << 12;
            if (a + len > BASE + ((uint64_t)ALL << 12)) break;
            uint32_t q1 = page_of(a + len - 1), g = copied[p];
            static uint64_t was[PAGES];
            int exact = rnd(2);
            if (!exact) epoch++;
            int r = exact ? vk_mem_changed(a, len, 0, &g) : vk_mem_changed_snap(a, len, 0, epoch, &g);
            CHECK((r < 0) == (q1 >= WATCHED * PAGES));
            if (r < 0) break;
            for (uint32_t q = p; q <= q1; q++) was[q - p] = bytes_[q];
            CHECK(!vk_mem_changed(a, len, g, &now));
            uint32_t w = p + rnd(q1 - p + 1), hit = rnd(3);
            if (hit == 1) cpu_write(w);
            if (hit == 2) other_write(w, 1);
            CHECK(vk_mem_newest(BASE + ((uint64_t)w << 12), 1) > g == (hit == 2));
            epoch++;
            CHECK(vk_mem_changed_snap(a, len, g, epoch, &now) == !!hit);
            CHECK(!vk_mem_changed_snap(a, len, now, epoch, &g));
            uint32_t r0 = (uint32_t)(a >> 21), rn = (uint32_t)((a + len - 1) >> 21) - r0 + 1;
            CHECK(vk_mem_snap_clean(r0, rn, now, epoch) == VK_SNAP_CLEAN);
            CHECK(vk_mem_snap_clean(r0, rn, now, epoch + 1) == VK_SNAP_UNSNAPPED);
            if (hit) CHECK(vk_mem_snap_clean(r0, rn, now - 1, epoch) == VK_SNAP_WRITTEN);
            break;
        }
        }
    }
    // The last two regions are not watched
    CHECK(vk_mem_changed(BASE + ((uint64_t)WATCHED * PAGES << 12) - 4096, 8192, 0, &now) == -1);
    CHECK(pg_look(BASE + ((uint64_t)(WATCHED - 1) * PAGES << 12), BASE + ((uint64_t)WATCHED * PAGES << 12) + 1, ++epoch) == 0);
    CHECK(vk_mem_snap_clean((uint32_t)(BASE >> 21) + WATCHED, 1, now, epoch) == VK_SNAP_UNTRACKED);
    CHECK(vk_mem_snap_clean((uint32_t)(BASE >> 21) + WATCHED - 1, 1, UINT32_MAX, epoch) == VK_SNAP_CLEAN);
    CHECK(vk_mem_changed(BASE, 0, 77, &now) == 0 && now == 77);
    // A question whose answer does not fit into one list
    for (uint32_t p = 0; p < 5 * PAGES; p++) cpu_write(p);
    uint32_t g = pg_now();
    CHECK(vk_mem_changed(BASE, 4 * PAGES * 4096ull, g, &now) == 1);
    CHECK(vk_mem_changed(BASE + 4 * PAGES * 4096ull - 4096, 4096, now, &now) == 0);
    CHECK(vk_mem_newest(BASE + 4 * PAGES * 4096ull - 4096, 4096) > g);
    CHECK(vk_mem_changed(BASE + 4 * PAGES * 4096ull, 4096, now, &now) == 1);
    CHECK(!pg_page_written(BASE, now));
    cpu_write(0);
    CHECK(pg_page_written(BASE + 7, now) && dirty[0]);
}

// ---- freezing
static void freezing(void) {
    uint32_t epoch = 100000000, now;
    uint64_t all = (uint64_t)WATCHED * PAGES << 12;
    pg_init(5, 1);
    for (int i = 0; i < 12; i++) pg_submission(), pg_look(BASE, BASE + all, ++epoch);
    for (int r = 0; r < WATCHED; r++) CHECK(reg[r].frozen);
    asked_pages = 0;
    CHECK(pg_look(BASE, BASE + all, ++epoch) && !asked_pages);
    now = pg_now();
    cpu_write(3 * PAGES + 9);
    CHECK(!reg[3].frozen && vk_mem_changed(BASE, all, now, &now) == 1 && asked_pages == PAGES);
    done_value = 10;
    pg_gpu_writes(BASE + (5ull * PAGES << 12) - 8, BASE + (5ull * PAGES << 12) + 8, 11);
    CHECK(!reg[4].frozen && !reg[5].frozen && reg[6].frozen);
    for (int i = 0; i < 12; i++) pg_submission(), pg_look(BASE, BASE + all, ++epoch);
    CHECK(reg[3].frozen && !reg[4].frozen && !reg[5].frozen);
    done_value = 11;
    for (int i = 0; i < 12; i++) pg_submission(), pg_look(BASE, BASE + all, ++epoch);
    CHECK(reg[4].frozen && reg[5].frozen);
    // Written after it was chosen for freezing: it stays writable
    cpu_write(7 * PAGES);
    pg_look(BASE, BASE + all, ++epoch);
    for (int i = 0; i < 5; i++) pg_submission();
    CHECK(!reg[7].frozen);
    pg_look(BASE, BASE + all, ++epoch);
    cpu_write(7 * PAGES);
    vk_mem_changed(BASE + (7ull * PAGES << 12), 4096, now, &now);
    pg_submission();
    CHECK(!reg[7].frozen);
    PgStats s;
    pg_stats(&s), pg_stats(&s);
    CHECK(!s.asked && !s.kept && !s.thawed);
    // Too slow: it stops, and what is frozen stays
    mem_thaw(BASE, all);
    freeze_ns = 6000000, freezes = 0;
    pg_init(5, 0);
    for (int i = 0; i < 24; i++) pg_submission(), pg_look(BASE, BASE + all, ++epoch);
    CHECK(freezes == 1 && stop_lines == 1);
    freeze_ns = 0, freezes = 0;
    pg_init(0, 1);
    mem_thaw(BASE, all);
    for (int i = 0; i < 12; i++) pg_submission(), pg_look(BASE, BASE + all, ++epoch);
    CHECK(!freezes);
}

// ---- many threads
enum { VIEWS = 40 };
static uint32_t epoch_now = 200000000;
static uint64_t at_epoch[ALL];              // written[] when the epoch began
static PlatMutex epoch_lock = PLAT_MUTEX_INIT;
static int over;
static uint64_t copies, wasted, checks_;

static void writer(void *arg) {
    x += (uintptr_t)arg * 7919;
    while (!__atomic_load_n(&over, __ATOMIC_RELAXED)) {
        // A few regions at a time, so the others come to rest and are frozen
        uint32_t group = __atomic_load_n(&epoch_now, __ATOMIC_RELAXED) / 4;
        uint32_t p = (group * 5 + rnd(5)) % WATCHED * PAGES + rnd(24);
        if (rnd(2)) cpu_write(p);
        else other_write(p, 1 + rnd(8));
        if (!rnd(64)) plat_yield();
    }
}

static void reader(void *arg) {
    x += (uintptr_t)arg * 104729;
    static struct { uint64_t have[32]; uint32_t since; } all_views[8][VIEWS];
    typeof(&all_views[0][0]) v = all_views[(uintptr_t)arg & 7];
    while (!__atomic_load_n(&over, __ATOMIC_RELAXED)) {
        uint32_t i = rnd(VIEWS), p = i % WATCHED * PAGES + i % 5, n = 4 + i % 20, now;
        uint64_t must[32], a = BASE + ((uint64_t)p << 12);
        int exact = !rnd(4), r;
        if (exact) {
            for (uint32_t k = 0; k < n; k++) must[k] = __atomic_load_n(&written[p + k], __ATOMIC_SEQ_CST);
            r = vk_mem_changed(a, (uint64_t)n << 12, v[i].since, &now);
        } else {    // what was written when this submission began
            plat_mutex_lock_shared(&epoch_lock);
            for (uint32_t k = 0; k < n; k++) must[k] = at_epoch[p + k];
            r = vk_mem_changed_snap(a, (uint64_t)n << 12, v[i].since, epoch_now, &now);
            plat_mutex_unlock_shared(&epoch_lock);
        }
        CHECK(r >= 0);
        __atomic_fetch_add(&checks_, 1, __ATOMIC_RELAXED);
        int differs = 0;
        if (r) for (uint32_t k = 0; k < n; k++) {
            uint64_t b = __atomic_load_n(&bytes_[p + k], __ATOMIC_SEQ_CST);
            differs |= b != v[i].have[k];
            v[i].have[k] = b;
        }
        if (r) __atomic_fetch_add(&copies, 1, __ATOMIC_RELAXED);
        if (r && !differs) __atomic_fetch_add(&wasted, 1, __ATOMIC_RELAXED);
        v[i].since = now;
        for (uint32_t k = 0; k < n; k++) CHECK(v[i].have[k] >= must[k]);
    }
}

static void gpu(void *arg) {       // records writes of the submission that will be done next
    x += (uintptr_t)arg * 31337;
    while (!__atomic_load_n(&over, __ATOMIC_RELAXED)) {
        plat_mutex_lock_shared(&epoch_lock);        // the value does not finish while this holds
        uint32_t r = rnd(WATCHED);
        uint64_t a = BASE + ((uint64_t)r * PAGES << 12);
        pg_gpu_writes(a + rnd(4096), a + 8192, __atomic_load_n(&done_value, __ATOMIC_SEQ_CST) + 1);
        for (int i = 0; i < 200; i++) CHECK(!mem_frozen(a));
        plat_mutex_unlock_shared(&epoch_lock);
    }
}

static void freezer(void *arg) {   // as hard as it can be: also while the others are inside
    (void)arg;
    while (!__atomic_load_n(&over, __ATOMIC_RELAXED)) pg_submission();
}

static void together(void) {
    pg_init(1, 1);
    PlatThread *t[10];
    int n = 0;
    for (uintptr_t i = 1; i <= 3; i++) t[n++] = plat_thread_new(writer, (void *)i, "writer");
    for (uintptr_t i = 1; i <= 4; i++) t[n++] = plat_thread_new(reader, (void *)i, "reader");
    t[n++] = plat_thread_new(gpu, (void *)1, "gpu");
    t[n++] = plat_thread_new(freezer, NULL, "freezer");
    uint64_t t0 = plat_now_ms();
    int epochs = 0;
    while (plat_now_ms() - t0 < 4000) {
        plat_mutex_lock(&epoch_lock);
        for (uint32_t p = 0; p < WATCHED * PAGES; p++) at_epoch[p] = __atomic_load_n(&written[p], __ATOMIC_SEQ_CST);
        epoch_now++, epochs++;
        __atomic_fetch_add(&done_value, 1, __ATOMIC_SEQ_CST);
        plat_mutex_unlock(&epoch_lock);
        plat_sleep_ms(1);
    }
    over = 1;
    while (n) plat_thread_join(t[--n]);
    printf("%d submissions, %llu checks, %llu copies, %llu of them for nothing, %d freezes, generation %u\n", epochs,
           (unsigned long long)checks_, (unsigned long long)copies, (unsigned long long)wasted, freezes, pg_now());
    CHECK(checks_ > 10000 && copies > 1000 && freezes > 100);
}

int main(void) {
    for (int r = 0; r < REGIONS; r++) reg[r].lock = (PlatMutex)PLAT_MUTEX_INIT;
    alone();
    freezing();
    together();
    pg_shutdown();
    puts("ok");
    return 0;
}
