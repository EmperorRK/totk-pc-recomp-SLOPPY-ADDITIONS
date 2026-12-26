// The game's uniform blocks as they were when it submitted. On the console the GPU reads them soon after; here we record
// for some milliseconds first, while the game already writes the next frame's blocks to the same memory, with no fence to
// hold it back (TotK 1.2.1: f_70008c6460, 14 to 24 ms after the submission). Late draws then got the matrix of another
// object: rocks in the air, a flat horizon. So when a submission's recording starts, every block that it binds is copied.
//
// Where the GPU itself writes, the copy is wrong: grains that it still writes for an earlier submission are not copied,
// and those that this submission writes count as gone from there on (vk_usnap_drop).
//
// The copy of a submission that drew the scene is kept until the next such one is over: the last frame's blocks tell how
// objects move (vk_usnap_prev). That submission is the last to read it.
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include "vk.h"
#include "vk_dlaa.h"
#include "vk_frame.h"
#include "vk_grains.h"

#define BLOCK_MOST (64ull << 10)        // of a binding
#define MIB (1ull << 20)
enum { CALLS = 16 };                    // of command buffers within each other

typedef struct Arena {
    struct Arena *next;
    VkBuffer buffer;
    VmaAllocation alloc;
    uint64_t size, since;               // since: the count of arena_get when it came back
    uint8_t *map;                       // quick to write, but mostly the GPU's own memory: slow to read
    uint8_t *ours;                      // so what the CPU reads often, the marked grains, is here, too, at the same places
} Arena;

typedef struct { Grains set; Arena *arena; int ours; } Snap;    // arena NULL: nothing. ours: the marked grains are in arena->ours
static Snap snap[2], *cur = &snap[0], *prev = &snap[1];

static int mode = -1;                   // TOTK_UBO_SNAPSHOT
static uint64_t submission, generation;
static int scene;                       // it draws the scene
static PlatMutex lock = PLAT_MUTEX_INIT;        // drops, which come from many threads
static PlatMutex arena_lock = PLAT_MUTEX_INIT;
static Arena *idle;
static uint64_t taken;                  // calls of arena_get

typedef struct { uint64_t lo, hi, by; } Write;
static Write *writes, newest[256];      // the GPU's, of submissions that may not be over; the last ones, to see repeats
static int nwrites, rwrites;
static GrRun *runs;
static int nruns, rruns;

static struct { uint64_t with, without, bytes, ours, ns, hits, gone, busy, refused, walks; } sums;

// ---- buffers
static Arena *arena_get(uint64_t size) {
    Arena *a = NULL, *small = NULL;
    plat_mutex_lock(&arena_lock);
    taken++;
    for (Arena **at = &idle; *at;) {
        Arena *x = *at;
        if (!a && x->size >= size) *at = x->next, a = x;
        else if (x->size < size && taken - x->since > 600) *at = x->next, x->next = small, small = x;   // the submissions have outgrown it
        else at = &x->next;
    }
    plat_mutex_unlock(&arena_lock);
    while (small) {
        Arena *next = small->next;
        vmaDestroyBuffer(vk_ctx()->vma, small->buffer, small->alloc), free(small->ours), free(small);
        small = next;
    }
    if (a) return a;
    if (!(a = calloc(1, sizeof *a))) rt_fatal("vk: out of memory for the copies of uniform blocks");
    a->size = (size + size / 2 + 4 * MIB - 1) & ~(4 * MIB - 1);
    // The motion of objects copies the camera's block out of it
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = a->size,
                             .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE,
                                  .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT};
    VmaAllocationInfo info;
    if (vmaCreateBuffer(vk_ctx()->vma, &bi, &ai, &a->buffer, &a->alloc, &info) != VK_SUCCESS) {
        rt_log("vk_usnap: no buffer of %.1f MiB for the uniform blocks: this submission reads the game's own", (double)a->size / MIB);
        free(a);
        return NULL;
    }
    a->map = info.pMappedData;
    rt_log("vk_usnap: a buffer of %.1f MiB for the uniform blocks", (double)a->size / MIB);
    return a;
}

static void arena_back(void *arg) {
    Arena *a = arg;
    plat_mutex_lock(&arena_lock);
    a->next = idle, a->since = taken, idle = a;
    plat_mutex_unlock(&arena_lock);
}

// ---- what a submission binds
static void bound(const p_bind_buf *b) {
    if (!b->addr || !b->size) return;
    if (b->index == 6 && b->size == VK_C9_BYTES) vk_frame_light_bound(b->addr);         // the light, which vk_frame.c may change
    uint64_t size = b->size < BLOCK_MOST ? b->size : BLOCK_MOST, step = vk_mvprev_step(b->stage, b->index, b->size);
    int read = b->stage == 0 && (b->index == 1 || vk_mvprev_kept(b->index));            // by the CPU: the camera, objects, bones
    gr_add(&cur->set, b->addr, b->addr + size, read);
    if (!step) return;                  // the game's other copy, on either side, has the last frame's block
    gr_add(&cur->set, b->addr + step, b->addr + step + size, read);
    if (b->addr >= step) gr_add(&cur->set, b->addr - step, b->addr - step + size, read);
}

