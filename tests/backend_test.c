// The Vulkan back end's entries (runtime/vk_backend.c with vk_presenter.c, vk_replayq.c and vk_shown.c) over a model of
// the layers below: a random game makes tens of thousands of calls, and the model checks at every step that things happen
// in the order the game asked for, that nothing touches storage or images another step still needs, and that no call waits
// longer than it must. Arguments: 0, the replay on the caller's thread; 1, on its own; then "old" for a back end that
// keeps the game's window object (it is not overwritten after the call then).
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "gfx.h"
#include "host.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include "vk.h"
#include "vk_dlaa.h"
#include "vk_exec.h"
#include "vk_fg.h"

#define CHECK(c) ((c) ? (void)0 : (printf("backend_test.c:%d: %s (step %d)\n", __LINE__, #c, step), fflush(stdout), _Exit(1)))
#define GET(x) __atomic_load_n(&(x), __ATOMIC_SEQ_CST)
#define SET(x, v) __atomic_store_n(&(x), v, __ATOMIC_SEQ_CST)
#define ADD(x, v) __atomic_add_fetch(&(x), v, __ATOMIC_SEQ_CST)
#define MS UINT64_C(1000000)

static int async, keeps_window, step;
static uint32_t game_thread, effect_thread;
static uint64_t rng = 88172645463325252ull;
static uint64_t rnd(void) { rng ^= rng << 13, rng ^= rng >> 7; return rng ^= rng << 17; }   // the game's thread only
static int slow;   // the replaying thread's steps and the blits take this long, in ns
static void breathe(void) {   // on the replaying thread: now and then a step takes its time
    static uint64_t n;
    if (GET(slow)) plat_sleep_ns((uint64_t)GET(slow));
    if (async && n++ % 7 == 0) plat_sleep_ns(n % 5 * 60000);
}

// ---- the program around it
unsigned rt_trace;
int flight_on, vk_dump_armed;
GfxStats gfx_counters;
static int lines, no_colour, once_lines;
void rt_log(const char *f, ...) {
    char t[4096];
    va_list a;
    va_start(a, f);
    vsnprintf(t, sizeof t, f, a);
    va_end(a);
    ADD(lines, 1);
    if (strstr(t, "no colour image")) ADD(no_colour, 1);
    if (strstr(t, "over the run")) once_lines++;
}
void rt_fatal(const char *f, ...) {
    va_list a;
    va_start(a, f);
    vprintf(f, a);
    printf(" (fatal, step %d)\n", step);
    fflush(stdout);
    _Exit(2);
}
uint64_t kern_now_ns(void) { return plat_now_ns(); }
static _Thread_local int core_away;
int kern_core_away(void) { return core_away ? 0 : (core_away = 1); }
void kern_core_back(int *away) { if (*away) core_away = *away = 0; }
static int ready_knob;
int rt_ab(void) { return 0; }
int rt_knob(const char *n, const char *d) { CHECK(!strcmp(n, "PRESENT_READY") && !strcmp(d, "0")); return ready_knob; }
int cfg_bool(const char *n) { CHECK(!strncmp(n, "TOTK_REPLAY_", 12)); return async; }
const char *cfg_get(const char *n) { (void)n; return NULL; }
static uint64_t submits;
uint64_t nvn_submit_count(void) { return GET(submits); }
const GfxBackend *gfx_backend(void) { return &gfx_vulkan_backend; }
void perf_core_thread(int role) { (void)role; }
void perf_replay_thread(void) { SET(effect_thread, plat_thread_id()); }
uint64_t perf_begin(void) { return 1; }
void perf_end(int kind, uint64_t t0) { CHECK(kind == PERF_DRAIN && t0); }
static double step_now;
double frame_step_now_s(void) { return step_now; }
static int64_t world = -1;
int64_t frame_step_world_us(void) { return GET(world); }

