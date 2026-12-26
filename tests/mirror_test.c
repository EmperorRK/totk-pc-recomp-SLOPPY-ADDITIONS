// Runs runtime/vk_mirror.c with vk_wback.c and vk_landing.c between a game that writes and reads its memory, a replay, a
// second recording thread, an imitated GPU that also runs the merge shader's rules, and a completion thread. Pools come and
// go, get a mirror, are refused one and get it later. At every step the GPU must find in the mirror exactly what the game
// wrote for that frame and what the GPU wrote before, and the game's memory must end up with both.
// clang <a runtime file's flags> tests/mirror_test.c runtime/vk_mirror.c runtime/vk_wback.c runtime/vk_landing.c <platform>
#include "vk_mirror.h"
#include "vk_wback.h"
#include "cfg.h"
#include "host.h"
#include "platform/platform.h"
#include "vk_ahead.h"
#include "vk_landing.h"
#include "vk_pagegen.h"
#include "vk_rec.h"
#include "vk_room.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) ((void)((c) || (wrong(__LINE__, #c), 0)))
#define GET(x) __atomic_load_n(&(x), __ATOMIC_ACQUIRE)
#define SET(x, v) __atomic_store_n(&(x), v, __ATOMIC_RELEASE)
static const char *mode_name = "small cases";
static void wrong(int line, const char *what) { printf("line %d: %s (%s)\n", line, what, mode_name); fflush(stdout); _Exit(1); }
void rt_fatal(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); puts(" (fatal)"); fflush(stdout); _Exit(2); }
void rt_log(const char *f, ...) { (void)f; }
static int lazy_s;
const char *cfg_get(const char *k) { (void)k; return NULL; }
int cfg_bool(const char *k) { return strcmp(k, "TOTK_MIRROR_LAZY") ? 1 : lazy_s; }
int rt_knob(const char *k, const char *d) { (void)k, (void)d; return 1; }
VkAheadGuards vk_ahead_g;
int vk_ahead_on;
void vk_ahead_read(uint64_t a, uint64_t n, int c, uint64_t f) { (void)a, (void)n, (void)c, (void)f; }
VkBindEpoch vk_bind_epoch;
uint64_t blocks_texture_room(void) { return 0; }

enum { W = 1024, MOST_PAGES = 200 };
static uint32_t rnd(void) { static _Thread_local uint32_t s = 77; s = s * 1664525 + 1013904223; return s >> 8; }

// ---- the write watch: a stamp a page
static uint32_t gen = 1;
static uint8_t *watched;                // the arena all pools lie in
static uint64_t watched_size;
static uint32_t *stamps;
static uint64_t page_of(uint64_t at) { return (at - (uintptr_t)watched) >> 12; }
static void wrote(uint64_t lo, uint64_t hi) { for (uint64_t p = page_of(lo); p <= page_of(hi - 1); p++) SET(stamps[p], __atomic_add_fetch(&gen, 1, __ATOMIC_ACQ_REL)); }
static uint32_t *meanwhile;             // written by the game while a mirror is brought up to date
uint32_t pg_now(void) { return GET(gen); }
static int unwatched, looks;
static uint64_t looked[2];              // the last one
int pg_look(uint64_t lo, uint64_t hi, uint32_t e) { CHECK(e && lo < hi); looks++, looked[0] = lo, looked[1] = hi; return !unwatched; }
uint64_t pg_next(uint64_t at, uint64_t hi, uint32_t since, uint64_t *end) {
    while (at < hi && GET(stamps[page_of(at)]) <= since) at += 4096;
    if (at >= hi && meanwhile) *meanwhile = 77, wrote((uintptr_t)meanwhile, (uintptr_t)meanwhile + 4), meanwhile = NULL;
    for (*end = at; *end < hi && GET(stamps[page_of(*end)]) > since;) *end += 4096;
    return at;
}
uint32_t vk_texture_epoch(void) { return 1; }

// ---- buffers: their handle is their memory. Freed ones are kept for a while, and must not change.
typedef struct { uint8_t *m; uint64_t size; } Buf;
static Buf gone[128];
static uint32_t ngone;
static PlatMutex mem_lock = PLAT_MUTEX_INIT;
static int live, fail_alloc, asked;
static VkCtx ctx;
VkCtx *vk_ctx(void) { return &ctx; }
static VmaAllocation buf_new(uint64_t size, VkBuffer *h) {
    Buf *b = malloc(sizeof *b);
    *b = (Buf){(uint8_t *)plat_aligned_alloc(size + 4096, 4096) + 4096, size};
    ((uint64_t *)b->m)[-1] = size;
    memset(b->m, 0xcd, size < 1 << 20 ? size : 1 << 20);
    *h = (VkBuffer)b->m;
    __atomic_add_fetch(&live, 1, __ATOMIC_RELAXED);
    return (VmaAllocation)b;
}
VkResult vmaCreateBuffer(VmaAllocator v, const VkBufferCreateInfo *bi, const VmaAllocationCreateInfo *ai, VkBuffer *b, VmaAllocation *a, VmaAllocationInfo *info) {
    (void)v, (void)ai, (void)info;
    CHECK(bi->size);
    asked++;
    if (fail_alloc) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    *a = buf_new(bi->size, b);
    return VK_SUCCESS;
}
static void inside(VkBuffer h, uint64_t off, uint64_t n) {       // of the game's memory: any of it
    uint8_t *m = (uint8_t *)h;
    CHECK(m >= watched && m < watched + watched_size ? m + off + n <= watched + watched_size : off + n <= ((uint64_t *)m)[-1]);
}
static void gone_check(Buf *b) {
    for (uint64_t i = 0; i < b->size && i < 1 << 20; i += 4) CHECK(*(uint32_t *)(b->m + i) == 0xeeeeeeee);
    plat_aligned_free(b->m - 4096), b->m = NULL;
}
void vmaDestroyBuffer(VmaAllocator v, VkBuffer h, VmaAllocation a) {
    (void)v;
    Buf *b = (Buf *)a;
    CHECK((void *)h == b->m);
    ((uint64_t *)b->m)[-1] = 0;                 // nothing is inside it any more
    memset(b->m, 0xee, b->size < 1 << 20 ? b->size : 1 << 20);
    plat_mutex_lock(&mem_lock);
    Buf *g = &gone[ngone++ % 128];
    if (g->m) gone_check(g);
    *g = *b, live--;
    plat_mutex_unlock(&mem_lock);
    free(b);
}
VkResult vmaFlushAllocation(VmaAllocator v, VmaAllocation a, VkDeviceSize o, VkDeviceSize n) { (void)v, (void)a, (void)o, (void)n; return VK_SUCCESS; }
VkResult vmaInvalidateAllocation(VmaAllocator v, VmaAllocation a, VkDeviceSize o, VkDeviceSize n) { (void)v, (void)a, (void)o, (void)n; return VK_SUCCESS; }
void *vk_staging(VkDeviceSize size, VkBuffer *b, VmaAllocation *a) { CHECK(size && size <= 32 << 20); *a = buf_new(size, b); return (void *)*b; }
static struct { VkBuffer b; VmaAllocation a; uint64_t v; } later[4096];
static uint32_t lfirst, llast;
void vk_defer_buffer_until(VkBuffer b, VmaAllocation a, uint64_t v) { CHECK(llast - lfirst < 4096); later[llast % 4096].b = b, later[llast % 4096].a = a, later[llast++ % 4096].v = v; }
VkResult vmaFindMemoryTypeIndexForBufferInfo(VmaAllocator v, const VkBufferCreateInfo *b, const VmaAllocationCreateInfo *a, uint32_t *t) { (void)v, (void)b, (void)a; *t = 0; return VK_SUCCESS; }
static int insists;
void vkGetDeviceBufferMemoryRequirements(VkDevice d, const VkDeviceBufferMemoryRequirements *q, VkMemoryRequirements2 *r) { (void)d, (void)q; ((VkMemoryDedicatedRequirements *)r->pNext)->requiresDedicatedAllocation = insists; }
// ---- room
static int verdict;
void room_look(Room *r) { *r = (Room){0}; }
int room_judge(const Room *r, uint64_t n, uint64_t p) { (void)r, (void)n, (void)p; return verdict; }
void room_reason(const Room *r, int v, uint64_t n, char *t, size_t s) { (void)r, (void)v, (void)n; snprintf(t, s, "-"); }
void room_took(uint64_t b) { (void)b; }
void room_blocks(VmaStatistics *s) { memset(s, 0, sizeof *s); }
static int touched;
void shadow_touch_first(ShadowPool *p) { p->touched = 1, touched++; }

