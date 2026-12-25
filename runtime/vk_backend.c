// The Vulkan back end as the NVN front end sees it (gfx.h GfxBackend): what each call of the game does with the memory
// and texture layers (vk_memory.c, vk_texture.c), the submissions (vk_sync.c), the present thread (vk_presenter.c) and,
// with TOTK_REPLAY_ASYNC, the replay thread (vk_replayq.c). Every entry starts the device on first use.
//
// The order that must hold: a present's blit is on the GPU's queue before anything that comes after it submits, frees
// or writes what the blit reads (vk_present_drain); and with a replay thread, what the game frees or writes takes effect
// after the submissions it made before.
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "gfx.h"
#include "host.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include "vk.h"
#include "vk_color_grade.h"
#include "vk_dlaa.h"
#include "vk_exec.h"
#include "vk_fg.h"
#include "vk_itempick.h"
#include "vk_presenter.h"
#include "vk_prof.h"
#include "vk_replayq.h"
#include "vk_scene.h"
#include "vk_shown.h"

int vk_replay_async(void) {
    static int32_t known = -1;
    int on = __atomic_load_n(&known, __ATOMIC_ACQUIRE);
    if (on >= 0) return on;
    // Off by default. It overlaps the replay with the game's threads, which helps where the game waits for the GPU (a
    // GTX 1650 in the Depths went from 450-686 frames over 50 ms a minute to 10-13, issue #88) and nowhere else that was
    // measured. While it was the default, a GTX 1660 Ti held at 60 fps with the GPU at 26 % moved unevenly (#659), and
    // it adds up to a frame of delay.
    on = cfg_bool("TOTK_REPLAY_ASYNC");
    rt_log("vk: replay %s (TOTK_REPLAY_ASYNC=%d)", on ? "on its own thread, at most one frame behind the game" : "on the submitting thread", on);
    __atomic_store_n(&known, on, __ATOMIC_RELEASE);
    return on;
}

// ---- for the front end (nvn_sync.c, nvn_recording.c)

int gfx_replay_async(void) { return gfx_backend() == &gfx_vulkan_backend && vk_replay_async(); }

// Recordings used by submissions up to this one may be freed.
uint64_t gfx_replayed_submits(void) { return gfx_replay_async() ? rq_submits_done() : nvn_submit_count(); }

// After it, every copy that the submission of value v makes of the game's memory was made.
void gfx_replay_wait_value(uint64_t v) {
    if (gfx_replay_async()) rq_until_value(v);
}

// ---- submissions

static uint64_t submit(const uint64_t *handles, int n) {
    vk_sync_start();
    vk_present_drain();
    vk_texture_new_submit();
    return vk_sync_submit(handles, n);
}

static void *job(size_t bytes, int kind, void (*run)(ReplayJob *)) {
    ReplayJob *j = calloc(1, bytes);
    if (!j) rt_fatal("vk: out of memory (replay queue)");
    j->kind = kind, j->run = run;
    return j;
}

static void signalled(const char *what, uint64_t value, uint64_t promised) {
    if (value != promised)
        rt_fatal("vk: replayed %s signalled %llu, queued as %llu", what, (unsigned long long)value, (unsigned long long)promised);
}

typedef struct { ReplayJob q; uint64_t frame_id; int n; uint64_t handles[]; } SubmitJob;
static void run_submit(ReplayJob *q) {
    SubmitJob *j = (SubmitJob *)q;
    vk_reflex_submit_frame(j->frame_id);   // the frame the game was at, not the one it is at by now
    signalled("submission", submit(j->handles, j->n), q->value);
}

static uint64_t be_submit(const uint64_t *handles, int n) {
    if (!gfx_replay_async()) return submit(handles, n);
    vk_sync_start();
    SubmitJob *j = job(sizeof *j + sizeof *handles * (size_t)n, RQ_SUBMIT, run_submit);
    j->q.number = nvn_submit_count(), j->frame_id = vk_reflex_frame(), j->n = n;
    if (n) memcpy(j->handles, handles, sizeof *handles * (size_t)n);
    return rq_put(&j->q);
}

static void be_finish(void) {
    vk_sync_start();
    rq_drain(RW_FINISH);
    vk_present_drain();
    vk_sync_finish();
}

// ---- presents