// ---- the GPU: submissions are done a while after they were made, in order
static PlatMutex gm = PLAT_MUTEX_INIT;   // everything of the model
static PlatCond gc = PLAT_COND_INIT;
static uint64_t issued, promised, gpu_at, gpu_ns = 100000, blit_ns = 100000;   // when the last one will be done; how long one takes
static uint64_t done_at[1 << 20];
static int started;
static VkCtx ctx;
VkCtx *vk_ctx(void) { return &ctx; }
void vk_sync_start(void) { SET(started, 1); }
#define STARTED() CHECK(GET(started))
uint64_t vk_sync_issued(void) { return GET(issued); }
uint64_t vk_sync_reserve(void) { return ADD(promised, 1); }
static int drawn(uint64_t v) { CHECK(v <= GET(issued)); return !v || plat_now_ns() >= done_at[v]; }
uint64_t vk_sync_fence_done(void) {
    uint64_t v = GET(issued);
    while (!drawn(v)) v--;
    return v;
}
static uint64_t gpu_submit(uint64_t takes) {   // gm held
    uint64_t now = plat_now_ns(), v = issued + 1;
    CHECK(v < 1 << 20);
    gpu_at = (now > gpu_at ? now : gpu_at) + takes;
    done_at[v] = gpu_at;
    SET(issued, v);
    plat_cond_broadcast(&gc);
    return v;
}
static void await(uint64_t v) {
    plat_mutex_lock(&gm);
    while (issued < v) plat_cond_wait(&gc, &gm);
    plat_mutex_unlock(&gm);
    while (!drawn(v)) plat_yield();
}
static int in_guest_read;
int vk_sync_fence_wait(uint64_t v, uint64_t timeout) {
    CHECK(timeout == UINT64_MAX);
    if (in_guest_read) CHECK(core_away);
    await(v);
    return 1;
}
VKAPI_ATTR VkResult VKAPI_CALL vkWaitSemaphores(VkDevice d, const VkSemaphoreWaitInfo *w, uint64_t timeout) {
    CHECK(d == ctx.device && w->semaphoreCount == 1 && w->pSemaphores == &ctx.timeline && timeout == 1000 * MS);
    await(w->pValues[0]);
    return VK_SUCCESS;
}
uint64_t vk_gpu_last_end_ns(void) { return 0; }

// ---- what the game asked for and has not happened yet, in order
enum { E_SUBMIT, E_PRESENT, E_RELEASE, E_FINI, E_TEXELS };
#define PLACES 8
#define PLACE_BYTES 0x10000u
#define BASE 0x7000000000ull
typedef struct {
    int kind, id, n, skipped, cropped, crop[4], physical, place;
    uint64_t handles[4], value, frame_id, slot, staged, number;
    const void *key;
    double step;
} Want;
#define WANTS 4096
static Want want[WANTS];
static uint64_t wanted, happened;   // the effect thread takes them
static Want *ask(int kind, int id) {
    CHECK(wanted - GET(happened) < WANTS);
    Want *w = &want[wanted % WANTS];
    *w = (Want){.kind = kind, .id = id, .place = -1};
    return w;
}
static void asked(void) { SET(wanted, wanted + 1); }
static const Want *take(int kind) {   // what happens now is what comes next
    CHECK(plat_thread_id() == (async ? GET(effect_thread) : game_thread));
    CHECK(happened < GET(wanted));
    const Want *w = &want[happened % WANTS];
    CHECK(w->kind == kind);
    return w;
}
static uint64_t presents_through;
static void over(void) {
    if (want[happened % WANTS].kind == E_PRESENT) SET(presents_through, presents_through + 1);
    SET(happened, happened + 1);
}
static uint64_t writer_blits;   // pictures that must be on the queue before a write-back
// Something of this kind that has not happened yet over the storage of `place`?
static int waiting(int kind, int place, const void *key, int in_virtual) {
    for (uint64_t i = GET(happened); i < wanted; i++) {
        const Want *w = &want[i % WANTS];
        if (w->kind == kind && (w->place == place || (key && w->key == key) || (in_virtual && w->physical))) return 1;
    }
    return 0;
}

// ---- the present path below the present thread
typedef struct { Want w; uint64_t frame, resolved_value; int generated; } Shown;
static Shown shown[1 << 16];
static uint64_t resolved, blitted, flipped, flips, pairs_out;   // pictures given on, on the queue, shown
static uint64_t flip_ns[1 << 17], blit_value[1 << 16];
static int fg_on, immediate, swaps;
static _Thread_local int blit_open;
static _Thread_local uint64_t present_id, submit_id;
static uint64_t game_frame_id;
uint64_t vk_reflex_frame(void) { return game_frame_id; }
void vk_reflex_present_frame(uint64_t id) { present_id = id; }
void vk_reflex_submit_frame(uint64_t id) { submit_id = id; }
static void no_blit_missing(void) { CHECK(GET(blitted) == GET(resolved)); }   // before anything a blit's image must outlive

