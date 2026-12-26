// Runs runtime/vk_texback.c against a model of the game's memory and of a GPU that is a frame or two behind: what a return
// leaves in memory must be what a plain look at the history says. Then the grass map by itself, a frame late on purpose.
// Compile with a runtime file's flags: clang <flags> tests/texback_test.c runtime/vk_texback.c <platform files> -o t && ./t
// [grass side]. tests/texture_tests.py does it.
#include "vk_texback.h"
#include "cfg.h"
#include "gfx.h"
#include "host.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include "vk_ahead.h"
#include "vk_exec.h"
#include "vk_rec.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int step;
static void fail(int line, const char *what) { printf("step %d line %d: %s\n", step, line, what); fflush(stdout); _Exit(1); }
#define CHECK(c) ((c) ? (void)0 : fail(__LINE__, #c))
static uint64_t x = 88172645463325252ull;
static uint32_t rnd(uint32_t n) { x ^= x << 13, x ^= x >> 7, x ^= x << 17; return (uint32_t)(x >> 24) % n; }

// ---- the runtime around it
GfxStats gfx_counters;
unsigned rt_trace;
int vk_ahead_on = 1;
VkAheadGuards vk_ahead_g = {.lag = 1, .oneshot = 1};
static uint32_t side = 192;
static uint64_t recording = 1, done, told, small_said;
static int locks, may_flush = 1;
void rt_log(const char *f, ...) { (void)f; }
void rt_fatal(const char *f, ...) { printf("%s\n", f); _Exit(2); }
int rt_knob(const char *n, const char *d) { (void)n; return atoi(d); }
int rt_ab(void) { return 0; }
const char *cfg_get(const char *n) { (void)n; return NULL; }
int cfg_int(const char *n) { (void)n; return 65536; }
int cfg_bool(const char *n) { (void)n; return 1; }
void *rt_realloc_wait(void *o, size_t n, const char *w) { (void)w; return realloc(o, n); }
void perf_count(int k) { (void)k; }
uint32_t res_grass_cut_px(void) { return side; }
int nvn_sync_ahead_on(void) { return 1; }
uint64_t nvn_sync_ahead_guard(void) { return told; }
uint64_t vk_sync_fence_done(void) { return done; }
uint64_t vk_exec_recording_fence(void) { return recording; }
static int part = 1;
int vk_exec_part_mark(void) { return part; }
void vk_texture_lock(void) { locks++; }
void vk_texture_unlock(void) { locks--; }
void vk_ahead_small(uint64_t a, uint64_t v) { (void)a; small_said = v; }

// ---- the game's memory, with the time of the last write to each page
enum { PAGES = 256, BYTES = PAGES * 4096 };
static uint8_t *G;
static uint32_t page[PAGES], now_ = 1;
static int tracked = 1;
static void wrote(uint64_t a, uint64_t n) { for (uint64_t p = (a - (uintptr_t)G) / 4096; p * 4096 < a + n - (uintptr_t)G; p++) page[p] = now_; now_++; }
int vk_mem_changed(uint64_t a, uint64_t n, uint32_t since, uint32_t *now) {
    int r = 0;
    for (uint64_t p = (a - (uintptr_t)G) / 4096; p * 4096 < a + n - (uintptr_t)G; p++) r |= page[p] > since;
    *now = now_++;
    return tracked ? r : -1;
}

// ---- textures. An image is one tag for each part (a level of a layer), whose bytes in memory are all that tag
enum { N = 28 };
typedef struct {
    VkbItem i;
    VkTexImage img;
    tex_t t;
    TexVkFormat f;
    int parts;
    uint8_t tag[8];
    // the model's
    int ahead, streak, spoiled, mirrored, part;
    uint32_t at;                                  // memory time of the draw
    uint8_t *then;                                // its bytes then
    uint64_t order, value, frame, returned;
    struct { uint8_t tag; uint64_t value, frame; uint32_t at; int spoiled; } before;   // the end of the frame before the last draw's
} T;
static T t[N];
static int grass_like(const T *q) { return q->t.d.width == side && (q->t.d.flags & NVN_TEXTURE_FLAGS_LINEAR_RENDER_TARGET); }

