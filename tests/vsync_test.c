// runtime/vsync.c against a clock the test turns itself: when ticks come, what a stall does, who is signalled.
// Built with runtime/vsync.c alone; everything it calls is faked here. The clock thread's function runs on this thread
// and leaves through longjmp once the script of the case is through.
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gfx.h"
#include "host.h"
#include "platform/platform.h"
#include "vk.h"

#define CHECK(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

static uint64_t now_ns = 5000000123ull, wait_late;
static PlatThreadFn thread_fn;
static int spawns, locked, waits, prio = -1, until;
static jmp_buf leave, died;
static int want_fatal;
static uint64_t seen[100000], seen_at[100000], seen_tick[100000];
static int seen_n;
static void (*on_tick)(uint64_t tick);

uint64_t kern_now_ns(void) { return now_ns; }
void plat_wait_ns(uint64_t ns) { waits++; now_ns += ns + wait_late; }
int plat_thread_spawn(PlatThreadFn fn, void *arg, const char *name, size_t stack) {
    (void)arg, (void)stack;
    CHECK(!strcmp(name, "vsync"));
    thread_fn = fn, spawns++;
    return 1;
}
void plat_thread_priority(int p) { prio = p; }
void plat_mutex_lock(PlatMutex *m) { (void)m; CHECK(!locked); locked = 1; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; CHECK(locked); locked = 0; }
void rt_fatal(const char *f, ...) {
    (void)f;
    CHECK(want_fatal);
    locked = 0;
    longjmp(died, 1);
}
void kern_signal_system_event(uint64_t ev) {
    CHECK(!locked && seen_n < 100000);
    seen[seen_n] = ev, seen_at[seen_n] = now_ns, seen_tick[seen_n++] = gfx_vsync_ticks();
    if (ev != 7) return;                         // event 7 is bound first: once a tick
    if (on_tick) on_tick(gfx_vsync_ticks());
    if (gfx_vsync_ticks() >= (uint64_t)until) longjmp(leave, 1);
}

static void run(int ticks) {                     // the clock from its start to tick number `ticks`
    until = ticks, seen_n = waits = 0;
    if (!setjmp(leave)) thread_fn(NULL);
}
static void stall_at_10(uint64_t t) { if (t == 10) now_ns += 2000000000ull; }
static void late_at_10(uint64_t t) { if (t == 10) now_ns += 80000000ull; }    // under the limit: ticks catch up
static void bind_at_5(uint64_t t) { if (t == 5) gfx_vsync_bind(9); }

int main(int argc, char **argv) {
    (void)argv;
    volatile int32_t a = 0, b = 40;
    CHECK(gfx_vsync_ticks() == 0);
    const uint64_t t0 = now_ns;
    if (argc > 1) {                              // any argument: a counter alone starts the clock too
        gfx_vsync_bind_counter(&a);
        CHECK(spawns == 1);
        return 0;
    }
    gfx_vsync_bind(7);
    CHECK(spawns == 1);
    gfx_vsync_bind(7);
    gfx_vsync_bind_counter(&a);
    gfx_vsync_start();
    gfx_vsync_start();
    CHECK(spawns == 1 && !locked);
    CHECK(gfx_vsync_time_ns(0) == t0 && gfx_vsync_time_ns(1) == t0 + 16666666 && gfx_vsync_time_ns(60) == t0 + 1000000000);

    // ten minutes: every tick exactly when it is due, none drifts, the event once a tick although bound twice
    wait_late = 0;
    run(36000);
    CHECK(prio == PLAT_PRIO_HIGHEST && seen_n == 36000 && a == 36000 && waits == 36000);
    for (int i = 0; i < seen_n; i++)
        CHECK(seen_tick[i] == (uint64_t)i + 1 && seen_at[i] == t0 + (uint64_t)(i + 1) * 1000000000 / 60 && seen_at[i] == gfx_vsync_time_ns(i + 1));

    // waits that end late do not push the later ticks back
    now_ns = t0, wait_late = 900000;
    run(600);
    for (int i = 0; i < seen_n; i++) CHECK(seen_at[i] == gfx_vsync_time_ns(i + 1) + 900000);

    // 80 ms late: the ticks missed follow at once and the schedule stays
    now_ns = t0, wait_late = 0, on_tick = late_at_10;
    run(20);
    CHECK(gfx_vsync_time_ns(0) == t0);
    CHECK(seen_at[10] == seen_at[13] && seen_at[14] == gfx_vsync_time_ns(15) && waits == 16);

    // two seconds gone: one tick at once, then the usual distance, and the tick times follow
    now_ns = t0, on_tick = stall_at_10;
    run(20);
    CHECK(waits == 19 && seen_at[10] == t0 + 10ull * 1000000000 / 60 + 2000000000);
    CHECK(gfx_vsync_time_ns(11) == seen_at[10]);
    for (int i = 11; i < 20; i++) CHECK(seen_at[i] - seen_at[i - 1] - 16666666 <= 1);

    // a listener bound while the clock runs is there from the next tick on, all of them within one tick
    on_tick = bind_at_5;
    gfx_vsync_bind_counter(&b);
    a = 0, now_ns = gfx_vsync_time_ns(0);
    run(8);
    CHECK(a == 8 && b == 48);
    int nines = 0;
    for (int i = 0; i < seen_n; i++) nines += seen[i] == 9, nines += seen[i] == 9 && seen_tick[i] < 6 ? 100 : 0;
    CHECK(nines == 2);                           // ticks 6 and 7; the run leaves in tick 8 at event 7

    // full lists stop the game with a message; an event already in a full list is fine
    on_tick = NULL;
    for (uint64_t e = 100; e < 114; e++) gfx_vsync_bind(e);
    gfx_vsync_bind(113);
    gfx_vsync_bind(7);
    want_fatal = 1;
    if (!setjmp(died)) { gfx_vsync_bind(200); CHECK(!"a 17th event was taken"); }
    want_fatal = 0;
    gfx_vsync_bind_counter(&b);
    gfx_vsync_bind_counter(&b);
    want_fatal = 1;
    if (!setjmp(died)) { gfx_vsync_bind_counter(&b); CHECK(!"a 5th counter was taken"); }
    CHECK(spawns == 1);
    puts("vsync clock: times, drift, stall, late binding and limits passed");
    return 0;
}