#define IMAGE(id) ((VkImage)(uintptr_t)(0x100000 + (id)))
#define GENERATED(n) ((VkImage)(uintptr_t)(0x9000000 + (n)))
static void blit(VkImage src, VkFormat fmt, int w, int h, const int crop[4]) {
    CHECK(blitted < GET(resolved) && !blit_open);
    const Shown *s = &shown[blitted];
    CHECK(src == IMAGE(s->w.id) && fmt == (VkFormat)(s->w.id % 50 + 1) && w == s->w.id + 7 && h == s->w.id + 3);
    CHECK((crop != NULL) == s->w.cropped && (!crop || !memcmp(crop, s->w.crop, sizeof s->w.crop)));
    CHECK(present_id == s->w.frame_id && submit_id == s->w.frame_id);
    blit_open = 1;
    if (GET(slow)) plat_sleep_ns((uint64_t)GET(slow));
}
void vk_present_blit(VkImage src, VkImageLayout layout, VkFormat fmt, int w, int h, const int crop[4]) {
    CHECK(layout == VK_IMAGE_LAYOUT_GENERAL && !shown[blitted].generated);
    blit(src, fmt, w, h, crop);
}
static int pair_refused;   // the window takes no two pictures
int vk_present_blit_pair(VkImage gen, VkFormat gen_fmt, VkImage src, VkFormat fmt, int w, int h, const int crop[4]) {
    CHECK(shown[blitted].generated && gen == GENERATED(shown[blitted].frame) && gen_fmt == VK_FORMAT_R16G16B16A16_SFLOAT);
    blit(src, fmt, w, h, crop);
    return !pair_refused;
}
void vk_present_flip(void) {
    const Shown *s = &shown[flipped];
    CHECK(GET(blitted) > flipped);   // the blit was on the queue
    uint64_t now = plat_now_ns();
    static int second;
    int pair = s->generated && !pair_refused;
    CHECK(second || now >= s->w.slot);
    if (pair) CHECK(drawn(second ? blit_value[flipped] : s->resolved_value));
    if (!pair && ready_knob && immediate) CHECK(drawn(blit_value[flipped]));
    flip_ns[flips] = now;
    pairs_out += pair && second;
    second = pair && !second;
    if (!second) SET(flipped, flipped + 1);
    SET(flips, flips + 1);
}
int vk_present_is_immediate(void) { return immediate; }
void vk_pipeline_autosave(void) {}
void vk_thumbs_frame(uint64_t frame) { CHECK(flight_on && frame == shown[GET(blitted)].frame); }
typedef struct { uint64_t v; void (*fn)(void *); void *arg; } Later;
static Later afters[4096];   // told by all_out
static int after_n;
void vk_completion_add(uint64_t v, void (*fn)(void *), void *arg) { CHECK(rt_trace && after_n < 4096); afters[after_n] = (Later){v, fn, arg}, SET(after_n, after_n + 1); }

// ---- the frame's end
static int ends;
#define END(name) void name(void) { STARTED(), ends++; }
END(vk_color_alias_begin_frame) END(vk_scene_present) END(vk_itempick_tick) END(vk_mvsurvey_frame)
END(vk_mvprev_frame)
static uint64_t perf_frames;
static int dlaa_calls;
void vk_dlaa_game_present(void) { dlaa_calls++; }
void vk_dlaa_frame(void) { ends++; }
void perf_present(uint64_t frame) { CHECK(frame == ++perf_frames); }
void vk_exec_frame_log(const tex_t *t, uint64_t frame) {
    CHECK(async || perf_frames == frame);   // the flight recorder reads the counts this one resets
    CHECK(frame == gfx_counters.frames);
    (void)t;
    ends++;
}
void vk_prof_frame_end(uint64_t fence, uint64_t frame) { CHECK(fence <= GET(issued) && frame == gfx_counters.frames); ends++; }
void vk_mem_census(uint64_t frame) { CHECK(frame == gfx_counters.frames); ends++; }
static int waits_lines, waits_final, dumped;
static uint64_t waits_frame;
void vk_waits_log(uint64_t frame, int final) { waits_frame = frame; if (final) waits_final++; else waits_lines++; }
void vk_dump_present(uint64_t frame) { CHECK(vk_dump_armed && frame == gfx_counters.frames); dumped++; }
long vk_validation_errors_total(void) { return 0; }
static int capture, captured;
int rdoc_active(void) { return capture; }
void rdoc_after_present(uint64_t frame) { CHECK(capture && frame == gfx_counters.frames); no_blit_missing(); captured++; }

static VkTexImage image[256];
static const VkTexImage *window_now;
const VkTexImage *vk_texture_get(const tex_t *t) {
    const Want *w = take(E_PRESENT);
    breathe();
    CHECK(t && t->magic == NVN_TEX_MAGIC && (int)t->serial == w->id);
    image[w->id % 256] = (VkTexImage){.image = IMAGE(w->id), .format = (VkFormat)(w->id % 50 + 1), .width = (uint32_t)w->id + 7,
                                      .height = (uint32_t)w->id + 3,
                                      .aspect = w->skipped == 2 ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT};
    if (w->skipped && !async) over();
    return window_now = w->skipped == 1 ? NULL : &image[w->id % 256];
}
static int hdr_asked;
void vk_hdr_present_source(const VkTexImage *win, VkImage *im, VkFormat *f) { CHECK(win == window_now && *im == win->image && *f == win->format); hdr_asked = 1; }
int vk_fg_present_swap(VkImage *im, VkFormat *f) { CHECK(hdr_asked && *im && *f), hdr_asked = 0, swaps++; return 0; }
int vk_fg_active(void) { return fg_on; }
VkImage vk_fg_present_gen(VkImage p, VkFormat *f) {
    CHECK(p == window_now->image);
    if (!fg_on || gfx_counters.frames % 9 == 4) return VK_NULL_HANDLE;
    *f = VK_FORMAT_R16G16B16A16_SFLOAT;
    return GENERATED(gfx_counters.frames);
}
uint64_t vk_upload_flush(int wait) {   // the last thing before the picture is given on
    const Want *w = take(E_PRESENT);
    CHECK(!wait && !w->skipped && resolved < 1 << 16);
    uint64_t f = gfx_counters.frames;
    shown[resolved] = (Shown){*w, f, issued, fg_on && f % 9 != 4};
    SET(resolved, resolved + 1);
    over();
    return 0;
}