// The frame is over for everything that follows a frame, on the thread that replays.
static void end_frame(const tex_t *window, uint64_t frame) {
    static int in_world;
    vk_exec_frame_log(window, frame);
    vk_prof_frame_end(vk_sync_issued(), frame);
    vk_color_alias_begin_frame();
    vk_scene_present();
    vk_itempick_tick();
    vk_dlaa_frame();
    vk_mvsurvey_frame();
    vk_mvprev_frame();
    vk_mem_census(frame);
    // The waits of every 1800 frames, and once when a save is first in the world, so the next line holds play only.
    int entered = !in_world && frame_step_world_us() >= 0;
    if (entered) in_world = 1;
    if (entered || frame % 1800 == 0) vk_waits_log(frame, 0);
    if (vk_dump_armed) vk_dump_present(frame);
    __atomic_store_n(&gfx_counters.validation_errors, (uint64_t)vk_validation_errors_total(), __ATOMIC_RELAXED);
}

// p: what the game's call says about the picture; the rest is found here.
static void present(const tex_t *window, Picture p) {
    p.frame = __atomic_add_fetch(&gfx_counters.frames, 1, __ATOMIC_RELAXED);
    end_frame(window, p.frame);
    const VkTexImage *img = vk_texture_get(window);
    if (!img || !(img->aspect & VK_IMAGE_ASPECT_COLOR_BIT)) {
        static int said;
        if (said++ < 8) rt_log("vk: present of texture %p (format %#x) skipped: no colour image", (const void *)window, window ? window->d.format : 0);
        if (p.value) {   // somebody waits for it
            vk_present_drain();
            signalled("skipped present", vk_sync_submit(NULL, 0), p.value);
        }
        return;
    }
    p.image = img->image, p.format = img->format, p.w = (int)img->width, p.h = (int)img->height;
    vk_hdr_present_source(img, &p.image, &p.format);   // with HDR output the float picture it was made from
    vk_fg_present_swap(&p.image, &p.format);           // TOTK_FG_TEST
    p.generated = vk_fg_present_gen(p.image, &p.generated_format);
    vk_upload_flush(0);   // what vk_texture_get may have uploaded comes before the blit
    vkp_show(&p);
    if (rdoc_active()) vk_present_drain(), rdoc_after_present(p.frame);
}

typedef struct { ReplayJob q; Picture p; int has_window; tex_t window; } PresentJob;
static void run_present(ReplayJob *q) {
    PresentJob *j = (PresentJob *)q;
    j->p.value = q->value;
    present(j->has_window ? &j->window : NULL, j->p);
}

static void be_present(const tex_t *window, const int crop[4], uint64_t slot) {
    static _Thread_local int known;
    if (!known) known = 1, perf_core_thread(PCORE_RENDER);   // the thread that presents is the game's render thread
    vk_dlaa_game_present();
    vk_sync_start();
    int async = gfx_replay_async();
    if (async) rq_frame();
    Picture p = {.slot = slot, .called = kern_now_ns(), .id = vk_reflex_frame(), .step = frame_step_now_s(), .cropped = crop != NULL};
    if (crop) memcpy(p.crop, crop, sizeof p.crop);
    if (!async) {
        perf_present(__atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED) + 1);   // before end_frame starts the counts anew
        present(window, p);
        return;
    }
    static uint64_t frames;   // the game's; the replay may be one behind
    perf_present(++frames);
    if (frames % 1800 == 0) rq_log(frames);
    PresentJob *j = job(sizeof *j, RQ_PRESENT, run_present);
    j->p = p;
    if (window) j->window = *window, j->has_window = 1;   // a copy: the game may be done with the object before the replay is
    rq_put(&j->q);
}

// ---- memory pools

// A pool may be made again where one is still being torn down, or in the same object: the index of pools would hold two
// for one place. Pools the memory layer keeps no record of (vk_pool_init) need no wait.
static int be_pool_init(pool_t *p) {
    vk_sync_start();
    int recorded = p->size && (!(p->flags & NVN_MEMORY_POOL_FLAGS_GPU_NO_ACCESS) || (p->flags & NVN_MEMORY_POOL_FLAGS_PHYSICAL));
    if (recorded && rq_over(RQ_TEARDOWN, (uintptr_t)p->mem, (uintptr_t)p->mem + p->size, p, 0)) rq_drain(RW_INIT_OVER_FINI);
    return vk_pool_init(p);
}