static void walk(const op_hdr *h, int depth) {
    for (;;) {
        if (h->size < sizeof *h || h->size & 7 || h->op >= OP_COUNT_) rt_fatal("vk_usnap: the command at %p makes no sense: %u, %u bytes", (const void *)h, h->op, h->size);
        const void *p = nvn_op_payload(h);
        if (h->op == OP_END) return;
        if (h->op == OP_JUMP) { h = (const op_hdr *)(uintptr_t)((const p_jump *)p)->target; continue; }
        if (h->op == OP_BIND_UBO) bound(p);
        if (h->op == OP_CALL && depth < CALLS) walk(nvn_op_first(((const p_jump *)p)->target), depth + 1);
        h = nvn_op_next(h);
    }
}

static void take_out_writes(void) {     // the GPU's, for submissions that are not over: their bytes are not here yet
    uint64_t over = vk_sync_fence_done();
    int left = 0;
    plat_mutex_lock(&lock);
    for (int i = 0; i < nwrites; i++) {
        if (writes[i].by <= over) continue;
        writes[left++] = writes[i];
        sums.busy += (uint64_t)gr_remove(&cur->set, writes[i].lo, writes[i].hi);
    }
    nwrites = left;
    plat_mutex_unlock(&lock);
}

static int take_out_others(void) {      // what is no memory of the game that the CPU writes
    int n = 0;
    for (int i = 0; i < nruns; i++)
        for (uint64_t at = runs[i].lo, end; at < runs[i].hi; at = end) {
            VkMemSpan s;
            int ok = vk_mem_resolve(at, 1, &s) && s.avail;
            end = ok ? at + s.avail : (at | 4095) + 1;
            if (end > runs[i].hi || end < at) end = runs[i].hi;
            ok = ok && !s.alloc && s.pool && (s.cls == VK_MCLS_HOST_CACHED || s.cls == VK_MCLS_HOST_UNC);
            if (!ok) n += gr_remove(&cur->set, at, end);
        }
    sums.refused += (uint64_t)n;
    return n;
}

static void copy(int read) {
    Arena *a = cur->arena;
    if (read && !a->ours && !(a->ours = malloc(a->size))) rt_fatal("vk: out of memory for the copies of uniform blocks");
    for (int i = 0; i < nruns; i++) {
        const GrRun *r = &runs[i];
        for (uint64_t at = r->lo, end; at < r->hi; at = end) {
            int marked = 0;
            uint64_t place = r->place + (at - r->lo);
            const uint8_t *game = (const uint8_t *)(uintptr_t)at;
            end = read ? gr_same_mark(&cur->set, at, r->hi, &marked) : r->hi;
            if (marked) game = memcpy(a->ours + place, game, end - at), sums.ours += end - at;      // both the same, whatever the game does now
            memcpy(a->map + place, game, end - at);
        }
        vk_frame_edit(r->lo, r->hi, a->map + r->place);         // settings that change the game's own numbers
    }
}

static void log_sums(void) {
    double n = sums.with ? (double)sums.with : 1;
    rt_log("vk_usnap: %llu submissions with a copy of their uniform blocks, %llu without; each %.1f KiB (%.1f KiB for the CPU as well) in %.3f ms, bound %.0f times; "
           "pieces of 256 bytes: %.1f gone by the GPU's writes, %.1f left out for earlier ones, %.1f not in the game's memory; %llu command lists walked",
           (unsigned long long)sums.with, (unsigned long long)sums.without, (double)sums.bytes / n / 1024, (double)sums.ours / n / 1024, (double)sums.ns / n / 1e6,
           (double)__atomic_exchange_n(&sums.hits, 0, __ATOMIC_RELAXED) / n, (double)sums.gone / n, (double)sums.busy / n, (double)sums.refused / n, (unsigned long long)sums.walks);
    sums = (typeof(sums)){0};
}
void vk_usnap_exit_log(void) { if (sums.with + sums.without) log_sums(); }

static void changed(void) { __atomic_fetch_add(&generation, 1, __ATOMIC_RELAXED), vk_bind_epoch_bump(); }

void vk_usnap_begin(const uint64_t *handles, int n, uint64_t fence) {
    if (mode < 0) mode = rt_knob("UBO_SNAPSHOT", "1"), nvn_submit_ubo_log(mode != 0);
    if (sums.with + sums.without >= 3600) log_sums();
    submission = fence;
    gr_clear(&cur->set);
    vk_frame_edit_begin();
    changed();
    if (!RT_KNOB_ON(mode)) { sums.without++; return; }

    uint64_t t0 = plat_now_ns();
    const p_bind_buf *binds;
    uint32_t nbinds;
    if (nvn_submit_ubo_binds(handles, n, &binds, &nbinds)) for (uint32_t i = 0; i < nbinds; i++) bound(&binds[i]);
    else {                              // on another thread than the game's
        sums.walks++;
        for (int i = 0; i < n; i++) if (handles[i]) walk(nvn_op_first(handles[i]), 0);
    }
    take_out_writes();
    uint64_t size = gr_place(&cur->set, &runs, &nruns, &rruns);
    if (take_out_others()) size = gr_place(&cur->set, &runs, &nruns, &rruns);
    if (size && (cur->arena = arena_get(size))) {
        cur->ours = vk_objmv_wanted();
        copy(cur->ours);
        vmaFlushAllocation(vk_ctx()->vma, cur->arena->alloc, 0, size);
        sums.with++, sums.bytes += size, sums.ns += plat_now_ns() - t0;
    } else gr_clear(&cur->set);
}

