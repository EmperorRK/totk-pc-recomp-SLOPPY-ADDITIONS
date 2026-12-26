// runtime/memory.c, mem_pages.c and mem_kernel.c: random memory SVCs against a model that has a record for every page, with
// blocks that freeze and thaw in between and the contents checked; then threads that write while blocks freeze, the pool, and
// the kernel region. Arguments: seed, rounds, game version.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "layout.h"
#include "platform/platform.h"

#define PG 0x1000ull
#define MB (1ull << 20)
#define BLOCK_2M (2 * MB)

static int failed;
static void expect(int holds, const char *f, ...) {
    if (holds || failed++ > 12) return;
    va_list a;
    va_start(a, f);
    printf("  wrong: "), vprintf(f, a), printf("\n");
    va_end(a);
}

// ---- the rest of the runtime
int game = 121;
const int rt_game_version = 121;   // the script compiles another value in for the other versions
unsigned rt_trace;
static char last_line[512];
static int verbose;
void rt_log(const char *f, ...) {
    va_list a;
    va_start(a, f);
    vsnprintf(last_line, sizeof last_line, f, a);
    va_end(a);
    if (verbose) puts(last_line);
}
void rt_fatal(const char *f, ...) {
    va_list a;
    va_start(a, f);
    printf("FATAL: "), vprintf(f, a), printf("\n");
    va_end(a);
    fflush(stdout);
    _Exit(70);
}
const char *cfg_get(const char *name) { return getenv(name); }
void cfg_init(void) {}
uint64_t res_heap_extra_bytes(void) { return 64 * MB; }
uint64_t res_grass_heap_extra_bytes(void) { return 2 * MB; }
uint64_t res_tex_heap_pool_bytes(void) { return 1500 * MB; }
uint64_t res_actor_heap_extra_bytes(void) { return 4 * MB; }
uint64_t mod_heaps_extra_bytes(void) { return 16 * MB; }
uint64_t res_coop_pool_extra_bytes(void) { return 8 * MB; }
static int heap_known;
int plugins_heap_known(void) { return heap_known; }
static int refuse_commits, waits;
int rt_oom_forced(int site) { return site == RT_OOM_COMMIT && refuse_commits > 0 && refuse_commits--; }
int rt_oom_wait(const char *what, uint64_t bytes, int (*retry)(void *), void *arg) {
    (void)what, (void)bytes;
    waits++;
    while (!retry(arg)) {}
    return 1;
}
static const RtLoaded mods[] = {
    {.name = "main", .base = MOD_MAIN_BASE, .size = 0x40000, .text_end = 0x9f0c, .data_off = 0x20000},
    {.name = "sdk", .base = MOD_MAIN_BASE + 0x50000, .size = 0x11000, .text_end = 0x3000, .data_off = 0x3000},
    {.name = "plugin0", .base = MOD_MAIN_BASE + 0x61000, .size = 0x3000, .text_end = 0x1000, .data_off = 0x2000},
};
const RtLayoutEntry rt_layout[] = {{"main", MOD_MAIN_BASE, 0x40000, 0, 0}, {"plugin0", MOD_MAIN_BASE + 0x61000, 0x3000, 0, 0}};
const int rt_layout_count = 2;
static int loaded;
int ldr_count(void) { return loaded; }
const RtLoaded *ldr_module(int i) { return &mods[i]; }
const char *ldr_describe(uint64_t a, char *buf, int n) { return snprintf(buf, (size_t)n, "%llx", (unsigned long long)a), buf; }

// ---- the model: regions, and records of the first pages of some
typedef struct { uint8_t state, perm, attr; uint64_t owner; } Kind;
typedef struct { uint64_t base, size, pages; Kind *page; Kind rest; uint64_t *stamp; } Region;
enum { LOW, HEAP, ALIAS, MODS, REGIONS = 16 };
static Region regions[REGIONS];
static int region_count;
static uint64_t image, mapped, heap_size, stamp;
static const RtGuestLayout *g;

