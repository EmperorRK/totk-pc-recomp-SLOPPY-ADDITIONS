// Runs runtime/vk_usnap.c and vk_grains.c against a model that remembers every piece of 256 bytes: random bindings, the
// game's writes behind the submission's back, the GPU's writes from two threads while two others look things up, and
// buffers that must stay as they are until the GPU is done.
// ARG: TOTK_UBO_SNAPSHOT, 0, 1 or 2 (ab).
// clang <a runtime file's flags> tests/usnap_test.c runtime/vk_usnap.c runtime/vk_grains.c <platform>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include "vk.h"
#include "vk_dlaa.h"
#include "vk_frame.h"

#define CHECK(x) ((x) ? (void)0 : (printf("%s:%d: %s\n", __FILE__, __LINE__, #x), exit(1)))
enum { SIZE = 6 << 20, G = 256, GRAINS = SIZE / G, SUBMISSIONS = 2500 };
#define BASE ((1ull << 37) + (3 << 20) + 0x40000)       // not at the start of a MiB
static uint32_t seed = 2024;
static uint32_t next(uint32_t *s, uint32_t n) { *s ^= *s << 13, *s ^= *s >> 17, *s ^= *s << 5; return *s % n; }
static uint32_t rnd(uint32_t n) { return next(&seed, n); }

// ---- the memory: pools of the game's, one that the CPU does not write, one of the GPU's, and holes
static uint8_t *mem = (uint8_t *)(uintptr_t)BASE;
static const struct { uint32_t lo, hi; int kind; } pools[] = {{0, 0x180000, 0}, {0x180000, 0x1a0000, 1}, {0x1a0000, 0x2a3000, 0}, {0x2b1000, 0x400000, 0}, {0x400000, 0x410000, 2}, {0x410000, 0x5f0000, 0}};
static int good(int g) { for (int i = 0; i < 6; i++) if ((uint32_t)g * G >= pools[i].lo && (uint32_t)g * G < pools[i].hi) return pools[i].kind == 0; return 0; }
int vk_mem_resolve(uint64_t addr, uint64_t size, VkMemSpan *s) {
    memset(s, 0, sizeof *s);
    for (int i = 0; i < 6; i++) {
        if (addr < BASE + pools[i].lo || addr >= BASE + pools[i].hi) continue;
        s->avail = BASE + pools[i].hi - addr, s->pool = (void *)&pools[i], s->cls = pools[i].kind == 1 ? VK_MCLS_DEVICE : i & 1 ? VK_MCLS_HOST_UNC : VK_MCLS_HOST_CACHED;
        if (pools[i].kind == 2) s->alloc = (void *)1;
        return s->avail >= size;
    }
    return 0;
}

static VkCtx ctx;
VkCtx *vk_ctx(void) { return &ctx; }
VkBindEpoch vk_bind_epoch;
static uint64_t done;
uint64_t vk_sync_fence_done(void) { return done; }
void rt_log(const char *f, ...) { (void)f; }
void rt_fatal(const char *f, ...) { printf("fatal: %s\n", f); exit(1); }
static int knob = 1, side, handed, wanted, prev_on = 1, step_on, light, no_memory;
int rt_knob(const char *n, const char *d) { CHECK(!strcmp(n, "UBO_SNAPSHOT") && d[0] == '1'); return knob; }
int rt_ab(void) { return side; }
int vk_objmv_wanted(void) { return wanted; }
int vk_mvprev_on(void) { return prev_on; }
int vk_mvprev_kept(int i) { return i == 4 || i == 2; }
uint64_t vk_mvprev_step(int stage, int i, uint64_t size) { return step_on && stage == 0 && i == 4 ? (size + 255) & ~255ull : 0; }

