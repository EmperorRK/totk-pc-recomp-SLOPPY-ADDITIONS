// Which released textures go: see vk_texage.h.
//
// Two kinds go without loss.
//   Taken over: the game has placed another texture on the storage since, so on the Switch the texels are gone as well.
//     It must be released for TAKEN_MS and unused by draws for QUIET submissions, for a slot of a finalized texture may
//     still show it (vk_texture.c slot_resolve). In a field the game took 19000 back within a second, 2 later than that
//     and none after 30 seconds, while 1.9 of the 2.0 GiB they held were leftovers of this kind.
//   Refilled: the CPU wrote the content and the storage still has it. It costs an upload, so it must be released for
//     REFILL_MS: without a wait a fight made 500 of them anew in 10 seconds.
// Any other holds the only copy of what the GPU rendered. Dropping those because they were old gave black flashes in a
// boss fight in the Depths, so they stay until there are HARD of them.
//
// Few go at a time. Dropping all of 4096 at once took 333 to 422 ms on a GTX 1050 Ti, every 40 to 50 seconds, and the
// ones in use were then made again.
#include "vk_texage.h"
#include <stdlib.h>
#include <string.h>
#include "cfg.h"
#include "host.h"
#include "platform/platform.h"
#include "vk.h"

enum { TAKEN_MS = 30000, REFILL_MS = 5000, QUIET = 600 };
enum { SOFT = 2048, HARD = 3072, SOFT_EVERY = 64 };   // how many are kept; past SOFT a look every so many releases
enum { FEW = 32, MANY = 256 };                        // to go at a time: usually, and out of memory
enum { REST = 8 };                                    // searches left out after one that found nothing

static void (*drop)(VkaItem *);
static VkaItem *all, *oldest, *newest;
static int count;                 // released
static uint64_t held;             // bytes of their own memory
static uint64_t order, now_ms, search_ns, n_taken, n_refills;
static uint32_t now_submit;
static int rest, soft_wait;

void vka_init(void (*f)(VkaItem *)) {
    drop = f;
    all = oldest = newest = NULL;
    count = rest = soft_wait = 0;
    held = 0;
}

void vka_made(VkaItem *i) {
    i->placed = ++order;
    i->prev = NULL, i->next = all;
    if (all) all->prev = i;
    all = i;
}

static void leave_released(VkaItem *i) {
    *(i->older ? &i->older->newer : &oldest) = i->newer;
    *(i->newer ? &i->newer->older : &newest) = i->older;
    i->older = i->newer = NULL;
    i->released = 0;
    held -= i->bytes, count--;
}

void vka_back(VkaItem *i) {
    if (!i->released) return;
    leave_released(i);
    i->placed = ++order;
}

void vka_gone(VkaItem *i) {
    if (i->released) leave_released(i);
    *(i->prev ? &i->prev->next : &all) = i->next;
    if (i->next) i->next->prev = i->prev;
}

// ---- taken over
static int may_be_taken(const VkaItem *i) { return i->own && (!i->bound || now_submit - i->bound >= QUIET); }
static int by_addr(const void *a, const void *b) {
    const VkaItem *x = *(VkaItem *const *)a, *y = *(VkaItem *const *)b;
    return x->addr < y->addr ? -1 : x->addr > y->addr;
}

// Sets taken in the released ones older than ms that wait for it. 0: there are none.
static int mark_taken(uint64_t ms) {
    int n = 0;
    uint64_t largest = 0;
    VkaItem **w = malloc(sizeof *w * (size_t)(count ? count : 1));
    if (!w) return 0;
    for (VkaItem *i = oldest; i && now_ms - i->ms >= ms; i = i->newer) {
        i->taken = 0;
        if (!may_be_taken(i)) continue;
        if (i->size > largest) largest = i->size;
        w[n++] = i;
    }
    if (n) qsort(w, (size_t)n, sizeof *w, by_addr);
    for (const VkaItem *t = all; n && t; t = t->next) {
        uint64_t from = t->addr > largest ? t->addr - largest : 0;   // none below reaches t
        int lo = 0, hi = n;
        while (lo < hi) {
            int m = (lo + hi) / 2;
            if (w[m]->addr < from) lo = m + 1;
            else hi = m;
        }
        for (; lo < n && w[lo]->addr < t->addr + t->size; lo++)
            if (t->placed > w[lo]->left && w[lo]->addr + w[lo]->size > t->addr) w[lo]->taken = 1;
    }
    free(w);
    return n;
}