static void region(uint64_t base, uint64_t size, uint64_t pages, Kind rest) {
    Region *r = &regions[region_count++];
    *r = (Region){base, size, pages, calloc(pages + 1, sizeof(Kind)), rest, calloc(pages + 1, 8)};
    for (uint64_t i = 0; i < pages; i++) r->page[i] = rest;
}
static Region *region_of(uint64_t a) {
    for (int i = 0; i < region_count; i++) if (a - regions[i].base < regions[i].size) return &regions[i];
    return NULL;
}
static Kind *kind_at(uint64_t a) {
    Region *r = region_of(a);
    uint64_t i = r ? (a - r->base) / PG : 0;
    return !r ? NULL : i < r->pages ? &r->page[i] : &r->rest;
}
static uint64_t *stamp_at(uint64_t a) {
    Region *r = region_of(a);
    return &r->stamp[(a - r->base) / PG];
}
static int same(const Kind *a, const Kind *b) { return a->state == b->state && a->perm == b->perm && a->attr == b->attr && a->owner == b->owner; }

static void check_query(uint64_t a) {
    RtMemoryInfo q;
    memset(&q, 0x5a, sizeof q);
    mem_query(a, &q);
    uint64_t lo = 0, hi = RT_ADDRESS_LIMIT;
    Kind k = {3, 5, 0, 0};
    Region *r = region_of(a);
    if (a >= RT_ADDRESS_LIMIT) {
        lo = RT_ADDRESS_LIMIT, hi = 0, k = (Kind){0x10, 0, 0, 0};
    } else if (r) {
        k = *kind_at(a);
        uint64_t i = (a - r->base) / PG, first = i < r->pages ? i : r->pages, end = i + 1;
        while (first && same(first - 1 < r->pages ? &r->page[first - 1] : &r->rest, &k)) first--;
        if (first == r->pages && i > first && !same(&r->rest, &k)) first = i;
        while (end < r->pages && same(&r->page[end], &k)) end++;
        if (end >= r->pages) end = same(&r->rest, &k) ? r->size / PG : r->pages;
        lo = r->base + first * PG, hi = r->base + end * PG;
    } else {
        for (int i = 0; i < region_count; i++) {
            uint64_t b = regions[i].base, e = b + regions[i].size;
            if (e <= a && e > lo) lo = e;
            if (b > a && b < hi) hi = b;
        }
    }
    expect(q.base == lo && q.base + q.size == hi && q.state == k.state && q.perm == k.perm && q.attr == k.attr && !q.ipc && !q.device && !q.pad,
           "QueryMemory %llx: %llx-%llx state %x perm %x attr %x, expected %llx-%llx %x %x %x", (unsigned long long)a, (unsigned long long)q.base,
           (unsigned long long)(q.base + q.size), q.state, q.perm, q.attr, (unsigned long long)lo, (unsigned long long)hi, k.state, k.perm, k.attr);
}

static uint64_t seed;
static uint64_t below(uint64_t n) {
    seed ^= seed << 13, seed ^= seed >> 7, seed ^= seed << 17;
    return (seed >> 11) % n;
}
static uint64_t *at(uint64_t a) { return (uint64_t *)(uintptr_t)a; }

// The page has what was written there last, and gets something new
static void use(uint64_t a) {
    expect(at(a)[0] == *stamp_at(a) && at(a)[511] == *stamp_at(a), "contents of %llx: %llx, not %llx", (unsigned long long)a, (unsigned long long)*at(a), (unsigned long long)*stamp_at(a));
    at(a)[0] = at(a)[511] = *stamp_at(a) = ++stamp;
}
static int host_state(uint64_t a) {
    uint64_t end;
    return plat_mem_state(a, a + PG, &end);
}
static int all(uint64_t a, uint64_t n, uint8_t state, int plain) {
    for (uint64_t p = a; p < a + n; p += PG) {
        const Kind *k = kind_at(p);
        if (!k || k->state != state || (plain && k->attr)) return 0;
    }
    return 1;
}
static void fill(uint64_t a, uint64_t n, Kind k, int fresh) {
    for (uint64_t p = a; p < a + n; p += PG) {
        *kind_at(p) = k;
        if (fresh) *stamp_at(p) = 0;
    }
}

