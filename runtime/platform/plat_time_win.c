// The clock and sleeping on Windows (platform.h, "time").
#include "plat_win.h"
#include <timeapi.h>

// The performance counter runs at a rate fixed at boot. Its scale is set before main, so no thread meets it unset, and
// first of all constructors (101): others read the clock, and their order is that of the link (guest_calls.c clock_set).
static uint64_t hz;
static PlatScale to_ns;

__attribute__((constructor(101))) static void clock_start(void) {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);   // cannot fail since Windows XP
    hz = (uint64_t)f.QuadPart;
    to_ns = plat_scale(1000000000u, hz);
}

uint64_t plat_counter(void) {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (uint64_t)t.QuadPart;
}

uint64_t plat_counter_hz(void) { return hz; }
uint64_t plat_now_ns(void) { return plat_scaled(to_ns, plat_counter()); }

// Sleep, condition waits and other timed waits end on a system tick, 15.6 ms apart unless a program asks for less.
void plat_timer_1ms(void) { timeBeginPeriod(1); }

// Windows 11 slows a process it takes for a background one: efficiency cores, a low clock, and the long tick again
// while its window is hidden. Naming both controls with their state clear says "never" to them. Refused before 1709.
int plat_power_full(void) {
    PROCESS_POWER_THROTTLING_STATE full = {.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION};
    full.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED | PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
    return SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &full, sizeof full) != 0;
}

// Each sleeping thread keeps a high-resolution timer (Windows 10 1803 and later), which ignores the tick and ends
// 0.1 to 0.5 ms late. Without one, Sleep and its tick have to do.
static __thread HANDLE timer;
static __thread int timer_asked;

void plat_win_time_thread_end(void) {
    if (timer) CloseHandle(timer);
    timer = NULL;
}

// One sleep, which may end early: ns rounded up to the timer's 100 ns steps, at most a day at a time.
static void nap(uint64_t ns) {
    if (!timer_asked) {
        timer_asked = 1;
        timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    }
    if (ns > 86400000000000u) ns = 86400000000000u;
    LARGE_INTEGER in = {.QuadPart = -(LONGLONG)((ns + 99) / 100)};   // negative: counted from now
    if (timer && SetWaitableTimerEx(timer, &in, 0, NULL, NULL, NULL, 0)) WaitForSingleObject(timer, INFINITE);
    else Sleep((DWORD)((ns + 999999) / 1000000));
}

void plat_wait_ns(uint64_t ns) {
    for (uint64_t end = plat_deadline_ns(ns), now; (now = plat_now_ns()) < end;) nap(end - now);
}

// The timer's lateness is kept out of the result: it is set EARLY ns short and the rest passes on the clock.
void plat_sleep_ns(uint64_t ns) {
    enum { EARLY = 300000 };
    uint64_t end = plat_deadline_ns(ns);
    if (ns > EARLY) plat_wait_ns(ns - EARLY);
    while (plat_now_ns() < end) SwitchToThread();
}

void plat_sleep_ms(uint32_t ms) { Sleep(ms); }

// ---- the wall clock. FILETIME counts 100 ns steps from 1601; 11,644,473,600 s passed until 1970.
uint64_t plat_unix_time_ns(void) {
    FILETIME t;
    GetSystemTimeAsFileTime(&t);
    return (plat_win_u64(t) - 116444736000000000u) * 100;
}

int plat_localtime(int64_t unix_s, struct tm *out) { return _localtime64_s(out, &(__time64_t){unix_s}) == 0; }
int plat_gmtime(int64_t unix_s, struct tm *out) { return _gmtime64_s(out, &(__time64_t){unix_s}) == 0; }
void plat_local_time(struct tm *out) { plat_localtime((int64_t)(plat_unix_time_ns() / 1000000000u), out); }

long plat_tz_west(void) {
    long west;
    _tzset();
    return _get_timezone(&west) ? 0 : west;
}