// ---- buffers
typedef struct { uint8_t *map; uint64_t size, sum, until, back; } Buf;    // back: when it was given back
static Buf bufs[64];
static int nbufs, live, closing, outgrown;
static uint64_t submission;
VkResult vmaCreateBuffer(VmaAllocator v, const VkBufferCreateInfo *b, const VmaAllocationCreateInfo *a, VkBuffer *o, VmaAllocation *al, VmaAllocationInfo *i) {
    (void)v, (void)a;
    if (no_memory) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    CHECK(nbufs < 64 && b->size >= 4 << 20);
    Buf *n = &bufs[nbufs++];
    *n = (Buf){malloc(b->size), b->size, 0, 0, submission}, live++;
    *o = (VkBuffer)n, *al = (VmaAllocation)n, i->pMappedData = n->map;
    return VK_SUCCESS;
}
void vmaDestroyBuffer(VmaAllocator v, VkBuffer b, VmaAllocation a) { (void)v; Buf *n = (Buf *)b; CHECK(a == (VmaAllocation)b && n->map && !n->until && (closing || submission - n->back > 600)); outgrown += !closing; free(n->map), n->map = NULL, live--; }
VkResult vmaFlushAllocation(VmaAllocator v, VmaAllocation a, VkDeviceSize at, VkDeviceSize n) { (void)v; CHECK(!at && n && n <= ((Buf *)a)->size); return VK_SUCCESS; }
static uint64_t sum_of(const Buf *b) { uint64_t h = 0; for (uint64_t i = 0; i < (2 << 20); i += 8) h = (h ^ *(uint64_t *)(b->map + i)) * 0x9e3779b97f4a7c15ull; return h; }

static struct { void (*fn)(void *); void *arg; uint64_t value; } todo[64];
static int ntodo;
void vk_completion_add_free(uint64_t value, void (*fn)(void *), void *arg) { CHECK(ntodo < 64); todo[ntodo].fn = fn, todo[ntodo].arg = arg, todo[ntodo++].value = value; }

// ---- the model
typedef struct { uint8_t have[GRAINS], marked[GRAINS]; uint32_t since[GRAINS]; uint8_t gpu[SIZE], cpu[SIZE]; int on, ours; Buf *buf; uint64_t value; } Copy;
static Copy copies[2], *now = &copies[0], *last = &copies[1];
static uint64_t writing[GRAINS];        // the newest submission by which the GPU writes it
static uint64_t lights[4];
static int nlights, begun, edits;
void vk_frame_edit_begin(void) { nlights = 0, begun++; }
void vk_frame_light_bound(uint64_t a) { if (nlights < 4) lights[nlights++] = a; }
void vk_frame_edit(uint64_t lo, uint64_t hi, uint8_t *map) {
    for (int i = 0; i < nlights; i++) {
        int again = 0;
        for (int k = 0; k < i; k++) again |= lights[k] == lights[i];
        if (!again && lights[i] >= lo && lights[i] + VK_C9_BYTES <= hi) map[lights[i] - lo + 7] ^= 0xff, edits++;
    }
}

// ---- command lists
static uint64_t code[3][4096], handles[3];
static p_bind_buf list[600];
static int nlist;
void nvn_submit_ubo_log(int on) { CHECK(on == (knob != 0)); }
int nvn_submit_ubo_binds(const uint64_t *h, int n, const p_bind_buf **b, uint32_t *c) { CHECK(h == handles && n == 3); *b = list, *c = (uint32_t)nlist; return handed; }
static uint64_t *put(uint64_t *at, int op, const void *p, size_t size) {
    op_hdr h = {0};
    h.op = (typeof(h.op))op, h.size = (typeof(h.size))((sizeof h + size + 7) & ~7ull);
    memcpy(at, &h, sizeof h), memcpy((uint8_t *)at + sizeof h, p, size);
    return at + h.size / 8;
}
static void encode(void) {              // the list in three command buffers; the third is called from the first, halfway, and jumps once
    uint64_t *a = code[0], *b = code[1], *c = code[2];
    p_jump j = {0};
    int third = nlist / 3;
    for (int i = 0; i < third; i++) {
        if (i == third / 2) j.target = (typeof(j.target))(uintptr_t)code[2], a = put(a, OP_CALL, &j, sizeof j);
        a = put(a, OP_BIND_UBO, &list[i], sizeof list[i]);
    }
    if (!third) j.target = (typeof(j.target))(uintptr_t)code[2], a = put(a, OP_CALL, &j, sizeof j);
    a = put(a, OP_BIND_SSBO, &list[0], sizeof list[0]), put(a, OP_END, &j, 0);
    for (int i = third; i < 2 * third; i++) b = put(b, OP_BIND_UBO, &list[i], sizeof list[i]);
    put(b, OP_END, &j, 0);
    for (int i = 2 * third; i < nlist; i++) {
        if (i == 2 * third + 3) {       // over a gap that makes no sense
            uint64_t *to = c + 40;
            j.target = (typeof(j.target))(uintptr_t)to, c = put(c, OP_JUMP, &j, sizeof j), memset(c, 0xee, (size_t)(to - c) * 8), c = to;
        }
        c = put(c, OP_BIND_UBO, &list[i], sizeof list[i]);
    }
    put(c, OP_END, &j, 0);
    handles[0] = (uintptr_t)code[0], handles[1] = 0, handles[2] = (uintptr_t)code[1];
}