enum { ALIAS_PAGES = 4096, STACK_PAGES = 512, HEAP_PAGES = 8192 };
typedef struct { uint64_t to, from, n; } Move;
static Move moves[4096];
static int move_count;
static int expected_code;
static void result(const char *what, uint32_t got, uint32_t want) { expect(got == want, "%s: %#x, expected %#x", what, got, want), expected_code = (int)want; }

static uint64_t some(uint64_t base, uint64_t pages) { return base + below(pages) * PG; }

static void one_call(void) {
    const Kind free_low = {0, 0, 0, 1}, normal_heap = {5, 3, 0, 2}, free_heap = {0, 0, 0, 2}, normal_alias = {5, 3, 0, 3}, free_alias = {0, 0, 0, 3};
    uint64_t a = some(g->alias.base, ALIAS_PAGES), n = (1 + below(below(4) ? 30 : 900)) * PG;
    if (a + n > g->alias.base + ALIAS_PAGES * PG) n = PG;
    switch (below(12)) {
    case 0: case 1: {   // MapPhysicalMemory
        uint64_t missing = 0;
        for (uint64_t p = a; p < a + n; p += PG) missing += kind_at(p)->state == 0 ? PG : 0;
        int fits = mapped + missing + heap_size + image <= g->pool;
        result("MapPhysicalMemory", mem_map_physical(a, n), fits ? 0 : 0x10801);
        for (uint64_t p = a; fits && p < a + n; p += PG) if (kind_at(p)->state == 0) {
            fill(p, PG, normal_alias, 1);
            expect(!mem_frozen(p), "a block with a new page is still frozen");
        }
        if (fits) mapped += missing;
        break;
    }
    case 2: {   // UnmapPhysicalMemory
        int moved = 0;
        for (uint64_t p = a; p < a + n; p += PG) moved |= kind_at(p)->attr == 4;
        result("UnmapPhysicalMemory", mem_unmap_physical(a, n), moved ? 0xdc01 : 0);
        for (uint64_t p = a; !moved && p < a + n; p += PG) if (kind_at(p)->state) mapped -= PG, *kind_at(p) = free_alias;
        break;
    }
    case 3: {   // SetHeapSize, not over a moved stack
        uint64_t size = below(HEAP_PAGES * PG / BLOCK_2M + 1) * BLOCK_2M, address = 0;
        if (!below(8)) size += PG;
        for (int i = 0; i < move_count; i++) if (moves[i].from - g->heap.base < heap_size && moves[i].from + moves[i].n > g->heap.base + size) return;
        int fine = size % BLOCK_2M == 0 && size + image <= g->pool;
        result("SetHeapSize", mem_set_heap_size(size, &address), fine ? 0 : 0xd401);
        if (!fine) break;
        expect(address == g->heap.base, "address of the heap");
        if (size > heap_size) fill(g->heap.base + heap_size, size - heap_size, normal_heap, 1);
        else fill(g->heap.base + size, heap_size - size, free_heap, 0);
        heap_size = size;
        break;
    }
    case 4: case 5: {   // MapMemory
        uint64_t to = some(g->stack.base, STACK_PAGES - 16), from = below(2) && heap_size ? some(g->heap.base, HEAP_PAGES) : a;
        n = (1 + below(16)) * PG;
        int in_heap = from >= g->heap.base && from + n <= g->heap.base + heap_size, in_alias = from >= g->alias.base && from < g->alias.base + ALIAS_PAGES * PG;
        int fine = (in_heap || in_alias) && all(to, n, 0, 1) && all(from, n, 5, 1);
        result("MapMemory", mem_map(to, from, n), fine ? 0 : 0xdc01);
        if (!fine) break;
        for (uint64_t p = 0; p < n; p += PG) *stamp_at(to + p) = *stamp_at(from + p);
        fill(to, n, (Kind){0xb, 3, 0, 1000 + from}, 0);
        fill(from, n, (Kind){5, 0, 4, 1000 + to}, 0);
        moves[move_count++] = (Move){to, from, n};
        break;
    }
    case 6: case 7: {   // UnmapMemory
        if (!move_count) break;
        int i = (int)below((uint64_t)move_count);
        Move m = moves[i];
        if (!below(4)) {
            if (below(2) && m.n > PG) result("UnmapMemory of a part", mem_unmap(m.to, m.from, m.n - PG), 0xd401);
            else {   // one of two results, by whether there is memory
                uint32_t got = mem_unmap(m.to, some(g->alias.base, 64), m.n);
                expect(got == 0xd401 || got == 0xdc01, "UnmapMemory to elsewhere: %#x", got);
            }
            break;
        }
        for (uint64_t p = 0; p < m.n; p += PG) use(m.to + p), *stamp_at(m.from + p) = *stamp_at(m.to + p);
        result("UnmapMemory", mem_unmap(m.to, m.from, m.n), 0);
        fill(m.to, m.n, free_low, 0);
        fill(m.from, m.n, m.from < g->alias.base ? normal_heap : normal_alias, 0);
        moves[i] = moves[--move_count];
        break;
    }
    case 8: {   // SetMemoryPermission and SetMemoryAttribute
        const RtLoaded *m = &mods[below(3)];
        a = some(m->base, m->size / PG), n = (1 + below(6)) * PG;
        int data = a - m->base >= m->data_off && n <= m->size - (a - m->base), open = data;
        for (uint64_t p = a; data && p < a + n; p += PG) open &= !(kind_at(p)->attr & 16);
        uint32_t perm = (uint32_t[]){0, 1, 3, 5}[below(4)];
        mem_plugin_writes = (int)below(2);
        if (below(30)) {
            uint32_t want = perm == 5 ? 0xd801 : open ? 0 : 0xd401;
            result("SetMemoryPermission", mem_set_permission(a, n, perm), want);
            for (uint64_t p = a; !want && p < a + n; p += PG) {
                kind_at(p)->perm = (uint8_t)perm;
                expect(host_state(p) == (perm == 3 || (perm == 1 && mem_plugin_writes) ? PLAT_PROT_RW : perm == 1 ? PLAT_PROT_READ : PLAT_PROT_NONE), "the host's permission of module data");
            }
        } else {
            result("SetMemoryAttribute", mem_set_attribute(a, n, 16, 16), data ? 0 : 0xd401);
            for (uint64_t p = a; data && p < a + n; p += PG) kind_at(p)->attr |= 16;
        }
        break;
    }
    case 9: case 10: {   // freeze a block, then write to it, thaw it, or leave it so
        uint64_t block = below(2) || mem_heap_lazy() ? g->alias.base + below(ALIAS_PAGES * PG / BLOCK_2M) * BLOCK_2M : g->heap.base + below(HEAP_PAGES * PG / BLOCK_2M) * BLOCK_2M;
        int possible = 0, impossible = 0, runs = 0, before = 0;
        for (uint64_t p = block; p < block + BLOCK_2M; p += PG) {
            int there = kind_at(p)->state == 5;
            possible |= there, impossible |= kind_at(p)->attr == 4;
            runs += there && !before, before = there;
        }
        int was = mem_frozen(block), is = mem_freeze(block);
        expect(is == mem_frozen(block), "mem_freeze and mem_frozen do not agree");
        expect(!is || (possible && !impossible), "a block froze that cannot");
        expect(is || was || !possible || impossible || runs > 16 || getenv("HELD"), "a block did not freeze");
        uint64_t frozen, froze, by_fault, by_others;
        mem_freeze_stats(&frozen, &froze, &by_fault, &by_others);
        for (uint64_t p = block; is && p < block + BLOCK_2M; p += PG)
            if (kind_at(p)->state == 5 && !below(5)) {
                expect(host_state(p) == PLAT_PROT_READ, "a frozen page is writable");
                use(p);
                expect(!mem_frozen(block), "a written block is still frozen");
                mem_freeze_stats(&frozen, &froze, &by_fault, &by_others);
                expect(by_fault == 1 && !froze && !by_others, "the count of thaws");
                break;
            }
        break;
    }
    case 11: {   // what is wrong from the start
        result("MapPhysicalMemory of nothing", mem_map_physical(a, 0), 0xcc01);
        result("UnmapPhysicalMemory, not aligned", mem_unmap_physical(a + 1, n), 0xcc01);
        result("MapPhysicalMemory beyond the region", mem_map_physical(g->alias.base + g->alias.size - PG, 2 * PG), 0xdc01);
        result("MapPhysicalMemory of the heap", mem_map_physical(g->heap.base, PG), 0xdc01);
        result("MapPhysicalMemory with a huge size", mem_map_physical(a, 0 - PG), 0xdc01);
        result("MapMemory, not aligned", mem_map(g->stack.base + 8, a, PG), 0xcc01);
        result("MapMemory outside the stack region", mem_map(g->stack.base - PG, a, PG), 0xdc01);
        result("SetMemoryPermission, not aligned", mem_set_permission(mods[0].base + 1, PG, 1), 0xcc01);
        result("SetMemoryPermission, wrong size", mem_set_permission(mods[0].base, 1, 1), 0xca01);
        result("SetMemoryPermission of the heap", mem_set_permission(g->heap.base, PG, 1), 0xd401);
        result("SetMemoryAttribute, uncached", mem_set_attribute(mods[0].base + 0x20000, PG, 8, 8), 0xd801);
        result("SetMemoryAttribute of a huge size", mem_set_attribute(mods[0].base + 0x20000, 0 - PG, 16, 16), 0xd401);
        result("SetHeapSize beyond the pool", mem_set_heap_size((g->pool & ~(BLOCK_2M - 1)) + BLOCK_2M, NULL), 0xd401);
        break;
    }
    }
}

