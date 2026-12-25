// What the CPU wrote, into the mirrors (vk_mirror.h).
//
// The first use of a mirror in a submission brings it up to date: every page written since the last time is marked. Before
// each part goes to the queue, vk_sync.c seals the marks and has them copied by a command buffer of its own, right ahead of
// the part (vk_memory.c, vk_mem_mirror_prologue). Marks are bits, one a page: whoever asks for a page, and however often,
// it is copied once.
//
// With a frame of lead (TOTK_SYNC_AHEAD=1) the game writes the next frame while this one is still in the queue. Then the
// pages are copied by the CPU, now, into staging memory. What the GPU has not written back yet is not in the game's memory
// at that time, and must not be lost: see judge().
#include "vk_mirror.h"

#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "platform/platform.h"
#include "vk_ahead.h"
#include "vk_blocks.h"
#include "vk_landing.h"
#include "vk_pagegen.h"
#include "vk_room.h"
#include "vk_wback.h"

#define LOAD(x) __atomic_load_n(&(x), __ATOMIC_ACQUIRE)
#define STORE(x, v) __atomic_store_n(&(x), v, __ATOMIC_RELEASE)
#define ADD(x, v) __atomic_fetch_add(&(x), v, __ATOMIC_RELAXED)
#define MIB(x) ((double)(x) / 1048576.0)

// Marks, lists, making and refusing mirrors. Taken before the locks of the pools and the shadows. Never held while waiting
// for the GPU or copying.
static PlatMutex lock = PLAT_MUTEX_INIT;
static int lazy, retry;                 // settings
uint64_t mirror_sub;
static uint32_t epoch;                  // the submission's, for the write watch
static uint64_t gen, frame_now;

typedef struct { Mirror **m; int n, room; } List;
static List all, marked, waiting;       // lock; mirrors, those with marks, pools refused for want of room

typedef struct { MirrorRun *r; int n, room; } Runs;
static Runs sealed, plain, past;        // the replay thread's own

static struct {
    uint64_t subs, looks_ns, synced, sync_ns, made, copied, cpu_ns, copies, pages, flushed;    // since the last log line
    uint64_t waits[4], wait_ns[4], wait_most, past_runs, past_bytes, landed, refused_past;     // the whole run
    uint64_t total;
} n;
enum { W_OWN, W_PART, W_VALUE, W_OLDER };

enum { WHY_ROOM, WHY_FAILED, WHY_UNWATCHED, WHY_OVERLAP, WHYS };    // the first two may pass
static struct { int64_t n, bytes; int told; } refused[WHYS];
static uint64_t mirror_bytes, tries, tries_good, holes_n;

static void *more(void *p, int *room, size_t size) {
    *room = *room ? *room * 2 : 64;
    p = realloc(p, (size_t)*room * size);
    if (!p) rt_fatal("vk: out of memory for the mirrors");
    return p;
}
static void put(List *l, Mirror *m) {
    if (l->n == l->room) l->m = more(l->m, &l->room, sizeof *l->m);
    l->m[l->n++] = m;
}
static int drop(List *l, const Mirror *m) {
    for (int i = 0; i < l->n; i++)
        if (l->m[i] == m) return l->m[i] = l->m[--l->n], 1;
    return 0;
}
static uint64_t size_of(const Mirror *m) { return m->hi - m->lo; }
static uint64_t words_of(const Mirror *m) { return ((size_of(m) >> PG_PAGE_BITS) + 63) / 64; }
static uint64_t *bits(uint64_t words) {
    uint64_t *b = calloc(words, 8);
    if (!b) rt_fatal("vk: out of memory for the mirrors");
    return b;
}
// Of word w of a bitmap, the bits of [from, to).
static uint64_t part_of_word(uint64_t w, uint64_t from, uint64_t to) {
    uint64_t v = ~0ull;
    if (w == from / 64) v &= ~0ull << from % 64;
    if (w == (to - 1) / 64) v &= ~0ull >> (63 - (to - 1) % 64);
    return v;
}