static void want(uint64_t addr, uint64_t size, int read) {
    if (addr + size <= BASE) return;
    for (uint64_t g = (addr < BASE ? 0 : (addr - BASE) / G); g <= (addr + size - 1 - BASE) / G && g < GRAINS; g++) now->have[g] = 1, now->marked[g] |= (uint8_t)read;
}
static uint64_t some(uint32_t *s, uint32_t size) { uint64_t at = next(s, 4) ? next(s, 0x20000) + (next(s, 3) * 0x1e0000u) : next(s, SIZE - size); return BASE + (at + size > SIZE ? SIZE - size : at); }

static int everything;                  // every submission binds all there is
static void bindings(void) {
    nlist = (int)(rnd(10) ? 60 + rnd(300) : rnd(5));
    memset(now->have, 0, GRAINS), memset(now->marked, 0, GRAINS);
    for (int i = 0; i < nlist; i++) {
        uint32_t size = rnd(30) ? 1 + rnd(rnd(5) ? 1200 : 9000) : 60000 + rnd(30000);
        p_bind_buf b = {0};
        b.stage = (typeof(b.stage))rnd(3), b.index = (typeof(b.index))rnd(8), b.size = (typeof(b.size))size;
        b.addr = some(&seed, size) & ~(rnd(10) ? 255ull : 15ull);
        if (i && rnd(3) == 0) b = list[rnd((uint32_t)i)];
        if (!rnd(200)) b.addr = 0;
        if (!rnd(200)) b.size = 0;
        if (light && i == 3) b.index = 6, b.size = VK_C9_BYTES, b.stage = 1;
        if (!rnd(100)) b.addr = (1ull << 39) - 512, b.size = 4096;
        list[i] = b;
        if (!b.addr || !b.size) continue;
        uint64_t n = b.size < 65536 ? b.size : 65536;
        int read = b.stage == 0 && (b.index == 1 || b.index == 2 || b.index == 4);
        want(b.addr, n, read);
        uint64_t step = vk_mvprev_step(b.stage, b.index, b.size);
        if (step) want(b.addr + step, n, read), want(b.addr - step, n, read);
    }
    if (submission % 400 == 399 || everything) {
        nlist = SIZE / 65536, memset(now->have, 0, GRAINS), memset(now->marked, 0, GRAINS);
        for (int i = 0; i < nlist; i++) list[i] = (p_bind_buf){0, 5, BASE + (uint64_t)i * 65536, 65536}, want(list[i].addr, 65536, 0);
    }
    encode();
}