static void give_back(Snap *s, uint64_t fence) {
    if (s->arena) vk_completion_add_free(fence, arena_back, s->arena);
    s->arena = NULL;
}

void vk_usnap_end(uint64_t fence) {
    int drew = __atomic_exchange_n(&scene, 0, __ATOMIC_RELAXED);
    if (drew || !vk_mvprev_on()) give_back(prev, fence);
    if (drew && cur->arena && cur->ours) {
        Snap *was = prev;
        prev = cur, cur = was;
    } else give_back(cur, fence);
    changed();
}

void vk_usnap_scene(void) { if (!__atomic_load_n(&scene, __ATOMIC_RELAXED)) __atomic_store_n(&scene, 1, __ATOMIC_RELAXED); }

// ---- the GPU's writes
void vk_usnap_drop_at(uint64_t addr, uint64_t size, uint32_t at) {
    if (mode <= 0 || !size) return;
    Write w = {addr, addr + size, submission};
    plat_mutex_lock(&lock);
    // The terrain writes the same block before each of hundreds of draws
    Write *last = &newest[(addr * 0x9e3779b97f4a7c15ull ^ size * 0xbf58476d1ce4e5b9ull) >> 56];
    if (last->lo != w.lo || last->hi != w.hi || last->by != w.by) {
        if (nwrites == rwrites) {
            writes = realloc(writes, sizeof w * (size_t)(rwrites = rwrites ? rwrites * 2 : 1024));
            if (!writes) rt_fatal("vk: out of memory for the GPU's writes");
        }
        writes[nwrites++] = *last = w;
    }
    int gone = cur->arena ? gr_go(&cur->set, w.lo, w.hi, at) : 0;
    if (gone) sums.gone += (uint64_t)gone, changed();
    plat_mutex_unlock(&lock);
}
void vk_usnap_drop(uint64_t addr, uint64_t size) { vk_usnap_drop_at(addr, size, 0); }
uint64_t vk_usnap_gen(void) { return __atomic_load_n(&generation, __ATOMIC_RELAXED); }

// ---- lookups
static int64_t find(const Snap *s, uint64_t addr, uint64_t size, uint32_t now) { return s->arena ? gr_find(&s->set, addr, size, now) : -1; }

int vk_usnap_find(uint64_t addr, uint64_t size, uint64_t at, uint64_t align, VkDescriptorBufferInfo *out, uint64_t *hits) {
    int64_t place = find(cur, addr, size, at < UINT32_MAX ? (uint32_t)at : UINT32_MAX);
    if (place < 0 || (uint64_t)place & (align - 1)) return 0;
    *out = (VkDescriptorBufferInfo){cur->arena->buffer, (uint64_t)place, size};
    if (hits) ++*hits;
    else vk_usnap_hits_add(1);
    return 1;
}
void vk_usnap_hits_add(uint64_t n) { if (n) __atomic_fetch_add(&sums.hits, n, __ATOMIC_RELAXED); }

static const uint8_t *ours(const Snap *s, uint64_t addr, uint64_t size, int64_t place) {
    int marked = 0;
    return s->ours && gr_same_mark(&s->set, addr, addr + size, &marked) >= addr + size && marked ? s->arena->ours + place : NULL;
}

const uint8_t *vk_usnap_bytes(uint64_t addr, uint64_t size) {
    int64_t place = find(cur, addr, size, UINT32_MAX);
    if (place < 0) return NULL;
    const uint8_t *quick = ours(cur, addr, size, place);
    return quick ? quick : cur->arena->map + place;
}

int vk_usnap_prev(uint64_t addr, uint64_t size, uint64_t align, VkDescriptorBufferInfo *out, const uint8_t **bytes) {
    int64_t place = find(prev, addr, size, UINT32_MAX);
    if (place < 0 || (uint64_t)place & (align - 1) || !(*bytes = ours(prev, addr, size, place))) return 0;
    *out = (VkDescriptorBufferInfo){prev->arena->buffer, (uint64_t)place, size};
    return 1;
}

void vk_usnap_shutdown(void) {          // the device is idle
    for (int i = 0; i < 2; i++) {
        if (snap[i].arena) arena_back(snap[i].arena);
        gr_free(&snap[i].set);
        snap[i] = (Snap){0};
    }
    for (Arena *a; (a = idle);) idle = a->next, vmaDestroyBuffer(vk_ctx()->vma, a->buffer, a->alloc), free(a->ours), free(a);
}
