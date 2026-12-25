// Drawn texels back into the game's memory: see vk_texback.h.
//
// Who reads them. TotK moves its grass maps between pools with memcpy once the GPU is done, and a copy of storage that was
// not brought up to date carried zeros. Its grass code reads a map of cut and trampled grass, drawn anew each frame,
// straight from a CPU-cached pool after the frame's fence, with no call at all in between; so does the Purah Pad's camera
// with the name and place of what is under the reticle. On the Switch the bytes are simply there.
//
// A CPU write to the storage after the draw ends the image's claim: TotK reuses the storage of a finished map for other
// data, and writing the old image over it gave stale maps and wrong textures in the distance.
#include "vk_texback.h"
#include <stdlib.h>
#include <string.h>
#include "cfg.h"
#include "gfx.h"
#include "host.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include "vk_ahead.h"
#include "vk_exec.h"
#include "vk_rec.h"

enum { STREAK = 16 };       // drawn in so many frames in a row: a target the CPU does not read
enum { KEEP_UP = 64 };      // values since the last return within which copies are made ahead of time
enum { LATELY = 16 };       // frames within which a returned target is one the game follows, not a single read

// A copy of all texels of an image in host memory: made at the end of the submission that drew them (vkb_record), so that
// a fence wait finds them there, or on the spot. Reading at the wait alone queued the copy behind the next frame, which
// the GPU was already at, and held the game's thread for 4.5 to 7 ms about every 9th frame.
typedef struct VkbShot {
    uint64_t value, frame;   // the submission that writes it, the frame of the draw
    uint32_t gen;            // the storage's page generation at the draw; 0: something else wrote the image as well
    uint8_t old;             // the game wrote into the image since (vkb_edited)
    int n;
    VktRead r[];             // one for each level and layer
} VkbShot;

// The items that are ahead, by address. Written under the texture lock and list_lock, read under either.
static PlatMutex list_lock = PLAT_MUTEX_INIT;
static VkbItem **list;
static int count, room;
static uint64_t largest;       // no storage in the list is larger
static uint64_t draws;
static int waiting;            // vkb_waiting
static uint64_t shots_due;     // the newest value that drew something a shot is wanted of
static VkbItem *with_shots;

// What was returned lately, by address: the game makes its textures anew all the time.
static struct { uint64_t addr, until; } lately[64];

static struct {
    int ready, exact, whole_gobs, shots, lag;
    uint64_t limit;
    uint32_t grass;
} set;
static struct { uint64_t waits, ns, longest, shots, used, unready, grass; } stat;

static uint64_t frame_now(void) { return __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED); }

static void settings(void) {
    if (set.ready) return;
    int limit = cfg_int("TOTK_WB_FENCE_LIMIT");
    const char *early = cfg_get("TOTK_WB_EAGER");
    set.limit = limit < 0 ? 0 : (uint64_t)limit;
    set.exact = cfg_bool("TOTK_WB_EXACT");
    set.whole_gobs = cfg_bool("TOTK_WB_FAST");
    set.grass = res_grass_cut_px();
    // Only while the game runs a frame ahead does its thread get to a fence before the GPU is through with the next frame.
    set.shots = nvn_sync_ahead_on() && !(early && !strcmp(early, "0"));
    set.lag = rt_knob("WB_GRASS_LAG", "1");
    set.ready = 1;
}

// ---------------------------------------------------------------- which
// The map of cut grass: a linear square of a side the grass range decides (res_grass_cut_px). At the game's own 128 texels
// it is within the limit; the larger ones a wide grass range needs are not, and without this the CPU went on reading the map
// from before the first cut, so that cut grass reacted to every swing (issue #1653). Between 188 and 212 % another linear target
// of the game has the same size and comes along.
static int grass_map(const VkbItem *i) {
    const nvn_texdesc *d = &i->tex.t->d;
    return d->width == set.grass && d->height == set.grass && d->format == NVN_FORMAT_RGBA8 && (d->flags & NVN_TEXTURE_FLAGS_LINEAR_RENDER_TARGET);
}

// Whether a fence wait returns it. A large target drawn in every frame is the GPU's own scratch: four of 256x256 cost 2.7 ms a
// frame in Hyrule Field. The 260x260 grass maps that fire spreads by (issue #132) are drawn once per change, or up to 9 frames in a
// row while a map tile loads. What is left out here still returns when the game reads through a call.
static int wanted(const VkbItem *i) {
    return i->size <= set.limit || i->streak < STREAK || (set.grass > 128 && grass_map(i));
}