// ---- the queue
#include "hazards.h"
typedef struct { uint32_t at, is; } Word;
enum { COPY, FILL, SHADER, EXPECT, STORE, PART, END, WAIT, BARRIER };
typedef struct { int what; uint8_t *from, *to; uint64_t n; Word *w; uint32_t k[4]; uint8_t *b[5]; uint64_t size[5]; } Op;
static Op queue[8192];
static uint32_t head, tail;
static uint64_t issued, reached, done, part_seq, parts_over;
static int stop, hold;
static void push(Op o) {
    while (tail - GET(head) >= 8191) plat_yield();
    queue[tail & 8191] = o;
    SET(tail, tail + 1);
}
typedef struct { Op *op; int n, room; Op bound; } List;         // a command buffer
static void add(VkCommandBuffer cb, Op o) {
    List *l = (List *)cb;
    if (l->n == l->room) l->op = realloc(l->op, sizeof *l->op * (size_t)(l->room = l->room ? l->room * 2 : 64));
    l->op[l->n++] = o;
}
// What needs a barrier (hazards.h), in the order of the queue
static void words_use(const Op *o, uint64_t access, int flags) {
    uint32_t lo = UINT32_MAX, hi = 0;
    for (uint64_t i = 0; i < o->n; i++) lo = o->w[i].at < lo ? o->w[i].at : lo, hi = o->w[i].at >= hi ? o->w[i].at + 1 : hi;
    if (o->n) hz_use(o->to + lo * 4ull, (hi - lo) * 4ull, HZ_ALL, access, flags | HZ_GAME);
}
static int to_guest(const uint8_t *at);
static void track(const Op *o) {
    const uint64_t cs = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, rd = VK_ACCESS_2_SHADER_STORAGE_READ_BIT, wr = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    switch (o->what) {
    case COPY: hz_use(o->from, o->n, HZ_COPY_FROM, 0), hz_use(o->to, o->n, HZ_COPY_TO, HZ_WRITE | (to_guest(o->to) ? HZ_HOST : 0)); break;
    case FILL: hz_use(o->to, o->n, VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, HZ_WRITE); break;
    case SHADER:
        for (uint32_t i = 0; i < o->k[0]; i++) {
            const uint32_t *r = (uint32_t *)o->b[3] + i * 4;
            const int back = o->k[2] != 2;
            hz_use(o->b[0] + (back ? r[0] : r[1]) * 4ull, r[2] * 4ull, cs, rd, 0), hz_use(o->b[1] + r[1] * 4ull, r[2] * 4ull, cs, rd, 0);
            hz_use(o->b[2] + r[0] * 4ull, r[2] * 4ull, cs, wr, HZ_WRITE | (back ? HZ_SAME | HZ_HOST : 0));
        }
        if (o->k[2]) hz_use(o->b[4], o->size[4], cs, o->k[2] == 1 ? wr : rd, o->k[2] == 1 ? HZ_WRITE | HZ_SAME : 0);
        break;
    case EXPECT: words_use(o, VK_ACCESS_2_MEMORY_READ_BIT, 0); break;
    case STORE: words_use(o, VK_ACCESS_2_MEMORY_WRITE_BIT, HZ_WRITE); break;
    case BARRIER: hz_barrier(&(VkMemoryBarrier2){.srcStageMask = o->size[0], .srcAccessMask = o->size[1], .dstStageMask = o->size[2], .dstAccessMask = o->size[3]}); break;
    }
}
static void send(List *l) { for (int i = 0; i < l->n; i++) { track(&l->op[i]); if (l->op[i].what != BARRIER) push(l->op[i]); } l->n = 0; }
void rc_vkCmdPipelineBarrier2(VkCommandBuffer cb, const VkDependencyInfo *d) {
    const VkMemoryBarrier2 *b = d->pMemoryBarriers;
    CHECK(d->memoryBarrierCount == 1);
    add(cb, (Op){.what = BARRIER, .size = {b->srcStageMask, b->srcAccessMask, b->dstStageMask, b->dstAccessMask}});
}
static uint64_t copied_bytes;
void rc_vkCmdCopyBuffer(VkCommandBuffer cb, VkBuffer from, VkBuffer to, uint32_t n, const VkBufferCopy *r) {
    CHECK(n);
    for (uint32_t i = 0; i < n; i++) {
        CHECK(r[i].size);
        inside(from, r[i].srcOffset, r[i].size), inside(to, r[i].dstOffset, r[i].size);
        for (uint32_t j = 0; j < i; j++) CHECK(r[i].dstOffset >= r[j].dstOffset + r[j].size || r[j].dstOffset >= r[i].dstOffset + r[i].size);
        copied_bytes += r[i].size;
        add(cb, (Op){.what = COPY, .from = (uint8_t *)from + r[i].srcOffset, .to = (uint8_t *)to + r[i].dstOffset, .n = r[i].size});
    }
}
void rc_vkCmdFillBuffer(VkCommandBuffer cb, VkBuffer b, VkDeviceSize o, VkDeviceSize n, uint32_t v) { add(cb, (Op){.what = FILL, .to = (uint8_t *)b + o, .n = n, .k = {v}}); }
void rc_vkCmdBindPipeline(VkCommandBuffer cb, VkPipelineBindPoint p, VkPipeline q) { (void)cb, (void)p; CHECK(q); }
void rec_push(PFN_vkCmdPushDescriptorSetKHR f, VkCommandBuffer cb, VkPipelineBindPoint p, VkPipelineLayout l, uint32_t s, uint32_t n, const VkWriteDescriptorSet *w) {
    (void)f, (void)p, (void)l, (void)s;
    Op *bound = &((List *)cb)->bound;
    CHECK(n == 5);
    for (int i = 0; i < 5; i++) {
        CHECK(w[i].dstBinding == (uint32_t)i && w[i].pBufferInfo->offset % 64 == 0);
        bound->b[i] = (uint8_t *)w[i].pBufferInfo->buffer + w[i].pBufferInfo->offset, bound->size[i] = w[i].pBufferInfo->range;
    }
}
void rc_vkCmdPushConstants(VkCommandBuffer cb, VkPipelineLayout l, VkShaderStageFlags s, uint32_t o, uint32_t n, const void *v) { (void)l, (void)s, (void)o; memcpy(((List *)cb)->bound.k, v, n); }
static int nshader[3];
void rc_vkCmdDispatch(VkCommandBuffer cb, uint32_t x, uint32_t y, uint32_t z) {
    Op bound = ((List *)cb)->bound;
    CHECK(x == (bound.k[1] + 63) / 64 && x <= 65535 && y == 1 && z == 1);
    bound.what = SHADER, nshader[bound.k[2]]++;
    add(cb, bound);
}
static List uploads;
VkCommandBuffer vk_upload_begin(void) { return (VkCommandBuffer)&uploads; }
void vk_upload_end(void) {}
static void run_op(const Op *o);
uint64_t vk_upload_flush(int w) {
    (void)w;
    for (int i = 0; i < uploads.n; i++) run_op(&uploads.op[i]);
    uploads.n = 0;
    return 0;
}

