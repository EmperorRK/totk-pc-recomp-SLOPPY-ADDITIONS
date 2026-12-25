// runtime/sys_time.c: the clocks and calendars. The PC's clock and time zone are the test's.
#include "system_host.h"
#include MODULE
#define TI "_ZN2nn4time"
#define TO_CALENDAR(out, extra, t) CALL(TI "14ToCalendarTimeEPNS0_12CalendarTimeEPNS0_22CalendarAdditionalInfoERKNS0_9PosixTimeE", AT(out), AT(extra), AT(t))
#define CREATE(s) CALL(TI "13ClockSnapshot29CreateWithStandardSystemClockEPS1_", AT(s))

static Calendar of_x0(uint64_t x) { return (union { uint64_t x; Calendar c; }){x}.c; }
static Calendar in_utc(int64_t t) { return of_x0(CALL(TI "19ToCalendarTimeInUtcERKNS0_9PosixTimeE", AT(&t))); }
static int64_t from_utc(Calendar c) { return (int64_t)CALL(TI "18ToPosixTimeFromUtcERKNS0_12CalendarTimeE", AT(&c)); }
static int is(Calendar c, int y, int mo, int d, int h, int mi, int s) {
    const int ok = c.year == y && c.month == mo && c.day == d && c.hour == h && c.minute == mi && c.second == s && !c.unused;
    if (!ok) printf("  %d-%d-%d %d:%d:%d (%d)\n", c.year, c.month, c.day, c.hour, c.minute, c.second, c.unused);
    return ok;
}

