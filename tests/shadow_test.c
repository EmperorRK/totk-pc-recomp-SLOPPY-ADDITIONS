// Runs runtime/vk_shadow.c with vk_shmerge.c and vk_landing.c between a game, a replay, an imitated GPU and a completion
// thread, all at once. A frame's submission must read exactly what the game wrote for that frame, although the game goes
// on early; the game must find what the GPU wrote; and a second thread makes, uses and gives up pools meanwhile.
// clang <a runtime file's flags> tests/shadow_test.c runtime/vk_shadow.c runtime/vk_shmerge.c runtime/vk_landing.c <platform>
#include "vk_shadow.h"
#include "cfg.h"
#include "host.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include "vk_landing.h"
#include "vk_pagegen.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void wrong(int line, const char *what) { printf("line %d: %s\n", line, what), fflush(stdout), _Exit(1); }
#define CHECK(c) ((void)((c) || (wrong(__LINE__, #c), 0)))
#define GET(x) __atomic_load_n(&(x), __ATOMIC_ACQUIRE)
#define SET(x, v) __atomic_store_n(&(x), v, __ATOMIC_RELEASE)
void rt_fatal(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); puts(" (fatal)"); fflush(stdout); _Exit(2); }
static int logging;
void rt_log(const char *f, ...) { if (!logging) return; va_list a; va_start(a, f); vprintf(f, a); puts(""); }
static const char *defer = "1", *snap = "1";
const char *cfg_get(const char *k) { return strcmp(k, "TOTK_SHADOW") ? NULL : "1"; }
const char *cfg_value(const char *k) { return strcmp(k, "TOTK_SHADOW_DEFER") ? "1" : defer; }
int cfg_bool(const char *k) { return strcmp(cfg_value(k), "0") != 0; }
int rt_knob(const char *k, const char *d) { (void)k, (void)d; return snap[0] == '1'; }
void mem_thaw(uint64_t a, uint64_t n) { (void)a, (void)n; }
int kern_core_away(void) { return 0; }
void kern_core_back(int *a) { (void)a; }
int nvn_sync_ahead_on(void) { return 1; }

enum { PAGES = 16, SMALL = 4, W = 1024, RING = 200 };
static _Alignas(4096) uint32_t guest[(PAGES + SMALL) * W];

// ---- the write watch
static uint32_t gen, stamp[PAGES + SMALL];
static void wrote(uint32_t w) { SET(stamp[w / W], __atomic_add_fetch(&gen, 1, __ATOMIC_ACQ_REL)); }
static void (*hook)(int where);         // a small case that needs to be at just this point of the module
static void at_point(int where) { if (hook) hook(where); }
enum { NOW, LOOK, GUARD };
uint32_t pg_now(void) { at_point(NOW); return GET(gen); }
static uint32_t page_of(uint64_t at) { return (uint32_t)((at - (uintptr_t)guest) / 4096); }
uint64_t pg_next(uint64_t at, uint64_t hi, uint32_t since, uint64_t *end) {
    while (at < hi && GET(stamp[page_of(at)]) <= since) at += 4096;
    for (*end = at; *end < hi && GET(stamp[page_of(*end)]) > since;) *end += 4096;
    return at;
}
static int untracked;
int vk_mem_changed_snap(uint64_t at, uint64_t n, uint32_t since, uint32_t epoch, uint32_t *now) {
    (void)epoch;
    *now = GET(gen);
    at_point(LOOK);
    if (untracked) return -1;
    uint64_t end;
    return pg_next(at, at + n, since, &end) < at + n;
}
uint32_t vk_texture_epoch(void) { return 1; }