// ---- submissions
static int new_submit;
static uint64_t submits_through;
void vk_texture_new_submit(void) { take(E_SUBMIT), no_blit_missing(), new_submit = 1; }
static uint64_t written[PLACES];
static int stale[PLACES];   // drawn by the GPU, not in the storage yet
uint64_t vk_sync_submit(const uint64_t *h, int n) {
    if (blit_open) {   // the present thread's own value for the blit it just made
        CHECK(!h && !n);
        plat_mutex_lock(&gm);
        uint64_t v = gpu_submit(blit_ns);
        plat_mutex_unlock(&gm);
        blit_open = 0, blit_value[blitted] = v;
        SET(blitted, blitted + 1);
        return v;
    }
    STARTED();
    no_blit_missing();
    const Want *w = take(new_submit ? E_SUBMIT : E_PRESENT);
    breathe();
    plat_mutex_lock(&gm);
    uint64_t v = gpu_submit(gpu_ns);
    if (new_submit) {
        SET(submits_through, w->number);
        CHECK(n == w->n && (!n || !memcmp(h, w->handles, sizeof *h * (size_t)n)));
        if (async) CHECK(submit_id == w->frame_id);
        int place = (int)(w->handles[0] % PLACES);
        if (n) SET(written[place], v), SET(stale[place], 1);
    } else {
        CHECK(w->skipped && async && !n);
    }
    plat_mutex_unlock(&gm);
    new_submit = 0;
    over();
    return v;
}
void vk_sync_finish(void) { STARTED(), no_blit_missing(); CHECK(GET(happened) == wanted); await(GET(issued)); }

// ---- memory and textures
int vk_pool_init(pool_t *p) {
    STARTED();
    int place = (int)(((uintptr_t)p->mem - BASE) / PLACE_BYTES);
    if (!(p->flags & NVN_MEMORY_POOL_FLAGS_GPU_NO_ACCESS)) CHECK(!waiting(E_FINI, place, p, 0));
    return 1;
}
void vk_pool_fini(pool_t *p) { const Want *w = take(E_FINI); CHECK(!async && w->key == p); no_blit_missing(), over(); }
static const Want *begun;
int vk_pool_fini_begin(const pool_t *p, uint64_t *lo, uint64_t *size, int *physical) {
    CHECK(async && begun && begun->key == p);
    if (begun->skipped) return 0;
    *lo = BASE + (uint64_t)begun->place * PLACE_BYTES, *size = PLACE_BYTES, *physical = begun->physical;
    return 1;
}
void vk_pool_fini_queued(const pool_t *p) {
    const Want *w = take(E_FINI);
    CHECK(async && w->key == p);
    no_blit_missing(), breathe(), over();
}
int vk_pool_map_virtual(pool_t *v, int n, const void *r) {
    STARTED();
    CHECK(GET(happened) == wanted && n == 3 && r == &rng && v);
    no_blit_missing();
    return 5;
}
void vk_texture_release(const tex_t *t) {
    const Want *w = take(E_RELEASE);
    CHECK((int)t->serial == w->id && t->magic == NVN_TEX_MAGIC);
    no_blit_missing(), breathe(), over();
}
static int registered;
void vk_texture_register(int id, const tex_t *t, const view_t *v) { STARTED(); CHECK(id == 9 && t && !v); registered++; }
void vk_sampler_register(int id, const samp_par *s) { STARTED(); CHECK(id == 8 && s); registered++; }
void vk_guest_written(uint64_t a, uint64_t n) { STARTED(); CHECK(a == BASE + 5 && n == 6); registered++; }