uint64_t mirror_gen(void) { return LOAD(gen); }
void mirror_changed(void) { __atomic_fetch_add(&gen, 1, __ATOMIC_RELEASE), vk_bind_epoch_bump(); }
void mirror_frame(uint64_t frame) { __atomic_store_n(&frame_now, frame, __ATOMIC_RELAXED); }
int mirror_lazy(void) { return lazy; }
void mirror_count(uint64_t *count, uint64_t *bytes) { *count = (uint64_t)all.n, *bytes = mirror_bytes; }
uint64_t mirror_copied(void) { return __atomic_load_n(&n.total, __ATOMIC_RELAXED); }

void mirror_setup(void) {
    lazy = cfg_bool("TOTK_MIRROR_LAZY"), retry = rt_knob("MEM_MIRROR_RETRY", "1") != 0;
    if (lazy) rt_log("mem: mirrors take only the 64 KiB pieces that are used (TOTK_MIRROR_LAZY=1)");
    if (!retry) rt_log("mem: a pool refused a mirror for room gets no other try (TOTK_MEM_MIRROR_RETRY=0)");
}

void mirror_offer(Mirror *m, uint64_t lo, uint64_t hi, VkBuffer guest, ShadowPool *shadow) {
    *m = (Mirror){.lo = lo, .hi = hi, .guest = guest, .shadow = shadow};
}

// ---- marks
// With mirror_lazy a mirror takes only the 64 KiB grains that were ever used as a buffer: much of a pool may be textures or
// loading areas that no buffer reads. A grain's first use copies all of it, so a write is not lost when it was left out
// before.
static int kept_nibble(const Mirror *m, uint64_t w) { return (int)(m->kept[w / 16] >> w % 16 * 4 & 15); }

// lock: 64 pages of m, starting with page w * 64
static uint64_t want(Mirror *m, uint64_t w, uint64_t pages) {
    if (m->missing) {
        int k = kept_nibble(m, w);
        pages &= (k & 1 ? 0xffffull : 0) | (k & 2 ? 0xffffull << 16 : 0) | (k & 4 ? 0xffffull << 32 : 0) | (k & 8 ? 0xffffull << 48 : 0);
    }
    if (!pages) return 0;
    m->want[w] |= pages;
    if (!m->listed) m->listed = 1, put(&marked, m);
    return (uint64_t)__builtin_popcountll(pages);
}
static uint64_t want_pages(Mirror *m, uint64_t from, uint64_t to) {
    uint64_t got = 0;
    for (uint64_t w = from / 64; w <= (to - 1) / 64; w++) got += want(m, w, part_of_word(w, from, to));
    return got;
}

int mirror_keeps(const Mirror *m, uint64_t off, uint64_t size) {
    uint64_t end = size < size_of(m) - off ? off + size : size_of(m);
    if (!m->kept || end <= off) return 1;
    uint64_t from = off >> GRAIN_BITS, to = ((end - 1) >> GRAIN_BITS) + 1;
    for (uint64_t w = from / 64; w <= (to - 1) / 64; w++)
        if (~LOAD(m->kept[w]) & part_of_word(w, from, to)) return 0;
    return 1;
}

// lock: the grains of [off, off + size) are used from now on. The bit comes last: whoever sees it without the lock may count
// on the marks.
static void keep(Mirror *m, uint64_t off, uint64_t size) {
    if (!m->missing || off >= size_of(m) || !size) return;
    uint64_t end = size < size_of(m) - off ? off + size : size_of(m), pages = size_of(m) >> PG_PAGE_BITS;
    for (uint64_t g = off >> GRAIN_BITS; g <= (end - 1) >> GRAIN_BITS; g++) {
        uint64_t bit = 1ull << g % 64, first = g * 16, last = first + 16 < pages ? first + 16 : pages;
        if (m->kept[g / 64] & bit) continue;
        m->want[first / 64] |= part_of_word(first / 64, first, last);
        if (!m->listed) m->listed = 1, put(&marked, m);
        STORE(m->kept[g / 64], m->kept[g / 64] | bit);
        STORE(m->missing, m->missing - 1);
    }
    if (m->shadow) shadow_touch(m->shadow);
}

void mirror_flushed(Mirror *m, uint64_t lo, uint64_t hi) {
    if (LOAD(m->state) != MIRROR_ON) return;
    if (lo < m->lo) lo = m->lo;
    if (hi > m->hi) hi = m->hi;
    if (lo >= hi) return;
    uint64_t from = (lo - m->lo) >> PG_PAGE_BITS, to = ((hi - 1 - m->lo) >> PG_PAGE_BITS) + 1;
    for (uint64_t w = from / 64; w <= (to - 1) / 64; w++) __atomic_fetch_or(&m->flushed[w], part_of_word(w, from, to), __ATOMIC_RELAXED);
    STORE(m->has_flushed, 1);
}