// Whether the CPU wrote the storage since page generation `since`. Pages at the ends that a neighbour shares do not count while
// there is one in between; *shared: there is none.
static int written_since(const VkbItem *i, uint32_t since, uint32_t *now, int *shared) {
    uint64_t lo = (i->addr + 4095) / 4096 * 4096, hi = (i->addr + i->size) / 4096 * 4096;
    *shared = lo >= hi;
    return vk_mem_changed(*shared ? i->addr : lo, *shared ? i->size : hi - lo, since, now) == 1;
}

// The same since the draw. Without a page of its own the bytes decide: a 512-byte target of the Purah Pad's camera lies on a
// page the game writes every frame, and going by the page left the name beside the reticle blinking.
static int rewritten(const VkbItem *i) {
    uint32_t now;
    int shared;
    if (!written_since(i, i->gen, &now, &shared)) return 0;
    return !shared || !i->bytes || memcmp(i->bytes, (const void *)(uintptr_t)i->addr, i->size);
}

int vkb_holds_newest(const VkbItem *i) { return i->ahead && !rewritten(i); }

static int returned_lately(uint64_t addr, uint64_t frame) {
    for (size_t k = 0; k < sizeof lately / sizeof *lately; k++)
        if (lately[k].addr == addr) return lately[k].until >= frame;
    return 0;
}

static void note_returned(uint64_t addr, uint64_t frame) {
    size_t at = 0;
    for (size_t k = 0; k < sizeof lately / sizeof *lately; k++) {
        if (lately[k].addr == addr) { at = k; break; }
        if (lately[k].until < lately[at].until) at = k;
    }
    lately[at].addr = addr, lately[at].until = frame + LATELY;
}

// ---------------------------------------------------------------- the list
// The first item that may reach past addr.
static int first_near(uint64_t addr) {
    uint64_t from = addr > largest ? addr - largest : 0;
    int lo = 0;
    for (int n = count; n > 0;) {
        int half = n / 2;
        if (list[lo + half]->addr < from) lo += half + 1, n -= half + 1;
        else n = half;
    }
    return lo;
}

// The next one that shares bytes with [addr, addr + size), from *k on; NULL at the end.
static VkbItem *next_over(uint64_t addr, uint64_t size, int *k) {
    while (*k < count && list[*k]->addr < addr + size) {
        VkbItem *i = list[(*k)++];
        if (i->addr + i->size > addr) return i;
    }
    return NULL;
}

static void set_ahead(VkbItem *i) {
    if (i->ahead) return;
    plat_mutex_lock(&list_lock);
    if (count == room) {
        room = room ? room * 2 : 256;
        list = realloc(list, (size_t)room * sizeof *list);
        if (!list) rt_fatal("vk: out of memory for the list of drawn textures");
    }
    int k = count;
    for (; k > 0 && list[k - 1]->addr > i->addr; k--) list[k] = list[k - 1];
    list[k] = i;
    if (i->size > largest) largest = i->size;
    __atomic_store_n(&count, count + 1, __ATOMIC_RELEASE);
    plat_mutex_unlock(&list_lock);
    i->ahead = 1;
}

static void set_level(VkbItem *i) {
    if (!i->ahead) return;
    plat_mutex_lock(&list_lock);
    int k = first_near(i->addr);
    while (list[k] != i) k++;
    memmove(list + k, list + k + 1, (size_t)(count - k - 1) * sizeof *list);
    __atomic_store_n(&count, count - 1, __ATOMIC_RELEASE);
    plat_mutex_unlock(&list_lock);
    i->ahead = 0;
}

int vkb_ahead(uint64_t addr, uint64_t size) {
    if (!size || !__atomic_load_n(&count, __ATOMIC_ACQUIRE)) return 0;
    plat_mutex_lock_shared(&list_lock);
    int k = first_near(addr);
    int some = next_over(addr, size, &k) != NULL;
    plat_mutex_unlock_shared(&list_lock);
    return some;
}

uint64_t vkb_value(uint64_t addr, uint64_t size) {
    uint64_t v = 0;
    int k = first_near(addr);
    for (VkbItem *i; (i = next_over(addr, size, &k));) {
        if (i->value > v) v = i->value;
        if (i->written > v) v = i->written;
    }
    return v;
}