static int place_of(const tex_t *t) { return (int)(((uintptr_t)t->mem - BASE) / PLACE_BYTES); }
static int is_virtual(const tex_t *t) { return (t->pool_flags & NVN_MEMORY_POOL_FLAGS_VIRTUAL) != 0; }
#define NOT_ASKED (~0ull)
static uint64_t writer;   // what the caller must have waited for
uint64_t vk_texture_last_write(const tex_t *t) { return writer = GET(written[place_of(t)]); }
void vk_read_texels(const tex_t *t, const view_t *v, const NVNcopyRegion *r, uint8_t *to, uint64_t row, uint64_t slice) {
    STARTED();
    CHECK(v == (void *)11 && r == (void *)12 && to == (void *)13 && row == 14 && slice == 15);
    CHECK(!waiting(E_FINI, place_of(t), NULL, is_virtual(t)) && !waiting(E_TEXELS, place_of(t), NULL, 0));
    if (async) CHECK(writer != NOT_ASKED && drawn(writer));
}
struct VkTexWrite { int id; };
static uint64_t staged_waiting(void) {
    uint64_t s = 0;
    for (uint64_t i = GET(happened); i < wanted; i++) if (want[i % WANTS].kind == E_TEXELS) s += want[i % WANTS].staged;
    return s;
}
VkTexWrite *vk_write_texels_begin(const tex_t *t, const view_t *v, const NVNcopyRegion *r, const uint8_t *from, uint64_t row,
                                  uint64_t slice, uint64_t *staged) {
    CHECK(async && begun && v == (void *)11 && r == (void *)12 && from == (void *)13 && row == 14 && slice == 15);
    CHECK(!waiting(E_FINI, place_of(t), NULL, is_virtual(t)) && staged_waiting() <= (256u << 20) + (begun->skipped ? 0 : begun->staged));
    if (begun->skipped) return NULL;
    VkTexWrite *w = malloc(sizeof *w);
    w->id = begun->id, *staged = begun->staged;
    return w;
}
void vk_write_texels_queued(VkTexWrite *x) { const Want *w = take(E_TEXELS); CHECK(x->id == w->id); no_blit_missing(), breathe(), free(x), over(); }
void vk_write_texels(const tex_t *t, const view_t *v, const NVNcopyRegion *r, const uint8_t *from, uint64_t row, uint64_t slice) {
    const Want *w = take(E_TEXELS);
    CHECK(!async && (int)t->serial == w->id && v == (void *)11 && r == (void *)12 && from == (void *)13 && row == 14 && slice == 15);
    no_blit_missing(), over();
}
// The write-back: the CPU's side of what the GPU drew.
static int over_place(uint64_t a, uint64_t n, int p) { uint64_t lo = BASE + (uint64_t)p * PLACE_BYTES; return a < lo + PLACE_BYTES && lo < a + n; }
int vk_texture_cpu_stale(uint64_t a, uint64_t n) {
    for (int p = 0; p < PLACES; p++) if (over_place(a, n, p) && GET(stale[p])) return 1;
    return 0;
}
int vk_texture_small_dirty(void) { return vk_texture_cpu_stale(BASE, PLACES * PLACE_BYTES); }
uint64_t vk_texture_dirty_fence(uint64_t a, uint64_t n) {
    uint64_t v = 0;
    for (int p = 0; p < PLACES; p++) if (over_place(a, n, p) && GET(written[p]) > v) v = GET(written[p]);
    return writer = v;
}
static int backs, small_backs;
void vk_texture_write_back(uint64_t a, uint64_t n) {
    STARTED();
    if (async) CHECK(writer != NOT_ASKED && drawn(writer));
    CHECK(GET(blitted) >= writer_blits);
    for (int p = 0; p < PLACES; p++) if (over_place(a, n, p)) CHECK(!waiting(E_FINI, p, NULL, 0) && !waiting(E_TEXELS, p, NULL, 0)), SET(stale[p], 0);
    backs++;
}
static uint64_t synced;
void vk_texture_write_back_small(uint64_t v) {
    STARTED();
    CHECK(v == synced && GET(blitted) >= writer_blits);
    for (int p = 0; p < PLACES; p++)
        if (GET(stale[p]) && GET(written[p]) <= v) CHECK(!waiting(E_FINI, p, NULL, 0) && !waiting(E_TEXELS, p, NULL, 0)), SET(stale[p], 0);
    small_backs++;
}

// ---- the end
static int ended;
#define LAST(name) void name(void) { ended++; }
LAST(vk_fg_exit_log) LAST(vk_texture_eager_log) LAST(vk_mem_shadow_read_log) LAST(vk_mem_verify_log) LAST(vk_ahead_log_final)
LAST(vk_ahead_log_guards) LAST(vk_counter_log) LAST(vk_usnap_exit_log) LAST(vk_prof_exit_log)
static int downs;
void vk_sync_shutdown(void) { CHECK(downs++ == 0 && ended == 9 && GET(happened) == wanted); no_blit_missing(); }
void vk_mem_shutdown(void) { CHECK(downs++ == 1); }
void vk_shutdown(void) { CHECK(downs++ == 2); }
// asked by older back ends only
uint64_t vk_mem_dying_resolves(void);
uint64_t vk_mem_dying_resolves(void) { return 0; }
size_t vk_texture_texel_span(const tex_t *t, const view_t *v, const NVNcopyRegion *r, uint64_t row, uint64_t img);
size_t vk_texture_texel_span(const tex_t *t, const view_t *v, const NVNcopyRegion *r, uint64_t row, uint64_t img) {
    (void)t, (void)v, (void)r, (void)row, (void)img;
    return 0;
}

// ---- the game
#define B gfx_vulkan_backend
static pool_t pool[PLACES];   // pool k is at place k, or at another after it was made anew
static int alive[PLACES], next_id = 1;
static uint64_t last_value, presents_called;