// Regions of the write watch that this submission's mirrors lie in. The next submission will most likely use the same: it
// asks about them ahead of its recording, in few calls, neighbours together.
enum { GAP = 2 };                       // regions between two pools that are asked about with them
typedef struct { uint64_t from, to; } Regions;
static Regions *hot;                    // lock
static int nhot, rhot;

static int by_start(const void *a, const void *b) {
    const Regions *x = a, *y = b;
    return x->from < y->from ? -1 : x->from > y->from;
}
static void look_ahead(void) {
    qsort(hot, (size_t)nhot, sizeof *hot, by_start);
    for (int i = 0; i < nhot;) {
        Regions r = hot[i];
        for (i++; i < nhot && hot[i].from <= r.to + GAP; i++) if (hot[i].to > r.to) r.to = hot[i].to;
        pg_look(r.from << PG_REGION_BITS, r.to << PG_REGION_BITS, epoch);
    }
    nhot = 0;
}

// lock: the first use in this submission
static void bring_up(Mirror *m) {
    uint64_t t0 = plat_now_ns(), pages = 0, words = words_of(m), over = vk_sync_fence_done();
    uint32_t since = m->seen;
    pg_look(m->lo, m->hi, epoch);
    m->seen = pg_now();
    for (uint64_t at = m->lo, end; (at = pg_next(at, m->hi, since, &end)) < m->hi; at = end)
        pages += want_pages(m, (at - m->lo) >> PG_PAGE_BITS, (end - m->lo) >> PG_PAGE_BITS);
    ADD(n.pages, pages);
    // The write watch has seen what the game flushed as well. This is for a write it might miss.
    if (LOAD(m->has_flushed)) {
        __atomic_exchange_n(&m->has_flushed, 0, __ATOMIC_ACQ_REL);      // a flush after this sets it again
        for (uint64_t w = 0; w < words; w++)
            if (m->flushed[w]) ADD(n.flushed, want(m, w, __atomic_exchange_n(&m->flushed[w], 0, __ATOMIC_ACQUIRE)));
    }
    for (int k = 0; k < MASKS; k++) {
        if (!m->again[k].value || m->again[k].value > over) continue;
        for (uint64_t w = 0; w < words; w++) if (m->again[k].pages[w]) want(m, w, m->again[k].pages[w]), m->again[k].pages[w] = 0;
        m->again[k].value = 0;
    }
    if (m->shadow) shadow_touch(m->shadow);             // the copies read it, so it has to be brought up to date before them
    if (nhot == rhot) hot = more(hot, &rhot, sizeof *hot);
    hot[nhot++] = (Regions){m->lo >> PG_REGION_BITS, ((m->hi - 1) >> PG_REGION_BITS) + 1};
    ADD(n.synced, 1), ADD(n.sync_ns, plat_now_ns() - t0);
    STORE(m->current, mirror_sub);
}

// ---- making and refusing
// What is refused for want of room gets other tries, with longer and longer pauses: textures go, other pools are given up.
// A mirror takes over at the start of a submission only. Within one, some commands may name the game's memory already.
enum { TRY_FRAMES = 30, TRY_POOLS = 32, PAUSE_MOST = 6 };
#define TRY_BYTES (64ull << 20)         // copied whole in one submission: some ms over PCIe
static uint64_t last_tries;

static void no_wait(Mirror *m) {        // lock
    if (!m->waiting) return;
    m->waiting = 0, drop(&waiting, m);
    refused[m->why].n--, refused[m->why].bytes -= (int64_t)size_of(m);
}

static void refuse(Mirror *m, int why, const char *text) {
    refused[why].n++, refused[why].bytes += (int64_t)size_of(m);
    if (refused[why].told++ < 4)
        rt_log("mem: pool %#llx+%#llx stays imported%s: %s", (unsigned long long)m->lo, (unsigned long long)size_of(m),
               m->tries ? " after another try" : "", text);
    m->why = why;
    if (retry && why <= WHY_FAILED) {
        m->next_try = frame_now + ((uint64_t)TRY_FRAMES << (m->tries < PAUSE_MOST ? m->tries : PAUSE_MOST));
        m->tries++, m->waiting = 1, put(&waiting, m);
    }
    STORE(m->state, MIRROR_NO);
}