// ---- buffers: their handle is their memory. Freed ones are kept for a while, and must not change.
#ifdef _WIN32
#define PAGES_NEW(n) _aligned_malloc(n, 4096)
#define PAGES_FREE _aligned_free
#else
#define PAGES_NEW(n) aligned_alloc(4096, ((n) + 4095) & ~4095ull)
#define PAGES_FREE free
#endif
typedef struct { uint8_t *m; uint64_t size; } Buf;
static Buf gone[256];
static uint32_t ngone;
static PlatMutex mem_lock = PLAT_MUTEX_INIT;
static int live;
static VkCtx ctx;
VkCtx *vk_ctx(void) { return &ctx; }
static VmaAllocation buf_new(uint64_t size, void **map) {
    Buf *b = malloc(sizeof *b);
    *b = (Buf){PAGES_NEW(size), size};
    *map = b->m;
    __atomic_add_fetch(&live, 1, __ATOMIC_RELAXED);
    return (VmaAllocation)b;
}
VkResult vmaCreateBuffer(VmaAllocator v, const VkBufferCreateInfo *bi, const VmaAllocationCreateInfo *ai, VkBuffer *b, VmaAllocation *a,
                         VmaAllocationInfo *info) {
    (void)v, (void)ai;
    *a = buf_new(bi->size, &info->pMappedData), *b = (VkBuffer)info->pMappedData;
    return VK_SUCCESS;
}
static void gone_check(Buf *b) {
    for (uint64_t i = 0; i < b->size; i += 4) CHECK(*(uint32_t *)(b->m + i) == 0xeeeeeeee);
    PAGES_FREE(b->m), b->m = NULL;
}
void vmaDestroyBuffer(VmaAllocator v, VkBuffer h, VmaAllocation a) {
    (void)v;
    Buf *b = (Buf *)a;
    CHECK((void *)h == b->m);
    memset(b->m, 0xee, b->size);
    plat_mutex_lock(&mem_lock);
    Buf *g = &gone[ngone++ % 256];
    if (g->m) gone_check(g);
    *g = *b;
    __atomic_sub_fetch(&live, 1, __ATOMIC_RELAXED);
    plat_mutex_unlock(&mem_lock);
    free(b);
}
VkResult vmaFlushAllocation(VmaAllocator v, VmaAllocation a, VkDeviceSize o, VkDeviceSize n) { (void)v, (void)a, (void)o, (void)n; return VK_SUCCESS; }
void *vk_staging(VkDeviceSize size, VkBuffer *b, VmaAllocation *a) {
    void *m;
    CHECK(size <= 32 << 20);
    *a = buf_new(size, &m), *b = (VkBuffer)m;
    return m;
}

// ---- the queue
enum { COPY, READ, WRITE, READ_OTHER, END };
typedef struct { int what; uint32_t v; uint8_t *from, *to; uint64_t n; } Op;
static Op queue[4096];
static uint32_t head, tail;
static uint64_t issued, reached, done, guard;
static int stop;
static void push(Op o) {
    while (tail - GET(head) >= 4095) plat_yield();
    queue[tail & 4095] = o;
    SET(tail, tail + 1);
}
#include "hazards.h"
void rc_vkCmdPipelineBarrier2(VkCommandBuffer cb, const VkDependencyInfo *d) { (void)cb; for (uint32_t i = 0; i < d->memoryBarrierCount; i++) hz_barrier(&d->pMemoryBarriers[i]); }
static int ncopied;
void rc_vkCmdCopyBuffer(VkCommandBuffer cb, VkBuffer from, VkBuffer to, uint32_t n, const VkBufferCopy *r) {
    (void)cb;
    ncopied++;
    for (uint32_t i = 0; i < n; i++)
        hz_use((uint8_t *)from + r[i].srcOffset, r[i].size, HZ_COPY_FROM, 0), hz_use((uint8_t *)to + r[i].dstOffset, r[i].size, HZ_COPY_TO, HZ_WRITE);
    for (; n--; r++) push((Op){COPY, 0, (uint8_t *)from + r->srcOffset, (uint8_t *)to + r->dstOffset, r->size});
}

// Words of the first eight pages: the game's, the game's, the GPU's, both's. Then the ring, and the other thread's.
static uint32_t slot(uint32_t v) { return 8 * W + v % RING * 16; }
static void gpu(void *arg) {
    volatile uint32_t *s = arg;
    uint32_t r = 1;
    for (;;) {
        while (GET(head) == GET(tail)) { if (GET(stop)) return; plat_yield(); }
        Op o = queue[head & 4095];
        r = r * 1664525 + 1013904223;
        if (r >> 29 == 0 && o.what == END) plat_sleep_ms(1);
        if (o.what == COPY) memcpy(o.to, o.from, o.n);
        if (o.what == READ)
            for (uint32_t w = 0; w < 8 * W; w += 4) {
                CHECK(s[w] == o.v && s[w + 1] == o.v);
                if (o.v % 8 == 0 && o.n) CHECK(s[w + 3] == o.v * 10);
            }
        if (o.what == WRITE) {
            for (uint32_t w = 0; w < 8 * W; w += 4) {
                s[w + 2] = o.v;
                if (o.v % 8 == 0) s[w + 3] = o.v * 10 + 1;
            }
            for (int i = 0; i < 16; i++) s[slot(o.v) + i] = o.v;
        }
        if (o.what == READ_OTHER) CHECK(s[12 * W] >= o.v && s[15 * W + 1023] >= o.v);
        if (o.what == END) SET(reached, o.v);
        SET(head, head + 1);
    }
}

