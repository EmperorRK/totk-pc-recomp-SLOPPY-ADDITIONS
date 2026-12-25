// Runs the loading window's clock and hearts (runtime/start_clock.c, hearts.c) through made-up starts and checks what the
// player would see. Two starts in a row: the first leaves its loading-time.txt, the second reads it and is checked.
//   loadwin_pace.exe <first> <second> [csv]     first "none": a player's first start
// Until the game window opens, the share and the hearts never go back, never stand still for more than STILL_S, and the
// last quarter does not come. When it opens, at least AT_WINDOW of the row is there, unless the start was much faster
// than the one before. The text kept for the next start then reads back.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "hearts.h"
#include "start_clock.h"

#define TICK 0.033
#define STILL_S 2.0
// A start slow in everything but the game's own part, after one slow only there, is given more time than it takes: 28 of 48
#define AT_WINDOW 0.55

typedef struct { const char *name; Span stage[LW_STAGES]; } Start;   // LW_GAME ends when the game window opens
static const uint64_t TOTAL[LW_STAGES] = {[LW_SHADERS] = 5812, [LW_PIPELINES] = 8009};
static const Start STARTS[] = {
    {"warm", {{0.05, 0.45}, {0.45, 0.90}, {0.45, 1.40}, {0.90, 1.60}, {1.60, 2.50}, {2.70, 6.50}}},
    {"cold", {{0.05, 0.45}, {0.45, 0.90}, {0.45, 66.6}, {0.90, 1.60}, {1.60, 2.50}, {66.9, 70.7}}},      // files not cached
    {"pipes", {{0.05, 0.45}, {0.45, 0.90}, {0.45, 1.40}, {0.90, 1.60}, {1.60, 7.10}, {7.30, 11.1}}},     // pipelines anew
    {"slowgame", {{0.05, 0.45}, {0.45, 0.90}, {0.45, 1.40}, {0.90, 1.60}, {1.60, 2.50}, {2.70, 22.0}}},
    {"slow4", {{0.10, 1.80}, {1.80, 3.60}, {1.80, 5.60}, {3.60, 6.40}, {6.40, 10.0}, {10.8, 26.0}}},     // a slow PC
};

static double t;
static int failed;
static void check(int ok, const char *what, ...) {
    if (ok) return;
    va_list a;
    va_start(a, what);
    printf("FAIL at %.2f s: ", t);
    vprintf(what, a);
    printf("\n");
    va_end(a);
    failed = 1;
}

static uint64_t done_of(const Start *s, int stage) {
    double f = (t - s->stage[stage].from) / (s->stage[stage].to - s->stage[stage].from);
    return (uint64_t)(fmin(fmax(f, 0), 1) * (double)TOTAL[stage]);
}