static int64_t is_there(const Copy *c, uint64_t addr, uint64_t size, uint64_t at, int *marked) {        // 1: all; and then whether all, none (0) or some (-1) is marked
    int m = 0, n = 0;
    if (!c->on || addr < BASE || addr + size > BASE + SIZE) return 0;
    for (uint64_t g = (addr - BASE) / G; g <= (addr + size - 1 - BASE) / G; g++, n++) {
        if (!c->have[g] || (at == UINT64_MAX ? c->since[g] != UINT32_MAX : c->since[g] <= at)) return 0;
        m += c->marked[g];
    }
    *marked = m == n ? 1 : m ? -1 : 0;
    return 1;
}
static uint64_t found, missed, quick;
static void look(uint32_t *s) {
    uint32_t size = 1 + next(s, next(s, 6) ? 1000 : 66000);
    uint64_t addr = some(s, size), hits = 0, align = next(s, 4) ? 256 : next(s, 2) ? 64 : 1, at = next(s, 2) ? UINT32_MAX - 1 : next(s, 300);
    if (next(s, 8) && nlist) addr = list[next(s, (uint32_t)nlist)].addr + next(s, 2) * 48, size = 1 + next(s, 256);
    if (next(s, 3)) addr &= ~255ull;
    if (addr < BASE || addr + size > BASE + SIZE) return;
    int marked = 0, there = (int)is_there(now, addr, size, at, &marked);
    VkDescriptorBufferInfo o = {0};
    int got = vk_usnap_find(addr, size, at, align, &o, next(s, 2) ? &hits : NULL);
    CHECK(got == (there && (addr & (align - 1)) == 0));
    if (got) {
        const Buf *b = (const Buf *)o.buffer;
        CHECK(b == now->buf && o.range == size && o.offset % align == 0 && o.offset + size <= b->size && !memcmp(b->map + o.offset, now->gpu + (addr - BASE), size));
        found++;
    } else missed++;
    there = (int)is_there(now, addr, size, UINT64_MAX, &marked);
    const uint8_t *p = vk_usnap_bytes(addr, size);
    CHECK(!p == !there);
    if (p) {
        int in_map = p >= now->buf->map && p < now->buf->map + now->buf->size;
        CHECK(in_map == !(marked == 1 && now->ours) && !memcmp(p, (in_map ? now->gpu : now->cpu) + (addr - BASE), size));
        quick += (uint64_t)!in_map;
    }
    p = NULL;
    there = (int)is_there(last, addr, size, UINT64_MAX, &marked) && marked == 1 && last->ours && (addr & (align - 1)) == 0;
    CHECK(vk_usnap_prev(addr, size, align, &o, &p) == there);
    if (there) CHECK(o.buffer == (VkBuffer)last->buf && !memcmp(p, last->cpu + (addr - BASE), size) && !memcmp(last->buf->map + o.offset, last->gpu + (addr - BASE), size) && o.range == size);
}

// ---- the GPU's writes, from two threads, and two that look meanwhile
static pthread_mutex_t model = PTHREAD_MUTEX_INITIALIZER;
static int dropping;
static void drop(uint32_t *s, int chunked) {
    uint32_t size = next(s, 50) ? 1 + next(s, 3000) : 1 + next(s, SIZE / 2), at = chunked ? 100 + next(s, 200) : 0;
    uint64_t addr = some(s, size), before = vk_usnap_gen(), epoch = vk_bind_epoch.v;
    static struct { uint64_t addr; uint32_t size; } usual[8];           // every time the same
    int u = (int)next(s, 8);
    if (!dropping && next(s, 2)) { if (!usual[u].size) usual[u].addr = addr, usual[u].size = size; else addr = usual[u].addr, size = usual[u].size; }
    if (!next(s, 200)) size = 3u << 30;         // to far behind the end
    pthread_mutex_lock(&model);
    int news = 0;
    for (uint64_t g = (addr - BASE) / G; g <= (addr + size - 1 - BASE) / G && g < GRAINS; g++) {
        writing[g] = submission;
        if (now->have[g] && now->on && at < now->since[g]) now->since[g] = at, news = 1;
    }
    pthread_mutex_unlock(&model);
    for (int k = next(s, 5) ? 1 : 40; k > 0; k--) if (chunked) vk_usnap_drop_at(addr, size, at); else vk_usnap_drop(addr, size);
    CHECK(!news || dropping || (vk_usnap_gen() != before && vk_bind_epoch.v != epoch));
    if (!news && !dropping) CHECK(vk_usnap_gen() == before);
}
static void *drops(void *arg) { uint32_t s = (uint32_t)(uintptr_t)arg; for (int i = 0; i < 60; i++) drop(&s, 1); return NULL; }
static void *looks(void *arg) {
    uint32_t s = (uint32_t)(uintptr_t)arg;
    while (__atomic_load_n(&dropping, __ATOMIC_ACQUIRE)) {
        uint32_t size = 1 + next(&s, 700);
        uint64_t addr = some(&s, size) & ~255ull;
        if (nlist) addr = list[next(&s, (uint32_t)nlist)].addr & ~255ull;
        if (addr < BASE || addr + size > BASE + SIZE) continue;
        int here = now->on;
        for (uint64_t g = (addr - BASE) / G; g <= (addr + size - 1 - BASE) / G; g++) here &= now->have[g];
        VkDescriptorBufferInfo o;
        CHECK(vk_usnap_find(addr, size, 50, 256, &o, NULL) == here);    // all go later than that
        if (here) CHECK(!memcmp(now->buf->map + o.offset, now->gpu + (addr - BASE), size));
        if (vk_usnap_find(addr, size, 150, 256, &o, NULL)) CHECK(here && !memcmp(now->buf->map + o.offset, now->gpu + (addr - BASE), size));
    }
    return NULL;
}