VkcShape vkc_shape(const nvn_texdesc *d, uint32_t levels, uint32_t layers) { return (VkcShape){d->width, d->height, 1, levels, layers}; }
void vkc_box_whole(const nvn_texdesc *d, uint32_t level, uint32_t layer, VkcBox *o) { (void)d; *o = (VkcBox){.level = level, .layer = layer, .n = 1, .row = 16, .img = 16}; }
static const T *of_tex(const tex_t *p) { return (const T *)((const char *)p - offsetof(T, t)); }
int vkc_box_store(const tex_t *p, const VkcBox *b, uint8_t *rows, size_t row, size_t img, int write, int whole) {
    (void)row, (void)img, (void)whole;
    const T *q = of_tex(p);
    uint64_t n = q->i.size / (uint64_t)q->parts, k = b->level * q->img.layers + b->layer;
    CHECK(write);
    memset((uint8_t *)(uintptr_t)q->i.addr + k * n, rows[0], n);
    wrote(q->i.addr + k * n, n);
    return 1;
}

// ---- the GPU: a copy counts when its value is done, one in the upload batch when that is waited for
typedef struct { uint8_t tag, dead; uint64_t busy; } Buf;
static long nbufs;
static int copies_open, batch, flushed;
int vkt_read_plan(const VktTex *v, const VkcBox *b, VktRead *r) { (void)v; *r = (VktRead){.box = *b}; r->form.comp = of_tex(v->t)->t.d.format != NVN_FORMAT_RGBA8; return 1; }
void vkt_read_stage(VktRead *r) { Buf *b = calloc(1, sizeof *b); nbufs++; r->buf = (VkBuffer)b, r->mem = (VmaAllocation)b, r->map = &b->tag; }
void vkt_wait(VkCommandBuffer cb, VkPipelineStageFlags2 from, VkAccessFlags2 made, VkPipelineStageFlags2 to, VkAccessFlags2 need) {
    (void)from, (void)need;
    CHECK(cb);
    if (to == VK_PIPELINE_STAGE_2_COPY_BIT) copies_open = 1;
    else CHECK(copies_open && made == VK_ACCESS_2_TRANSFER_WRITE_BIT && to == VK_PIPELINE_STAGE_2_HOST_BIT), copies_open = 0;
}
void vkt_read_copy(VkCommandBuffer cb, VkImage img, const VktRead *r) {
    Buf *b = (Buf *)r->buf;
    const T *q = (const T *)img;
    CHECK(copies_open && b && !b->dead && b->busy <= done);
    b->tag = q->tag[r->box.level * q->img.layers + r->box.layer] ^ (r->form.comp ? 0x55 : 0);
    b->busy = batch ? UINT64_MAX : recording;
    CHECK((cb == (VkCommandBuffer)8) == batch);
}
static Buf *batched[4096];
static int nbatched;
const uint8_t *vkt_read_done(const VktRead *r) { const Buf *b = (const Buf *)r->buf; CHECK(!b->dead && (b->busy <= done || (b->busy == UINT64_MAX && flushed))); return r->map; }
void vkt_read_rows(const VktRead *r, uint8_t *mem) { CHECK(r->form.comp); mem[0] = *vkt_read_done(r) ^ 0x55; }
static void buf_free(VkBuffer v) { Buf *b = (Buf *)v; CHECK(!b->dead); b->dead = 1, nbufs--; CHECK(nbatched < 4096); batched[nbatched++] = b; }
void vkt_read_free(VktRead *r) { CHECK(((Buf *)r->buf)->busy <= done || flushed); buf_free(r->buf); }
void vk_defer_buffer_until(VkBuffer v, VmaAllocation a, uint64_t tl) { CHECK(a == (VmaAllocation)v && tl >= ((Buf *)v)->busy); buf_free(v); }
VkCommandBuffer vk_upload_begin(void) { CHECK(!batch); batch = 1, flushed = 0; return (VkCommandBuffer)8; }
void vk_upload_end(void) { CHECK(batch && !copies_open); batch = 0; }
uint64_t vk_upload_flush(int wait) { CHECK(wait && may_flush && !batch); flushed = 1; return 1; }

// ---- the same by the book
static uint64_t frame_(void) { return gfx_counters.frames; }
static int m_wanted(const T *q) { return q->i.size <= 65536 || q->streak < 16 || (side > 128 && grass_like(q)); }
static int m_rewritten(const T *q) {
    uint64_t a = q->i.addr - (uintptr_t)G, lo = (a + 4095) / 4096, hi = (a + q->i.size) / 4096, some = 0;
    if (lo < hi) { for (uint64_t p = lo; p < hi; p++) some |= page[p] > q->at; return some; }
    return memcmp(q->then, G + a, q->i.size) != 0;
}
static uint8_t *E;   // what must be in memory
static void m_put(const T *q, uint8_t *to, const uint8_t *tag) { uint64_t n = q->i.size / (uint64_t)q->parts; for (int k = 0; k < q->parts; k++) memset(to + (q->i.addr - (uintptr_t)G) + (uint64_t)k * n, tag[k], n); }
static long n_before, n_back, n_kept;