// Keeps the allocation of a buffer to the blocks VMA has, in the memory type it would get without that. 0: the driver
// insists on memory of its own for it.
static int into_holes(const VkCtx *c, const VkBufferCreateInfo *bi, VmaAllocationCreateInfo *ai) {
    VkMemoryDedicatedRequirements own = {.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS};
    VkMemoryRequirements2 needs = {.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2, .pNext = &own};
    VkDeviceBufferMemoryRequirements q = {.sType = VK_STRUCTURE_TYPE_DEVICE_BUFFER_MEMORY_REQUIREMENTS, .pCreateInfo = bi};
    uint32_t type;
    vkGetDeviceBufferMemoryRequirements(c->device, &q, &needs);
    if (own.requiresDedicatedAllocation || vmaFindMemoryTypeIndexForBufferInfo(c->vma, bi, ai, &type) != VK_SUCCESS) return 0;
    ai->flags = VMA_ALLOCATION_CREATE_NEVER_ALLOCATE_BIT, ai->memoryTypeBits = 1u << type;
    return 1;
}

static void make(Mirror *m) {           // lock
    VkCtx *c = vk_ctx();
    uint64_t size = size_of(m);
    int alone = vk_pool_alone(m);
    mirror_changed();
    if (alone < 0 || !m->guest || !size) { STORE(m->state, MIRROR_NO); return; }
    if (!alone) return refuse(m, WHY_OVERLAP, "it overlaps another pool");
    if (m->hi > RT_ADDRESS_LIMIT) return refuse(m, WHY_UNWATCHED, "outside the write-watched address space");
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = vk_pool_usage(c),
                             .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, .requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT};
    Room room;
    room_look(&room);
    int fits = room_judge(&room, size, 0);
    char text[256];
    room_reason(&room, fits, size, text, sizeof text);
    if (fits > ROOM_HOLES || (fits == ROOM_HOLES && !into_holes(c, &bi, &ai))) return refuse(m, WHY_ROOM, text);
    int watched = pg_look(m->lo, m->hi, epoch);
    m->seen = pg_now();                 // before anything is copied
    if (!watched) return refuse(m, WHY_UNWATCHED, "its range is not write-watched");
    VmaStatistics before, after;
    room_blocks(&before);
    VkResult r = vmaCreateBuffer(c->vma, &bi, &ai, &m->buffer, &m->alloc, NULL);
    if (r != VK_SUCCESS) {
        m->buffer = VK_NULL_HANDLE, m->alloc = NULL;
        if (fits == ROOM_HOLES) return refuse(m, WHY_ROOM, text);
        snprintf(text, sizeof text, "device-local allocation of %.1f MiB failed (%d)", MIB(size), (int)r);
        return refuse(m, WHY_FAILED, text);
    }
    room_blocks(&after);
    if (after.blockBytes > before.blockBytes) room_took(after.blockBytes - before.blockBytes);
    holes_n += fits == ROOM_HOLES;
    uint64_t words = words_of(m), grains = (size + (1ull << GRAIN_BITS) - 1) >> GRAIN_BITS;
    m->want = bits(words), m->flushed = bits(words);
    if (lazy) m->kept = bits((grains + 63) / 64), m->missing = (uint32_t)grains;
    else want_pages(m, 0, size >> PG_PAGE_BITS);
    if (m->shadow) shadow_touch(m->shadow);
    put(&all, m), mirror_bytes += size, ADD(n.made, 1);
    if (m->tries && ++tries_good <= 4)
        rt_log("mem: pool %#llx+%#llx got its %.1f MiB mirror on another try", (unsigned long long)m->lo, (unsigned long long)size, MIB(size));
    __atomic_store_n(&m->made, mirror_sub, __ATOMIC_RELAXED);
    STORE(m->state, MIRROR_ON);
}

int mirror_use_first(Mirror *m, uint64_t off, uint64_t size, int may_make) {
    plat_mutex_lock(&lock);
    if (m->state == MIRROR_NONE && may_make) make(m);
    int is = m->state == MIRROR_ON;
    if (is && m->current != mirror_sub) bring_up(m);
    if (is) keep(m, off, size);
    plat_mutex_unlock(&lock);
    return is;
}

