// The console's clocks (nn::time) on the PC's. The user's and the network clock are the PC's clock; the steady clock
// counts seconds since the PC started. Calendars are in the PC's time zone.
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "host.h"
#include "platform/platform.h"

enum { INVALID = 0x74, OTHER_CLOCK = 0x18074 };  // results: an argument is missing; times of two different clocks
enum { DAY = 86400 };
#define SECOND 1000000000ll                      // a TimeSpan is in ns

// Laid out as in the SDK, whose inline code reads these from the game.
typedef struct { int64_t seconds; uint8_t clock[16]; } SteadyTime;   // clock: which run of the steady clock counted them
typedef struct { int64_t offset; SteadyTime set_at; } ClockContext;  // a clock is the steady clock and an offset
typedef struct { int16_t year; int8_t month, day, hour, minute, second, unused; } Calendar;
typedef struct { int32_t weekday, yearday; char zone[8]; uint8_t summer, unused[3]; int32_t offset; } CalendarExtra;
typedef struct {
    ClockContext user_context, network_context;
    int64_t user, network;
    Calendar user_calendar, network_calendar;
    CalendarExtra user_extra, network_extra;
    SteadyTime steady;
    char place[0x24];
    uint8_t corrected_by_network, kind, unused[2];
} Snapshot;
_Static_assert(sizeof(SteadyTime) == 0x18 && sizeof(Calendar) == 8 && sizeof(CalendarExtra) == 0x18, "nn::time");
_Static_assert(sizeof(Snapshot) == 0xd0, "nn::time::ClockSnapshot");

// ---- the calendar
static int64_t divide_down(int64_t a, int64_t b) { return a / b - (a % b < 0); }

// Days from 1970-01-01 to the first day of a year, in a calendar without an end on either side.
static int64_t year_start(int64_t year) {
    const int64_t past = year - 1;               // whole years since the year 1
    return past * 365 + divide_down(past, 4) - divide_down(past, 100) + divide_down(past, 400) - 719162;
}
static int64_t month_start(int64_t year, int month) {   // month 0 to 11
    static const int16_t before[12] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
    return year_start(year) + before[month] + (month > 1 && year_start(year + 1) - year_start(year) == 366);
}

static Calendar utc_calendar(int64_t t) {
    const int64_t days = divide_down(t, DAY), second = t - days * DAY;
    int64_t year = 1970 + divide_down(days * 400, 146097);   // 400 years have so many days; this may be one off
    while (year_start(year) > days) year--;
    while (year_start(year + 1) <= days) year++;
    int month = 11;
    while (month_start(year, month) > days) month--;
    return (Calendar){(int16_t)year, (int8_t)(month + 1), (int8_t)(days - month_start(year, month) + 1),
                      (int8_t)(second / 3600), (int8_t)(second / 60 % 60), (int8_t)(second % 60), 0};
}

static int64_t utc_seconds(int64_t year, int64_t month, int64_t day, int64_t hour, int64_t minute, int64_t second) {   // month from 1 on
    const int64_t years = divide_down(month - 1, 12);
    return (month_start(year + years, (int)(month - 1 - years * 12)) + day - 1) * DAY + hour * 3600 + minute * 60 + second;
}

static void read_zone(void *west) { *(long *)west = plat_tz_west(); }
static long zone_west(void) {                    // reads the PC's time zone, which has to come before the first conversion
    static PlatOnce once = PLAT_ONCE_INIT;
    static long west;
    plat_once(&once, read_zone, &west);
    return west;
}

