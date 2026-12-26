// Runs runtime/vk_landing.c against a plain list of everything that was noted, searched from end to end.
// Compile with a runtime file's flags: clang <flags> tests/landing_test.c runtime/vk_landing.c <platform> -o t && ./t
#include "vk_landing.h"
#include "platform/platform.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { printf("line %d: %s\n", __LINE__, #c); fflush(stdout); _Exit(1); } } while (0)
void rt_fatal(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); puts(" (fatal)"); fflush(stdout); _Exit(2); }
void rt_log(const char *f, ...) { (void)f; }

static uint64_t x = 88172645463325252ull;
static uint32_t rnd(uint32_t n) { x ^= x << 13, x ^= x >> 7, x ^= x << 17; return (uint32_t)(x >> 24) % n; }

typedef struct { uint64_t lo, hi, value, part; int plain; } W;
static W all[200000];
static int n;

static Landing newest(uint64_t lo, uint64_t hi, uint64_t done, uint64_t below) {
    Landing l = {0};
    for (int i = 0; i < n; i++)
        if (all[i].lo < hi && all[i].hi > lo && all[i].value > done && all[i].value < below && all[i].value > l.value) l.value = all[i].value;
    int unknown = 0;
    for (int i = 0; i < n; i++) {
        if (all[i].lo >= hi || all[i].hi <= lo || all[i].value <= done) continue;
        if (all[i].value < l.value) l.older = 1;
        if (all[i].value != l.value) continue;
        l.plain |= all[i].plain, unknown |= !all[i].part;
        if (all[i].part > l.part) l.part = all[i].part;
    }
    if (unknown) l.part = 0;
    return l;
}
static uint64_t part_before(uint64_t lo, uint64_t hi, uint64_t value, uint64_t part) {
    uint64_t p = 0;
    for (int i = 0; i < n; i++)
        if (all[i].lo < hi && all[i].hi > lo && all[i].value == value && all[i].part < part && all[i].part > p) p = all[i].part;
    return p;
}

static void put(uint64_t lo, uint64_t hi, uint64_t value, uint64_t part, int plain) {
    CHECK(n < (int)(sizeof all / sizeof *all));
    all[n++] = (W){lo, hi, value, part, plain};
    land_put(lo, hi, value, part, plain);
}

int main(void) {
    uint64_t value = 10, done = 5, part = 100, joined;
    int peak, found = 0, older = 0, mine = 0;
    // Few enough writes that none are joined: every answer is exact
    for (int step = 0; step < 300000; step++) {
        uint32_t space = step / 5000 & 1 ? 1 << 20 : 4000;
        uint64_t lo = 1000 + rnd(space), hi = lo + 1 + rnd(rnd(6) ? 200 : space / 4);
        if (rnd(3) == 0) lo &= ~63ull, hi = lo + 64;
        switch (rnd(12)) {
        case 0: if (rnd(4) == 0) part++; break;
        case 1:
            if (rnd(12) == 0) value++, part++;
            if (rnd(10) == 0) done += rnd(3);
            if (done >= value) done = value - 1;
            break;
        case 2: case 3: case 4:
            put(lo, hi, rnd(20) ? value : value + 1, rnd(12) ? part : 0, rnd(5) == 0);
            break;
        case 5: if (n) { W w = all[n - 1 - rnd(n < 20 ? n : 20)]; if (w.value > done) put(w.lo, w.hi, w.value, w.part, rnd(5) == 0); } break;
        case 6: put(lo, lo, value, part, 1), n--; break;
        case 7: {
            uint64_t p = rnd(3) ? part : part + 1, v = rnd(9) ? value : value + 1, a = part_before(lo, hi, v, p);
            CHECK(land_part_before(lo, hi, v, p) == a);
            mine += a > 0;
            break;
        }
        default: {
            uint64_t below = rnd(3) ? value : rnd(2) ? value - rnd(3) : UINT64_MAX;
            Landing a = newest(lo, hi, done, below), b = land_newest(lo, hi, done, below);
            CHECK(a.value == b.value && a.part == b.part && a.plain == b.plain && a.older == b.older);
            found += a.value > 0, older += a.older;
            int k = 0;
            for (int i = 0; i < n; i++) if (all[i].value > done) all[k++] = all[i];
            n = k;
        }
        }
    }
    land_stats(&peak, &joined);
    printf("%d found, %d with an older one, %d in earlier parts, at most %d writes\n", found, older, mine, peak);
    CHECK(!joined && found > 20000 && older > 5000 && mine > 3000);

    // Too many: answers may name more than was written, never less
    n = 0, done = value += 10;
    for (int step = 0; step < 24000; step++) {
        uint64_t lo = 64 * (uint64_t)rnd(1 << 16), v = done + 1 + rnd(2);
        if (rnd(300) == 0) part++;
        put(lo, lo + 1 + rnd(100), v, rnd(500) ? part : 0, 0);
        if (rnd(20)) continue;
        lo = 64 * (uint64_t)rnd(1 << 16);
        Landing a = newest(lo, lo + 300, done, UINT64_MAX), b = land_newest(lo, lo + 300, done, UINT64_MAX);
        CHECK(b.value >= a.value && b.older >= a.older);
        if (a.value && a.value == b.value) CHECK(!b.part || (a.part && b.part >= a.part));
        uint64_t p = part_before(lo, lo + 300, v, part), q = land_part_before(lo, lo + 300, v, part);
        CHECK(q >= p && q < part);
    }
    land_stats(&peak, &joined);
    printf("joined %llu times, at most %d writes\n", (unsigned long long)joined, peak);
    CHECK(joined > 4 && peak <= 2 * 2048);
    Landing l = land_newest(0, UINT64_MAX, done + 2, UINT64_MAX);
    CHECK(!l.value && !land_part_before(0, UINT64_MAX, done + 1, UINT64_MAX));
    land_reset();
    land_put(1, 2, 3, 4, 1);
    CHECK(land_newest(1, 2, 0, 9).value == 3);
    land_reset();

    // The ranges read last
    uint64_t now = 100;
    CHECK(!land_read_known(0, 0, 0) && !land_read_known(5, 64, now));
    for (int i = 0; i < 64; i++) land_read_note(i * 64u, 64, now + (uint64_t)i);
    CHECK(land_read_known(0, 64, now + 64) && !land_read_known(0, 64, now + 65) && !land_read_known(0, 32, now) && !land_read_known(1, 64, now));
    land_read_note(640, 64, now + 63);          // again: takes no other's place
    CHECK(land_read_known(0, 64, now + 64));
    land_read_note(0, 64, now + 64);
    CHECK(land_read_known(64, 64, now + 64));
    land_read_note(9999, 64, now + 64);         // in place of the oldest
    CHECK(!land_read_known(64, 64, now + 64) && land_read_known(128, 64, now + 64) && land_read_known(0, 64, now + 100));
    land_reset();
    CHECK(!land_read_known(0, 64, now + 64));
    puts("ok");
    return 0;
}