// lock: the pools whose pause is over and that would fit now
static void other_tries(void) {
    uint64_t frame = frame_now, promised = 0;
    if (!waiting.n || frame - last_tries < TRY_FRAMES) return;
    last_tries = frame;
    Mirror *pick[TRY_POOLS];
    int np = 0;
    Room room;
    room_look(&room);
    for (int i = 0; i < waiting.n && np < TRY_POOLS; i++) {
        Mirror *m = waiting.m[i];
        if (frame < m->next_try || (np && promised + size_of(m) > TRY_BYTES) || room_judge(&room, size_of(m), promised) > ROOM_HOLES) continue;
        pick[np++] = m, promised += size_of(m);
    }
    for (int i = 0; i < np; i++) no_wait(pick[i]), make(pick[i]);
    if (np && !tries) rt_log("mem: frame %llu: %d pools refused a mirror for room get another try (%.1f MiB)", (unsigned long long)frame, np, MIB(promised));
    tries += (uint64_t)np;
}

int mirror_probe_refuse(Mirror *m) {
    plat_mutex_lock(&lock);
    if (m->state == MIRROR_NONE) refuse(m, WHY_ROOM, "refused by --probe-vkexec");
    int waits = m->waiting;
    plat_mutex_unlock(&lock);
    return waits;
}
int mirror_probe_retry(Mirror *m) {
    plat_mutex_lock(&lock);
    m->next_try = 0, last_tries = frame_now - TRY_FRAMES;
    other_tries();
    plat_mutex_unlock(&lock);
    return m->state == MIRROR_ON;
}

void mirror_no_wait(Mirror *m) {
    if (LOAD(m->state) == MIRROR_ON) return;
    plat_mutex_lock(&lock);
    no_wait(m);
    if (m->state == MIRROR_NONE) STORE(m->state, MIRROR_NO);
    plat_mutex_unlock(&lock);
}

void mirror_leave(Mirror *m) {
    plat_mutex_lock(&lock);
    no_wait(m);
    if (m->state == MIRROR_NONE) STORE(m->state, MIRROR_NO);
    if (drop(&all, m)) mirror_bytes -= size_of(m);
    mirror_changed();
    plat_mutex_unlock(&lock);
}

void mirror_free(VkCtx *c, Mirror *m) {
    wb_free(c, m);
    if (m->buffer) vmaDestroyBuffer(c->vma, m->buffer, m->alloc);
    free(m->want), free(m->flushed), free(m->kept);
    for (int k = 0; k < MASKS; k++) free(m->again[k].pages);
    *m = (Mirror){.state = MIRROR_NO};
}

void mirror_begin(void) {
    uint64_t t0 = plat_now_ns();
    plat_mutex_lock(&lock);
    __atomic_store_n(&mirror_sub, mirror_sub + 1, __ATOMIC_RELAXED);
    mirror_changed();
    epoch = vk_texture_epoch();
    look_ahead();
    other_tries();
    plat_mutex_unlock(&lock);
    ADD(n.subs, 1), ADD(n.looks_ns, plat_now_ns() - t0);
}

// ---- copying
static void add_run(Runs *l, Mirror *m, uint64_t off, uint64_t size, uint64_t past_value) {
    MirrorRun *last = l->n ? &l->r[l->n - 1] : NULL;
    if (last && last->m == m && !past_value && !last->past && last->off + last->size == off) { last->size += size; return; }
    if (l->n == l->room) l->r = more(l->r, &l->room, sizeof *l->r);
    l->r[l->n++] = (MirrorRun){m, off, size, past_value};
}

// Several threads record parts of one submission, and mark, while the replay thread sends off the parts before. The shadows
// (vk_shadow.c) are brought up to date after this and before the copies, for the pools touched by then. A mark made in
// between would have its page copied out of a shadow that does not have it yet, and never again: terrain stood as stretched
// slabs over the ground in the Depths. So what is marked from here on waits for the next part.
int mirror_seal(void) {
    plat_mutex_lock(&lock);
    for (int i = 0; i < marked.n; i++) {
        Mirror *m = marked.m[i];
        uint64_t words = words_of(m);
        for (uint64_t w = 0; w < words; w++) {
            uint64_t v = m->want[w];
            m->want[w] = 0;
            while (v) {
                int from = __builtin_ctzll(v), len = ~(v >> from) ? __builtin_ctzll(~(v >> from)) : 64;
                add_run(&sealed, m, (w * 64 + (uint64_t)from) << PG_PAGE_BITS, (uint64_t)len << PG_PAGE_BITS, 0);
                v = from + len < 64 ? v & ~0ull << (from + len) : 0;
            }
        }
        m->listed = 0;
    }
    marked.n = 0;
    plat_mutex_unlock(&lock);
    return sealed.n > 0;
}

