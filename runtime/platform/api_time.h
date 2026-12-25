// Clocks, waiting, the calendar (plat_time_*.c).
#pragma once
#include <stdint.h>
#include <time.h>

// ---- the clock that measures: it only goes forward, from an arbitrary start
uint64_t plat_now_ns(void);
static inline uint64_t plat_now_ms(void) { return plat_now_ns() / 1000000; }
uint64_t plat_counter(void);      // the counter behind it, in units of its own: plat_counter_hz() of them a second
uint64_t plat_counter_hz(void);

// When a wait of ns that starts now is over. One that would end after the clock's last value ends there: added up
// without care it would lie in the past, and an endless wait would not wait at all.
static inline uint64_t plat_deadline_ns(uint64_t ns) {
    uint64_t end;
    return __builtin_add_overflow(plat_now_ns(), ns, &end) ? UINT64_MAX : end;
}

// Converts between units, t * num / den, without the division of a 128-bit number that this would take each time: the
// ratio is kept as its whole part and its fraction in 2^64ths. Never above the exact result, below it by less than 2
// for any t whose t * (num % den) / den is below 2^64, and never smaller for a later t.
typedef struct { uint64_t q, f; } PlatScale;
static inline PlatScale plat_scale(uint64_t num, uint64_t den) {
    PlatScale s = {.q = num / den};
    s.f = (uint64_t)(((unsigned __int128)(num - s.q * den) << 64) / den);
    return s;
}
static inline uint64_t plat_scaled(PlatScale s, uint64_t t) {
    unsigned __int128 part = (unsigned __int128)s.f * t;
    return s.q * t + (uint64_t)(part >> 64);
}

// ---- waiting
void plat_timer_1ms(void);         // makes this process's timed waits as exact as the system can; once, before threads start
void plat_sleep_ms(uint32_t ms);   // about; the least costly
void plat_sleep_ns(uint64_t ns);   // to the point, by watching the clock at the end; never shorter
void plat_wait_ns(uint64_t ns);    // without watching the clock: never shorter, later by up to PLAT_WAIT_LATE_NS
#ifdef _WIN32
#define PLAT_WAIT_LATE_NS 500000u
#else
#define PLAT_WAIT_LATE_NS 60000u
#endif

// ---- the calendar
uint64_t plat_unix_time_ns(void);                     // since the start of 1970, UTC; the user may set this clock
void plat_local_time(struct tm *out);                 // now, in the user's time zone
int plat_localtime(int64_t unix_s, struct tm *out);   // a time in seconds since 1970 in the user's time zone; 0: no such date
int plat_gmtime(int64_t unix_s, struct tm *out);      // the same in UTC
long plat_tz_west(void);                              // seconds the time zone is behind UTC, without summer time: New York 18000