// kept: read before and written after. before: the start before the checked one, NULL for the first of the two.
static void run(const Start *s, char *kept, size_t room, int checked, const Start *before, FILE *csv) {
    static uint32_t pixels[600 * 120];
    double window = s->stage[LW_GAME].to;
    StartClock clock;
    HeartRow row;
    StartView v = {0};
    start_clock_init(&clock, kept);
    start_clock_begin(&clock, LW_START, s->stage[LW_START].from);
    hearts_init(&row);
    double share = 0, place = 0, moved = 0;
    int state[LW_STAGES] = {1};
    t = 0;
    for (int i = 0; row.leaving < 0 || hearts_opacity(&row) > 0; i++, t += TICK) {
        for (int k = 0; k < LW_STAGES; k++) {
            if (!state[k] && t >= s->stage[k].from) {
                state[k] = 1, start_clock_begin(&clock, k, t);
                if (TOTAL[k]) start_clock_count(&clock, k, TOTAL[k], t);
            }
            if (state[k] == 1 && t >= s->stage[k].to && k != LW_GAME) {
                if (TOTAL[k]) start_clock_done(&clock, k, done_of(s, k), t);
                state[k] = 2, start_clock_end(&clock, k, t);
            }
        }
        if (t >= window && row.leaving < 0) {
            if (checked && !(before && window < 0.8 * before->stage[LW_GAME].to))
                check(row.quarters + row.part >= AT_WINDOW * HEART_QUARTERS, "%d quarters at the game window", row.quarters);
            start_clock_window(&clock, t);
            hearts_leave(&row);
        }
        int asks = i % 2 == 0 && row.leaving < 0;
        if (asks) {
            for (int k = 0; k < LW_STAGES; k++)
                if (state[k] == 1 && TOTAL[k]) start_clock_done(&clock, k, done_of(s, k), t);
            v = start_clock_view(&clock, t);
            if (csv) fprintf(csv, "%.3f,%.4f,%.4f,%d,%.3f,%.2f\n", t, v.share, row.shown, row.quarters, row.part, v.game_left_s);
        }
        double shown = row.shown;
        hearts_share(&row, v.share, TICK);
        if (i % 10 == 0) hearts_draw(&row, pixels, 600, 120, 300, 60, 1);
        if (!checked || row.leaving >= 0) continue;
        double now_at = row.quarters + row.part;
        check(v.share >= share && v.share < 1, "share %.4f after %.4f", v.share, share);
        check(row.shown >= shown, "shown %.4f after %.4f", row.shown, shown);
        check(now_at >= place - 1e-9, "the hearts went back: %.3f after %.3f", now_at, place);
        check(row.quarters < HEART_QUARTERS, "the last quarter came %.2f s early", window - t);
        if (now_at > place + 1e-6) moved = t;
        check(t - moved <= STILL_S, "the hearts stood still for %.2f s", t - moved);
        if (t - moved > STILL_S) moved = t;   // one line per halt
        share = v.share, place = now_at;
    }
    if (checked) check(row.quarters == HEART_QUARTERS, "%d quarters at the end", row.quarters);
    check(start_clock_keep(&clock, kept, room) > 0, "nothing kept");
    StartClock again;
    start_clock_init(&again, kept);
    check(again.kept_window > 0 && again.kept[LW_GAME].to > 0, "what was kept does not read back: %s", kept);
}

static const Start *find(const char *name) {
    for (size_t i = 0; i < sizeof STARTS / sizeof *STARTS; i++)
        if (!strcmp(STARTS[i].name, name)) return &STARTS[i];
    return NULL;
}

int main(int argc, char **argv) {
    const Start *first = argc > 1 ? find(argv[1]) : NULL, *second = argc > 2 ? find(argv[2]) : NULL;
    if (!second || (!first && strcmp(argv[1], "none"))) {
        fprintf(stderr, "usage: loadwin_pace <none|warm|cold|pipes|slowgame|slow4> <warm|cold|pipes|slowgame|slow4> [csv]\n");
        return 2;
    }
    char kept[512] = "";
    if (first) run(first, kept, sizeof kept, 0, NULL, NULL);
    FILE *csv = argc > 3 ? fopen(argv[3], "w") : NULL;
    if (csv) fprintf(csv, "t,share,shown,quarters,part,left\n");
    run(second, kept, sizeof kept, 1, first, csv);
    if (csv) fclose(csv);
    // Files a player can have: cut, empty or nonsense ones give the length alone or nothing, never a wrong timeline
    static const struct { const char *text; double window, game; } odd[] = {
        {"", 0, 0}, {"start_ms 0\n", 0, 0}, {"start_ms 9000\n", 9, 0}, {"nonsense", 0, 0}, {"start_ms 99999999\n", 0, 0},
        {"start_ms 9000\nstages_ms 0 1 2", 9, 0}, {"start_ms 9000\nstages_ms 0 1 1 2 2 3 3 4 4 5 6 9001\n", 9, 0},
        {"start_ms 9000\nstages_ms 0 1 1 2 2 3 3 4 4 5 6 9000\n", 9, 9}};
    for (size_t i = 0; i < sizeof odd / sizeof *odd; i++) {
        StartClock c;
        start_clock_init(&c, odd[i].text);
        check(c.kept_window == odd[i].window && c.kept[LW_GAME].to == odd[i].game, "odd file %d", (int)i);
    }
    printf("%s -> %s: %s\n", argv[1], argv[2], failed ? "FAIL" : "ok");
    return failed;
}