static VkBufferCopy *regions;
static int nregions, rregions;
static void add_region(uint64_t from, uint64_t to, uint64_t size) {
    if (nregions == rregions) regions = more(regions, &rregions, sizeof *regions);
    regions[nregions++] = (VkBufferCopy){from, to, size};
}
static void copy_regions(VkCommandBuffer cb, VkBuffer from, VkBuffer to) {
    if (nregions) vkCmdCopyBuffer(cb, from, to, (uint32_t)nregions, regions);
    ADD(n.copies, (uint64_t)nregions);
    nregions = 0;
}

// By the GPU, from the game's memory or its shadow.
static void copy_in_place(VkCommandBuffer cb, const Runs *l, uint64_t value) {
    for (int i = 0; i < l->n; i++) {
        const MirrorRun *r = &l->r[i];
        if (vk_ahead_on) vk_ahead_read(r->m->lo + r->off, r->size, AH_MSYNC, value);
        add_region(r->off, r->off, r->size);
        ADD(n.copied, r->size), ADD(n.total, r->size);
        if (i + 1 == l->n || l->r[i + 1].m != r->m) copy_regions(cb, r->m->guest, r->m->buffer);
    }
}

// By the CPU into staging memory, and on by the GPU.
static void copy_staged(VkCommandBuffer cb, const Runs *l, uint64_t value) {
    uint64_t left = 0, room = 0, at = 0;
    for (int i = 0; i < l->n; i++) left += l->r[i].size;
    ADD(n.copied, left), ADD(n.total, left);
    VkBuffer b = VK_NULL_HANDLE;
    VmaAllocation a = NULL;
    uint8_t *to = NULL;
    for (int i = 0; i < l->n; i++) {
        const MirrorRun *r = &l->r[i];
        for (uint64_t done = 0; done < r->size;) {
            if (at == room) {
                if (b) copy_regions(cb, b, r->m->buffer), vmaFlushAllocation(vk_ctx()->vma, a, 0, VK_WHOLE_SIZE), vk_defer_buffer_until(b, a, value);
                room = left < STAGING_MOST ? left : STAGING_MOST, at = 0;
                to = vk_staging(room, &b, &a);
            }
            uint64_t size = r->size - done < room - at ? r->size - done : room - at;
            memcpy(to + at, (const void *)(uintptr_t)(r->m->lo + r->off + done), size);
            add_region(at, r->off + done, size);
            at += size, done += size, left -= size;
        }
        if (i + 1 == l->n || l->r[i + 1].m != r->m) copy_regions(cb, b, r->m->buffer);
    }
    if (b) vmaFlushAllocation(vk_ctx()->vma, a, 0, VK_WHOLE_SIZE), vk_defer_buffer_until(b, a, value);
}

typedef struct { uint64_t own, part, value, older; } Need;      // what has to be over before the CPU copies

// These bytes are to be copied now. Submissions that are still running may write them back from the mirror later: until then
// the game's memory has old words there, and the mirror the new ones.
// - An earlier part of this very submission: it is waited for.
// - An earlier submission whose changes are in the mirror's mask: the copy leaves those words alone, and the pages are
//   copied once more when that submission is over, for the words the CPU wrote after it. Returns that submission.
// - Submissions before that one wrote there as well: waited for, there is only one mask to go by.
// - Any other: waited for.
static uint64_t judge(Mirror *m, uint64_t lo, uint64_t hi, uint64_t value, uint64_t over, Need *need) {
    static uint64_t parts_over;
    uint64_t own = land_part_before(lo, hi, value, vk_sync_part_seq());
    if (own > need->own) need->own = own;
    Landing l = land_newest(lo, hi, over, value);
    if (!l.value) return 0;
    // Part numbers go on through all submissions, so the newest one that is over tells about all before it.
    if (l.part && (l.part <= parts_over || l.part <= (parts_over = vk_sync_part_done()))) { ADD(n.landed, 1); return 0; }
    if (!l.plain && wb_masks() && wb_masked(m, l.value)) {
        if (l.older && l.value - 1 > need->older) need->older = l.value - 1;
        return l.value;
    }
    ADD(n.refused_past, 1);
    if (l.value > need->value) need->value = l.value, need->part = l.part;
    else if (l.value == need->value) need->part = !l.part || !need->part ? 0 : l.part > need->part ? l.part : need->part;
    return 0;
}