static void draw(T *q, int mirrored) {
    static uint64_t orders;
    static uint8_t tags;
    vk_texture_lock();
    part++;
    if (q->i.written != recording) q->part = part;
    if (mirrored) {
        if (q->frame != frame_()) q->before.tag = q->tag[0], q->before.value = q->value, q->before.frame = q->frame, q->before.at = q->at, q->before.spoiled = q->spoiled, q->spoiled = 0;
        q->streak = q->frame == frame_() && q->streak ? q->streak : q->frame + 1 == frame_() && q->streak ? q->streak + (q->streak < 16) : 1;
        q->ahead = 1, q->order = ++orders, q->value = recording, q->frame = frame_(), q->mirrored = 1;
        memcpy(q->then, (void *)(uintptr_t)q->i.addr, q->i.size);
    }
    vkb_drawn(&q->i, mirrored);
    q->at = now_ - 1;
    for (int k = 0; k < q->parts; k++) q->tag[k] = ++tags;
    CHECK(q->i.written == recording && q->i.part == q->part);
    CHECK(!mirrored || !m_wanted(q) || vkb_waiting());
    vk_texture_unlock();
}

static int by_order(const void *a, const void *b) { const T *p = *(T *const *)a, *q = *(T *const *)b; return p->order < q->order ? -1 : 1; }
// all: a return of a range, else of what is done by value
static void back(int all, uint64_t a, uint64_t n, uint64_t value) {
    T *v[N];
    int k = 0, later = 0;
    memcpy(E, G, BYTES);
    uint32_t pg[PAGES];
    memcpy(pg, page, sizeof pg);
    T *lag[N];
    int nlag = 0;
    for (T *q = t; q < t + N; q++) {
        if (!q->ahead || (all ? q->i.addr >= a + n || q->i.addr + q->i.size <= a : !m_wanted(q))) continue;
        if (!all && q->value > value) { later = 1, lag[nlag++] = q; continue; }
        if (m_rewritten(q)) q->ahead = 0, n_kept++;
        else v[k++] = q;
    }
    qsort(v, (size_t)k, sizeof *v, by_order);
    vk_texture_lock();
    if (all) vkb_return(a, n);
    else vkb_return_done(value);
    vk_texture_unlock();
    CHECK(all || vkb_waiting() == later);
    for (int j = 0; j < nlag; j++) {   // the frame before may have come instead
        T *q = lag[j];
        if (q->i.returned <= q->returned) continue;
        CHECK(grass_like(q) && q->before.frame + 1 == q->frame && q->i.returned == q->before.value && q->before.value <= value && q->before.value <= done);
        CHECK(q->value <= told && !q->before.spoiled && !q->spoiled && q->parts == 1);
        for (uint64_t p = (q->i.addr - (uintptr_t)G) / 4096; p * 4096 < q->i.addr + q->i.size - (uintptr_t)G; p++) CHECK(pg[p] <= q->before.at);
        for (T *o = t; o < t + N; o++) CHECK(o == q || !o->ahead || o->i.addr >= q->i.addr + q->i.size || o->i.addr + o->i.size <= q->i.addr);
        m_put(q, E, &q->before.tag);
        q->returned = q->i.returned, q->at = now_ - 1, n_before++;
    }
    for (int j = 0; j < k; j++) m_put(v[j], E, v[j]->tag), v[j]->ahead = 0, v[j]->returned = v[j]->value, n_back++;
    if (getenv("DBG") && memcmp(E, G, BYTES)) {
        int b = 0; while (E[b] == G[b]) b++;
        printf("all %d value %llu done %llu told %llu at %x want %d have %d\n", all, (unsigned long long)value, (unsigned long long)done, (unsigned long long)told, b, E[b], G[b]);
        for (T *q = t; q < t + N; q++) { uint64_t o = q->i.addr - (uintptr_t)G; if (o <= (uint64_t)b && o + q->i.size > (uint64_t)b) printf("%d: at %llx size %llu parts %d tags %d %d before %d value %llu frame %llu streak %d ahead %d/%d order %llu grass %d ret %llu\n", (int)(q - t), (unsigned long long)o, (unsigned long long)q->i.size, q->parts, q->tag[0], q->tag[1], q->before.tag, (unsigned long long)q->value, (unsigned long long)q->frame, q->streak, q->ahead, q->i.ahead, (unsigned long long)q->order, grass_like(q), (unsigned long long)q->i.returned); }
    }
    CHECK(!memcmp(E, G, BYTES));
    for (T *q = t; q < t + N && !all; q++) CHECK((m_wanted(q) && (q->ahead || value <= q->returned + 64)) || (!q->i.shot[0] && !q->i.shot[1]));
    for (T *q = t; q < t + N; q++) CHECK(q->i.ahead == q->ahead), CHECK(!q->ahead || vkb_holds_newest(&q->i) == !m_rewritten(q));
}