// ---- threads: each writes its own words all over 32 MiB while the main thread freezes and counts pages
enum { WRITERS = 4, SPAN_PAGES = 4096 };
static uint64_t race_base;
static int stop;
static uint64_t written[WRITERS];
static void writer(void *arg) {
    int me = (int)(intptr_t)arg;
    uint64_t x = 88172645463325252ull + (uint64_t)me, n = 0;
    uint32_t *mine = calloc(SPAN_PAGES, 4);
    while (!__atomic_load_n(&stop, __ATOMIC_RELAXED)) {
        x ^= x << 13, x ^= x >> 7, x ^= x << 17;
        uint64_t page = (x >> 20) % SPAN_PAGES;
        uint32_t *word = (uint32_t *)(uintptr_t)(race_base + page * PG) + me;
        if (*word != mine[page]) { expect(0, "a write was lost"); break; }
        *word = ++mine[page];
        n++;
        if (n % 64 == 0) plat_sleep_ms(0);
    }
    for (uint64_t p = 0; p < SPAN_PAGES; p++) if (((uint32_t *)(uintptr_t)(race_base + p * PG))[me] != mine[p]) expect(0, "a write is missing at the end");
    written[me] = n;
    free(mine);
}
static void race(void) {
    race_base = g->alias.base + 1024 * MB;
    expect(!mem_map_physical(race_base, SPAN_PAGES * PG), "memory for the threads");
    PlatThread *t[WRITERS];
    for (int i = 0; i < WRITERS; i++) t[i] = plat_thread_new(writer, (void *)(intptr_t)i, "writer");
    static uint64_t pages[SPAN_PAGES];
    uint64_t froze = 0, end = plat_now_ms() + 1500;
    while (plat_now_ms() < end) {
        uint64_t b = race_base + below(SPAN_PAGES * PG / BLOCK_2M) * BLOCK_2M;
        froze += (uint64_t)mem_freeze(b);
        mem_written_pages(b, BLOCK_2M, pages, SPAN_PAGES);
        mem_map_physical(b, BLOCK_2M);
    }
    __atomic_store_n(&stop, 1, __ATOMIC_RELAXED);
    for (int i = 0; i < WRITERS; i++) plat_thread_join(t[i]);
    expect(froze > 20 && written[0] > 100, "the threads and the freezing did not meet (%llu, %llu)", (unsigned long long)froze, (unsigned long long)written[0]);
    mem_unmap_physical(race_base, SPAN_PAGES * PG);
}