// ---- completion
typedef struct { uint64_t v; void (*fn)(void *); void *arg; } Free;
static Free frees[64];
static uint32_t ffirst, flast;
static ShadowPool pool, other;
void vk_completion_add_free(uint64_t v, void (*fn)(void *), void *arg) {
    while (flast - GET(ffirst) >= 63) plat_yield();
    frees[flast & 63] = (Free){v, fn, arg};
    SET(flast, flast + 1);
}
static uint64_t range(int i) { return (uintptr_t)&guest[i * 5000 + 100]; }     // three, that overlap and end inside pages
static void completion(void *arg) {
    (void)arg;
    while (!GET(stop) || GET(done) < GET(issued)) {
        if (GET(reached) == done) { plat_yield(); continue; }
        uint64_t v = done + 1;
        shadow_gpu_end(&pool, (uintptr_t)guest, 8 * 4096);
        shadow_gpu_end(&pool, range(0), 20000);
        shadow_gpu_end(&pool, (uintptr_t)&guest[slot((uint32_t)v)], 64);
        SET(done, v);
        while (ffirst != GET(flast) && frees[ffirst & 63].v <= v) { Free f = frees[ffirst & 63]; f.fn(f.arg); SET(ffirst, ffirst + 1); }
    }
}
uint64_t vk_sync_fence_done(void) { return GET(done); }
uint64_t vk_sync_fence_reached(void) { return GET(reached); }
uint64_t vk_sync_issued(void) { return GET(issued); }
uint64_t nvn_sync_ahead_guard(void) { at_point(GUARD); return GET(guard); }
static int waits;
int vk_sync_fence_wait(uint64_t v, uint64_t ns) {
    (void)ns;
    CHECK(v <= GET(issued));
    __atomic_add_fetch(&waits, 1, __ATOMIC_RELAXED);
    while (GET(done) < v) plat_yield();
    return 1;
}

// ---- a thread that records as well
static uint32_t want;
static int made;
static void second(void *arg) {
    (void)arg;
    for (uint32_t k = 1; !GET(stop); k++) {
        guest[12 * W] = k, wrote(12 * W);
        guest[15 * W + 1023] = k, wrote(15 * W);
        shadow_touch(&pool);
        SET(want, k);
        if (k % 16) { if (k % 3 == 0) plat_yield(); continue; }
        uint64_t lo = (uintptr_t)&guest[PAGES * W];
        CHECK(shadow_make(&ctx, &other, lo + 5, lo + SMALL * 4096 - 5, 0) && other.m.lo == lo && other.m.hi == lo + SMALL * 4096);
        CHECK(!memcmp(other.m.shadow, &guest[PAGES * W], SMALL * 4096));
        for (int i = 0; i < 40; i++) {
            guest[(PAGES + i % SMALL) * W + 7]++, wrote((PAGES + (uint32_t)i % SMALL) * W);
            shadow_touch(&other);
            shadow_gpu_begin(&other, lo + 4096, 4096);
            if (i % 7 == 0) plat_yield();
            if (i % 9) shadow_gpu_end(&other, lo + 4096, 4096);
        }
        int in_use;
        uint64_t last = shadow_leave(&other, &in_use);
        if (in_use) last = GET(issued) + 1;
        while (GET(done) < last && !GET(stop)) plat_yield();
        if (GET(stop)) return;          // main frees it
        shadow_free(&ctx, &other);
        shadow_gpu_end(NULL, lo + 4096, 4096), shadow_gpu_end(NULL, lo + 4096, 4096);
        for (int i = 0; i < 8; i++) shadow_gpu_end(NULL, lo + 4096, 4096);
        made++;
    }
}

static void submit(uint32_t v, int part) {
    shadow_touch(&pool);
    if (!part) {
        shadow_gpu_begin(&pool, (uintptr_t)guest, 8 * 4096);
        shadow_gpu_begin(&pool, range(0), 20000);
        shadow_gpu_begin(&pool, (uintptr_t)&guest[slot(v)], 64);
    }
    uint32_t k = GET(want);
    vk_mem_shadow_sync(v);
    if (vk_mem_shadow_deferred()) vk_mem_shadow_prologue(NULL, v);
    CHECK(!vk_mem_shadow_deferred());
    uint8_t *drawn = pool.m.shadow;
    hz_use(drawn, 16 * 4096, HZ_ALL, VK_ACCESS_2_MEMORY_READ_BIT, HZ_GAME);
    if (!part) hz_use(drawn, 12 * 4096, HZ_ALL, VK_ACCESS_2_MEMORY_WRITE_BIT, HZ_GAME | HZ_WRITE);
    push((Op){.what = READ, .v = v, .n = !part});
    push((Op){.what = READ_OTHER, .v = k});
    if (!part) push((Op){.what = WRITE, .v = v});
}