static tex_t texture(int place, int id) {
    return (tex_t){.magic = NVN_TEX_MAGIC, .mem = (uint8_t *)(uintptr_t)(BASE + (uint64_t)place * PLACE_BYTES), .L.size = rnd() % 9 ? PLACE_BYTES : 0,
                   .serial = (uint64_t)id, .pool_flags = rnd() % 3 ? 0 : NVN_MEMORY_POOL_FLAGS_VIRTUAL};
}
static void happened_now(void) { if (!async) CHECK(happened == wanted); }

static void game_submit(void) {
    Want *w = ask(E_SUBMIT, next_id++);
    uint64_t h[4] = {rnd(), rnd(), rnd(), rnd()};
    w->n = (int)(rnd() % 5), w->frame_id = game_frame_id;
    memcpy(w->handles, h, sizeof h);
    w->number = ADD(submits, 1);
    asked();
    uint64_t v = B.submit(h, w->n);
    memset(h, 0x5a, sizeof h);
    // The value is the one it signals: the next in the order of the queue.
    if (async) CHECK(v == GET(promised) && v > last_value);
    else CHECK(v <= GET(issued) && v > last_value);
    last_value = v;
    happened_now();
}
static void game_present(uint64_t slot, int skipped) {
    static tex_t windows[64];
    Want *w = ask(E_PRESENT, next_id++);
    tex_t *t = &windows[w->id % 64];
    int crop[4] = {(int)(rnd() % 100), (int)(rnd() % 100), (int)(rnd() % 100), (int)(rnd() % 100)};
    *t = texture(0, w->id);
    w->cropped = rnd() % 2, w->frame_id = ++game_frame_id, w->slot = slot, w->skipped = skipped;
    memcpy(w->crop, crop, sizeof crop);
    step_now = (double)(rnd() % 100) / 1000;
    asked();
    // At most one frame ahead: once this one is put, the one before it is through.
    B.present(t, w->cropped ? crop : NULL, slot);
    presents_called++;
    CHECK(GET(presents_through) + 1 >= presents_called && dlaa_calls == (int)presents_called && perf_frames == presents_called);
    if (!keeps_window) memset(t, 0x5a, sizeof *t);
    memset(crop, 0x5a, sizeof crop);
    happened_now();
}
static void game_fini(int k) {
    Want *w = ask(E_FINI, next_id++);
    w->key = &pool[k], w->place = (int)(((uintptr_t)pool[k].mem - BASE) / PLACE_BYTES), w->physical = (pool[k].flags & NVN_MEMORY_POOL_FLAGS_PHYSICAL) != 0;
    w->skipped = async && rnd() % 8 == 0;
    begun = w;
    if (!w->skipped) asked();
    B.pool_fini(&pool[k]);
    begun = NULL, alive[k] = 0;
    memset(&pool[k], 0x5a, sizeof pool[k]);
    happened_now();
}
static void game_init(int k) {
    const uint32_t kinds[] = {0, NVN_MEMORY_POOL_FLAGS_PHYSICAL, NVN_MEMORY_POOL_FLAGS_VIRTUAL, NVN_MEMORY_POOL_FLAGS_GPU_NO_ACCESS};
    int place = rnd() % 3 ? k : (int)(rnd() % PLACES);
    for (int i = 0; i < PLACES; i++) if (i != k && alive[i] && (uintptr_t)pool[i].mem == BASE + (uint64_t)place * PLACE_BYTES) return;
    pool[k] = (pool_t){.magic = NVN_POOL_MAGIC, .flags = kinds[rnd() % 4], .size = PLACE_BYTES,
                       .mem = (uint8_t *)(uintptr_t)(BASE + (uint64_t)place * PLACE_BYTES)};
    CHECK(B.pool_init(&pool[k]) == 1);
    alive[k] = 1;
}
static void game_write(int place, uint64_t staged) {
    Want *w = ask(E_TEXELS, next_id++);
    tex_t t = texture(place, w->id);
    t.L.size = PLACE_BYTES;
    w->place = place, w->staged = staged, w->skipped = async && rnd() % 10 == 0;
    begun = w;
    if (!w->skipped) asked();
    B.write_texels(&t, (void *)11, (void *)12, (void *)13, 14, 15);
    begun = NULL;
    memset(&t, 0x5a, sizeof t);
    happened_now();
}
// Pictures the present thread has for sure: with a replay thread the last one may be on its way to it.
static uint64_t given_on(void) { uint64_t n = GET(resolved); return n && async ? n - 1 : n; }
static void one_step(void) {
    int k = (int)(rnd() % PLACES);
    uint64_t t0 = plat_now_ns();
    writer = NOT_ASKED;
    if (!async) SET(started, 0);   // every entry starts the device if need be
    switch (rnd() % 22) {
    case 0: case 1: case 2: case 3: case 4: game_submit(); break;
    case 5: case 6: case 7: game_present(rnd() % 3 ? t0 + rnd() % 400000 : 0, rnd() % 12 ? 0 : 1 + (int)(rnd() % 2)); break;
    case 8: case 9: case 10: {
        tex_t t = texture(k, next_id);
        if (rnd() % 9 == 0) t.mem = NULL;
        if (t.mem || !async) ask(E_RELEASE, next_id++), asked();
        B.texture_release(&t);
        memset(&t, 0x5a, sizeof t);
        happened_now();
        break;
    }
    case 11: case 12: if (alive[k]) game_fini(k); else game_init(k); break;
    case 13: case 14: if (!alive[k]) game_init(k); game_write((int)(rnd() % PLACES), rnd() % 4 ? 4096 : 100 << 20); break;
    case 15: case 16: {
        tex_t t = texture(k, 1);
        B.read_texels(&t, (void *)11, (void *)12, (void *)13, 14, 15);
        break;
    }
    case 17: case 18: {
        uint64_t a = BASE + rnd() % (PLACES * PLACE_BYTES - 1), n = 1 + rnd() % (rnd() % 2 ? 64 : 2 * PLACE_BYTES);
        int back = backs, need = vk_texture_cpu_stale(a, n);
        in_guest_read = 1;
        writer_blits = given_on();
        B.guest_read(a, n);
        in_guest_read = 0;
        CHECK(core_away == 0 && (!need || backs == back + 1));
        break;
    }
    case 19:
        if (!last_value) break;
        synced = last_value;
        writer_blits = given_on();
        if (async) gfx_replay_wait_value(synced), CHECK(GET(issued) >= synced);
        await(synced);
        B.cpu_synced(synced);
        break;
    case 20:
        if (rnd() % 4) break;
        if (rnd() % 2) CHECK(B.pool_map_virtual(&pool[0], 3, &rng) == 5);
        else B.program_release(NULL), CHECK(GET(happened) == wanted);
        break;
    default:
        if (rnd() % 8 == 0) B.finish(), CHECK(gfx_replayed_submits() == submits);
        if (rnd() % 8 == 0) {
            tex_t t = {0};
            samp_par s = {0};
            B.texture_register(9, &t, NULL);
            if (!async) SET(started, 0);
            B.sampler_register(8, &s);
            if (!async) SET(started, 0);
            B.guest_written(BASE + 5, 6);
        }
        if (async) { uint64_t v = gfx_replayed_submits(); CHECK(gfx_replay_async() && v <= GET(submits_through)); }
        else CHECK(!gfx_replay_async() && gfx_replayed_submits() == submits);
        break;
    }
}