static void rest(void) {
    // held awake by mem_thaw; written pages; a commit that is refused at first
    uint64_t a = g->alias.base + 2048 * MB, pages[8];
    refuse_commits = 3, waits = 0;
    result("MapPhysicalMemory while memory is short", mem_map_physical(a, 4 * MB), 0);
    expect(waits == 1 && !refuse_commits, "a refused commit waits");
    expect(mem_freeze(a) && !mem_freeze(a + PG) && !mem_freeze(a + 16 * MB) && !mem_freeze(mods[0].base) && mem_frozen(a + 5) && !mem_frozen(a + 2 * MB) && !mem_frozen(~0ull), "what can freeze");
    mem_thaw(a + MB, 2 * MB);
    expect(!mem_frozen(a) && host_state(a) == PLAT_PROT_RW && !mem_freeze(a) && !mem_freeze(a + 2 * MB), "a thawed block stays awake");
    mem_thaw(0, 0), mem_thaw(RT_ADDRESS_LIMIT + 5, 100), mem_thaw(RT_ADDRESS_LIMIT - PG, ~0ull);
    mem_written_pages(a, 4 * MB, (uint64_t[1024]){0}, 1024);
    *at(a + 0x5008) = 1, *at(a + 0x9000) = 2, *at(a + 0xa000) = 3;
    expect(mem_written_peek(a, MB, pages, 8) == 3 && mem_written_pages(a, MB, pages, 2) == 2 && pages[0] == a + 0x5000 && pages[1] == a + 0x9000 && mem_written_pages(a, MB, pages, 8) == 1 && pages[0] == a + 0xa000 && !mem_written_pages(a, MB, pages, 8), "the written pages");
    expect(mem_written_pages(mods[0].base, PG, pages, 8) == UINT64_MAX && !mem_written_pages(a, 0, pages, 8) && mem_written_pages(g->alias.base - PG, 2 * PG, pages, 8) == UINT64_MAX, "pages that are not watched");

    // readable
    mem_set_heap_size(4 * MB, NULL), heap_size = 4 * MB;
    expect(mem_guest_readable(g->heap.base + 4 * MB - 8, 8) && !mem_guest_readable(g->heap.base + 4 * MB - 8, 9) && mem_guest_readable(mods[0].base + 0x1000, 8) && !mem_guest_readable(0, 8) && !mem_guest_readable(~0ull, 8) && mem_guest_readable((uint64_t)(uintptr_t)&failed, 4) && mem_guest_readable(a, PG) && !mem_guest_readable(a + 8 * MB, 1), "what is readable");
    if (mem_heap_lazy()) {
        uint64_t faults, ns, committed, size;
        mem_set_heap_size(0, NULL), mem_set_heap_size(16 * MB, NULL);
        mem_heap_lazy_stats(&faults, &ns, &committed, &size);
        expect(size == 16 * MB && !committed && mem_heap_uncommitted() == 16 * MB, "a lazy heap begins empty");
        expect(*at(g->heap.base + 5 * MB + 16) == 0 && mem_heap_uncommitted() == 15 * MB && host_state(g->heap.base + 4 * MB) == PLAT_MEM_RESERVED, "its first read");
        mem_heap_commit(g->heap.base + 7 * MB - 1, 2);
        expect(mem_heap_uncommitted() == 13 * MB, "a range for a file");
        mem_thaw(g->heap.base + 15 * MB, 100 * MB), mem_heap_commit(g->heap.base - MB, MB), mem_heap_commit(g->heap.base + 16 * MB, MB), mem_heap_commit(0, 0);
        expect(mem_heap_uncommitted() == 12 * MB, "ranges over its ends");
        mem_set_heap_size(6 * MB, NULL);
        expect(mem_heap_uncommitted() == 5 * MB, "it shrinks");
        mem_set_heap_size(4 * MB, NULL);
    }

    // the main thread's stack, which the kernel makes
    uint64_t end = g->stack.base + g->stack.size, at = end - MB;
    result("the heap for a stack", mem_set_heap_size(8 * MB, NULL), 0);
    mem_main_stack(at, MB);
    RtMemoryInfo below_it, itself, above_it;
    mem_query(at - 1, &below_it), mem_query(at + 5, &itself), mem_query(end, &above_it);
    expect(itself.base == at && itself.size == MB && itself.state == 0xb && itself.perm == 3 && !itself.attr && below_it.base + below_it.size == at && !below_it.state &&
           above_it.base == end && !above_it.state, "the main thread's stack");
    *(volatile char *)(uintptr_t)at = 1, *(volatile char *)(uintptr_t)(end - 1) = 1;
    result("a stack over it", mem_map(at - PG, g->heap.base, 2 * PG), 0xd401);
    result("a stack in it", mem_map(at + PG, g->heap.base, PG), 0xd401);
    result("a stack under it", mem_map(at - PG, g->heap.base, PG), 0);
    result("that one unmapped", mem_unmap(at - PG, g->heap.base, PG), 0);
    result("it unmapped", mem_unmap(at, g->heap.base, MB), 0xd401);
    result("no heap", mem_set_heap_size(0, NULL), 0);

    // the kernel region
    enum { BLOCKS = 300 };
    static struct { uint8_t *p; uint64_t size; } b[BLOCKS];
    for (int i = 0; i < 6000; i++) {
        int k = (int)below(BLOCKS);
        if (b[k].p) {
            for (uint64_t j = 0; j < b[k].size; j += 61) if (b[k].p[j] != (uint8_t)k) { expect(0, "two blocks of the kernel region overlap"); break; }
            mem_kernel_free(b[k].p, b[k].size), b[k].p = NULL;
        } else {
            uint64_t align = 1ull << below(17), size = below(6) ? below(3000) : below(200000);
            b[k].p = mem_kernel_alloc(size, align), b[k].size = size;
            expect(!((uintptr_t)b[k].p % align) && (uintptr_t)b[k].p - RT_KERNEL_BASE < RT_KERNEL_SIZE, "a block of the kernel region is misplaced");
            for (uint64_t j = 0; j < size; j++) if (b[k].p[j]) { expect(0, "a block of the kernel region is not empty"); break; }
            memset(b[k].p, k, size);
        }
    }
    void *p = mem_kernel_alloc(0x200, 16);
    mem_kernel_free(p, 0x200), mem_kernel_free(NULL, 5);
    expect(mem_kernel_alloc(0x200, 16) == p, "a freed block is used again");
}