// 0 for a time the PC's time zone rules do not cover.
static int local_calendar(int64_t t, Calendar *out, CalendarExtra *extra) {
    struct tm l;
    zone_west();
    if (!plat_localtime(t, &l)) return 0;
    const int year = l.tm_year + 1900, month = l.tm_mon + 1;
    *out = (Calendar){(int16_t)year, (int8_t)month, (int8_t)l.tm_mday, (int8_t)l.tm_hour, (int8_t)l.tm_min, (int8_t)l.tm_sec, 0};
    const int offset = (int)(utc_seconds(year, month, l.tm_mday, l.tm_hour, l.tm_min, l.tm_sec) - t);
    *extra = (CalendarExtra){.weekday = l.tm_wday, .yearday = l.tm_yday, .summer = l.tm_isdst > 0, .offset = offset};
    // Zones without letters of their own are named by their offset in the console's tables: +03, -0330.
    const int past = offset < 0 ? -offset : offset;
    char name[24];
    int n = snprintf(name, sizeof name, "%c%02d", offset < 0 ? '-' : '+', past / 3600);
    if (past % 3600) snprintf(name + n, sizeof name - (size_t)n, "%02d", past / 60 % 60);
    snprintf(extra->zone, sizeof extra->zone, "%s", offset ? name : "UTC");
    return 1;
}

// ---- the clocks
static void make_clock_id(void *id) {
    if (!plat_random(id, 16)) rt_fatal("time: no random numbers for the clock's id");
}
static SteadyTime steady_now(void) {
    static PlatOnce once = PLAT_ONCE_INIT;
    static uint8_t id[16];
    plat_once(&once, make_clock_id, id);
    SteadyTime s = {.seconds = (int64_t)(plat_now_ms() / 1000)};
    memcpy(s.clock, id, sizeof s.clock);
    return s;
}
static int same_clock(const SteadyTime *a, const SteadyTime *b) { return !memcmp(a->clock, b->clock, sizeof a->clock); }

static volatile int32_t ready;
static void initialize(Cpu *c) { plat_xchg32(&ready, 1); ret_x(c, 0); }
static void finalize(Cpu *c) { plat_xchg32(&ready, 0); ret_x(c, 0); }
static void is_initialized(Cpu *c) { ret_x(c, (uint64_t)ready); }

// Result GetCurrentTime(PosixTime *out) of both clocks
static void current_time(Cpu *c) {
    int64_t *out = arg_p(c, 0);
    if (out) *out = (int64_t)time(NULL);
    ret_x(c, out ? 0 : INVALID);
}

// time_point StandardSteadyClock::now(): the game's SDK takes the seconds from x0. It passes no address for a larger
// result, so nothing may be written through x8.
static void steady_clock(Cpu *c) { ret_x(c, (uint64_t)steady_now().seconds); }

// Result ToCalendarTime(CalendarTime *out, CalendarAdditionalInfo *extra, const PosixTime &)
static void to_calendar(Cpu *c) {
    Calendar *out = arg_p(c, 0), calendar;
    CalendarExtra *extra_out = arg_p(c, 1), extra;
    const int64_t *t = arg_p(c, 2);
    const int ok = out && t && local_calendar(*t, &calendar, &extra);
    if (ok) *out = calendar;
    if (ok && extra_out) *extra_out = extra;
    ret_x(c, ok ? 0 : INVALID);
}

// CalendarTime ToCalendarTimeInUtc(const PosixTime &): 8 bytes, so it is returned in x0
static void to_calendar_utc(Cpu *c) {
    const int64_t *t = arg_p(c, 0);
    const union { Calendar calendar; uint64_t x; } r = {utc_calendar(t ? *t : 0)};
    ret_x(c, r.x);
}

// PosixTime ToPosixTimeFromUtc(const CalendarTime &): fields outside their range carry over
static void from_calendar_utc(Cpu *c) {
    const Calendar *in = arg_p(c, 0);
    if (!in) rt_fatal("nn::time::ToPosixTimeFromUtc: no calendar");
    ret_x(c, (uint64_t)utc_seconds(in->year, in->month, in->day, in->hour, in->minute, in->second));
}

// ---- snapshots: everything about the clocks at one moment
static void snapshot_empty(Cpu *c) {
    Snapshot *s = arg_p(c, 0);
    if (s) memset(s, 0, sizeof *s);
}