// The rules of shaders/wb_merge.comp
static void shader(const Op *o) {
    const uint32_t *post = (uint32_t *)o->b[0], *pre = (uint32_t *)o->b[1], *r = (uint32_t *)o->b[3];
    uint32_t *dst = (uint32_t *)o->b[2], *mask = (uint32_t *)o->b[4], first = 0;
    CHECK(o->k[0] * 16ull == o->size[3]);
    for (uint32_t i = 0; i < o->k[0]; i++, r += 4) {
        CHECK(r[3] == first);
        first += r[2];
        for (uint32_t k = 0; k < r[2]; k++) {
            uint32_t x = r[0] + k, y = r[1] + k, bit = o->k[3] + x;
            CHECK(x * 4ull < o->size[2] && (o->k[2] == 0 || bit / 8 < o->size[4]));
            if (o->k[2] == 2) { if (!(mask[bit / 32] >> bit % 32 & 1)) dst[x] = post[y]; }
            else if (post[x] != pre[y]) { __atomic_store_n(&dst[x], post[x], __ATOMIC_RELAXED); if (o->k[2] == 1) mask[bit / 32] |= 1u << bit % 32; }
        }
    }
    CHECK(first == o->k[1]);
}
static void run_op(const Op *o) {
    switch (o->what) {
    case COPY: memcpy(o->to, o->from, o->n); break;
    case FILL: memset(o->to, (int)o->k[0], o->n); break;
    case SHADER: shader(o); break;
    case STORE: for (uint64_t i = 0; i < o->n; i++) ((uint32_t *)o->to)[o->w[i].at] = o->w[i].is; free(o->w); break;
    case EXPECT:
        for (uint64_t i = 0; i < o->n; i++)
            if (((uint32_t *)o->to)[o->w[i].at] != o->w[i].is) {
                printf("%s: submission %u part %u: word %#x of pool %u is %#x, not %#x\n", mode_name, o->k[0], o->k[1], o->w[i].at, o->k[2], ((uint32_t *)o->to)[o->w[i].at], o->w[i].is);
                fflush(stdout), _Exit(1);
            }
        free(o->w);
        break;
    case PART: SET(parts_over, o->n); break;
    case END: SET(reached, o->n); break;
    case WAIT: while (GET(hold)) plat_yield();
    }
}
static void gpu(void *arg) {
    (void)arg;
    for (;;) {
        while (GET(head) == GET(tail)) { if (GET(stop)) return; plat_yield(); }
        const Op *o = &queue[head & 8191];
        if ((o->what == END || o->what == PART) && rnd() % 16 == 0) plat_sleep_ms(1);
        run_op(o);
        SET(head, head + 1);
    }
}
uint64_t vk_sync_fence_done(void) { return GET(done); }
uint64_t vk_sync_issued(void) { return GET(issued); }
static int tracked, waits, part_waits;
uint64_t vk_sync_part_seq(void) { return tracked ? part_seq + 1 : 0; }
uint64_t vk_sync_part_done(void) { return GET(parts_over); }
int vk_sync_fence_wait(uint64_t v, uint64_t ns) { (void)ns; CHECK(v <= GET(issued)); waits++; while (GET(done) < v) plat_yield(); return 1; }
int vk_sync_part_wait(uint64_t p, uint64_t v) {
    CHECK((p && p <= part_seq) || (!p && v && v <= issued));
    if (!p) return vk_sync_fence_wait(v, 0);
    part_waits++;
    while (GET(parts_over) < p && (!v || GET(done) < v)) plat_yield();
    return 1;
}

// ---- pools, and what must be in them. Of every page a few words: the game's, the GPU's, one that both write, one the GPU
// changes and puts back, and some bytes that only a plain copy can bring back.
enum { CPU, GPU, BOTH, FLIP, ODD, ROLES };
typedef struct { Mirror m; uint32_t *g; int pages, there, uses; uint32_t is[MOST_PAGES][ROLES]; uint64_t both_by[MOST_PAGES], last; } Pool;
enum { POOLS = 4, FRAMES_KEPT = 16 };
static const int sizes[POOLS] = {180, 5, 40, 1};
static Pool *pools[POOLS];
static uint32_t history[FRAMES_KEPT][POOLS][MOST_PAGES];        // of the GPU's words, by submission
static uint32_t place(uint32_t p, int role) { return p * W + (p * 37 + (uint32_t)role * 96) % (W - 8); }
static int alone_is = 1;
int vk_pool_alone(const Mirror *m) { (void)m; return alone_is; }
VkBufferUsageFlags vk_pool_usage(const VkCtx *c) { (void)c; return 0; }

typedef struct { uint64_t v, lo, hi; } Landed;          // told at completion
static Landed landed[8192];
static uint32_t dfirst, dlast;
static PlatMutex land_lock = PLAT_MUTEX_INIT;
static void completion(void *arg) {
    (void)arg;
    while (!GET(stop) || GET(done) < GET(issued)) {
        if (GET(reached) == done) { plat_yield(); continue; }
        uint64_t v = done + 1;
        while (GET(issued) < v) plat_yield();
        for (;;) {
            plat_mutex_lock(&land_lock);
            int more = dfirst != dlast && landed[dfirst % 8192].v <= v;
            Landed l = landed[dfirst % 8192];
            dfirst += (uint32_t)more;
            plat_mutex_unlock(&land_lock);
            if (!more) break;
            wrote(l.lo, l.hi);
        }
        SET(done, v);
    }
}
static void collect(void) { for (; lfirst != llast && later[lfirst % 4096].v <= GET(done); lfirst++) vmaDestroyBuffer(ctx.vma, later[lfirst % 4096].b, later[lfirst % 4096].a); }