int main(int argc, char **argv) {
    seed = argc > 1 ? strtoull(argv[1], NULL, 0) * 0x9e3779b97f4a7c15ull + 1 : 1;
    int rounds = argc > 2 ? atoi(argv[2]) : 20000;
    heap_known = getenv("HEAP_KNOWN") != NULL;
    mem_init(), mem_init();
    g = mem_layout();
    uint64_t v, low = g->aslr.base, more = 1522 * MB;
    expect(g->stack.base == low + 256 * MB && g->stack.size == 256 * MB && g->heap.base == low + 768 * MB && g->heap.size == 4096 * MB + more &&
           g->alias.size == 65536 * MB && !(g->alias.base % (4096 * MB)) && g->alias.base >= low + 8192 * MB && !(low % (1024 * MB)) &&
           g->aslr.size == RT_ADDRESS_LIMIT - low, "the layout");
    if (!getenv("TOTK_APP_POOL")) expect(g->pool == 0xCD500000 + 64 * MB + more + 8 * MB, "the pool at first");
    for (int i = 0; i < 3; i++) if (!plat_mem_commit(mods[i].base, mods[i].size)) return printf("no memory for the modules\n"), 2;
    for (int i = 0; i < 3; i++) plat_mem_protect(mods[i].base, mods[i].data_off, PLAT_PROT_READ), image += mods[i].size;

    // before the modules are there, then with them
    region(low, 768 * MB, 0, (Kind){0, 0, 0, 1});
    regions[LOW].pages = (256 * MB) / PG + STACK_PAGES;
    regions[LOW].page = calloc(regions[LOW].pages, sizeof(Kind)), regions[LOW].stamp = calloc(regions[LOW].pages, 8);
    for (uint64_t i = 0; i < regions[LOW].pages; i++) regions[LOW].page[i] = regions[LOW].rest;
    region(g->heap.base, 8192 * MB - 768 * MB, HEAP_PAGES, (Kind){0, 0, 0, 2});
    region(g->alias.base, g->alias.size, ALIAS_PAGES, (Kind){0, 0, 0, 3});
    region(0, low, 0, (Kind){0, 0, 0, 4});
    region(RT_KERNEL_BASE, RT_KERNEL_SIZE, 0, (Kind){0xc, 3, 0, 5});
    region(RT_HOSTFN_BASE, RT_HOSTFN_SIZE, 0, (Kind){0x10, 0, 0, 6});
    check_query(mods[0].base), check_query(low), check_query(g->heap.base), check_query(0);
    loaded = 3;
    for (int i = 0; i < 3; i++) {
        region(mods[i].base, mods[i].size, mods[i].size / PG, (Kind){4, 3, 0, 7});
        for (uint64_t p = 0; p < mods[i].data_off / PG; p++) regions[region_count - 1].page[p] = (Kind){3, p * PG < mods[i].text_end ? 5 : 1, 0, 7};
    }

    // the pool, held down on 1.2.1 only
    uint64_t whole = g->pool - 8 * MB, most = (image + 0xfff & ~0xfffull) + 3008 * MB + 0x4355c000;
    int held = rt_game_version == 121 && !heap_known && !getenv("TOTK_APP_POOL") && whole + 8 * MB > most;
    expect(mem_info(6, &v) && v == (held ? most - 8 * MB : whole) && mem_info(21, &v) && v == (held ? most - 8 * MB : whole), "the pool: %llx", (unsigned long long)v);
    const uint64_t info[][2] = {{2, g->alias.base}, {3, g->alias.size}, {4, g->heap.base}, {5, g->heap.size}, {7, image}, {12, low}, {13, g->aslr.size}, {14, g->stack.base}, {15, g->stack.size}, {16, 32 * MB}, {17, 4096 * 24 + 16 * MB}, {22, image}, {28, 0}};
    for (size_t i = 0; i < sizeof info / sizeof *info; i++) expect(mem_info((uint32_t)info[i][0], &v) && v == info[i][1], "GetInfo %d", (int)info[i][0]);
    for (uint32_t i = 0; i < 40; i++) if (!mem_info(i, &v)) expect(i < 2 || i == 8 || i == 9 || i == 10 || i == 11 || (i > 17 && i != 21 && i != 22 && i != 28), "GetInfo %u is missing", i);
    expect(!mem_info(18, &v) && !mem_info(0, &v), "GetInfo of something else");

    for (int i = 0; i < rounds && failed < 12; i++) {
        one_call();
        uint64_t spot[] = {some(g->alias.base, ALIAS_PAGES + 8), some(g->stack.base - 4 * PG, STACK_PAGES + 8), some(g->heap.base, HEAP_PAGES + 8), some(mods[0].base, 0x70), below(1ull << 40)};
        check_query(spot[below(5)] + below(PG));
        uint64_t p = spot[below(3)];
        const Kind *k = kind_at(p);
        if (k->perm == 3) use(p);
        else expect(host_state(p) == (k->attr == 4 ? PLAT_PROT_NONE : PLAT_MEM_RESERVED), "the host's state of a page without access");
        mem_info(7, &v);
        expect(v == image + heap_size + mapped, "the memory in use");
    }
    while (move_count--) result("the last UnmapMemory", mem_unmap(moves[move_count].to, moves[move_count].from, moves[move_count].n), 0);
    result("the last UnmapPhysicalMemory", mem_unmap_physical(g->alias.base, ALIAS_PAGES * PG), 0);
    result("the last SetHeapSize", mem_set_heap_size(0, NULL), 0);
    expect(mem_info(7, &v) && v == image, "nothing is in use at the end");
    if (failed < 12) race(), rest();
    printf("memory: %d failed\n", failed);
    return failed != 0;
}
