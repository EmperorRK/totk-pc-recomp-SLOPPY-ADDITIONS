// Submitting work and waiting for it: syncs, the queue's submit and finish, and two places where the wait differs from
// the console's: the frame wait that may run one frame late, and a guard for one uniform buffer of 1.2.1.
//
// A fence value stands for "everything submitted up to here". The back end numbers its submissions with them and says
// how far the GPU has come (gfx.h GfxBackend fence_done). An NVN sync only remembers the value to wait for.
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "nvn_call.h"
#include "platform/platform.h"
#include "vk_ahead.h"

#define SYNC_MAGIC MAGIC('S', 'Y', 'N', 'C')

static uint64_t newest_fence;
uint64_t nvn_fence_last(void) { return __atomic_load_n(&newest_fence, __ATOMIC_ACQUIRE); }
static void raise_to(uint64_t *v, uint64_t to) {   // several threads may raise it: the largest stays
    uint64_t now = __atomic_load_n(v, __ATOMIC_RELAXED);
    while (now < to && !__atomic_compare_exchange_n(v, &now, to, 1, __ATOMIC_RELEASE, __ATOMIC_RELAXED)) {}
}

// ---- syncs
NVN_PROC(nvnSyncInitialize) {
    *ARG_OBJ(sync_t) = (sync_t){.magic = SYNC_MAGIC};
    ret_x(c, 1);
}
NVN_PROC(nvnSyncFinalize) { ARG_OBJ(sync_t)->magic = 0; }
// The value goes in before the mark that there is one: another thread may be about to wait.
static void fence_sync(sync_t *s, uint64_t fence) {
    __atomic_store_n(&s->fence, fence, __ATOMIC_RELAXED);
    __atomic_store_n(&s->fenced, 1, __ATOMIC_RELEASE);
}
void nvn_sync_fence(sync_t *s, uint64_t fence) {
    if (s && s->magic == SYNC_MAGIC) fence_sync(s, fence);   // it may be gone since its command was recorded
}
// void nvnQueueFenceSync(NVNqueue *queue, NVNsync *sync, NVNsyncCondition condition, int flags)
NVN_PROC(nvnQueueFenceSync) { fence_sync(arg_p(c, 1), nvn_fence_last()); }

// ---- one more frame in flight (TOTK_SYNC_AHEAD)
// Once a frame the game waits for the GPU to finish the frame it presented last. On the console that frame is long
// done by then. Here it may still be on its way through the replay and the GPU for about 11 ms, and this one wait then
// sets the frame rate. With the switch on it waits for the frame before that one instead.
//
// The game goes on to overwrite memory the GPU still needs, and to read results the GPU has not written yet. So that it
// notices neither, the wait still lasts until the replay has handed the frame over, by which time every copy the replay
// makes of the game's memory exists. What the GPU reads later than that is the back end's to protect: with shadow
// storage through the guard value below, in place with the measures of vk_ahead.c. Results come a frame late, except
// those vk_ahead_oneshot knows the game reads at once; for them the wait lasts as long as they need.
//
// "check" leaves the wait as it is and lets the back end count what the late wait would have run into.
enum { LATE_OFF, LATE_ON, LATE_CHECK };
static uint64_t shown[2];    // the newest fence value at the last present and at the one before
static uint64_t told_done;   // the newest value the game took for done before it was

// Where the wait returns to, in each version the port knows. It is the wait on the per-frame sync; the function has
// another nvnSyncWait, for one object. 0: unknown, and the switch has no effect.
static uint64_t frame_wait_lr(void) {
    switch (rt_game_version) {
    case 110: return 0x7000b39aa4ull;
    case 121: return 0x7000b23dfcull;
    case 143: return 0x70002db99cull;
    default: return 0;
    }
}

static int late_setting(void) {
    const char *v = cfg_value("TOTK_SYNC_AHEAD");
    int want = !strcmp(v, "0") ? LATE_OFF : !strcmp(v, "check") ? LATE_CHECK : LATE_ON;
    if (want == LATE_ON && !vk_mem_shadow_on() && !vk_mem_mirror_on()) {
        // With memory = import the GPU reads vertices and storage buffers straight from the game's memory, and the game
        // was seen to rewrite about 10 KiB of those in the frame after the wait.
        rt_log("nvn: TOTK_SYNC_AHEAD needs shadow storage or copies of the pools in video memory; the game waits for the "
               "GPU as before");
        want = LATE_OFF;
    }
    if (want && !frame_wait_lr()) {
        rt_log("nvn: TOTK_SYNC_AHEAD: the frame wait of this game version is not known; it stays as it is");
        want = LATE_OFF;
    }
    // Patch set qstamp takes out the game's own check of how old a depth query is, which a late wait would trip. It is
    // switched by the same setting, so it goes back when the setting could not be met.
    if (want != LATE_ON) rt_patch_switch(rt_patch_set("qstamp"), 0);
    else rt_log("nvn: TOTK_SYNC_AHEAD: the game's frame wait runs one frame late (%s)",
                vk_mem_shadow_on() ? "shadow storage" : "in place, with the back end's guards");
    return want;
}
static int late_mode(void) {   // asked first at a present or a wait, when the back end is up and knows its storage
    static int mode = -1;
    if (mode < 0) mode = late_setting();
    return mode;
}
int nvn_sync_ahead_on(void) { return late_mode() == LATE_ON; }
uint64_t nvn_sync_ahead_guard(void) { return __atomic_load_n(&told_done, __ATOMIC_ACQUIRE); }
void nvn_sync_ahead_present(void) {
    if (late_mode() == LATE_OFF) return;
    __atomic_store_n(&shown[1], shown[0], __ATOMIC_RELEASE);
    __atomic_store_n(&shown[0], nvn_fence_last(), __ATOMIC_RELEASE);
}