static void run_teardown(ReplayJob *q) {
    vk_present_drain();
    vk_pool_fini_queued(q->pool);
}

// With a replay thread the pool is only marked: it stays for the submissions before, and the game has its storage back
// at once, as after a teardown it waited for. Calls that could reach that storage through the pool's images ask rq_over.
static void be_pool_fini(pool_t *p) {
    vk_sync_start();
    if (!gfx_replay_async()) {
        vk_present_drain();
        vk_pool_fini(p);
        return;
    }
    uint64_t lo, size;
    int physical;
    if (!vk_pool_fini_begin(p, &lo, &size, &physical)) return;   // no record
    ReplayJob *j = job(sizeof *j, RQ_TEARDOWN, run_teardown);
    j->lo = lo, j->hi = lo + size, j->pool = p, j->physical = physical;
    rq_put(j);
}

static int be_pool_map_virtual(pool_t *v, int n, const void *requests) {
    vk_sync_start();
    rq_drain(RW_MAP_VIRTUAL);
    vk_present_drain();
    return vk_pool_map_virtual(v, n, requests);
}

// ---- textures, samplers, programs

static void be_texture_register(int id, const tex_t *t, const view_t *v) { vk_sync_start(); vk_texture_register(id, t, v); }
static void be_sampler_register(int id, const samp_par *s) { vk_sync_start(); vk_sampler_register(id, s); }

typedef struct { ReplayJob q; tex_t t; } ReleaseJob;
static void run_release(ReplayJob *q) {
    vk_present_drain();
    vk_texture_release(&((ReleaseJob *)q)->t);
}

// Queued behind the submissions before it: they still find the texture's own image in its slots, and those after it
// what else lives at its storage, as when each submission is replayed at once.
static void be_texture_release(const tex_t *t) {
    vk_sync_start();
    if (!gfx_replay_async()) {
        vk_present_drain();
        vk_texture_release(t);
    } else if (t && t->mem) {
        ReleaseJob *j = job(sizeof *j, RQ_PLAIN, run_release);
        j->t = *t;
        rq_put(&j->q);
    }
}

static void be_program_release(const prog_t *p) { (void)p; rq_drain(RW_PROGRAM); }   // queued commands may name it

// ---- texels between the game and images

// With a replay thread a read waits for the newest submission recorded so far that writes there, replay and GPU, not
// for the whole queue. Later ones write after the read, as on the console when the GPU has not reached them: the game
// sees their texels only after it waited for their sync, and then they are done.
static void await_writer(int why, uint64_t value) {
    uint64_t t0 = kern_now_ns();
    int wait = value && vk_sync_fence_done() < value;
    if (wait) {
        NVN_BLOCKING();
        vk_sync_fence_wait(value, UINT64_MAX);
    }
    rq_waited(why, wait ? kern_now_ns() - t0 : 0);
}

typedef struct { uint64_t lo, hi; int in_virtual; } Storage;
static Storage storage_of(const tex_t *t) {
    uint64_t lo = (uintptr_t)t->mem;
    return (Storage){lo, lo + (t->L.size ? t->L.size : 1), (t->pool_flags & NVN_MEMORY_POOL_FLAGS_VIRTUAL) != 0};
}

static void be_read_texels(const tex_t *t, const view_t *v, const NVNcopyRegion *r, uint8_t *to, uint64_t row, uint64_t slice) {
    vk_sync_start();
    if (gfx_replay_async()) {
        Storage s = storage_of(t);
        if (rq_over(RQ_TEARDOWN, s.lo, s.hi, NULL, s.in_virtual)) rq_drain(RW_TEXELS_OVER_FINI);   // the image found may be the old pool's
        if (rq_over(RQ_TEXELS, s.lo, s.hi, NULL, 0)) rq_drain(RW_READ_OVER_WRITE);                  // the image lacks that write
        await_writer(RW_READ, vk_texture_last_write(t));
    }
    vk_read_texels(t, v, r, to, row, slice);
}

typedef struct { ReplayJob q; VkTexWrite *w; } TexelsJob;
static void run_texels(ReplayJob *q) {
    vk_present_drain();
    vk_write_texels_queued(((TexelsJob *)q)->w);
}