static void run(const char *d, const char *s, int unknown) {
    defer = d, snap = s, untracked = unknown;
    memset(guest, 0, sizeof guest), memset(stamp, 0, sizeof stamp);
    gen = 1, head = tail = want = 0, issued = reached = done = guard = 0, stop = made = waits = ncopied = 0, ffirst = flast = 0;
    CHECK(shadow_setup(1) && vk_mem_shadow_on());
    CHECK(shadow_make(&ctx, &pool, (uintptr_t)guest, (uintptr_t)&guest[PAGES * W], 0));
    PlatThread *t[3] = {plat_thread_new(gpu, pool.m.shadow, "gpu"), plat_thread_new(completion, NULL, "completion"), plat_thread_new(second, NULL, "second")};
    int read_waits = 0, known_waits = 0;
    uint32_t v = 1;
    for (uint64_t t0 = plat_now_ms(); plat_now_ms() - t0 < 2500 || v < 300; v++) {
        // The game: was told that v - 1 is done, waits for v - 2
        while (v > 2 && GET(done) < v - 2) plat_yield();
        uint64_t over = GET(done);
        for (uint32_t w = 0; w < 8 * W; w += 4) {
            volatile uint32_t *g = &guest[w];
            CHECK(g[0] == v - 1 && g[1] == v - 1 && g[2] >= over && g[2] < v);
        }
        if (v > 1) {
            int before = waits;
            shadow_read((uintptr_t)&guest[2], 64);      // the same place every frame
            known_waits += waits - before, before = waits;
            if (v % 5 == 0) {                           // one it has not read for long
                shadow_read((uintptr_t)&guest[slot(v - 1)], 64);
                for (int i = 0; i < 16; i++) CHECK(GET(guest[slot(v - 1) + i]) == v - 1);
            }
            read_waits += waits - before;
        }
        if (v % 8 == 7 && v > 8) {
            while (GET(done) < v - 1) plat_yield();
            for (uint32_t w = 3; w < 8 * W; w += 4) CHECK(guest[w] == (v - 7) * 10 + 1);
        }
        for (uint32_t w = 0; w < 8 * W; w += 4) {
            guest[w] = guest[w + 1] = v;
            if (v % 8 == 0) guest[w + 3] = v * 10;
        }
        for (uint32_t p = 0; p < 8; p++) wrote(p * W);
        submit(v, 0), submit(v, 1);
        push((Op){.what = END, .v = v});
        SET(issued, v);
        SET(guard, v);
        vk_mem_shadow_fence();
    }
    while (GET(done) < issued) plat_yield();
    SET(stop, 1);
    for (int i = 0; i < 3; i++) plat_thread_join(t[i]);
    int in_use;
    CHECK(shadow_leave(&pool, &in_use) <= issued);
    printf("defer %s, snap %s%s: %u frames, %d copies, the game waited %d times, %d pools made\n", d, s, unknown ? ", no watch" : "", v,
           ncopied, read_waits, made);
    CHECK(known_waits <= 3 && read_waits > 20 && made > 5 && (d[0] == '1' ? ncopied > 100 : !ncopied));
    vk_mem_shadow_read_log();
    shadow_free(&ctx, &pool);
    if (other.buffer) shadow_free(&ctx, &other);
    shadow_shutdown();
    CHECK(!live);
    for (int i = 0; i < 256; i++) if (gone[i].m) gone_check(&gone[i]);
    land_reset();
}