// The value a late wait for `asked` lasts for: the frame before, when asked belongs to the frame presented last.
static uint64_t late_value(uint64_t asked, int mode) {
    uint64_t last = __atomic_load_n(&shown[0], __ATOMIC_ACQUIRE), before = __atomic_load_n(&shown[1], __ATOMIC_ACQUIRE);
    if (asked > last || asked <= before) return asked;
    uint64_t early = mode == LATE_ON ? vk_ahead_oneshot(before, asked) : 0;
    return early > before ? early : before;
}

// ---- added delays (TOTK_INJ_REPLAY, TOTK_INJ_GUEST)
// To find out whether the replay or the game's own thread limits the frame rate, one of them gets TOTK_INJECT_US of
// useless work per frame: the replay at its first submission after a present, the game right after its frame wait. The
// frame time grows by as much only in the chain that limits it. "ab" does so in the B blocks of an A/B run.
typedef struct { const char *knob; int mode; uint32_t due; uint64_t spun, told; } Delay;
static Delay in_replay = {.knob = "INJ_REPLAY"}, in_game = {.knob = "INJ_GUEST"};
static uint64_t delay_ns;
static int delays_read;
static void read_delays(void) {
    const char *v = cfg_get("TOTK_INJECT_US");
    int us = v ? atoi(v) : 1000;
    delay_ns = us > 0 ? (uint64_t)us * 1000 : 0;
    in_replay.mode = rt_knob(in_replay.knob, "0");
    in_game.mode = rt_knob(in_game.knob, "0");
    if (in_replay.mode || in_game.mode)
        rt_log("inject: %d us of work per frame: replay mode %d, game mode %d", us, in_replay.mode, in_game.mode);
    __atomic_store_n(&delays_read, 1, __ATOMIC_RELEASE);
}
static void delay(Delay *d) {
    if (!__atomic_load_n(&delays_read, __ATOMIC_ACQUIRE) || !d->mode) return;
    if (!__atomic_exchange_n(&d->due, 0, __ATOMIC_ACQ_REL) || !RT_KNOB_ON(d->mode)) return;
    __atomic_fetch_add(&d->spun, 1, __ATOMIC_RELAXED);
    for (uint64_t end = kern_now_ns() + delay_ns; kern_now_ns() < end;) plat_pause();
}
void nvn_inject_replay(void) { delay(&in_replay); }
void nvn_inject_present(void) {
    static unsigned presents;
    if (!delays_read) read_delays();
    if (!in_replay.mode && !in_game.mode) return;
    __atomic_store_n(&in_replay.due, 1, __ATOMIC_RELEASE);
    if (++presents % 60) return;
    rt_log("inject: last 60 presents: replay spins %llu, guest spins %llu (B blocks %d)",
           (unsigned long long)(in_replay.spun - in_replay.told), (unsigned long long)(in_game.spun - in_game.told), rt_ab());
    in_replay.told = in_replay.spun;
    in_game.told = in_game.spun;
}

// NVNsyncWaitResult nvnSyncWait(const NVNsync *sync, uint64_t timeout_ns)
NVN_PROC(nvnSyncWait) {
    const sync_t *s = ARG_OBJ(sync_t);
    if (!__atomic_load_n(&s->fenced, __ATOMIC_ACQUIRE)) { ret_x(c, NVN_SYNC_WAIT_RESULT_TIMEOUT_EXPIRED); return; }   // nothing will ever signal it
    uint64_t timeout = arg_x(c, 1), asked = __atomic_load_n(&s->fence, __ATOMIC_RELAXED);
    const GfxBackend *gpu = gfx_backend();
    int frame_wait = timeout && c->x[30] == frame_wait_lr();   // without a timeout the game only asks
    int mode = frame_wait ? late_mode() : LATE_OFF;
    int watched = mode && vk_ahead_on;   // vk_ahead.c counts, in check mode or beside the late wait
    int behind = gpu->fence_done() < asked;
    if (watched) vk_ahead_frame_entry();
    // A check run asks for every frame: what the game writes does not depend on how fast this PC is.
    uint64_t late = mode == LATE_CHECK || (mode == LATE_ON && behind) ? late_value(asked, mode) : asked;
    uint64_t want = mode == LATE_ON ? late : asked;
    if (want != asked) {
        {
            NVN_BLOCKING();
            gfx_replay_wait_value(asked);
        }
        raise_to(&told_done, asked);
        vk_mem_shadow_fence();   // copies that began under the old guard value end before the game writes again
    }
    int result = NVN_SYNC_WAIT_RESULT_ALREADY_SIGNALED;
    if (gpu->fence_done() < want) {
        NVN_BLOCKING();
        result = gpu->fence_wait(want, timeout) ? NVN_SYNC_WAIT_RESULT_CONDITION_SATISFIED
                                                : NVN_SYNC_WAIT_RESULT_TIMEOUT_EXPIRED;
    }
    int done = result != NVN_SYNC_WAIT_RESULT_TIMEOUT_EXPIRED;
    if (watched) vk_ahead_frame_lag(asked, late, behind);
    if (done) gpu->cpu_synced(want == asked ? asked : gpu->fence_done());
    if (watched) vk_ahead_frame_done(done);
    if (mode == LATE_ON) vk_counter_frame();
    if (frame_wait) {
        in_game.due = 1;
        delay(&in_game);
    }
    ret_x(c, (uint64_t)result);
}