// Oldest first, until need bytes are free or so many went. Returns the bytes; *went counts them.
static uint64_t drop_taken(uint64_t need, int most, int *went) {
    if (most <= FEW && rest > 0) return rest--, 0;
    if (!oldest || now_ms - oldest->ms < TAKEN_MS) return 0;
    uint64_t t0 = plat_now_ns(), freed = 0;
    int n = 0, any = mark_taken(TAKEN_MS);
    for (VkaItem *i = oldest, *next; any && i && n < most && freed < need && now_ms - i->ms >= TAKEN_MS; i = next) {
        next = i->newer;
        if (!i->taken || !may_be_taken(i)) continue;
        freed += i->bytes;
        drop(i), n++;
    }
    if (!n && most <= FEW) rest = REST;
    *went += n, n_taken += (uint64_t)n;
    uint64_t ns = plat_now_ns() - t0;
    if (ns > search_ns) search_ns = ns;
    return freed;
}

static uint64_t drop_refills(uint64_t need, int most, int *went) {
    uint64_t freed = 0;
    for (VkaItem *i = oldest, *next; i && *went < most && freed < need && now_ms - i->ms >= REFILL_MS; i = next) {
        next = i->newer;
        if (!i->refills) continue;
        freed += i->bytes;
        drop(i), ++*went, n_refills++;
    }
    return freed;
}

// ---- when
void vka_release(VkaItem *i, uint64_t bytes, int refills) {
    if (i->released) return;
    i->released = 1, i->refills = refills != 0, i->taken = 0;
    i->left = order, i->ms = now_ms, i->bytes = bytes;
    i->older = newest, i->newer = NULL;
    *(newest ? &newest->newer : &oldest) = i;
    newest = i;
    held += bytes, count++;
    int over = count - SOFT;
    if (over <= 0) return;
    if (--soft_wait <= 0) {
        int went = 0;
        soft_wait = SOFT_EVERY;
        drop_refills(UINT64_MAX, over > SOFT_EVERY ? over : SOFT_EVERY, &went);
        if (went < over) drop_taken(UINT64_MAX, FEW, &went);
    }
    while (count > HARD) drop(oldest);
}

// Limits, from the settings: TOTK_TEX_RELEASED_MIB, their own memory (0: none; at 256 a ten minute ride kept 216 MiB
// where it had kept 818, and made 15 textures again), and TOTK_TEX_VRAM_PRESSURE, percent of the video memory in use by
// all (0: off).
static uint64_t cap;
static int percent = -1;

static void read_limits(void) {
    const char *p = cfg_get("TOTK_TEX_VRAM_PRESSURE"), *m = cfg_get("TOTK_TEX_RELEASED_MIB");
    percent = p && *p ? atoi(p) : 90;
    if (percent < 0 || percent > 100) percent = 90;
    cap = (m && *m ? strtoull(m, NULL, 10) : 256) << 20;
    rt_log("vk: released textures go above %llu MiB of them (TOTK_TEX_RELEASED_MIB, 0 never) and above %d%% of the video memory "
           "(TOTK_TEX_VRAM_PRESSURE, 0 never)", (unsigned long long)(cap >> 20), percent);
}

void vka_submit(uint32_t submit, uint64_t ms) {
    now_submit = submit, now_ms = ms;
    if (percent < 0) read_limits();
    if (!oldest || submit % 8) return;   // the video memory is asked for rarely
    uint64_t need = cap && held > cap ? held - cap : 0, used, budget;
    int exact, went = 0;
    if (percent && vk_mem_vram(&used, &budget, &exact)) {
        uint64_t line = budget / 100 * (uint64_t)percent;
        if (used > line && used - line > need) need = used - line;
    }
    if (!need) return;
    uint64_t freed = drop_taken(need, FEW, &went);
    if (freed < need) drop_refills(need - freed, FEW, &went);
}

void vka_out_of_memory(void) {
    static int logged;
    int went = 0, taken;
    uint64_t freed = drop_taken(UINT64_MAX, MANY, &went);
    taken = went;
    freed += drop_refills(UINT64_MAX, MANY, &went);
    if (logged < 16)
        logged++, rt_log("vk: out of memory: %d released textures dropped (%d taken over, %d that an upload brings back), %.0f MiB, %d kept",
                         went, taken, went - taken, freed / 1048576.0, count);
}

void vka_log(uint64_t frame) {
    uint64_t n[3] = {0}, b[3] = {0};
    mark_taken(0);
    for (const VkaItem *i = oldest; i; i = i->newer) {
        int k = i->refills ? 1 : i->taken ? 0 : 2;
        n[k]++, b[k] += i->bytes;
    }
    const double M = 1048576.0;
    rt_log("mem: released frame %llu: %d textures, %.0f MiB of their own: taken over %llu (%.0f MiB), an upload brings back %llu "
           "(%.0f MiB), others %llu (%.0f MiB); since the last line %llu taken over and %llu others dropped, longest search %.2f ms",
           (unsigned long long)frame, count, held / M, (unsigned long long)n[0], b[0] / M, (unsigned long long)n[1], b[1] / M,
           (unsigned long long)n[2], b[2] / M, (unsigned long long)n_taken, (unsigned long long)n_refills, search_ns / 1e6);
    search_ns = n_taken = n_refills = 0;
}