// With a replay thread the game's memory is written and the texels are staged now; the copy into the image is recorded
// in its turn, between the submissions around it (vk_sync.c submits the uploads recorded before each).
#define STAGED_MOST (256ull << 20)   // bytes staged for copies not made yet
static void be_write_texels(const tex_t *t, const view_t *v, const NVNcopyRegion *r, const uint8_t *from, uint64_t row, uint64_t slice) {
    vk_sync_start();
    if (!gfx_replay_async()) {
        vk_present_drain();
        vk_write_texels(t, v, r, from, row, slice);
        return;
    }
    Storage s = storage_of(t);
    if (rq_staged() > STAGED_MOST) rq_drain(RW_STAGING);
    if (rq_over(RQ_TEARDOWN, s.lo, s.hi, NULL, s.in_virtual)) rq_drain(RW_TEXELS_OVER_FINI);
    uint64_t staged = 0;
    VkTexWrite *w = vk_write_texels_begin(t, v, r, from, row, slice, &staged);
    if (!w) return;   // no image to write
    TexelsJob *j = job(sizeof *j, RQ_TEXELS, run_texels);
    j->w = w, j->q.lo = s.lo, j->q.hi = s.hi, j->q.staged = staged;
    rq_put(&j->q);
}

// ---- the game's memory

static void be_guest_written(uint64_t addr, uint64_t size) { vk_sync_start(); vk_guest_written(addr, size); }

// The CPU is about to read storage that the GPU drew: the texels go there first. An image that a queued teardown drops,
// or that lacks a queued write, would bring old ones: the queue goes before.
static void be_guest_read(uint64_t addr, uint64_t size) {
    if (!vk_texture_cpu_stale(addr, size)) return;
    vk_sync_start();
    if (gfx_replay_async()) {
        if (rq_over(RQ_TEARDOWN, addr, addr + size, NULL, 0)) rq_drain(RW_BACK_OVER_FINI);
        if (rq_over(RQ_TEXELS, addr, addr + size, NULL, 0)) rq_drain(RW_BACK_OVER_WRITE);
        await_writer(RW_GUEST_READ, vk_texture_dirty_fence(addr, size));
    }
    vk_present_drain();
    vk_texture_write_back(addr, size);
}

// The CPU waited for `value`, so its replay is over too. Targets a later submission draws are left alone
// (vk_texture_write_back_small), so the queue need not be empty.
static void be_cpu_synced(uint64_t value) {
    if (!vk_texture_small_dirty()) return;
    vk_sync_start();
    if (rq_any(RQ_TEARDOWN, vk_texture_cpu_stale)) rq_drain(RW_BACK_OVER_FINI);
    if (rq_any(RQ_TEXELS, vk_texture_cpu_stale)) rq_drain(RW_BACK_OVER_WRITE);
    vk_present_drain();
    vk_texture_write_back_small(value);
}

const GfxBackend gfx_vulkan_backend = {
    .name = "vulkan",
    .pool_init = be_pool_init, .pool_fini = be_pool_fini, .pool_map_virtual = be_pool_map_virtual,
    .texture_register = be_texture_register, .sampler_register = be_sampler_register,
    .texture_release = be_texture_release, .program_release = be_program_release,
    .submit = be_submit, .present = be_present, .finish = be_finish,
    .fence_wait = vk_sync_fence_wait, .fence_done = vk_sync_fence_done,
    .read_texels = be_read_texels, .write_texels = be_write_texels,
    .guest_written = be_guest_written, .guest_read = be_guest_read, .cpu_synced = be_cpu_synced,
};

// ---- the end

// The numbers of the run: the game ends through perf.c, probes through vk_backend_shutdown, and one may follow the other.
void gfx_exit_log(void) {
    static int32_t once;
    uint64_t frames = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    vk_fg_exit_log();
    if (!plat_xchg32(&once, 1)) shown_log_run(), rq_log_run(frames);
    vk_texture_eager_log();
    vk_mem_shadow_read_log();
    vk_mem_verify_log();
    vk_waits_log(frames, 0);   // since the last line, then the run
    vk_waits_log(frames, 1);
    vk_ahead_log_final();
    vk_ahead_log_guards();
    vk_counter_log();
    vk_drawplan_check_log();
    vk_usnap_exit_log();
    vk_prof_exit_log();
}

void vk_backend_shutdown(void) {
    rq_drain(RW_FINISH);
    gfx_exit_log();
    vk_present_drain();
    vk_sync_shutdown();
    vk_mem_shutdown();
    vk_shutdown();
}