static void next_value(void) {
    vkb_record((VkCommandBuffer)16, recording);
    CHECK(!locks && !copies_open);
    for (T *q = t; q < t + N; q++) CHECK(q->i.returned || !q->i.shot[0]);   // nobody asked for it yet
    recording++;
    while (nbatched) free(batched[--nbatched]);
    flushed = 0;
}

static void make(T *q, uint32_t w, int linear, uint64_t at, uint64_t size, uint32_t levels, uint32_t layers, int format) {
    if (q->then) vkb_gone(&q->i), free(q->then);
    memset(q, 0, sizeof *q);
    q->img.levels = levels, q->img.layers = layers, q->img.image = (VkImage)q, q->parts = (int)(levels * layers);
    q->t.d.width = q->t.d.height = w, q->t.d.format = format, q->t.L.size = size;
    if (linear) q->t.d.flags = NVN_TEXTURE_FLAGS_LINEAR_RENDER_TARGET;
    q->i = (VkbItem){.tex = {&q->img, &q->t, &q->f}, .addr = (uintptr_t)G + at, .size = size};
    q->then = malloc(size);
}

static void any(T *q) {
    static const uint64_t S[] = {512, 512, 2048, 6144, 8192, 20480, 65536, 131072};
    if (!rnd(3)) { make(q, side, rnd(4) != 0, 4096 * rnd(4) * 40, side * side * 4, 1, 1, NVN_FORMAT_RGBA8); return; }
    uint64_t n = S[rnd(8)], at = rnd(12) * 65536ull + rnd(5) * 512 * (n < 8192);
    make(q, 8, 0, at, n, 1 + rnd(2), 1 + rnd(2), rnd(4) ? NVN_FORMAT_RGBA8 : NVN_FORMAT_RGBA8 + 1);
}

static void random_play(int steps) {
    for (T *q = t; q < t + N; q++) any(q);
    for (step = 0; step < steps; step++) {
        T *q = &t[rnd(N)];
        uint32_t op = rnd(100);
        if (op < 40) draw(q, 1);
        else if (op < 43) { vk_texture_lock(); if (q->i.written != recording) q->part = part; vkb_stored(&q->i), q->spoiled |= recording > q->value; vk_texture_unlock(); CHECK(q->i.written == recording); }
        else if (op < 53) { uint64_t n = 1 + rnd(600), a = rnd(BYTES - 600); if (rnd(3)) a = q->i.addr - (uintptr_t)G + rnd((uint32_t)q->i.size / 2); if (rnd(4)) memset(G + a, (int)rnd(256), n); wrote((uintptr_t)G + a, n); }
        else if (op < 58) { uint64_t a = q->i.addr + (rnd(4) ? rnd((uint32_t)q->i.size) : q->i.size), n = 1 + rnd(9000); int some = 0; uint64_t v = 0;
            for (T *o = t; o < t + N; o++) if (o->ahead && o->i.addr < a + n && o->i.addr + o->i.size > a) { some = 1; if (o->i.written > v) v = o->i.written; }
            CHECK(vkb_ahead(a, n) == some && vkb_value(a, n) == v && !vkb_ahead(a, 0));
            back(1, a, n, 0); }
        else if (op < 60) any(q);
        else if (op < 61) any(q), draw(q, 0), CHECK(!q->i.ahead), any(q);   // its storage is not the CPU's
        else {
            next_value();
            if (rnd(3)) gfx_counters.frames++;
            for (int k = 0; k < 6; k++) if (rnd(8)) draw(&t[k], 1);   // a few are drawn all the time
            if (rnd(5)) { uint64_t d = recording - 1 - rnd(3) % recording; if (d > done && d < recording) done = d; }
            told = rnd(6) ? recording : done;
            uint64_t v = 0;
            for (T *o = t; o < t + N; o++) if (o->ahead && m_wanted(o) && o->value > done && o->value <= recording && o->value > v) v = o->value;
            uint64_t one = vkb_oneshot(done, recording);
            CHECK(one <= v);
            one = vkb_oneshot(recording - 2, recording - 1);
            CHECK(!one || one == recording - 1);
            if (rnd(4)) back(0, 0, 0, done - (done > 0 && !rnd(4)));
        }
    }
    for (T *q = t; q < t + N; q++) vkb_gone(&q->i), free(q->then), q->then = NULL;
    CHECK(!nbufs && !vkb_ahead((uintptr_t)G, BYTES));
    CHECK(n_before > steps / 2000 && n_back > steps / 10 && n_kept > steps / 100);
}