static void all_out(void) {   // every picture was shown
    B.finish();
    CHECK(GET(blitted) == GET(resolved));
    while (GET(flipped) < GET(blitted)) plat_yield();
    for (int i = 0; i < GET(after_n); i++) await(afters[i].v), afters[i].fn(afters[i].arg);
    after_n = 0;
}

// ---- times
static int by_size(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return (x > y) - (x < y); }
static double middle(double *v, int n) { qsort(v, (size_t)n, sizeof *v, by_size); return v[n / 2]; }

// A picture is shown at its slot, a late one does not push the next back, and nobody waits for a slot but the picture.
// 0: not in time.
static int slots_once(void) {
    all_out();
    double off[40], took[40];
    uint64_t first = GET(flips), at = plat_now_ns() + 10 * MS, slot[40];
    for (int i = 0; i < 40; i++) {
        slot[i] = at += 6 * MS;
        while (plat_now_ns() + 5 * MS < at) plat_yield();   // the one before is out
        game_present(at, 0);
        uint64_t t0 = plat_now_ns();
        game_submit();   // waits for the blit only
        if (async) B.program_release(NULL);
        took[i] = (double)(plat_now_ns() - t0) / 1e6;
        if (i == 20) plat_sleep_ns(20 * MS);   // the next frames are late
    }
    all_out();
    for (int i = 0; i < 40; i++) off[i] = (double)(int64_t)(flip_ns[first + (uint64_t)i] - slot[i]) / 1e6;
    CHECK(off[39] >= 0);                    // never early
    return off[39] < 5 && middle(off, 40) < 0.7 && middle(took, 40) < 3;       // the last one is on time again
}
// Real time, and other programs may have the processor: one try of several has to be in time.
static void slots(void) {
    int tries = 0;
    while (!slots_once()) CHECK(++tries < 6);
}
// A drain waits for the pictures before it only, while another thread keeps the present thread busy.
static int presenting;
static void keep_presenting(void *arg) {
    (void)arg;
    game_thread = plat_thread_id();
    for (int i = 0; i < 150; i++) game_present(0, 0);
    SET(presenting, 0);
}
static int drains_once(void) {
    all_out();
    uint32_t me = game_thread;
    SET(presenting, 1), SET(slow, 300000);
    CHECK(plat_thread_spawn(keep_presenting, NULL, "movie", 0));
    int came_back = 0;   // while pictures kept coming
    uint64_t last = 0;
    while (GET(presenting)) {
        uint64_t r = GET(resolved);
        vk_present_drain();
        CHECK(GET(blitted) + 1 >= r);   // (counted here a moment before it is given on)
        if (GET(blitted) != last) last = GET(blitted), came_back += GET(presenting);
    }
    game_thread = me, slow = 0;
    return came_back > 50;
}
static void drains(void) {               // real time again
    int tries = 0;
    while (!drains_once()) CHECK(++tries < 6);
}
static int pairs_in_time(void) {        // half a frame between the two of a pair, a whole one between pairs
    all_out();
    double gap[60], half[60];
    int n = 0;
    uint64_t from = GET(flips), at = plat_now_ns() + 5 * MS, was = pairs_out, frame0 = gfx_counters.frames;
    for (int i = 0; i < 50; i++) game_submit(), game_present(at += 8 * MS, 0);
    all_out();
    CHECK(gfx_frame_gen_live() == (gfx_counters.frames % 9 != 4));
    uint64_t f = from, before = 0;
    for (int i = 0; i < 50; i++) {
        int pair = (frame0 + 1 + (uint64_t)i) % 9 != 4;
        if (pair && before && i > 12) half[n] = (double)(flip_ns[f + 1] - flip_ns[f]) / 1e6, gap[n++] = (double)(flip_ns[f] - before) / 1e6;
        before = pair ? flip_ns[f] : 0;
        f += 1 + (uint64_t)pair;
    }
    CHECK(f == GET(flips) && pairs_out - was > 40 && n > 20);
    return fabs(middle(half, n) - 4) < 0.7 && fabs(middle(gap, n) - 8) < 0.7;
}
static void pairs(void) {
    int tries = 0;
    uint64_t was;
    fg_on = 1, gpu_ns = 300000, SET(world, 1000000);
    while (!pairs_in_time()) CHECK(++tries < 6);
    gpu_ns = 4 * MS;   // the pair waits for it
    for (int i = 0; i < 10; i++) game_submit(), game_present(0, 0);
    all_out(), gpu_ns = 100000, blit_ns = 5 * MS;
    for (int i = 0; i < 10; i++) game_submit(), game_present(0, 0);
    all_out(), was = pairs_out, blit_ns = 100000;
    pair_refused = 1;   // then the game's frame goes out alone
    for (int i = 0; i < 12; i++) game_present(0, 0);
    all_out();
    CHECK(pairs_out == was);
    pair_refused = 0, fg_on = 0, gpu_ns = 100000;
}