static void waited(int kind, uint64_t t0) {
    uint64_t t = plat_now_ns() - t0;
    ADD(n.waits[kind], 1), ADD(n.wait_ns[kind], t);
    if (t > n.wait_most) n.wait_most = t;
}

static void again_later(Mirror *m, uint64_t off, uint64_t size, uint64_t value) {       // lock
    int k = (int)(value % MASKS);
    if (!m->again[k].pages) m->again[k].pages = bits(words_of(m));
    uint64_t from = off >> PG_PAGE_BITS, to = (off + size + PG_PAGE_SIZE - 1) >> PG_PAGE_BITS;
    for (uint64_t w = from / 64; w <= (to - 1) / 64; w++) m->again[k].pages[w] |= part_of_word(w, from, to);
    m->again[k].value = value;
}

void mirror_copies(VkCommandBuffer cb, uint64_t value) {
    if (!sealed.n) return;
    if (!vk_ahead_g.msync) {
        copy_in_place(cb, &sealed, value);
        sealed.n = 0;
        return;
    }
    Need need = {0};
    uint64_t over = vk_sync_fence_done();
    plain.n = past.n = 0;
    for (int i = 0; i < sealed.n; i++) {
        Mirror *m = sealed.r[i].m;
        uint64_t lo = m->lo + sealed.r[i].off, end = lo + sealed.r[i].size;
        // Mostly nobody writes there. If somebody does, in pieces: only those that need it take the long way.
        uint64_t step = end - lo > WORDS_MOST && (land_newest(lo, end, over, value).value || land_part_before(lo, end, value, vk_sync_part_seq()))
                            ? WORDS_MOST : end - lo;
        for (; lo < end; lo += step) {
            if (step > end - lo) step = end - lo;
            uint64_t v = judge(m, lo, lo + step, value, over, &need);
            add_run(v ? &past : &plain, m, lo - m->lo, step, v);
        }
    }
    uint64_t t0 = plat_now_ns();
    if (need.own) vk_sync_part_wait(need.own, 0), waited(W_OWN, t0);            // behind every earlier submission, too
    else if (need.value) vk_sync_part_wait(need.part, need.value), waited(need.part ? W_PART : W_VALUE, t0);
    if (!need.own && need.older > need.value && need.older > vk_sync_fence_done()) {
        t0 = plat_now_ns();
        vk_sync_fence_wait(need.older, UINT64_MAX);
        waited(W_OLDER, t0);
    }
    t0 = plat_now_ns();
    over = vk_sync_fence_done();
    int left = 0;
    plat_mutex_lock(&lock);
    for (int i = 0; i < past.n; i++) {
        MirrorRun r = past.r[i];
        if (r.past <= over) { add_run(&plain, r.m, r.off, r.size, 0); continue; }       // by now it is all there
        again_later(r.m, r.off, r.size, r.past);
        ADD(n.past_bytes, r.size);
        past.r[left++] = r;
    }
    plat_mutex_unlock(&lock);
    ADD(n.past_runs, (uint64_t)left);
    copy_staged(cb, &plain, value);
    if (left) wb_copy_past(cb, past.r, left, value);
    ADD(n.cpu_ns, plat_now_ns() - t0);
    sealed.n = 0;
}