// ---------------------------------------------------------------- shots
static VkbShot *shot_new(const VkbItem *i) {
    const nvn_texdesc *d = &i->tex.t->d;
    VkcShape s = vkc_shape(d, i->tex.img->levels, i->tex.img->layers);
    VkbShot *z = calloc(1, sizeof *z + (size_t)s.levels * s.layers * sizeof *z->r);
    if (!z) rt_fatal("vk: out of memory for a copy of a texture");
    for (uint32_t k = 0; k < s.levels * s.layers; k++) {
        VkcBox b;
        vkc_box_whole(d, k / s.layers, k % s.layers, &b);
        if (!vkt_read_plan(&i->tex, &b, &z->r[z->n])) continue;
        vkt_read_stage(&z->r[z->n++]);
    }
    return z;
}

static void shot_copy(VkCommandBuffer cb, const VkbItem *i, const VkbShot *z) {
    for (int k = 0; k < z->n; k++) vkt_read_copy(cb, i->tex.img->image, &z->r[k]);
}

// The GPU may be at it still.
static void shot_free(VkbShot *z) {
    if (!z) return;
    for (int k = 0; k < z->n; k++) vk_defer_buffer_until(z->r[k].buf, z->r[k].mem, z->value);
    free(z);
}

static void shots_free(VkbItem *i) {
    shot_free(i->shot[0]), shot_free(i->shot[1]);
    i->shot[0] = i->shot[1] = NULL;
}

// Into the storage. 0: some of it lies outside.
static int shot_put(const VkbItem *i, const VkbShot *z) {
    int all = 1;
    for (int k = 0; k < z->n; k++) {
        const VktRead *r = &z->r[k];
        if (!r->form.comp) {   // rows as the storage has them
            all &= vkc_box_store(i->tex.t, &r->box, (uint8_t *)vkt_read_done(r), r->row, r->slice, 1, set.whole_gobs);
            continue;
        }
        uint8_t *rows = rt_realloc_wait(NULL, r->box.img * r->box.n, "vk: rows of a texture for the game's memory");
        if (!rows) rt_fatal("vk: out of memory for the rows of a texture");
        vkt_read_rows(r, rows);
        all &= vkc_box_store(i->tex.t, &r->box, rows, r->box.row, r->box.img, 1, set.whole_gobs);
        free(rows);
    }
    return all;
}

static int follows(const VkbItem *i, uint64_t value) { return i->returned && value <= i->returned + KEEP_UP; }

// The newest shot has the newest texels.
static int shot_current(const VkbItem *i) { return i->shot[0] && !i->shot[0]->old && i->shot[0]->value == i->value && i->value == i->written; }

void vkb_record(VkCommandBuffer cb, uint64_t value) {
    if (!cb || __atomic_load_n(&shots_due, __ATOMIC_ACQUIRE) < value) return;
    vk_texture_lock();
    int open = 0;
    for (int k = 0; k < count; k++) {
        VkbItem *i = list[k];
        if (i->value != value || !wanted(i) || !follows(i, value)) continue;
        // The game reads the cut map after every frame's wait, which may be for the frame before this one: that one's copy
        // stays, or the CPU got no map at all until the waits were made exact, every 17th frame (issue #1852).
        if (vk_ahead_g.oneshot && i->shot[0] && i->streak > 1 && i->shot[0]->frame + 1 == i->frame && grass_map(i) && RT_KNOB_ON(set.lag)) {
            VkbShot *z = i->shot[0];
            i->shot[0] = i->shot[1], i->shot[1] = z;
        }
        if (!i->shot[0] && !i->shot[1]) i->next_shot = with_shots, with_shots = i;
        if (i->shot[0] && i->shot[0]->value > vk_sync_fence_done()) shot_free(i->shot[0]), i->shot[0] = NULL;
        if (!i->shot[0]) i->shot[0] = shot_new(i);
        VkbShot *z = i->shot[0];
        z->value = value, z->frame = i->frame, z->old = 0, z->gen = i->written == value ? i->gen : 0;
        if (!z->n) continue;
        if (!open++) vkt_wait(cb, VKT_ANY, VKT_COPY_READ);
        shot_copy(cb, i, z);
        stat.shots++;
    }
    if (open) vkt_wait(cb, VKT_COPY_WRITE, VKT_HOST_READ);
    vk_texture_unlock();
}