// Every day from the year -200 to 3000, counted one by one.
static void calendar(void) {
    static const int8_t length[13] = {0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
#define LEAP(y) (((y) % 4 == 0 && (y) % 100 != 0) || (y) % 400 == 0)
    int year = 1970, month = 1, day = 1;
    for (int64_t n = 0; year < 3000; n++) {
        const int64_t t = n * DAY + n % DAY;
        const Calendar c = in_utc(t);
        if (!(c.year == year && c.month == month && c.day == day && c.hour * 3600 + c.minute * 60 + c.second == n % DAY && from_utc(c) == t)) {
            CHECK(0, "day %lld", (long long)n);
            break;
        }
        if (++day > length[month] + (month == 2 && LEAP(year))) day = 1, month++;
        if (month > 12) month = 1, year++;
    }
    year = 1969, month = 12, day = 31;
    for (int64_t n = -1; year > -200; n--) {
        const Calendar c = in_utc(n * DAY + DAY - 1);
        if (!is(c, year, month, day, 23, 59, 59) || from_utc(c) != n * DAY + DAY - 1) {
            CHECK(0, "day %lld", (long long)n);
            break;
        }
        if (!--day) {
            if (!--month) month = 12, year--;
            day = length[month] + (month == 2 && LEAP(year));
        }
    }
    CHECK(is(in_utc(951782400), 2000, 2, 29, 0, 0, 0), "a leap day");
    CHECK(is(of_x0(CALL(TI "19ToCalendarTimeInUtcERKNS0_9PosixTimeE", 0)), 1970, 1, 1, 0, 0, 0), "no time");
    // fields outside their range carry over
    SAME(from_utc((Calendar){1970, 13, 1, 0, 0, 0, 0}), 365 * DAY);
    SAME(from_utc((Calendar){1970, 0, 1, 0, 0, 0, 0}), -31 * DAY);
    SAME(from_utc((Calendar){1970, -11, 1, 0, 0, 0, 0}), -365 * DAY);
    SAME(from_utc((Calendar){1970, 1, 0, 25, 61, -1, 0}), 3600 + 61 * 60 - 1);
    CHECK(FATAL(CALL(TI "18ToPosixTimeFromUtcERKNS0_12CalendarTimeE", 0)), "no calendar");
}

static void zone(long west, int summer) { zone_seconds_west = west; zone_has_summer = summer; }
static void local(void) {
    static const struct { long west; int summer, offset; const char *name; } z[] = {
        {0, 0, 0, "UTC"}, {-3 * 3600, 0, 10800, "+03"}, {12600, 0, -12600, "-0330"}, {18000, 1, -14400, "-04"}, {-20700, 0, 20700, "+0545"}, {3600, 1, 0, "UTC"}, {-43200, 1, 46800, "+13"}};
    const int64_t t = 1719792000;                // 2024-07-01 00:00 UTC, a Monday, the 183rd day
    for (int i = 0; i < 7; i++) {
        zone(z[i].west, z[i].summer);
        Calendar c, want = in_utc(t + z[i].offset);
        CalendarExtra e;
        memset(&e, 0xee, sizeof e);
        SAME(TO_CALENDAR(&c, &e, &t), 0);
        CHECK(is(c, want.year, want.month, want.day, want.hour, want.minute, want.second), "zone %s", z[i].name);
        CHECK(!strcmp(e.zone, z[i].name) && e.offset == z[i].offset, "zone %s is %s, %d", z[i].name, e.zone, e.offset);
        SAME(e.summer, z[i].summer);
        SAME(e.weekday, z[i].offset < 0 ? 0 : 1);
        SAME(e.yearday, z[i].offset < 0 ? 181 : 182);
    }
    zone(0, 1);
    const int64_t winter = 1704067200;
    CalendarExtra e;
    Calendar c = {.year = 7};
    TO_CALENDAR(&c, &e, &winter);
    SAME(e.summer, 0);
    SAME(TO_CALENDAR(&c, 0, &t), 0);
    const int64_t before = -1;
    c.year = 7;
    e.offset = 7;
    SAME(TO_CALENDAR(&c, &e, &before), 0x74);
    SAME(TO_CALENDAR(&c, &e, 0), 0x74);
    SAME(TO_CALENDAR(0, &e, &t), 0x74);
    CHECK(c.year == 7 && e.offset == 7, "nothing is written with an error");
}

static void clocks(void) {
    SAME(CALL(TI "13IsInitializedEv", 0), 0);
    SAME(CALL(TI "10InitializeEv", 0), 0);
    SAME(CALL(TI "13IsInitializedEv", 0), 1);
    SAME(CALL(TI "8FinalizeEv", 0), 0);
    SAME(CALL(TI "13IsInitializedEv", 0), 0);
    int64_t t = 0;
    SAME(CALL(TI "23StandardUserSystemClock14GetCurrentTimeEPNS0_9PosixTimeE", AT(&t)), 0);
    SAME(t, now_unix);
    t = 0;
    SAME(CALL(TI "26StandardNetworkSystemClock14GetCurrentTimeEPNS0_9PosixTimeE", AT(&t)), 0);
    SAME(t, now_unix);
    SAME(CALL(TI "26StandardNetworkSystemClock14GetCurrentTimeEPNS0_9PosixTimeE", 0), 0x74);
    now_ns = 12999999999ull;
    SAME(CALL(TI "19StandardSteadyClock3nowEv", 0), 12);
}

static int64_t at(const void *s, int offset) { int64_t v; memcpy(&v, (const char *)s + offset, 8); return v; }
static void snapshots(void) {
    uint8_t a[0xd8], b[0xd8];                    // by offset, as the game's inline code reads them
    memset(a, 0xcc, sizeof a);
    CALL(TI "13ClockSnapshotC1Ev", AT(a));
    CHECK(a[0] == 0 && a[0xcf] == 0 && a[0xd0] == 0xcc, "the constructor clears 0xd0 bytes");
    CALL(TI "13ClockSnapshotC1Ev", 0);
    SAME(CREATE(0), 0x74);
    now_unix = 1719792000;
    now_ns = 1000 * SECOND;
    last_once->state = 0;                        // reads the zone again
    zone(18000, 1);
    memset(a, 0xcc, sizeof a);
    SAME(CREATE(a), 0);
    SAME(a[0xd0], 0xcc);
    for (int i = 0; i < 2; i++) {                // the user's clock, then the network's
        SAME(at(a, 0x20 * i), 1719792000 - 1000);
        SAME(at(a, 0x20 * i + 8), 1000);
        CHECK(!memcmp(a + 0x20 * i + 16, a + 0x98, 16), "context %d is of the steady clock", i);
        SAME(at(a, 0x40 + 8 * i), 1719792000);
        CHECK(is(of_x0((uint64_t)at(a, 0x50 + 8 * i)), 2024, 6, 30, 20, 0, 0), "calendar %d", i);
        CHECK(!strcmp((char *)a + 0x60 + 0x18 * i + 8, "-04"), "zone %d", i);
    }
    SAME(at(a, 0x90), 1000);
    CHECK(at(a, 0x98) || at(a, 0xa0), "the steady clock has an id");
    CHECK(!strcmp((char *)a + 0xa8, "Etc/GMT+5"), "the place is %s", a + 0xa8);
    SAME(a[0xcc], 1);
    CHECK(!a[0xcd] && !a[0xce] && !a[0xcf], "the end");
    static const struct { long west; const char *place; } z[] = {{-7200, "Etc/GMT-2"}, {0, "UTC"}, {-19800, "UTC"}};
    for (int i = 0; i < 3; i++) {
        last_once->state = 0;
        zone(z[i].west, 0);
        CREATE(b);
        CHECK(!strcmp((char *)b + 0xa8, z[i].place), "west %ld is %s", z[i].west, b + 0xa8);
    }

#define SPAN(out, from, to) CALL(TI "20CalculateSpanBetweenEPNS_8TimeSpanERKNS0_13ClockSnapshotES5_", AT(out), AT(from), AT(to))
#define MOVED(from, to) CALL(TI "48CalculateStandardUserSystemClockDifferenceByUserERKNS0_13ClockSnapshotES3_", AT(from), AT(to))
    int64_t span = 5;
    now_ns += 90 * SECOND;
    now_unix += 90 + 3600;                       // the player set the clock an hour forward
    CREATE(b);
    SAME(SPAN(&span, a, b), 0);
    SAME(span, 90 * SECOND);
    SAME(SPAN(&span, b, a), 0);
    SAME(span, -90 * SECOND);
    SAME(MOVED(a, b), 3600 * SECOND);
    SAME(MOVED(b, a), -3600 * SECOND);
    SAME(SPAN(0, a, b), 0x74);
    SAME(SPAN(&span, 0, b), 0x74);
    SAME(SPAN(&span, a, 0), 0x74);
    CHECK(FATAL(MOVED(0, b)) && FATAL(MOVED(a, 0)), "a missing snapshot");
    b[0xa7] ^= 1;                                // the steady clock of another run
    span = 5;
    SAME(SPAN(&span, a, b), 0x18074);
    SAME(span, 5);
    SAME(MOVED(a, b), 3600 * SECOND);
    b[0x1f] ^= 1;                                // the user's clock was set in another run
    SAME(MOVED(a, b), 0);
    now_unix = -5;
    CHECK(FATAL(CREATE(b)), "a clock before 1970");
}

int main(void) {
    calendar();
    clocks();
    local();
    snapshots();
    DONE("system_time");
}
