"""Submitting and waiting (runtime/nvn_sync.c) in a pretended console: does each wait of the game last as long as it must,
and no longer?

A made-up game submits work, presents frames and waits for them. The replay and the GPU take random times for each
submission, on a clock of the test. From that clock the test knows when a wait may end at the earliest: once the GPU is
done with what the game asked for, or, for the frame wait that may run one frame late (TOTK_SYNC_AHEAD), once it is done
with the frame before and the replay has handed over the newest. Values that the game waits for, results, what the back
end is told and in which order, and the one read lock that waits for submissions are compared for every game version and
every way to set the switch.

Usage: sync_ahead_check.py [--cc clang] [--waits N]
"""
import argparse
import itertools
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent / 'diff'))
from common import scratch
from runtime_parts import build

TEST = r'''
#include "nvn_call.h"
static int version_;
#define rt_game_version version_   // a constant of the build, one of four numbers here
#include "nvn_sync.c"
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>

enum { OFF, ON, CHECK };
enum { DONE_BEFORE = NVN_SYNC_WAIT_RESULT_ALREADY_SIGNALED, REACHED = NVN_SYNC_WAIT_RESULT_CONDITION_SATISFIED,
       TIMED_OUT = NVN_SYNC_WAIT_RESULT_TIMEOUT_EXPIRED };
enum { WORK = 400000 };
static int setting, shadow, mirror, detector, inject;
unsigned rt_trace;

static uint32_t word;
static uint32_t roll(uint32_t n) { word ^= word << 13; word ^= word >> 17; word ^= word << 5; return word % n; }
static const char *doing = "the start";
static void wrong(const char *format, ...) {
    va_list a;
    va_start(a, format);
    fprintf(stderr, "version %d, switch %d, shadow %d, mirror %d, detector %d, delays %d, at %s: ", version_, setting, shadow, mirror, detector, inject, doing);
    vfprintf(stderr, format, a);
    fputc('\n', stderr);
    exit(1);
}
#define NEED(true_, ...) do { if (!(true_)) wrong(__VA_ARGS__); } while (0)

// ---- the clock, and what was submitted
static uint64_t now = 1000, replayed[WORK], drawn[WORK], submitted, single[WORK];   // single: 1 for a picture the game reads at once
static int away;                                       // the thread has given its core up
int kern_core_away(void) { NEED(!away, "gives the core up twice"); away = 1; return 1; }
void kern_core_back(int *given) { NEED(away && *given, "takes a core back that it has"); away = 0; }
static uint64_t drawn_by(uint64_t t) {                  // the newest value the GPU is done with
    static uint64_t low;
    while (low < submitted && drawn[low + 1] <= t) low++;
    return low;
}
static uint64_t later(uint64_t a, uint64_t b) { return a > b ? a : b; }

// ---- the back end, and the order of what it hears
static char heard[64];
static int heard_n;
static uint64_t synced, lag_asked, lag_value, one_from, one_to;
static int lag_behind, frame_done, prepared, waits;
static void hear(char what) { if (heard_n < 63) heard[heard_n++] = what, heard[heard_n] = 0; }
static uint64_t fence_done(void) { return drawn_by(now); }
static int fence_wait(uint64_t value, uint64_t timeout) {
    NEED(away, "waits for the GPU and keeps the core");
    NEED(value && value <= submitted, "waits for value %" PRIu64 ", which nobody submitted", value);
    waits++;
    uint64_t left = drawn[value] > now ? drawn[value] - now : 0;
    now += left <= timeout ? left : timeout;
    return left <= timeout;
}
static void finish(void) { NEED(away, "finishes and keeps the core"); if (submitted) now = later(now, drawn[submitted]); }
static void cpu_synced(uint64_t value) { synced = value; hear('s'); }
static uint64_t submit(const uint64_t *handles, int n) {
    NEED(prepared == 1, "submits what is not prepared");
    NEED(n < 1 || handles[n - 1] == 77, "submits other handles");
    prepared = 0;
    if (++submitted == WORK) exit(2);
    replayed[submitted] = later(now, replayed[submitted - 1]) + roll(600);
    drawn[submitted] = later(replayed[submitted], drawn[submitted - 1]) + (roll(4) ? roll(500) : roll(3000));
    single[submitted] = !roll(5);
    return submitted;
}
static const GfxBackend backend = {.submit = submit, .fence_wait = fence_wait, .fence_done = fence_done, .finish = finish, .cpu_synced = cpu_synced};
const GfxBackend *gfx_backend(void) { return &backend; }
static int async;
int gfx_replay_async(void) { return async; }
void nvn_submit_prepare(const uint64_t *handles, int n) { (void)handles; (void)n; prepared++; }
void nvn_submit_prepare_async(const uint64_t *handles, uint64_t *replay, int n) { memcpy(replay, handles, sizeof *replay * (size_t)n); prepared++; }
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
static sync_t in_commands;                              // a sync that the commands themselves signal
void nvn_submit_fence_syncs(const uint64_t *handles, int n, uint64_t fence) { (void)handles; if (n & 1) nvn_sync_fence(&in_commands, fence); }
static uint64_t replay_asked;
void gfx_replay_wait_value(uint64_t value) { NEED(away, "waits for the replay and keeps the core"); replay_asked = value; now = later(now, replayed[value]); hear('r'); }
void vk_mem_shadow_fence(void) {
    NEED(nvn_sync_ahead_guard() >= replay_asked, "the guard value comes after the copies");
    hear('g');
}
int vk_mem_shadow_on(void) { return shadow; }
int vk_mem_mirror_on(void) { return mirror; }

// ---- the detector and the small pictures
int vk_ahead_on;
uint64_t vk_ahead_oneshot(uint64_t from, uint64_t to) {
    hear('o');
    one_from = from, one_to = to;
    for (uint64_t v = to; v > from; v--) if (single[v]) return v;
    return 0;
}
void vk_ahead_frame_entry(void) { hear('e'); }
void vk_ahead_frame_lag(uint64_t asked, uint64_t value, int behind) { hear('l'); lag_asked = asked, lag_value = value, lag_behind = behind; }
void vk_ahead_frame_done(int ok) { hear('d'); frame_done = ok; }
void vk_counter_frame(void) { hear('c'); }

// ---- settings, logs, patches
const char *cfg_value(const char *name) {
    NEED(!strcmp(name, "TOTK_SYNC_AHEAD"), "reads %s", name);
    return setting == CHECK ? "check" : setting == ON ? "1" : "0";
}
const char *cfg_get(const char *name) { return strcmp(name, "TOTK_INJECT_US") ? NULL : "50"; }
static int lock_guard = 1;
int cfg_bool(const char *name) { NEED(!strcmp(name, "TOTK_LOD_GUARD"), "reads %s", name); return lock_guard; }
int rt_knob(const char *name, const char *def) { (void)name; return inject ? 1 : atoi(def); }
int rt_ab(void) { return 0; }
void rt_log(const char *format, ...) { (void)format; }
void nvn_count_call(uint8_t *seen, const char *name) { (void)seen; (void)name; }
static int own_check = -1;                              // the game's own check of a query's age: 1 taken out
int rt_patch_set(const char *name) { return !strcmp(name, "qstamp") && rt_game_version == 143 ? 5 : -1; }
void rt_patch_switch(int set, int on) { NEED(set == rt_patch_set("qstamp"), "switches the patch set %d", set); own_check = on; }
uint64_t kern_now_ns(void) { return now += 100; }
void plat_sleep_ms(uint32_t ms) { NEED(away, "sleeps and keeps the core"); now += (uint64_t)ms * 1000000; }

// ---- the game
static Cpu cpu;
static uint64_t call(GuestFn proc, uint64_t a, uint64_t b, uint64_t c, uint64_t lr) {
    cpu.x[0] = a, cpu.x[1] = b, cpu.x[2] = c, cpu.x[30] = lr;
    heard_n = heard[0] = 0;
    proc(&cpu);
    NEED(!away, "keeps running without a core");
    return cpu.x[0];
}
static uint64_t frame_wait_at(void) { return version_ == 110 ? 0x7000b39aa4 : version_ == 121 ? 0x7000b23dfc : version_ == 143 ? 0x70002db99c : 0x7000765432; }
static uint64_t frame_end[2], told;                     // the newest value at the last present, and at the one before
static int mode;                                        // what the switch comes to
static long late_waits, single_waits, timeouts;
static int replay_due, delays;                                      // the added work is known: from the first present on

static void wait_for(sync_t *s, uint64_t asked, uint64_t timeout, uint64_t lr) {
    int frame = lr == frame_wait_at() && timeout && version_ != 999, m = frame ? mode : OFF;
    uint64_t start = now, behind = drawn_by(now) < asked, want = asked, detected = asked;
    int last_frame = asked > frame_end[1] && asked <= frame_end[0], looks = 0;
    if (m == CHECK && last_frame) detected = frame_end[1];
    if (m == ON && last_frame && behind) {
        looks = 1;
        want = frame_end[1];
        for (uint64_t v = frame_end[1] + 1; v <= asked; v++) if (single[v]) want = v;
        detected = want;
    }
    int late = want != asked;
    // the clock when the wait has to be over
    uint64_t ready = late ? later(start, replayed[asked]) : start, end = later(ready, want ? drawn[want] : 0);
    int result = end == ready ? DONE_BEFORE : end - ready <= timeout ? REACHED : TIMED_OUT;
    if (result == TIMED_OUT) end = ready + timeout;
    char order[16] = "";
    int watched = m && vk_ahead_on;
    if (watched) strcat(order, "e");
    if (looks) strcat(order, "o");
    if (late) strcat(order, "rg");
    if (watched) strcat(order, "l");
    if (result != TIMED_OUT) strcat(order, "s");
    if (watched) strcat(order, "d");
    if (m == ON) strcat(order, "c");
    waits = 0;
    uint64_t got = call(nvnSyncWait, (uintptr_t)s, timeout, 0, lr);
    uint64_t over = now;
    if (delays && frame) {
        NEED(over >= end + 50000 && over <= end + 50400, "the added work lasts %" PRIu64, over - end);
        end = over;
    }
    NEED(got == (uint64_t)result, "the result is %" PRIu64 " and not %d", got, result);
    NEED(over == end, "a wait for %" PRIu64 " from %" PRIu64 " ends at %" PRIu64 " and not at %" PRIu64 " (%s)", asked, start, over, end, late ? "late" : "exact");
    NEED(!strcmp(heard, order), "the back end hears %s and not %s", heard, order);
    if (looks) NEED(one_from == frame_end[1] && one_to == asked, "looks for single pictures in %" PRIu64 " to %" PRIu64, one_from, one_to);
    if (late) {
        told = later(told, asked);
        NEED(replay_asked == asked, "waits for the replay of %" PRIu64, replay_asked);
        late_waits++, single_waits += want > frame_end[1];
    }
    NEED(nvn_sync_ahead_guard() == told, "the guard value is %" PRIu64 " and not %" PRIu64, nvn_sync_ahead_guard(), told);
    if (result != TIMED_OUT) NEED(synced == (late ? drawn_by(ready > end ? ready : later(ready, want ? drawn[want] : 0)) : asked), "the back end takes %" PRIu64 " for seen", synced);
    else timeouts++;
    if (watched) NEED(lag_asked == asked && lag_value == detected && lag_behind == (int)behind && frame_done == (result != TIMED_OUT),
                      "the detector hears of %" PRIu64 ", %" PRIu64 ", %d, %d", lag_asked, lag_value, lag_behind, frame_done);
}

static void read_lock(void) {
    // x19's object: the same byte twice, and a return to the one place, make this thread wait for all submissions so far
    static uint8_t object[0x600];
    object[0x528] = (uint8_t)roll(2), object[0x529] = (uint8_t)roll(2);
    lock_guard = roll(4) != 0;
    uint64_t lr = roll(3) ? 0x70008c70c8 : 0x70008c70cc, start = now, from = submitted;
    int due = lr == 0x70008c70c8 && object[0x528] == object[0x529] && lock_guard && from;
    cpu.x[19] = (uintptr_t)object;
    call(on_release_read_lock, 0, 0, 0, lr);
    NEED(heard[0] == 'p', "the game's own unlock did not come first: \"%s\"", heard);
    NEED(now == (due ? later(start, drawn[from]) : start), "the read lock ends at %" PRIu64 ", from %" PRIu64 ", %s", now, start, due ? "with a wait" : "without");
}
uint64_t rt_original(Cpu *c) { (void)c; hear('p'); return 0; }

int main(int argc, char **argv) {
    int v[8] = {0};
    for (int i = 0; i < 8 && i + 1 < argc; i++) v[i] = atoi(argv[i + 1]);
    version_ = v[0], setting = v[1], shadow = v[2], mirror = v[3], detector = v[4], inject = v[5];
    word = 2654435761u * (uint32_t)(v[7] + 1) + (uint32_t)(version_ * 64 + setting * 32 + shadow * 16 + mirror * 8 + detector * 4 + inject * 2) + 1;
    mode = version_ == 999 || (setting == ON && !shadow && !mirror) ? OFF : setting;
    vk_ahead_on = mode == CHECK || (mode == ON && detector);
    sync_t frames[3], other, gone = {0};
    memset(frames, 0xFF, sizeof frames);                // the game's memory holds anything
    in_commands = frames[0];
    for (int i = 0; i < 3; i++) call(nvnSyncInitialize, (uintptr_t)&frames[i], 0, 0, 0);
    call(nvnSyncInitialize, (uintptr_t)&other, 0, 0, 0);
    call(nvnSyncInitialize, (uintptr_t)&in_commands, 0, 0, 0);
    NEED(call(nvnSyncWait, (uintptr_t)&frames[0], 5, 0, frame_wait_at()) == TIMED_OUT && now == 1000 && !heard_n, "a sync nobody signals");
    uint64_t values[3] = {0}, other_value = 0, command_value = 0;
    int total = v[6];
    for (int f = 0; f < total; f++) {
        doing = "a submission";
        for (int k = 0, n = roll(4) ? 1 + roll(3) : 0; k < n; k++) {
            uint64_t handles[40];
            int count = roll(8) ? (int)roll(4) : 33 + (int)roll(7);
            for (int i = 0; i < count; i++) handles[i] = 77;
            async = roll(2);
            queue_t queue = {0};
            call(nvnQueueSubmitCommands, (uintptr_t)&queue, (uint64_t)count, (uintptr_t)handles, 0);
            NEED(nvn_fence_last() == submitted && queue.submits == 1, "the newest value is %" PRIu64, nvn_fence_last());
            if (count & 1 && !gone.fenced) command_value = submitted;
            if (!roll(3)) call(nvnQueueFenceSync, 0, (uintptr_t)&other, 0, 0), other_value = submitted;
            uint64_t from = now;
            nvn_inject_replay();                        // the replay does its added work here, once a frame
            NEED(replay_due ? now >= from + 50000 && now <= from + 50400 : now == from, "the added work of the replay lasts %" PRIu64, now - from);
            replay_due = 0;
            now += roll(200);
        }
        sync_t *s = &frames[f % 3];
        call(nvnQueueFenceSync, 0, (uintptr_t)s, 0, 0), values[f % 3] = submitted;
        doing = "a present";
        if (roll(30)) {
            nvn_sync_ahead_present();
            nvn_inject_present();
            delays = replay_due = inject;
            if (mode) frame_end[1] = frame_end[0], frame_end[0] = submitted;
        }
        NEED(nvn_sync_ahead_on() == (mode == ON), "the switch is %d", nvn_sync_ahead_on());
        NEED(own_check == (mode == ON ? -1 : 0), "the game's own check of queries is switched %d", own_check);
        now += roll(700);
        doing = "another wait";
        if (other_value && !roll(3)) wait_for(&other, other_value, roll(2) ? UINT64_MAX : roll(2000), 0x7000123456);
        if (command_value && !roll(3)) wait_for(&in_commands, command_value, UINT64_MAX, frame_wait_at() + 4);
        if (!roll(4)) wait_for(s, values[f % 3], 0, frame_wait_at());                                     // the game only asks
        doing = "the frame wait";
        int which = roll(12) ? f % 3 : roll(3);         // now and then an older frame's
        if (which <= f) wait_for(&frames[which], values[which], roll(6) ? UINT64_MAX : 1 + roll(900), frame_wait_at());
        doing = "a read lock";
        if (!roll(5)) read_lock();
        doing = "a finish";
        if (!roll(40)) {
            uint64_t from = now;
            call(nvnQueueFinish, 0, 0, 0, 0);
            NEED(now == later(from, submitted ? drawn[submitted] : 0) && !strcmp(heard, "s") && synced == submitted, "ends at %" PRIu64, now);
        }
        if (!roll(200)) {                               // the sync is gone before its command runs
            if (!gone.fenced) {
                in_commands.fenced = 1;                 // and its memory is something else's by now
                call(nvnSyncFinalize, (uintptr_t)&in_commands, 0, 0, 0);
                gone = in_commands, command_value = 0;
            } else call(nvnSyncInitialize, (uintptr_t)&in_commands, 0, 0, 0), gone.fenced = 0;
        }
        NEED(!gone.fenced || !memcmp(&gone, &in_commands, sizeof gone), "a sync that is gone is written");
    }
    doing = "the end";
    NEED((late_waits > 0) == (mode == ON) && (single_waits > 0) == (mode == ON) && timeouts, "%ld late waits, %ld for a single picture, %ld timeouts", late_waits, single_waits, timeouts);
    printf("%ld\n", late_waits);
    return 0;
}
'''


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--cc')
    ap.add_argument('--waits', type=int, default=20000, help='frames per run (default 20000)')
    a = ap.parse_args()
    if a.cc:
        os.environ['CC'] = a.cc
    with scratch('sync') as folder:
        exe = build(folder, 'sync', [], TEST, flags=['-O2'])

        def run(case):
            return subprocess.run([str(exe), *map(str, case)], capture_output=True, text=True)
        ways = [(version, setting, shadow, mirror, detector, inject, a.waits, 1) for version, setting, shadow, mirror, detector in
                itertools.product((110, 121, 143, 999), (0, 1, 2), (0, 1), (0, 1), (0, 1)) for inject in (0, 1)]
        with ThreadPoolExecutor(6) as pool:
            done = list(pool.map(run, ways))
    failed = [d for d in done if d.returncode]
    for d in failed[:8]:
        print(d.stderr.strip() or f'exit code {d.returncode}')
    late = sum(int(d.stdout) for d in done if not d.returncode)
    print(f'waits: {len(ways) - len(failed)} of {len(ways)} ways to set the switch right, {late} waits ended a frame early')
    sys.exit(bool(failed))


if __name__ == '__main__':
    main()