// What one thread records for one part
static uint32_t *where(Pool *p, int use) { return use ? (uint32_t *)p->m.buffer : p->g; }

static void expect(List *r, int k, uint64_t v, uint32_t part) {
    Pool *p = pools[k];
    Word *w = malloc(sizeof *w * MOST_PAGES * ROLES);
    uint64_t n = 0;
    uint32_t from = rnd() % (uint32_t)p->pages, count = 1 + rnd() % (uint32_t)p->pages;
    if (from + count > (uint32_t)p->pages) count = (uint32_t)p->pages - from;
    int use = mirror_use(&p->m, from * 4096ull, count * 4096ull, 1);
    p->uses += use;
    for (uint32_t i = from; i < from + count; i++) for (int j = 0; j < ROLES; j++)
            if (use || !vk_ahead_g.lag || (j != CPU && j != BOTH)) w[n++] = (Word){place(i, j), p->is[i][j]};       // without a mirror the next frame's writes show
    add((VkCommandBuffer)r, (Op){.what = EXPECT, .to = (uint8_t *)where(p, use), .w = w, .n = n, .k = {(uint32_t)v, part, (uint32_t)k}});
}

static void gpu_writes(List *r, int k, uint64_t v, uint32_t part) {
    Pool *p = pools[k];
    uint32_t page = rnd() % (uint32_t)p->pages, pages = 1 + rnd() % 3;
    if (page + pages > (uint32_t)p->pages) pages = 1;
    uint64_t off = page * 4096ull, size = pages * 4096ull, value = tracked ? part_seq + 1 : 0;
    int odd = rnd() % 6 == 0;              // two pieces that are not whole words
    Word *w = malloc(sizeof *w * 16);
    uint64_t n = 0;
    for (uint32_t i = page; i < page + pages; i++) {
        if (odd) { w[n++] = (Word){place(i, ODD), p->is[i][ODD] = ((uint32_t)v * 8 + part) * 0x10001}; pages = 1; break; }
        w[n++] = (Word){place(i, GPU), p->is[i][GPU] = (uint32_t)v * 8 + part};
        w[n++] = (Word){place(i, FLIP), p->is[i][FLIP] ^= 1};
        if (rnd() % 4 == 0) w[n++] = (Word){place(i, BOTH), p->is[i][BOTH] = (uint32_t)v * 8 + 5}, p->both_by[i] = v;
    }
    if (odd) off = place(page, ODD) * 4ull, size = 4;
    int use = mirror_use(&p->m, off, size, 0);
    add((VkCommandBuffer)r, (Op){.what = STORE, .to = (uint8_t *)where(p, use), .w = w, .n = n});
    if (use) {
        if (odd) wb_note(&p->m, off, 2, 0), wb_note(&p->m, off + 1, 3, 1);
        else {
            if (rnd() % 4 == 0) wb_note(&p->m, off, 2048, 1);
            wb_note(&p->m, off, size, 1);
            if (rnd() % 2) wb_note(&p->m, off, size, 1);
            if (rnd() % 4 == 0) wb_note(&p->m, off, 2048, 0);
        }
    }
    uint64_t lo = p->m.lo + off;
    if (vk_ahead_g.lag) land_put(lo, lo + size, v, value, !(wb_masks() && use && p->m.made != mirror_sub));       // vk_mem_gpu_pending
    plat_mutex_lock(&land_lock);
    CHECK(dlast - dfirst < 8192);
    landed[dlast++ % 8192] = (Landed){v, lo, lo + size};
    plat_mutex_unlock(&land_lock);
    p->last = v;
}


static int to_guest(const uint8_t *at) {
    for (int k = 0; k < POOLS; k++) if (pools[k] && at >= (uint8_t *)pools[k]->g && at < (uint8_t *)(pools[k]->g + pools[k]->pages * W)) return 1;
    return 0;
}
static void stages(VkCommandBuffer cb, uint64_t after, uint64_t written, uint64_t before, uint64_t used) {
    add(cb, (Op){.what = BARRIER, .size = {after, written, before, used}});
}
// As vk_sync.c does it: the part is recorded; then what it needs in front of it; and both go to the queue in that order.
static void part_ends(List *part, List *also, uint64_t v, uint64_t *seq) {
    static List front;
    VkCommandBuffer cb = (VkCommandBuffer)&front;
    int back = wb_seal(), up = mirror_seal();
    // vk_mem_mirror_prologue
    const uint64_t copy = VK_PIPELINE_STAGE_2_COPY_BIT, work = copy | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, wrote = VK_ACCESS_2_MEMORY_WRITE_BIT,
                   any = VK_ACCESS_2_MEMORY_READ_BIT | wrote;
    if (up || back) stages(cb, HZ_ALL, wrote, work, any);
    if (up) mirror_copies(cb, v);
    if (up && back) stages(cb, work, wrote, copy, VK_ACCESS_2_TRANSFER_READ_BIT);
    if (back) wb_keep(cb);
    if (up || back) stages(cb, work, wrote, HZ_ALL, any);
    send(&front), send(part);
    if (also) send(also);
    hz_host();
    push((Op){.what = PART, .n = ++*seq});
}

static List second;                     // what the other thread records, and what it is to do
static uint32_t job, job_done;
static uint64_t job_v;
static void helper(void *arg) {
    (void)arg;
    for (uint32_t k = 1;; k++) {
        while (GET(job) != k) { if (GET(stop)) return; plat_yield(); }
        for (int i = 0; i < 6; i++) {
            int p = (int)(rnd() % 2) * 2;               // the even pools; the others are the replay's meanwhile
            if (i % 2) gpu_writes(&second, p, job_v, 1); else expect(&second, p, job_v, 1);
        }
        SET(job_done, k);
    }
}

static uint8_t *arena;
static uint64_t arena_at;
static void pool_new(int k) {
    Pool *p = pools[k] = calloc(1, sizeof *p);
    uint64_t size = (uint64_t)sizes[k] * 4096;
    if (arena_at + size > watched_size) arena_at = 0;           // all old ones are long over
    p->g = (uint32_t *)(arena + arena_at), p->pages = sizes[k], arena_at += size;
    memset(p->g, 0, size), wrote((uintptr_t)p->g, (uintptr_t)p->g + size);
    mirror_offer(&p->m, (uintptr_t)p->g, (uintptr_t)p->g + size, (VkBuffer)p->g, NULL);
}