int main(int argc, char **argv) {
    async = argc > 1 && atoi(argv[1]), ready_knob = argc > 2 && atoi(argv[2]);
    keeps_window = argc > 3 && !strcmp(argv[3], "old");
    game_thread = plat_thread_id();
    ctx.device = (VkDevice)0x77, ctx.timeline = (VkSemaphore)0x78;
    immediate = 1;
    for (int k = 0; k < PLACES; k++) step = -1, game_init(k);
    for (step = 0; step < 30000; step++) one_step();
    all_out();
    CHECK(registered > 100 && backs > 100 && small_backs > 100 && no_colour == 8 && swaps == (int)resolved && resolved > 2000);
    CHECK(ends == 9 * (int)gfx_counters.frames && waits_lines == (int)(gfx_counters.frames / 1800));
    // One more line when a save is in the world, and none for that later.
    int had = waits_lines;
    while (gfx_counters.frames % 1800 > 1700) game_present(0, 0), all_out(), had = waits_lines;
    SET(world, 5);
    game_present(0, 0), game_present(0, 0), all_out();
    CHECK(waits_lines == had + 1);
    vk_dump_armed = 1, capture = 1, flight_on = 1;
    game_present(0, 0), all_out();
    CHECK(dumped == 1 && captured == 1);
    vk_dump_armed = capture = flight_on = 0;
    SET(slow, 3000000);   // more staged than may wait
    for (int i = 0; i < 9; i++) game_write(i % PLACES, 100 << 20);
    all_out(), slow = 0;
    slots();
    drains();
    all_out();
    had = lines, rt_trace = RT_TRACE_PRESENT;   // a line for each frame
    for (int i = 0; i < 50; i++) game_present(0, 0);
    all_out(), rt_trace = 0;
    CHECK(lines - had >= 47 && lines - had <= 100);
    pairs();
    all_out();
    CHECK(!once_lines);
    game_submit(), game_present(0, 0);   // still on their way
    vk_backend_shutdown();
    CHECK(downs == 3 && waits_final == 1 && waits_frame == gfx_counters.frames && once_lines == 1 + async);
    gfx_exit_log();
    CHECK(once_lines == 1 + async);
    printf("%s: %llu calls that wait their turn, %llu pictures, %llu pairs\n", async ? "replay thread" : "no replay thread",
           (unsigned long long)happened, (unsigned long long)resolved, (unsigned long long)pairs_out);
    return 0;
}
