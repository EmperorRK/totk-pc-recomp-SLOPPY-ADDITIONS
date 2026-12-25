// The clock and sleeping on Linux (platform.h, "time").
#include "plat_linux.h"
#include <sched.h>
#include <sys/prctl.h>
#include <time.h>

static uint64_t read_clock(clockid_t id) {
    struct timespec t;
    clock_gettime(id, &t);
    return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
}

uint64_t plat_now_ns(void) { return read_clock(CLOCK_MONOTONIC); }
uint64_t plat_counter(void) { return plat_now_ns(); }
uint64_t plat_counter_hz(void) { return 1000000000u; }

// Waits end late by the thread's timer slack, 50 us unless told otherwise. New threads take it from their creator.
void plat_timer_1ms(void) { prctl(PR_SET_TIMERSLACK, 1000ul, 0, 0, 0); }

int plat_power_full(void) { return -1; }   // nothing here throttles a hidden program

// Sleeps to a point in time, so an interrupting signal cannot stretch the whole.
static void sleep_until(uint64_t end) {
    struct timespec at = {(time_t)(end / 1000000000u), (long)(end % 1000000000u)};
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &at, NULL) == EINTR) {}
}

void plat_wait_ns(uint64_t ns) { sleep_until(plat_deadline_ns(ns)); }
void plat_sleep_ms(uint32_t ms) { plat_wait_ns(ms * 1000000ull); }

// The wake-up's lateness is kept out of the result: the sleep ends EARLY ns short and the rest passes on the clock.
void plat_sleep_ns(uint64_t ns) {
    enum { EARLY = 100000 };
    uint64_t end = plat_deadline_ns(ns);
    if (ns > EARLY) sleep_until(end - EARLY);
    while (plat_now_ns() < end) sched_yield();
}

// ---- the wall clock
uint64_t plat_unix_time_ns(void) { return read_clock(CLOCK_REALTIME); }

// Windows' C library converts times from 1970 to the end of the year 3000 and refuses others, which the game's time
// service passes on as invalid: the same range here.
static int in_range(int64_t unix_s) { return unix_s >= 0 && unix_s <= 32535215999; }

int plat_localtime(int64_t unix_s, struct tm *out) { return in_range(unix_s) && localtime_r(&(time_t){unix_s}, out); }
int plat_gmtime(int64_t unix_s, struct tm *out) { return in_range(unix_s) && gmtime_r(&(time_t){unix_s}, out); }
void plat_local_time(struct tm *out) { plat_localtime((int64_t)(plat_unix_time_ns() / 1000000000u), out); }

long plat_tz_west(void) {
    tzset();
    return timezone;
}