// The memory of shots nobody will ask for.
static void shots_sweep(uint64_t value) {
    for (VkbItem **p = &with_shots, *i; (i = *p);) {
        if (!wanted(i) || (!i->ahead && !follows(i, value))) shots_free(i);
        if (i->shot[0] || i->shot[1]) p = &i->next_shot;
        else *p = i->next_shot;
    }
}

// ---------------------------------------------------------------- draws
static void stamp(VkbItem *i, uint64_t value) {
    if (value > i->written) i->written = value, i->part = vk_exec_part_mark();
}

void vkb_drawn(VkbItem *i, int mirrored) {
    uint64_t value = vk_exec_recording_fence(), frame = frame_now();
    stamp(i, value);
    if (!mirrored) return;
    settings();
    int shared;
    written_since(i, 0, &i->gen, &shared);   // what the CPU wrote up to here is older than the draw
    if (set.exact && shared) {
        if (!i->bytes && !(i->bytes = malloc(i->size))) rt_fatal("vk: out of memory for the bytes of a small texture");
        memcpy(i->bytes, (const void *)(uintptr_t)i->addr, i->size);
    }
    if (frame != i->frame || !i->streak) i->streak = !i->streak || frame != i->frame + 1 ? 1 : i->streak < STREAK ? i->streak + 1 : STREAK;
    i->order = ++draws, i->value = value, i->frame = frame;
    set_ahead(i);
    if (!wanted(i)) return;
    __atomic_store_n(&waiting, 1, __ATOMIC_RELEASE);
    if (set.shots && value > shots_due && follows(i, value)) __atomic_store_n(&shots_due, value, __ATOMIC_RELEASE);
}

void vkb_stored(VkbItem *i) {
    uint64_t value = vk_exec_recording_fence();
    if (i->shot[0] && i->shot[0]->value < value) i->shot[0]->gen = 0;   // a later draw does not make that shot whole again
    stamp(i, value);
}

void vkb_edited(VkbItem *i) {
    if (i->shot[0]) i->shot[0]->old = 1, i->shot[0]->gen = 0;
}

void vkb_gone(VkbItem *i) {
    set_level(i);
    shots_free(i);
    for (VkbItem **p = &with_shots; *p; p = &(*p)->next_shot)
        if (*p == i) { *p = i->next_shot; break; }
    free(i->bytes);
    i->bytes = NULL;
}

// ---------------------------------------------------------------- back
static int by_order(const void *a, const void *b) {
    uint64_t x = (*(VkbItem *const *)a)->order, y = (*(VkbItem *const *)b)->order;
    return (x > y) - (x < y);
}

// The texels of v into their storage, those the CPU has not written over. Which ones is settled before the first goes, for
// each is itself a write that another one's storage may see. They go in the order they were drawn: where two share
// storage the newer stays. Returns how many went, the first of v then.
static int bring_back(VkbItem **v, int n) {
    int k = 0, made = 0;
    for (int j = 0; j < n; j++) {
        if (rewritten(v[j])) set_level(v[j]), perf_count(PERF_CNT_WB_SKIP);
        else v[k++] = v[j];
    }
    if (!k) return 0;
    qsort(v, (size_t)k, sizeof *v, by_order);
    VkbShot **now = calloc((size_t)k, sizeof *now);
    if (!now) rt_fatal("vk: out of memory for a texture write-back");
    // All copies the GPU still has to make go in one batch with one wait: a wait for each took 0.1 ms, and a grass map has
    // nine levels.
    uint64_t done = vk_sync_fence_done();
    for (int j = 0; j < k; j++) {
        if (shot_current(v[j]) && v[j]->shot[0]->value <= done) {
            stat.used++;
            continue;
        }
        stat.unready += (uint64_t)set.shots;
        now[j] = shot_new(v[j]);
        made++;
    }
    if (made) {
        VkCommandBuffer cb = vk_upload_begin();
        vkt_wait(cb, VKT_ANY, VKT_COPY_READ);
        for (int j = 0; j < k; j++)
            if (now[j]) shot_copy(cb, v[j], now[j]);
        vkt_wait(cb, VKT_COPY_WRITE, VKT_HOST_READ);
        vk_upload_end();
        uint64_t t = plat_now_ns();
        vk_upload_flush(1);
        t = plat_now_ns() - t;
        stat.waits++, stat.ns += t;
        if (t > stat.longest) stat.longest = t;
    }
    for (int j = 0; j < k; j++) {
        VkbItem *i = v[j];
        shot_put(i, now[j] ? now[j] : i->shot[0]);
        for (int q = 0; now[j] && q < now[j]->n; q++) vkt_read_free(&now[j]->r[q]);
        free(now[j]);
        set_level(i);
        if (i->value > i->returned) i->returned = i->value;
        if (vk_ahead_g.oneshot) note_returned(i->addr, frame_now());
        perf_count(PERF_CNT_WB);
    }
    free(now);
    return k;
}