// static Result ClockSnapshot::CreateWithStandardSystemClock(ClockSnapshot *out)
static void snapshot_now(Cpu *c) {
    Snapshot *out = arg_p(c, 0);
    if (!out) {
        ret_x(c, INVALID);
        return;
    }
    Snapshot s = {.steady = steady_now(), .user = (int64_t)time(NULL), .corrected_by_network = 1};
    if (!local_calendar(s.user, &s.user_calendar, &s.user_extra)) rt_fatal("time: the PC's clock is out of range");
    s.user_context = (ClockContext){s.user - s.steady.seconds, s.steady};
    s.network = s.user;
    s.network_context = s.user_context;
    s.network_calendar = s.user_calendar;
    s.network_extra = s.user_extra;
    const long west = zone_west();            // the names of whole-hour zones count towards the west
    if (west && west % 3600 == 0) snprintf(s.place, sizeof s.place, "Etc/GMT%+ld", west / 3600);
    else strcpy(s.place, "UTC");
    *out = s;
    ret_x(c, 0);
}

// Result CalculateSpanBetween(TimeSpan *out, const ClockSnapshot &from, const ClockSnapshot &to)
static void span_between(Cpu *c) {
    int64_t *out = arg_p(c, 0);
    const Snapshot *from = arg_p(c, 1), *to = arg_p(c, 2);
    const uint32_t result = !out || !from || !to ? INVALID : !same_clock(&from->steady, &to->steady) ? OTHER_CLOCK : 0;
    if (!result) *out = (to->steady.seconds - from->steady.seconds) * SECOND;
    ret_x(c, result);
}

// TimeSpan CalculateStandardUserSystemClockDifferenceByUser(const ClockSnapshot &from, const ClockSnapshot &to): by how
// much the player set the clock forward in between
static void moved_by_player(Cpu *c) {
    const Snapshot *from = arg_p(c, 0), *to = arg_p(c, 1);
    if (!from || !to) rt_fatal("nn::time::CalculateStandardUserSystemClockDifferenceByUser: a snapshot is missing");
    const int comparable = same_clock(&from->user_context.set_at, &to->user_context.set_at);
    ret_x(c, comparable ? (uint64_t)((to->user_context.offset - from->user_context.offset) * SECOND) : 0);
}

HOST_OVERRIDE("_ZN2nn4time10InitializeEv", initialize);
HOST_OVERRIDE("_ZN2nn4time8FinalizeEv", finalize);
HOST_OVERRIDE("_ZN2nn4time13IsInitializedEv", is_initialized);
HOST_OVERRIDE("_ZN2nn4time23StandardUserSystemClock14GetCurrentTimeEPNS0_9PosixTimeE", current_time);
HOST_OVERRIDE("_ZN2nn4time26StandardNetworkSystemClock14GetCurrentTimeEPNS0_9PosixTimeE", current_time);
HOST_OVERRIDE("_ZN2nn4time19StandardSteadyClock3nowEv", steady_clock);
HOST_OVERRIDE("_ZN2nn4time14ToCalendarTimeEPNS0_12CalendarTimeEPNS0_22CalendarAdditionalInfoERKNS0_9PosixTimeE", to_calendar);
HOST_OVERRIDE("_ZN2nn4time19ToCalendarTimeInUtcERKNS0_9PosixTimeE", to_calendar_utc);
HOST_OVERRIDE("_ZN2nn4time18ToPosixTimeFromUtcERKNS0_12CalendarTimeE", from_calendar_utc);
HOST_OVERRIDE("_ZN2nn4time13ClockSnapshotC1Ev", snapshot_empty);
HOST_OVERRIDE("_ZN2nn4time13ClockSnapshot29CreateWithStandardSystemClockEPS1_", snapshot_now);
HOST_OVERRIDE("_ZN2nn4time20CalculateSpanBetweenEPNS_8TimeSpanERKNS0_13ClockSnapshotES5_", span_between);
HOST_OVERRIDE("_ZN2nn4time48CalculateStandardUserSystemClockDifferenceByUserERKNS0_13ClockSnapshotES3_", moved_by_player);
