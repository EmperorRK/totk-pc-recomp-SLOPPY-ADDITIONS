// Runs runtime/vk_poolmap.c against the index of all pools (nvn_pool_index.h), which has to give the same pool for every
// address, then with threads that ask while pools come and go.
// clang <a runtime file's flags> tests/poolmap_test.c runtime/vk_poolmap.c <platform>
#include "vk_poolmap.h"
#include "nvn_pool_index.h"
#include "platform/platform.h"
#include <stdarg.h>
#include <stdio.h>

#define CHECK(c) do { if (!(c)) { printf("line %d: %s\n", __LINE__, #c); fflush(stdout); _Exit(1); } } while (0)
void rt_fatal(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); puts(" (fatal)"); fflush(stdout); _Exit(2); }

static uint32_t rnd(uint64_t *x, uint32_t n) { *x ^= *x << 13, *x ^= *x >> 7, *x ^= *x << 17; return (uint32_t)(*x >> 24) % n; }

typedef struct { int number, ask, used; uint64_t lo, hi; } Pool;
enum { MOST = 4000 };
static Pool *pools[MOST];
static int npools;
static pidx idx;

// Whose a span is can be told from every part of it.
static PmPool of(const Pool *p) {
    uint64_t k = (uint64_t)(uintptr_t)p;
    int dev = (int)(p->lo >> 12 & 1);
    return (PmPool){p->lo, p->hi, p->lo & ~0xfffull, (p->hi + 0xfff) & ~0xfffull, (VkBuffer)(k + 1), dev ? (VmaAllocation)(k + 2) : NULL,
                    dev ? NULL : (void *)p, dev ? VK_MCLS_DEVICE : VK_MCLS_HOST_CACHED, p->ask};
}

static Pool *add(uint64_t lo, uint64_t hi, int ask) {
    Pool *p = calloc(1, sizeof *p);
    *p = (Pool){.lo = lo, .hi = hi, .ask = ask};
    PmPool m = of(p);
    pidx_ent e = {.lo = lo, .hi = hi, .buf = p, .key = p};
    pidx_insert(&idx, &e);
    p->number = pm_add(&m);
    pools[npools++] = p;
    return p;
}
static void drop(int i) {
    Pool *p = pools[i];
    pools[i] = pools[--npools];
    pidx_remove(&idx, p, NULL);
    int used = pm_remove(p->number);
    CHECK(used == p->used || !p->number);
    free(p);
}

static int asked, answered;
static void compare(uint64_t at, uint64_t n) {
    VkMemSpan s, want = {0};
    memset(&s, 0x5a, sizeof s);
    const pidx_ent *e = pidx_find(&idx, at, n);
    Pool *p = e ? e->buf : NULL;
    int got = pm_find(at, n, &s);
    asked++, answered += got;
    if (!got) {     // it may only have nothing to say where there is nothing, or at the very end of a pool
        CHECK(!p || p->ask || !n);
        return;
    }
    CHECK(p && !p->ask);
    PmPool m = of(p);
    want.buffer = m.buffer, want.offset = at - m.base, want.avail = m.end - at, want.alloc = m.alloc, want.cls = m.cls, want.pool = m.pool;
    want.alloc_offset = m.alloc ? want.offset : 0;
    CHECK(s.buffer == want.buffer && s.offset == want.offset && s.avail == want.avail && s.alloc == want.alloc);
    CHECK(s.cls == want.cls && s.pool == want.pool && s.alloc_offset == want.alloc_offset);
    p->used = 1;
}