typedef struct { const char *name; int lag, mask, parts, two, lazy, merge; } Mode;
static void run(const Mode *mode, int ms) {
    mode_name = mode->name, lazy_s = mode->lazy, tracked = mode->parts;
    vk_ahead_g = (VkAheadGuards){.lag = mode->lag, .msync = mode->lag, .mask = mode->mask, .wbmerge = mode->merge, .parts = mode->parts};
    // Part numbers go on, as they do in vk_sync.c
    head = tail = lfirst = llast = dfirst = dlast = job = job_done = 0, issued = reached = done = 0, stop = waits = part_waits = 0;
    memset(nshader, 0, sizeof nshader), memset(history, 0, sizeof history), copied_bytes = 0, verdict = 0;
    mirror_setup();
    for (int k = 0; k < POOLS; k++) pool_new(k);
    PlatThread *t[3] = {plat_thread_new(gpu, NULL, "gpu"), plat_thread_new(completion, NULL, "completion"), mode->two ? plat_thread_new(helper, NULL, "helper") : NULL};
    static List part;
    int made = 0, got_later = 0, in_mirrors = 0;
    uint64_t v = 1;
    for (uint64_t t0 = plat_now_ms(); plat_now_ms() - t0 < (uint64_t)ms || v < 200; v++) {
        uint64_t need = v - 1, lead = mode->lag ? rnd() % 5 : 0;
        need -= lead < need ? lead : need;
        while (GET(done) < need) plat_yield();
        uint64_t over = GET(done);
        collect();
        mirror_frame(v);
        for (int k = 0; k < POOLS; k++) {
            Pool *p = pools[k];
            for (int i = 0; i < p->pages; i++) {        // what the game sees: everything that is over, and its own
                uint32_t g = GET(p->g[place((uint32_t)i, GPU)]);
                CHECK(g >= history[over % FRAMES_KEPT][k][i] && g <= p->is[i][GPU]);
                CHECK(p->g[place((uint32_t)i, CPU)] == p->is[i][CPU]);
                if (p->both_by[i] <= over) CHECK(GET(p->g[place((uint32_t)i, BOTH)]) == p->is[i][BOTH]);
                if (over == v - 1) CHECK(p->g[place((uint32_t)i, FLIP)] == p->is[i][FLIP] && p->g[place((uint32_t)i, ODD)] == p->is[i][ODD]);
            }
            if (rnd() % 200 == 0) {                     // given up, and another one
                in_mirrors += p->uses > 0, got_later += p->m.tries && p->m.state == MIRROR_ON;
                mirror_no_wait(&p->m);
                while (GET(done) < p->last || GET(done) < v - 1) plat_yield();
                mirror_leave(&p->m), mirror_free(&ctx, &p->m), free(p);
                pool_new(k), made++;
                for (int f = 0; f < FRAMES_KEPT; f++) memset(history[f][k], 0, sizeof history[f][k]);
                p = pools[k];
            }
            for (int i = 0; i < 1 + p->pages / 8; i++) {
                uint32_t page = rnd() % (uint32_t)p->pages, both = rnd() % 4 == 0 && p->both_by[page] <= over;
                p->g[place(page, CPU)] = p->is[page][CPU] = (uint32_t)v;
                if (both) p->g[place(page, BOTH)] = p->is[page][BOTH] = (uint32_t)v * 8 + 7;
                uint64_t at = (uintptr_t)&p->g[page * W];
                if (rnd() % 8) wrote(at, at + 4096); else mirror_flushed(&p->m, at + 40, at + 44), p->m.state == MIRROR_ON ? (void)0 : wrote(at, at + 4096);
            }
        }
        verdict = rnd() % 3 ? 0 : rnd() % 2 ? ROOM_NO_VRAM : ROOM_HOLES, insists = rnd() % 2, fail_alloc = rnd() % 16 == 0;
        wb_begin(), mirror_begin();
        fail_alloc = 0;
        if (mode->two) {
            for (int k = 0; k < POOLS; k++) mirror_use(&pools[k]->m, 0, 1, 1);          // a mirror made in the middle would miss what the other thread names
            job_v = v, SET(job, (uint32_t)v);
            for (int i = 0; i < 6; i++) if (i % 2) gpu_writes(&part, 1 + (int)(rnd() % 2) * 2, v, 0); else expect(&part, 1 + (int)(rnd() % 2) * 2, v, 0);
            part_ends(&part, NULL, v, &part_seq);
            while (GET(job_done) != (uint32_t)v) plat_yield();
            wb_end((VkCommandBuffer)&part, v, 0);
            part_ends(&second, &part, v, &part_seq);
        } else for (uint32_t q = 0; q < 3; q++) {
            for (int i = 0; i < 3; i++) {
                int k = (int)(rnd() % POOLS);
                if (rnd() % 3) expect(&part, k, v, q);
            }
            for (int i = 0; i < 3; i++) if (rnd() % 2) gpu_writes(&part, (int)(rnd() % POOLS), v, q);
            if (q == 2) wb_end((VkCommandBuffer)&part, v, vk_sync_part_seq());
            else if (tracked) wb_part((VkCommandBuffer)&part, v, vk_sync_part_seq());
            part_ends(&part, NULL, v, &part_seq);
        }
        for (int k = 0; k < POOLS; k++) for (int i = 0; i < pools[k]->pages; i++) history[v % FRAMES_KEPT][k][i] = pools[k]->is[i][GPU];
        SET(issued, v);
        push((Op){.what = END, .n = v});
    }
    while (GET(done) < issued) plat_yield();
    SET(stop, 1);
    for (int i = 0; i < 3; i++) if (t[i]) plat_thread_join(t[i]);
    collect();
    for (int k = 0; k < POOLS; k++) {
        Pool *p = pools[k];
        for (int i = 0; i < p->pages; i++) for (int j = 0; j < ROLES; j++) CHECK(p->g[place((uint32_t)i, j)] == p->is[i][j]);
        mirror_leave(&p->m), mirror_free(&ctx, &p->m), free(p);
    }
    uint64_t count, bytes;
    mirror_count(&count, &bytes);
    CHECK(!count && !bytes);
    mirror_shutdown(), wb_shutdown(&ctx), land_reset();
    CHECK(!live);
    for (int i = 0; i < 128; i++) if (gone[i].m) gone_check(&gone[i]);
    printf("%s: %u frames, %d pools (%d in mirrors, %d of them later), %llu MiB copied, shader %d %d %d, waits %d and %d for a part\n", mode->name, (unsigned)v,
           made, in_mirrors, got_later, (unsigned long long)copied_bytes >> 20, nshader[0], nshader[1], nshader[2], waits, part_waits);
    CHECK(made > 2 && in_mirrors && nshader[1] + nshader[0] > 50 && (nshader[2] > 20) == (mode->mask && mode->lag));
}