// ---- checks, log lines, the end
int mirror_pick(uint64_t *at, MirrorRun *r, int most, uint64_t bytes) {
    enum { STEP = 1 << GRAIN_BITS };
    int got = 0;
    plat_mutex_lock(&lock);
    uint64_t whole = 0, pos = 0;
    for (int i = 0; i < all.n; i++) whole += size_of(all.m[i]) + STEP - 1 & -(uint64_t)STEP;
    if (*at >= whole) *at = 0;
    for (int i = 0; i < all.n && got < most && bytes; i++) {
        Mirror *m = all.m[i];
        for (uint64_t off = 0; off < size_of(m) && got < most && bytes; off += STEP, pos += STEP) {
            uint64_t g = off >> GRAIN_BITS, size = size_of(m) - off < STEP ? size_of(m) - off : STEP;
            if (pos < *at) continue;
            *at = pos + STEP;
            // Not in it, or not as of this submission, or with words of the CPU that will be copied once more
            if (m->current != mirror_sub || (m->missing && !(m->kept[g / 64] >> g % 64 & 1))) continue;
            int again = 0;
            for (int k = 0; k < MASKS; k++) again |= m->again[k].value && (m->again[k].pages[g / 4] >> g % 4 * 16 & 0xffff);
            if (again) continue;
            r[got++] = (MirrorRun){m, off, size, m->seen}, bytes -= size < bytes ? size : bytes;
        }
    }
    plat_mutex_unlock(&lock);
    return got;
}

void mirror_log(uint64_t frame) {
    static uint64_t last;
    double f = frame > last ? (double)(frame - last) : 1.0;
    uint64_t v[10], *s = &n.subs;
    last = frame;
    for (int i = 0; i < 10; i++) v[i] = __atomic_exchange_n(&s[i], 0, __ATOMIC_RELAXED);
    VmaStatistics held;
    room_blocks(&held);
    plat_mutex_lock(&lock);
    rt_log("mem: mirror frame %llu: pools %d, %.1f MiB device-local; stay imported: budget %lld (%.1f MiB), untracked %lld, "
           "overlapping %lld, failed %lld, retried %llu, made %llu; in free block space past the VRAM test %llu; %.0f MiB free inside "
           "VMA's device-local blocks, %.0f of it in the texture pool's", (unsigned long long)frame, all.n, MIB(mirror_bytes),
           (long long)refused[WHY_ROOM].n, MIB(refused[WHY_ROOM].bytes), (long long)refused[WHY_UNWATCHED].n,
           (long long)refused[WHY_OVERLAP].n, (long long)refused[WHY_FAILED].n, (unsigned long long)tries, (unsigned long long)tries_good,
           (unsigned long long)holes_n, MIB(held.blockBytes - held.allocationBytes), MIB(blocks_texture_room()));
    plat_mutex_unlock(&lock);
    rt_log("mem: mirror frame %llu: per frame: submits %.2f, syncs %.1f (%.3f ms, %.3f ms ahead), new %.2f, copied %.3f MiB in %.1f ranges "
           "(%.3f ms on the CPU), of it written pages %.3f MiB, flushed %.3f MiB", (unsigned long long)frame, v[0] / f, v[2] / f, v[3] / f / 1e6,
           v[1] / f / 1e6, v[4] / f, MIB(v[5]) / f, v[7] / f, v[6] / f / 1e6, MIB(v[8] << PG_PAGE_BITS) / f, MIB(v[9] << PG_PAGE_BITS) / f);
    wb_log((uint64_t)f);
}

void mirror_ahead_log(void) {
    static const char *const kind[] = {"an earlier part of their own submission", "a part", "a whole submission", "one before the masked one"};
    char text[256];
    int at = 0;
    for (int k = 0; k < 4; k++)
        at += snprintf(text + at, sizeof text - (size_t)at, "%s%s %llu (%.1f ms)", k ? ", " : "", kind[k], (unsigned long long)n.waits[k], n.wait_ns[k] / 1e6);
    rt_log("mem: sync-ahead: mirror copies waited for %s; longest %.2f ms; copied past %llu ranges (%.1f MiB) still being written, "
           "%llu had just landed, %llu could not be masked", text, n.wait_most / 1e6, (unsigned long long)n.past_runs, MIB(n.past_bytes),
           (unsigned long long)n.landed, (unsigned long long)n.refused_past);
}

void mirror_shutdown(void) {
    free(all.m), free(marked.m), free(waiting.m), free(hot), free(sealed.r), free(plain.r), free(past.r), free(regions);
    all = marked = waiting = (List){0}, sealed = plain = past = (Runs){0};
    hot = NULL, regions = NULL, nhot = rhot = nregions = rregions = 0;
    mirror_bytes = 0, memset(refused, 0, sizeof refused);
}
