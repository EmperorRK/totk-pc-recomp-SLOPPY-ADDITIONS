// The 60 Hz display clock the game paces itself by. The console's screen refreshes 60 times a second whatever the PC's
// monitor does, so this clock runs on time alone: tick n is due at epoch + n/60 s, computed from n every time, so
// rounding never adds up. Every tick signals the system events and raises the counters bound to it.
//
// Listeners are only ever added. A new one is written behind the last and then published by raising the count, so the
// clock thread reads the list without a lock and cannot be held up by a thread that binds.
#include "gfx.h"
#include "host.h"
#include "platform/platform.h"
#include "vk.h"

enum { HZ = 60, MAX_EVENTS = 16, MAX_COUNTERS = 4 };
#define SECOND_NS 1000000000ull
#define STALL_NS 100000000ull   // later than this the process was stopped (a debugger, a sleeping PC)

static PlatMutex bind_lock = PLAT_MUTEX_INIT;   // binders among themselves, and the one start
static uint64_t events[MAX_EVENTS];
static volatile int32_t *counters[MAX_COUNTERS];
static int event_count, counter_count;          // written under bind_lock, read by the clock thread
static uint64_t epoch, ticks;                   // written by the clock thread once it runs, read anywhere
static int running;

uint64_t gfx_vsync_ticks(void) { return __atomic_load_n(&ticks, __ATOMIC_ACQUIRE); }
uint64_t gfx_vsync_time_ns(uint64_t tick) { return __atomic_load_n(&epoch, __ATOMIC_ACQUIRE) + tick * SECOND_NS / HZ; }

static void clock_thread(void *unused) {
    (void)unused;
    plat_thread_priority(PLAT_PRIO_HIGHEST);
    for (uint64_t tick = 1;; tick++) {
        const uint64_t due = gfx_vsync_time_ns(tick), now = kern_now_ns();
        // After a stall the schedule moves by the time lost. Without this every missed tick would follow in one burst.
        if (now > due + STALL_NS) __atomic_store_n(&epoch, epoch + (now - due), __ATOMIC_RELEASE);
        else if (now < due) plat_wait_ns(due - now);
        // The count goes first: whoever the signal wakes reads the new tick
        __atomic_store_n(&ticks, tick, __ATOMIC_RELEASE);
        for (int i = 0, n = __atomic_load_n(&counter_count, __ATOMIC_ACQUIRE); i < n; i++) plat_inc32(counters[i]);
        for (int i = 0, n = __atomic_load_n(&event_count, __ATOMIC_ACQUIRE); i < n; i++) kern_signal_system_event(events[i]);
    }
}

static void start_locked(void) {
    if (running) return;
    running = 1;
    __atomic_store_n(&epoch, kern_now_ns(), __ATOMIC_RELEASE);
    if (!plat_thread_spawn(clock_thread, NULL, "vsync", 0)) rt_fatal("gfx: cannot start the vsync thread");
}

void gfx_vsync_start(void) {
    plat_mutex_lock(&bind_lock);
    start_locked();
    plat_mutex_unlock(&bind_lock);
}

// An event bound twice is still signalled once a tick.
void gfx_vsync_bind(uint64_t system_event) {
    plat_mutex_lock(&bind_lock);
    int at = 0;
    while (at < event_count && events[at] != system_event) at++;
    if (at == MAX_EVENTS) rt_fatal("gfx: more than %d vsync events", MAX_EVENTS);
    if (at == event_count) {
        events[at] = system_event;
        __atomic_store_n(&event_count, at + 1, __ATOMIC_RELEASE);
    }
    start_locked();
    plat_mutex_unlock(&bind_lock);
}

void gfx_vsync_bind_counter(volatile int32_t *counter) {
    plat_mutex_lock(&bind_lock);
    if (counter_count == MAX_COUNTERS) rt_fatal("gfx: more than %d vsync counters", MAX_COUNTERS);
    counters[counter_count] = counter;
    __atomic_store_n(&counter_count, counter_count + 1, __ATOMIC_RELEASE);
    start_locked();
    plat_mutex_unlock(&bind_lock);
}