VkResult vkCreateDescriptorSetLayout(VkDevice d, const VkDescriptorSetLayoutCreateInfo *i, const VkAllocationCallbacks *a, VkDescriptorSetLayout *o) { (void)d, (void)i, (void)a; *o = (VkDescriptorSetLayout)(uintptr_t)1; return VK_SUCCESS; }
VkResult vkCreatePipelineLayout(VkDevice d, const VkPipelineLayoutCreateInfo *i, const VkAllocationCallbacks *a, VkPipelineLayout *o) { (void)d, (void)i, (void)a; *o = (VkPipelineLayout)(uintptr_t)1; return VK_SUCCESS; }
VkResult vkCreateShaderModule(VkDevice d, const VkShaderModuleCreateInfo *i, const VkAllocationCallbacks *a, VkShaderModule *o) { (void)d, (void)i, (void)a; *o = (VkShaderModule)(uintptr_t)1; return VK_SUCCESS; }
static int pipes;
VkResult vkCreateComputePipelines(VkDevice d, VkPipelineCache c, uint32_t n, const VkComputePipelineCreateInfo *i, const VkAllocationCallbacks *a, VkPipeline *o) { (void)d, (void)c, (void)n, (void)i, (void)a; *o = (VkPipeline)(uintptr_t)1, pipes++; return VK_SUCCESS; }
void vkDestroyDescriptorSetLayout(VkDevice d, VkDescriptorSetLayout o, const VkAllocationCallbacks *a) { (void)d, (void)o, (void)a; }
void vkDestroyPipelineLayout(VkDevice d, VkPipelineLayout o, const VkAllocationCallbacks *a) { (void)d, (void)o, (void)a; }
void vkDestroyShaderModule(VkDevice d, VkShaderModule o, const VkAllocationCallbacks *a) { (void)d, (void)o, (void)a; }
void vkDestroyPipeline(VkDevice d, VkPipeline o, const VkAllocationCallbacks *a) { (void)d, (void)o, (void)a; pipes--; }
PFN_vkVoidFunction vkGetDeviceProcAddr(VkDevice d, const char *n) { (void)d, (void)n; return (PFN_vkVoidFunction)rt_fatal; }

// ---- one thing at a time, on this thread: the queue runs at once
static Mirror one[3];
static void offer(int k, uint64_t mib, uint64_t size) {
    uint64_t lo = (uintptr_t)arena + (mib << 20);
    memset(arena + (mib << 20), 0, size), wrote(lo, lo + size);
    mirror_offer(&one[k], lo, lo + size, (VkBuffer)(uintptr_t)lo, NULL);
}
static void begin(uint64_t v) { mirror_frame(v), wb_begin(), mirror_begin(); }
static List cb;
static uint64_t copy(uint64_t v) {      // what is marked; how many bytes
    uint64_t before = copied_bytes;
    if (mirror_seal()) mirror_copies((VkCommandBuffer)&cb, v);
    for (int i = 0; i < cb.n; i++) run_op(&cb.op[i]);
    cb.n = 0;
    return copied_bytes - before;
}
static void send_now(void) { for (int i = 0; i < cb.n; i++) run_op(&cb.op[i]); cb.n = 0; }
static List both;
static void over(uint64_t v) { issued = done = v, collect(); }
static void drop_one(int k) { mirror_leave(&one[k]), mirror_free(&ctx, &one[k]); }