// ---- small cases, on this thread
static ShadowPool a;
static int called, late_flag, left_in_use;
static uint32_t *shadow_of(void) { return (uint32_t *)a.m.shadow; }
static void write_at_now(int where) { if (where == NOW) guest[5] = 55, wrote(5); }
static void touch_at_look(int where) { if (where == LOOK) guest[6]++, wrote(6), shadow_touch(&a); }
static void leave_at_look(int where) { if (where == LOOK) shadow_leave(&a, &left_in_use); }
static void count_looks(int where) { called += where == LOOK; }
static void raise_guard(void *arg) { (void)arg; vk_mem_shadow_fence(); SET(late_flag, 1); }
static PlatThread *raiser;
static void raise_at_guard(int where) {
    if (where != GUARD || raiser) return;
    raiser = plat_thread_new(raise_guard, NULL, "guard");
    plat_sleep_ms(50);
    CHECK(!GET(late_flag));
}
static void play(void) {        // the GPU does it all
    for (; head != tail; head++) if (queue[head & 4095].what == COPY) memcpy(queue[head & 4095].to, queue[head & 4095].from, queue[head & 4095].n);
}
static void complete(uint64_t v) {
    reached = done = v;
    for (; ffirst != flast && frees[ffirst & 63].v <= v; ffirst++) frees[ffirst & 63].fn(frees[ffirst & 63].arg);
}
static void sync_a(uint64_t v) {
    vk_mem_shadow_sync(v);
    if (vk_mem_shadow_deferred()) vk_mem_shadow_prologue(NULL, v);
}

static void small_cases(void) {
    defer = "1", snap = "1", untracked = 0;
    memset(guest, 0, sizeof guest);
    head = tail = ffirst = flast = 0, issued = reached = done = guard = 0;
    shadow_setup(1);
    // Written while the shadow is made, just before the generation is taken
    hook = write_at_now;
    CHECK(shadow_make(&ctx, &a, (uintptr_t)guest, (uintptr_t)guest + 8192, 0));
    hook = NULL;
    shadow_touch(&a), sync_a(1);
    CHECK(shadow_of()[5] == 55 && a.used == 1);
    // Used and written by the part recorded next while this one is synced
    shadow_touch(&a);
    hook = touch_at_look, sync_a(1), hook = NULL;
    CHECK(a.touched && !a.syncing);
    sync_a(1);
    CHECK(shadow_of()[6] == 1 && !a.touched);
    // The guard is raised while a sync goes by the old one
    shadow_touch(&a);
    hook = raise_at_guard, sync_a(1), hook = NULL;
    plat_thread_join(raiser);
    // A copy by the GPU is over and its staging gone; then the GPU begins to write there, and so does the game
    guard = 1, guest[7] = 1, wrote(7), shadow_touch(&a), sync_a(2);
    CHECK(tail == 1 && shadow_of()[7] == 0 && a.late == 2);
    play(), complete(2);
    CHECK(shadow_of()[7] == 1);
    shadow_gpu_begin(&a, (uintptr_t)guest, 4096);
    guest[7] = 2, shadow_of()[8] = 3;
    shadow_gpu_end(&a, (uintptr_t)guest, 4096);
    CHECK(guest[7] == 2 && guest[8] == 3 && guest[5] == 55);
    // Given up while it is synced, and before
    shadow_touch(&a);
    hook = leave_at_look, sync_a(3), hook = NULL;
    CHECK(left_in_use);
    shadow_free(&ctx, &a);
    CHECK(shadow_make(&ctx, &a, (uintptr_t)guest, (uintptr_t)guest + 8192, 0));
    shadow_touch(&a);
    int in_use;
    CHECK(shadow_leave(&a, &in_use) == 0 && in_use);
    hook = count_looks, sync_a(3), hook = NULL;
    CHECK(!called);
    shadow_free(&ctx, &a);
    shadow_shutdown();
    CHECK(!live);
}

// More than a staging buffer holds, in pieces that do not fill one to the end.
static void large(void) {
    enum { SIZE = 102 << 20 };
    head = tail = ffirst = flast = 0, issued = reached = done = guard = 0, untracked = 1;
    uint32_t *g = _aligned_malloc(SIZE, 4096);
    memset(g, 0, SIZE);
    CHECK(shadow_make(&ctx, &a, (uintptr_t)g, (uintptr_t)g + SIZE, 0));
    shadow_touch(&a), sync_a(1);
    guard = 1;
    shadow_gpu_begin(&a, (uintptr_t)g, 4096);
    g[1] = 1;       // one word of the first page, so the pages after it do not end where a buffer does
    for (uint32_t w = W; w < SIZE / 4; w++) g[w] = w;
    shadow_touch(&a), sync_a(2);
    play(), complete(2);
    CHECK(!memcmp(g, a.m.shadow, SIZE));
    shadow_gpu_end(&a, (uintptr_t)g, 4096);
    int in_use;
    shadow_leave(&a, &in_use), shadow_free(&ctx, &a), shadow_shutdown();
    _aligned_free(g);
    CHECK(!live);
}

int main(void) {
    small_cases();
    large();
    run("1", "1", 0);
    run("0", "0", 0);
    run("1", "1", 1);
    puts("ok");
    return 0;
}