static VkbItem **need_list(void) {
    VkbItem **v = malloc((size_t)(count + 1) * sizeof *v);
    if (!v) rt_fatal("vk: out of memory for a texture write-back");
    return v;
}

void vkb_return(uint64_t addr, uint64_t size) {
    settings();
    VkbItem **v = need_list(), *i;
    int n = 0;
    for (int k = first_near(addr); (i = next_over(addr, size, &k));) v[n++] = i;
    bring_back(v, n);
    free(v);
}

// The draw of i belongs to a frame the game was told is done although the GPU has it still (vk_ahead.h): the texels of the
// frame before go into the storage meanwhile, and i stays ahead. Only with nothing in doubt, for the return of the
// draw itself puts everything right a frame later.
static void put_before(VkbItem *i, uint64_t value) {
    VkbShot *z = i->shot[1];
    if (!z || !z->gen || z->n != 1 || z->r[0].form.comp || z->r[0].box.n != 1) return;
    if (z->value > value || z->value > vk_sync_fence_done()) return;
    if (z->frame + 1 != i->frame || !shot_current(i) || i->value > nvn_sync_ahead_guard()) return;
    int k = first_near(i->addr);
    for (VkbItem *o; (o = next_over(i->addr, i->size, &k));)
        if (o != i) return;
    uint32_t now;
    // (also so when z went in before: that was a write)
    if (vk_mem_changed(i->addr, i->size, z->gen, &now) || !shot_put(i, z)) return;
    vk_mem_changed(i->addr, i->size, 0, &i->gen);   // that was no write of the game's
    i->shot[0]->gen = i->gen;
    i->returned = z->value;
    note_returned(i->addr, frame_now());
    stat.grass++;
    perf_count(PERF_CNT_WB);
}

int vkb_waiting(void) { return __atomic_load_n(&waiting, __ATOMIC_ACQUIRE); }

void vkb_return_done(uint64_t value) {
    settings();
    int n = 0, later = 0;
    VkbItem **v = need_list();
    for (int k = 0; k < count; k++) {
        VkbItem *i = list[k];
        if (!wanted(i)) continue;
        if (i->value <= value) v[n++] = i;
        else later = 1, put_before(i, value);
    }
    __atomic_store_n(&waiting, later, __ATOMIC_RELEASE);
    n = bring_back(v, n);
    shots_sweep(value);
    if (vk_ahead_on)
        for (int j = 0; j < n; j++) vk_ahead_small(v[j]->addr, v[j]->value);
    free(v);
}

// The game follows a target it was given lately and can take the one of the frame before. Any other is read once, a photo or
// what lies under a cursor, and must be the one just drawn.
uint64_t vkb_oneshot(uint64_t lo, uint64_t hi) {
    uint64_t v = 0, frame = frame_now();
    settings();
    for (int k = 0; k < count; k++) {
        const VkbItem *i = list[k];
        if (i->value > lo && i->value > v && i->value <= hi && wanted(i) && !returned_lately(i->addr, frame)) v = i->value;
    }
    return v;
}

void vkb_log(void) {
    static int32_t done;
    if (!set.ready || !nvn_sync_ahead_on() || plat_xchg32(&done, 1)) return;
    rt_log("vk: fence write-backs waited for the GPU %llu times, %.1f ms in all, longest %.2f ms (wb_eager %d)", (unsigned long long)stat.waits,
           (double)stat.ns / 1e6, (double)stat.longest / 1e6, set.shots);
    if (set.shots)
        rt_log("vk: wb_eager: %llu copies made ahead of time, %llu taken, %llu write-backs had none ready; grass cut map returned from "
               "the previous frame %llu times", (unsigned long long)stat.shots, (unsigned long long)stat.used,
               (unsigned long long)stat.unready, (unsigned long long)stat.grass);
}