static void complete(uint64_t to) {
    done = to;
    int left = 0;
    for (int i = 0; i < ntodo; i++) {
        if (todo[i].value > done) { todo[left++] = todo[i]; continue; }
        todo[i].fn(todo[i].arg);
    }
    ntodo = left;
    for (int i = 0; i < nbufs; i++)
        if (bufs[i].until && bufs[i].until <= done) CHECK(bufs[i].map && sum_of(&bufs[i]) == bufs[i].sum), bufs[i].until = 0, bufs[i].back = submission;   // as it was
}

static uint64_t with_prev, busy, shared;
static void submit(void) {
    submission++;
    side = rnd(2), handed = (int)rnd(3), wanted = rnd(5) > 0, prev_on = rnd(12) > 0, step_on = rnd(3) == 0, light = rnd(2), no_memory = submission < 4 || !rnd(60);
    for (int i = 0; i < 3000; i++) mem[rnd(4) ? rnd(0x20000) + rnd(3) * 0x1e0000u : rnd(SIZE)] = (uint8_t)rnd(256);
    bindings();
    int on = knob == 2 ? side : knob;
    uint64_t gen = vk_usnap_gen();
    CHECK(!vk_usnap_bytes(BASE, 1));
    int had = 0;
    for (int g = 0; g < GRAINS; g++) {
        if (now->have[g] && writing[g] > done) now->have[g] = 0, busy++;
        if (!good(g)) now->have[g] = 0;
        now->since[g] = UINT32_MAX, had |= now->have[g];
    }
    memcpy(now->cpu, mem, SIZE), memcpy(now->gpu, mem, SIZE);
    int was = nbufs, count = begun;
    vk_usnap_begin(handles, 3, submission);
    CHECK(begun == count + 1 && vk_usnap_gen() != gen);
    now->on = on && had, now->ours = wanted, now->buf = NULL;
    if (now->on) {                      // which one is it?
        for (int g = 0; g < GRAINS && !now->buf; g++) {
            VkDescriptorBufferInfo o;
            if (!now->have[g]) continue;
            int ok = vk_usnap_find(BASE + (uint64_t)g * G, 1, 0, 1, &o, NULL);
            if (!ok) { CHECK(no_memory && nbufs == was); break; }
            now->buf = (Buf *)o.buffer;
            CHECK(now->buf->map && !now->buf->until);
        }
        now->on = now->buf != NULL;
    }
    for (int i = 0; i < nlights && now->on; i++) {
        int again = 0, m;
        for (int k = 0; k < i; k++) again |= lights[k] == lights[i];
        if (!again && is_there(now, lights[i], VK_C9_BYTES, 0, &m)) now->gpu[lights[i] - BASE + 7] ^= 0xff;
    }
    for (int g = 0; g < GRAINS && submission % 400 == 399; g++) {
        VkDescriptorBufferInfo o;
        CHECK(vk_usnap_find(BASE + (uint64_t)g * G, G, 0, 1, &o, NULL) == (now->on && now->have[g]));
    }
    for (int i = 0; i < 3000; i++) mem[rnd(4) ? rnd(0x20000) + rnd(3) * 0x1e0000u : rnd(SIZE)] = (uint8_t)rnd(256);         // the game goes on
    for (int i = 0; i < 40; i++) look(&seed);
    if (rnd(4) == 0) {
        pthread_t t[4];
        __atomic_store_n(&dropping, 1, __ATOMIC_RELEASE), shared++;
        for (int i = 0; i < 4; i++) pthread_create(&t[i], NULL, i < 2 ? drops : looks, (void *)(uintptr_t)(rnd(1u << 30) + 1));
        pthread_join(t[0], NULL), pthread_join(t[1], NULL);
        __atomic_store_n(&dropping, 0, __ATOMIC_RELEASE);
        pthread_join(t[2], NULL), pthread_join(t[3], NULL);
    } else for (int i = (int)rnd(6), c = (int)rnd(2); i > 0; i--) drop(&seed, c), look(&seed);
    if (rnd(2)) vk_usnap_scene();
    else { side |= 2; }
    for (int i = 0; i < 40; i++) look(&seed);
    if (!rnd(8) || submission % 400 == 398) {        // from one start, further and further
        uint64_t at = some(&seed, 200000) & ~255ull;
        int far = 500 + (int)rnd(200);
        for (int k = 1; k <= far; k++) vk_usnap_drop(at, (uint64_t)k * 256);
        for (uint64_t g = (at - BASE) / G; g < (at - BASE) / G + (uint64_t)far; g++) { writing[g] = submission; if (now->have[g] && now->on) now->since[g] = 0; }
        for (int i = 0; i < 40; i++) look(&seed);
    }
    VkDescriptorBufferInfo o;
    CHECK(!vk_usnap_find(1ull << 60, 64, 0, 1, &o, NULL) && !vk_usnap_find(BASE, 0, 0, 1, &o, NULL) && !vk_usnap_find((1ull << 39) - 64, 128, 0, 1, &o, NULL));
    int drew = !(side & 2);
    Buf *mine = now->on ? now->buf : NULL, *before = last->on ? last->buf : NULL;
    gen = vk_usnap_gen();
    vk_usnap_end(submission);
    CHECK(vk_usnap_gen() != gen);
    if (before && (drew || !prev_on)) before->until = submission, before->sum = sum_of(before), last->on = 0;
    if (drew && mine && now->ours) {
        Copy *c = last;
        last = now, now = c, with_prev++;
    } else if (mine) mine->until = submission, mine->sum = sum_of(mine);
    now->on = 0;
    for (int i = 0; i < 10; i++) look(&seed);
    uint64_t to = submission - rnd(3);
    if (submission % 400 == 398) return;        // the next one binds all there is
    if (rnd(3) && to > done && to <= submission) complete(to);
    if (submission - done > 6) complete(submission);
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    CHECK(plat_mem_reserve(1ull << 37, 16 << 20, 0) && plat_mem_commit(1ull << 37, 16 << 20));
    for (int i = 0; i < SIZE; i++) mem[i] = (uint8_t)rnd(256);
    vk_usnap_drop(BASE, 100);           // before there is anything
    knob = getenv("ARG") ? atoi(getenv("ARG")) : 1;
    for (int i = 0; i < SUBMISSIONS; i++) submit();
    if (knob) CHECK(found > 5000 && missed > 5000 && quick > 1000 && with_prev > 100 && busy > 1000 && edits > 50 && shared > 100);
    CHECK(live < 12 && nbufs < 40);
    // Submissions that all bind more than the first buffers hold: those go, but not before 600 such submissions.
    everything = 1;
    for (int i = 0; i < 700 * (knob == 2 ? 3 : 1); i++) submit(), complete(submission);
    for (int i = 0; i < nbufs; i++) CHECK(!bufs[i].map || bufs[i].size > 6 << 20 || (last->on && last->buf == &bufs[i]));
    CHECK(!knob || outgrown);
    everything = 0;
    while (knob && !last->on) submit();         // one is left for the next frame
    complete(submission);
    closing = 1;
    vk_usnap_exit_log(), vk_usnap_shutdown();
    CHECK(!live);
    printf("setting %d: %llu found, %llu not, %llu for the CPU, %llu pieces the GPU still wrote, %d buffers\nusnap_test: ok\n", knob, (unsigned long long)found, (unsigned long long)missed,
           (unsigned long long)quick, (unsigned long long)busy, nbufs);
    return 0;
}