static void against_index(void) {
    uint64_t x = 88172645463325252ull;
    int crowd = 0;
    for (int step = 0; step < 60000; step++) {
        uint64_t space = 0x2000000000ull + (step / 10000 & 1 ? 0 : (1ull << 30) - (2 << 20)), g = pm_gen();
        CHECK(!(g & 1));
        if (rnd(&x, 3) == 0) {
            pm_begin();
            VkMemSpan s;
            CHECK(!pm_find(space, 1, &s) && pm_gen() != g);
            if (npools < 3000 && rnd(&x, 100) < (step / 20000 & 1 ? 40 : 60)) {
                uint64_t lo = space + (uint64_t)rnd(&x, 4 << 20), n = 1 + rnd(&x, rnd(&x, 8) ? 20000 : 3 << 20);
                if (rnd(&x, 4) == 0 && npools) lo = pools[rnd(&x, (uint32_t)npools)]->lo;      // begins where another does
                if (rnd(&x, 2)) lo &= ~0xfffull, n = (n + 0xfff) & ~0xfffull;
                add(lo, lo + n, rnd(&x, 12) == 0);
            } else if (npools) {
                int i = (int)rnd(&x, (uint32_t)npools);
                if (rnd(&x, 6)) drop(i);
                else pools[i]->ask = 1, pm_ask(pools[i]->number);
            }
            pm_end();
            CHECK(pm_gen() != g);
        }
        if (npools > crowd) crowd = npools;
        for (int k = 0; k < 6 && npools; k++) {
            const Pool *p = pools[rnd(&x, (uint32_t)npools)];
            uint64_t at = p->lo + rnd(&x, (uint32_t)(p->hi - p->lo)), n = rnd(&x, 3) ? rnd(&x, 5000) : p->hi - at;
            switch (rnd(&x, 10)) {
            case 0: at = p->hi, n = 0; break;
            case 1: at = p->lo, n = p->hi - p->lo; break;
            case 2: n = p->hi - at + 1; break;
            case 3: at = p->lo - 1, n = 1; break;
            case 4: at = space + rnd(&x, 4 << 20); break;
            }
            compare(at, n);
        }
    }
    compare(UINT64_MAX - 3, 10), compare(1ull << 47, 1), compare(0, 0), compare((1ull << 47) - 1, 1);
    printf("%d questions, %d answered, at most %d pools\n", asked, answered, crowd);
    CHECK(answered > asked / 2 && crowd > 800);

    // One that does not go in: no answers until it is gone
    VkMemSpan s;
    pm_begin();
    Pool *big = add((1ull << 47) - 4096, (1ull << 47) + 4096, 0), *p = add(0x5000, 0x6000, 0);
    CHECK(!big->number && p->number);
    pm_end();
    uint64_t g = pm_gen();
    CHECK(!pm_find(0x5000, 1, &s));
    pm_begin();
    uint64_t between = pm_gen();
    pm_end();
    CHECK(between != g && pm_gen() != between && pm_gen() != g && !pm_find(0x5000, 1, &s));
    pm_begin(), drop(npools - 2), pm_end();
    CHECK(pm_find(0x5000, 1, &s));
    p->used = 1;
    // Very many in one place
    pm_begin();
    int n0 = npools;
    for (uint64_t i = 0; i < 700; i++) add(0x100000 + i * 16, 0x100000 + i * 16 + 16, 0);
    pm_end();
    CHECK(!pm_find(0x100000, 1, &s));
    pm_begin();
    while (npools > n0 + 400) drop(npools - 1);
    pm_end();
    for (uint64_t i = 0; i < 410; i++) compare(0x100000 + i * 16 + 3, 4);
    pm_begin();
    while (npools) drop(npools - 1);
    pm_end();
    CHECK(!pm_find(0x100000, 1, &s) && !pm_find(0x5000, 1, &s));
    pm_begin(), add(0x5000, 0x6000, 0), pm_end();
    pm_begin(), add((1ull << 47) - 4096, (1ull << 47) + 4096, 0), pm_end();
    pm_reset(), npools = 0, idx.n = 0;
    CHECK(!pm_find(0x5000, 1, &s));
    pm_begin(), p = add(0x5000, 0x6000, 0), pm_end();
    compare(0x5010, 5);
    pm_reset(), npools = 0, idx.n = 0;
}

// Places of 200 KiB. In each a pool is made, given up, and made again with other parts; now[] has the number of the newest
// one, 0 while there is none.
enum { PLACES = 40, READERS = 5 };
static uint64_t now[PLACES];
static int over;
static uint64_t found[READERS];
static uint64_t place(uint32_t i) { return 0x3000000000ull + i * 200ull * 1024; }

static void reader(void *arg) {
    uint64_t x = 1234567 * ((uint64_t)(uintptr_t)arg + 1), n = 0;
    while (!__atomic_load_n(&over, __ATOMIC_RELAXED)) {
        uint32_t i = rnd(&x, PLACES), at = rnd(&x, 190 * 1024);
        uint64_t before = __atomic_load_n(&now[i], __ATOMIC_ACQUIRE);
        VkMemSpan s;
        if (!pm_find(place(i) + at, 1000, &s)) continue;
        uint64_t after = __atomic_load_n(&now[i], __ATOMIC_ACQUIRE), k = (uint64_t)s.buffer;
        CHECK(k % PLACES == i && s.offset == at && s.avail == 200 * 1024 - at);
        CHECK((uint64_t)s.alloc == k * 2 && s.alloc_offset == at && (uint64_t)s.pool == k * 3 && s.cls == (int)(k % 7));
        // One that was there at some time between the two looks; `now` is written before a change ends
        CHECK((!before || k >= before) && (!after || k <= after + PLACES));
        n++;
    }
    found[(uintptr_t)arg] = n;
}

static void together(void) {
    PlatThread *t[READERS];
    static int number[PLACES], crowd[PLACES][6];
    uint64_t x = 99, serial = 1, changes = 0;
    for (uintptr_t i = 0; i < READERS; i++) t[i] = plat_thread_new(reader, (void *)i, "reader");
    for (uint64_t t0 = plat_now_ms(); plat_now_ms() - t0 < 1500; changes++) {
        uint32_t i = rnd(&x, PLACES);
        pm_begin();
        if (number[i]) {
            __atomic_store_n(&now[i], 0, __ATOMIC_RELEASE);
            pm_remove(number[i]), number[i] = 0;
            for (int k = 0; k < 6; k++) if (crowd[i][k]) pm_remove(crowd[i][k]), crowd[i][k] = 0;
        } else {
            uint64_t k = ++serial * PLACES + i, lo = place(i);
            for (int j = 0; j < 6 && i % 3 == 0; j++)       // a chain; each ends too early to be the answer
                crowd[i][j] = pm_add(&(PmPool){.lo = lo - 8, .hi = lo + 900, .base = 0, .end = 1, .buffer = (VkBuffer)1});
            number[i] = pm_add(&(PmPool){lo, lo + 200 * 1024, lo, lo + 200 * 1024, (VkBuffer)k, (VmaAllocation)(k * 2), (void *)(k * 3), (int)(k % 7), 0});
            __atomic_store_n(&now[i], k, __ATOMIC_RELEASE);
        }
        pm_end();
        for (volatile uint32_t w = rnd(&x, 2000); w; w--) {}
    }
    over = 1;
    uint64_t n = 0;
    for (int i = 0; i < READERS; i++) plat_thread_join(t[i]), n += found[i];
    printf("%llu answers beside %llu changes\n", (unsigned long long)n, (unsigned long long)changes);
    CHECK(n > 1000000 && changes > 10000);
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    against_index();
    together();
    puts("ok");
    return 0;
}