static void small(void) {
    enum { M = 1 << 20 };
    static ShadowPool sh;
    uint64_t v = 100;
    vk_ahead_g = (VkAheadGuards){.lag = 1, .msync = 1, .mask = 1, .wbmerge = 1, .parts = 1};
    lazy_s = 0, mirror_setup(), over(v);

    // Refused by the driver: other tries, further and further apart, and the pool gets its mirror in the end
    offer(0, 0, M), begin(++v), fail_alloc = 1, asked = 0;
    uint64_t at[9] = {v}, frame = v;
    CHECK(!mirror_use(&one[0], 0, 4, 1) && asked == 1);
    int got = 1;
    for (; got < 9; frame++) {
        begin(frame);
        CHECK(!mirror_use(&one[0], 0, 4, 1));
        if (asked > got) CHECK(asked == got + 1), at[got++] = frame;
    }
    for (int i = 1; i < 9; i++) { uint64_t gap = 30ull << (i < 7 ? i - 1 : 6); CHECK(at[i] - at[i - 1] >= gap && at[i] - at[i - 1] <= gap + 30); }
    fail_alloc = 0;
    for (uint64_t end = frame + 1980; frame < end && !mirror_use(&one[0], 0, 4, 1); frame++) begin(frame);
    CHECK(one[0].state == MIRROR_ON && copy(v) == M);
    drop_one(0);
    // Not for good reasons: never again. And no room: again as soon as there is some
    offer(0, 0, M), offer(1, 1, M), offer(2, 2, M), begin(++frame), asked = 0;
    unwatched = 1, CHECK(!mirror_use(&one[0], 0, 4, 1)), unwatched = 0;
    alone_is = 0, CHECK(!mirror_use(&one[1], 0, 4, 1)), alone_is = 1;
    verdict = ROOM_NO_VRAM, CHECK(!mirror_use(&one[2], 0, 4, 1));
    for (int i = 0; i < 500; i++) begin(++frame);
    CHECK(!asked && one[2].state == MIRROR_NO);
    verdict = 0;
    for (int i = 0; i < 31; i++) begin(++frame);
    CHECK(asked == 1 && one[2].state == MIRROR_ON && one[0].state == MIRROR_NO && one[1].state == MIRROR_NO);
    copy(v);
    // Given up while it waits: the list lets it go
    drop_one(0), drop_one(1), drop_one(2);
    offer(0, 0, M), begin(++frame), verdict = ROOM_NO_VRAM, CHECK(!mirror_use(&one[0], 0, 4, 1)), verdict = 0;
    drop_one(0), asked = 0;
    for (int i = 0; i < 100; i++) begin(++frame);
    CHECK(!asked);
    // Two large ones in want of room: one a time
    offer(0, 0, 40 * M), offer(1, 40, 40 * M), begin(++frame), verdict = ROOM_NO_VRAM;
    CHECK(!mirror_use(&one[0], 0, 4, 1) && !mirror_use(&one[1], 0, 4, 1));
    verdict = 0;
    int first = 0;
    for (int i = 0; i < 100; i++) { begin(++frame); int on = (one[0].state == MIRROR_ON) + (one[1].state == MIRROR_ON); if (on == 1) first++; }
    CHECK(first >= 29 && one[0].state == MIRROR_ON && one[1].state == MIRROR_ON);
    CHECK(copy(v) == 80 * M && !memcmp((void *)one[0].buffer, arena, 40 * M));
    drop_one(1);

    // A word on its way into a large pool that was written all over: a small piece goes past it, the rest does not wait
    over(v), begin(++frame), v++;
    CHECK(mirror_use(&one[0], 0, 4, 0));
    CHECK(copy(v) == 0);
    wb_note(&one[0], 5 * M, 4, 1), wb_seal(), wb_keep((VkCommandBuffer)&cb);
    for (int i = 0; i < cb.n; i++) run_op(&cb.op[i]);
    cb.n = 0;
    ((uint32_t *)one[0].buffer)[5 * M / 4] = 7;
    static List back;
    wb_end((VkCommandBuffer)&back, v, 0);
    issued = v;
    for (uint32_t i = 0; i < 40 * M / 4096; i++) *(uint32_t *)(arena + i * 4096ull + 8) = i + 1;
    wrote((uintptr_t)arena, (uintptr_t)arena + 40 * M);
    begin(++frame), v++;
    CHECK(mirror_use(&one[0], 0, 4, 0));
    waits = 0, mirror_seal(), mirror_copies((VkCommandBuffer)&cb, v);
    for (int i = 0; i < back.n; i++) run_op(&back.op[i]);                 // the queue: first the one before
    uint64_t past = 0;
    for (int i = 0; i < cb.n; i++) { if (cb.op[i].what == SHADER) past += cb.op[i].k[1] * 4ull; run_op(&cb.op[i]); }
    cb.n = back.n = 0;
    for (uint32_t i = lfirst; i != llast; i++) CHECK(later[i % 4096].v >= v - 1);
    CHECK(later[(llast - 1) % 4096].v == v && later[(llast - 2) % 4096].v == v && !waits && past == 4 * M && ((uint32_t *)one[0].buffer)[5 * M / 4] == 7 && *(uint32_t *)(arena + 5 * M) == 7);
    for (uint32_t i = 0; i < 40 * M / 4096; i++) CHECK(*(uint32_t *)((uint8_t *)one[0].buffer + i * 4096ull + 8) == i + 1);
    // Checking: not the piece that is to be copied once more; everything else once a round
    uint64_t pos = 0, sum = 0;
    static uint8_t picked[40 * 16];
    MirrorRun some[64];
    while (sum < 36 * M) { int k = mirror_pick(&pos, some, 64, 64 * M);
        CHECK(k); for (int j = 0; j < k; j++) { sum += some[j].size; CHECK(!picked[some[j].off >> 16]++); CHECK(some[j].off < 4 * M || some[j].off >= 8 * M); } }
    CHECK(sum == 36 * M);
    // It is over: those pages come once more, and then no more
    over(v), begin(++frame), v++, mirror_use(&one[0], 0, 4, 0);
    CHECK(copy(v) == 4 * M);
    over(v), begin(++frame), v++, mirror_use(&one[0], 0, 4, 0);
    CHECK(copy(v) == 0);
    // The marks of a submission that is over are gone when a later one gets its place: only the new page comes again
    {
        while ((v + 1) % MASKS != 0) v++;
        over(v), begin(++frame), v++, mirror_use(&one[0], 0, 4, 0);
        land_put(one[0].lo, one[0].lo + 4096, v, 0, 0), wb_note(&one[0], 0, 4, 1), wb_seal(), wb_keep((VkCommandBuffer)&cb), wb_end((VkCommandBuffer)&cb, v, 0);
        cb.n = 0, issued = v, wrote(one[0].lo, one[0].lo + 4096);
        begin(++frame), v++, mirror_use(&one[0], 0, 4, 0), copy(v), over(v);
        begin(++frame), v++, mirror_use(&one[0], 0, 4, 0);
        CHECK(copy(v) == 4096);
        while ((v + 1) % MASKS != 0) v++;
        over(v), begin(++frame), v++, mirror_use(&one[0], 0, 4, 0);
        wb_note(&one[0], 65536, 4, 1), wb_seal(), wb_keep((VkCommandBuffer)&cb), wb_end((VkCommandBuffer)&cb, v, 0);
        cb.n = 0, issued = v, wrote(one[0].lo + 65536, one[0].lo + 65536 + 4096);
        begin(++frame), v++, mirror_use(&one[0], 0, 4, 0), copy(v), over(v);
        begin(++frame), v++, mirror_use(&one[0], 0, 4, 0);
        CHECK(copy(v) == 4096);
    }
    // Two submissions on their way, each into another piece: each piece goes past its own mask
    over(v), begin(++frame);
    for (int k = 0; k < 2; k++) {
        v++;
        if (k) begin(++frame);
        mirror_use(&one[0], 0, 4, 0), wb_note(&one[0], (uint64_t)(1 + k * 4) * M, 4, 1), wb_seal(), wb_keep((VkCommandBuffer)&cb), send_now();
        ((uint32_t *)one[0].buffer)[(1 + k * 4) * M / 4] = 1000 + (uint32_t)k;
        wb_end((VkCommandBuffer)&cb, v, 0), back = cb, cb = (List){0};
        for (int i = 0; i < back.n; i++) add((VkCommandBuffer)&both, back.op[i]);
        issued = v;
    }
    wrote(one[0].lo, one[0].hi), begin(++frame), v++, mirror_use(&one[0], 0, 4, 0);
    mirror_seal(), mirror_copies((VkCommandBuffer)&cb, v);
    for (int i = 0; i < both.n; i++) run_op(&both.op[i]);
    both.n = 0, send_now();
    CHECK(((uint32_t *)one[0].buffer)[1 * M / 4] == 1000 && ((uint32_t *)one[0].buffer)[5 * M / 4] == 1001);
    over(v);
    // A write while it is brought up to date comes with the next submission at the latest
    begin(++frame), v++, mirror_use(&one[0], 0, 4, 0), copy(v), over(v);
    begin(++frame), v++, meanwhile = (uint32_t *)arena, mirror_use(&one[0], 0, 4, 0);
    CHECK(copy(v) == 0), over(v);
    begin(++frame), v++, mirror_use(&one[0], 0, 4, 0), copy(v), over(v);
    CHECK(!meanwhile && *(uint32_t *)one[0].buffer == 77);

    // This submission asked ahead for what the last one used
    begin(++frame), looks = 0, looked[1] = 0;
    CHECK(mirror_use(&one[0], 0, 4, 0)), begin(++frame);
    CHECK(looks == 2 && looked[0] <= one[0].lo && looked[1] >= one[0].hi);
    // An earlier part of the same submission still writes into the game's memory there: the copy waits for it
    over(v), begin(++frame), v++, tracked = 1, part_waits = 0;
    parts_over = part_seq + 1, land_put(one[0].lo, one[0].lo + 4, v, part_seq + 1, 1), part_seq += 1;
    wrote(one[0].lo, one[0].lo + 4), mirror_use(&one[0], 0, 4, 0);
    CHECK(copy(v) == 4096 && part_waits == 1);
    drop_one(0), over(v);

    // The old words' memory is used again, and more than 16 MiB of it is not kept
    offer(0, 0, 60 * M), begin(++frame), v++, mirror_use(&one[0], 0, 4, 1), copy(v);
    int none = live;
    for (int round = 0; round < 4; round++) {
        asked = 0;
        for (int i = 0; i < 10; i++) wb_note(&one[0], (uint64_t)i * 4 * M, 4 * M, 1);
        wb_seal(), wb_keep((VkCommandBuffer)&cb), send_now();
        for (int i = 0; i < 10; i++) ((uint32_t *)one[0].buffer)[i * M + 5] = (uint32_t)(round * 10 + i + 1), ((uint32_t *)arena)[i * M + 6] = (uint32_t)(round + 90);
        wb_end((VkCommandBuffer)&cb, v, 0), send_now();
        for (int i = 0; i < 10; i++) CHECK(((uint32_t *)arena)[i * M + 5] == (uint32_t)(round * 10 + i + 1) && ((uint32_t *)arena)[i * M + 6] == (uint32_t)(round + 90));
        CHECK(live <= none + 10 + 10 + 1);          // chunks, a list each, the mask
        over(v), begin(++frame), v++;
        CHECK(live <= none + 4 + 1 && asked == (round ? 7 : 11));
    }
    // Chunks with room left at the end of a submission, and one of the few that stay is too small for the next write
    for (int round = 0; round < 3; round++) {
        for (int i = 0; i < 10; i++) wb_note(&one[0], (uint64_t)i * 4 * M, round ? M / 2 : 3 * M, 1);
        for (int i = 0; i < 10; i++) wb_note(&one[0], (uint64_t)i * 4 * M, round ? M / 2 : 3 * M, 1);           // known already
        if (round == 2) wb_note(&one[0], 41 * M, 3 * M, 1);
        wb_seal(), wb_keep((VkCommandBuffer)&cb), send_now();
        for (int i = 0; i < 11; i++) ((uint32_t *)one[0].buffer)[i * M + M / 4 + 5 - (round ? M / 4 : 0)] = (uint32_t)(round * 10 + i + 500);
        wb_end((VkCommandBuffer)&cb, v, 0);
        uint32_t ranges = 0;
        for (int i = 0; i < cb.n; i++) if (cb.op[i].what == SHADER) ranges += cb.op[i].k[0];
        CHECK(ranges == 10u + (round == 2)), send_now();
        for (int i = 0; i < 10; i++) CHECK(((uint32_t *)arena)[i * M + M / 4 + 5 - (round ? M / 4 : 0)] == (uint32_t)(round * 10 + i + 500));
        over(v), begin(++frame), v++;
    }
    // Memory that an earlier submission still uses is not taken again
    wb_note(&one[0], 0, 4, 1), wb_seal(), wb_keep((VkCommandBuffer)&cb), wb_end((VkCommandBuffer)&cb, v, 0);
    VkBuffer aside = (VkBuffer)cb.op[0].to;
    cb.n = 0, issued = v, begin(++frame), v++;
    wb_note(&one[0], 0, 4, 1), wb_seal(), wb_keep((VkCommandBuffer)&cb);
    CHECK((VkBuffer)cb.op[0].to != aside);
    wb_end((VkCommandBuffer)&cb, v, 0), cb.n = 0, over(v), begin(++frame), v++;
    // Not whole words, or too many: as they are
    nshader[1] = 0;
    wb_note(&one[0], 0, 4 * M + 4, 1), wb_note(&one[0], 8 * M + 1, 4, 1), wb_note(&one[0], 60 * M - 4, 64, 1), wb_note(&one[0], 60 * M, 4, 1);
    wb_seal(), wb_keep((VkCommandBuffer)&cb), cb.n = 0, copied_bytes = 0;
    wb_end((VkCommandBuffer)&cb, v, 0), cb.n = 0;
    CHECK(copied_bytes == 4 * M + 4 + 4 && nshader[1] == 1);
    drop_one(0), over(v);

    // No memory for a mask: the next submission waits for the writer
    vk_ahead_g.mask = 1;
    offer(0, 0, M), begin(++frame), v++, mirror_use(&one[0], 0, 4, 1), copy(v);
    wb_note(&one[0], 0, 4, 1), wb_seal(), wb_keep((VkCommandBuffer)&cb), fail_alloc = 1, wb_end((VkCommandBuffer)&cb, v, 0), fail_alloc = 0;
    CHECK(!wb_masked(&one[0], v) && one[0].mask.failed);
    cb.n = 0, drop_one(0), over(v);

    // Only the 64 KiB pieces that are used; the shadow is told in time
    lazy_s = 1, mirror_setup();
    offer(0, 0, M + 4096), one[0].shadow = &sh, sh.m.shadow = (void *)&sh, begin(++frame), v++, touched = 0;
    CHECK(mirror_use(&one[0], 0, 4, 1) && touched && copy(v) == 65536);
    CHECK(mirror_keeps(&one[0], 100, 65536 - 100) && !mirror_keeps(&one[0], 100, 65536) && !mirror_keeps(&one[0], M, 4));
    CHECK(mirror_use(&one[0], 65530, 100, 0) && copy(v) == 65536 && mirror_use(&one[0], M, UINT64_MAX, 0) && copy(v) == 4096);
    CHECK(mirror_use(&one[0], 0, 131072, 0) && copy(v) == 0);
    wrote(one[0].lo, one[0].hi), over(v), begin(++frame), v++, sh.touched = 0, touched = 0;
    CHECK(mirror_use(&one[0], 0, 4, 0) && touched && copy(v) == 131072 + 4096);
    wb_note(&one[0], 5 * 65536, 4, 1);                        // never bound: comes with it
    CHECK(copy(v) == 65536 && mirror_keeps(&one[0], 5 * 65536, 65536));
    begin(++frame), CHECK(mirror_use(&one[0], 0, UINT64_MAX, 0) && copy(v) == (16 - 3) * 65536ull && !one[0].missing);
    drop_one(0), over(v);
    lazy_s = 0, verdict = 0, mirror_setup();
    offer(0, 0, M), one[0].shadow = &sh, begin(++frame), v++, mirror_use(&one[0], 0, 4, 1), copy(v), over(v), begin(++frame), touched = sh.touched = 0;
    CHECK(mirror_use(&one[0], 0, 4, 0) && touched);
    drop_one(0);
    mirror_shutdown(), wb_shutdown(&ctx), land_reset();
    CHECK(!live);
}

int main(int argc, char **argv) {
    watched_size = 128 << 20, watched = arena = (uint8_t *)(uintptr_t)(1ull << 37), stamps = calloc(watched_size >> 12, 4);
    CHECK(plat_mem_reserve(1ull << 37, watched_size, 0) && plat_mem_commit(1ull << 37, watched_size));       // where the write watch can follow
    ctx.props.limits.minStorageBufferOffsetAlignment = 64;
    static const Mode modes[] = {
        {"in place, exact waits", 0, 0, 0, 0, 0, 0}, {"ahead", 1, 1, 1, 0, 0, 1}, {"ahead, two threads", 1, 1, 0, 1, 0, 1},
        {"ahead, no masks", 1, 0, 1, 0, 0, 1}, {"ahead, lazy", 1, 1, 1, 0, 1, 1}, {"two threads, lazy", 1, 1, 0, 1, 1, 1}};
    small();
    for (int i = 0; i < 6; i++) if (argc < 2 || atoi(argv[1]) == i) run(&modes[i], 1200);
    puts("ok");
    return 0;
}