// ---- the grass map a frame late
static uint8_t map_(void) { return *(uint8_t *)(uintptr_t)t[0].i.addr; }
static void frame(uint64_t f) { gfx_counters.frames = f; draw(&t[0], 1); }
static void refuse(uint8_t old) { uint64_t r = t[0].i.returned; vkb_return_done(recording - 2); CHECK(map_() == old && t[0].i.ahead && vkb_waiting() && t[0].i.returned == r); }

static void grass(void) {
    T *q = &t[0];
    make(q, side, 1, 0, side * side * 4, 1, 1, NVN_FORMAT_RGBA8);
    make(&t[1], 8, 0, 4096, 512, 1, 1, NVN_FORMAT_RGBA8);
    uint64_t f = frame_() + 100;
    done = recording - 1;
    frame(f);
    CHECK(vkb_oneshot(done, recording) == recording);   // the first is waited for
    next_value(), told = done = recording - 1;
    vkb_return_done(done);
    CHECK(map_() == q->tag[0] && !vkb_waiting());
    may_flush = 0;                                       // from here on no return may wait for the GPU
    uint8_t before = q->tag[0];
    for (int k = 1; k <= 100; k++) {
        frame(++f);
        if (k == 50) next_value(), draw(q, 1);           // a second submission of the frame
        next_value(), told = recording - 1, done = q->before.value;
        if (k == 1) { vkb_return_done(done); before = q->tag[0]; continue; }
        CHECK(!vkb_oneshot(done, recording));
        vkb_return_done(done);
        CHECK(map_() == before && q->i.ahead && vkb_waiting());
        uint32_t w = page[0];
        vkb_return_done(done);
        CHECK(page[0] == w);                             // not twice
        before = q->tag[0];
    }
    done = recording - 1, small_said = 0;
    vkb_return_done(done);
    CHECK(map_() == q->tag[0] && !q->i.ahead && !vkb_waiting() && small_said == done);
    // one thing in doubt at a time
    frame(++f), next_value(), told = done = recording - 1, vkb_return_done(done);
    uint8_t old = map_();
    frame(++f), next_value(), done = told = recording - 1;
    before = q->tag[0];
    frame(++f), next_value(), told = recording - 1;
    done--, refuse(old), done++;                         // the frame before is not done
    told--, refuse(old), told++;                         // the game was not told of this one
    uint64_t w = q->i.written; q->i.written++, refuse(old), q->i.written = w;   // something else writes the image
    vkb_drawn(&t[1].i, 1), refuse(old), vkb_gone(&t[1].i), t[1].i.returned = 0;  // another texture on the storage
    tracked = 0, refuse(old), tracked = 1;
    vkb_return_done(done);
    CHECK(map_() == before);
    // the CPU's write wins over both
    frame(++f), next_value(), told = recording - 1, done++;
    memset(G, 255, side * side * 4), wrote((uintptr_t)G, side * side * 4);
    refuse(255);
    done = recording - 1, vkb_return_done(done);
    CHECK(map_() == 255 && !q->i.ahead);
    // a shader wrote the image between two draws
    frame(++f), next_value(), vkb_stored(&q->i), CHECK(vkb_value(q->i.addr, 1) == recording), memset(page, 0, sizeof page), next_value(), frame(++f), next_value(), told = recording - 1, done = recording - 2;
    refuse(255);
    // a pause: read once again
    done = told = recording - 1, may_flush = 1, vkb_return_done(done);
    frame(f += 17);
    CHECK(vkb_oneshot(done, recording) == recording);
    vkb_gone(&q->i), vkb_gone(&t[1].i);
    CHECK(!nbufs);
}

int main(int argc, char **argv) {
    if (argc > 1) side = (uint32_t)atoi(argv[1]);
    G = (uint8_t *)(((uintptr_t)malloc(BYTES + 4096) + 4095) / 4096 * 4096), E = malloc(BYTES);
    for (int i = 0; i < BYTES; i++) G[i] = (uint8_t)rnd(256);
    random_play(40000);
    step = -1;
    grass();
    printf("texback ok: %ld returned, %ld kept, %ld grass maps of the frame before\n", n_back, n_kept, n_before);
}