// ---- submits
// The console's GPU starts on a submission within microseconds. Here the replay comes first, and the GPU reads uniform
// buffers 15 to 30 ms after the submit. 1.2.1 has one producer that counts on the console's speed: f_70008c6460 rewrites
// the per-object uniform blocks of the frame just submitted 14 to 23 ms later, without a fence, and objects were drawn
// with other objects' matrices. It is held back until the submissions made so far are done (TOTK_LOD_GUARD).
//
// Each submission takes a number when it starts and leaves its fence value under it when the back end has it.
enum { NOTES = 64 };
static struct { uint64_t number, fence; } notes[NOTES];
static uint64_t started;

// void nvnQueueSubmitCommands(NVNqueue *queue, int count, const NVNcommandHandle *handles)
NVN_PROC(nvnQueueSubmitCommands) {
    int n = ARG_I(1);
    const uint64_t *handles = arg_p(c, 2);
    if (n < 0 || (n && !handles)) rt_fatal("nvn: QueueSubmitCommands with %d handles at %p", n, (const void *)handles);
    NVN_BLOCKING();
    ARG_OBJ(queue_t)->submits++;
    uint64_t number = __atomic_add_fetch(&started, 1, __ATOMIC_SEQ_CST), fence;
    if (!gfx_replay_async()) {
        nvn_submit_prepare(handles, n);          // replayed here, before submit returns
        fence = gfx_backend()->submit(handles, n);
    } else {
        // The replay thread takes them in the order they were prepared in, so both happen under one lock.
        static PlatMutex order = PLAT_MUTEX_INIT;
        uint64_t few[32], *replay = n > 32 ? malloc(sizeof *replay * (size_t)n) : few;
        if (!replay) rt_fatal("nvn: out of memory (submit of %d handles)", n);
        plat_mutex_lock(&order);
        nvn_submit_prepare_async(handles, replay, n);
        fence = gfx_backend()->submit(replay, n);
        plat_mutex_unlock(&order);
        if (replay != few) free(replay);
    }
    nvn_submit_fence_syncs(handles, n, fence);
    raise_to(&newest_fence, fence);
    __atomic_store_n(&notes[number % NOTES].fence, fence, __ATOMIC_RELAXED);
    __atomic_store_n(&notes[number % NOTES].number, number, __ATOMIC_SEQ_CST);
}
NVN_NOP(nvnQueueFlush)   // nothing is held back
NVN_PROC(nvnQueueFinish) {
    const GfxBackend *gpu = gfx_backend();
    {
        NVN_BLOCKING();
        gpu->finish();
    }
    gpu->cpu_synced(gpu->fence_done());
}

// The producer is recognized where it gives back the read lock of its object (x19): the bytes at +0x528 and +0x529 are
// equal when it goes on to rewrite the blocks.
static void on_release_read_lock(Cpu *c) {
    uint64_t lr = c->x[30];
    const volatile uint8_t *object = (const volatile uint8_t *)(uintptr_t)c->x[19];
    rt_original(c);
    if (lr != 0x70008c70c8ull || object[0x528] != object[0x529] || !cfg_bool("TOTK_LOD_GUARD")) return;
    uint64_t newest = __atomic_load_n(&started, __ATOMIC_SEQ_CST);
    if (!newest) return;
    NVN_BLOCKING();
    // Bounded, as the game would hang if a submission waited for this thread: 200 ms for the replay, as much for the GPU.
    int ms = 0;
    while (__atomic_load_n(&notes[newest % NOTES].number, __ATOMIC_SEQ_CST) < newest && ms++ < 200) plat_sleep_ms(1);
    uint64_t fence = __atomic_load_n(&notes[newest % NOTES].fence, __ATOMIC_RELAXED);
    if (gfx_backend()->fence_done() < fence) gfx_backend()->fence_wait(fence, 200000000ull);
}
HOST_OBSERVER("_ZN2nn2os15ReleaseReadLockEPNS0_20ReaderWriterLockTypeE", on_release_read_lock);
