// The numbers about even motion and the spacing of generated pairs (runtime/vk_shown.c): each line of the log against the
// same numbers worked out from a plain list of what was shown, and the spacing against what a steady and an uneven game
// must give.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "vk.h"
#include "vk_fg.h"
#include "vk_shown.h"

#define CHECK(c) ((c) ? (void)0 : (printf("shown_test.c:%d: %s\n", __LINE__, #c), exit(1)))
#define NEAR(a, b, by) (fabs((double)(a) - (double)(b)) <= (by) ? (void)0 : \
                        (printf("shown_test.c:%d: %s is %f, not %f\n", __LINE__, #a, (double)(a), (double)(b)), exit(1)))

static uint64_t rng = 88172645463325252ull;
static uint64_t rnd(void) { rng ^= rng << 13, rng ^= rng >> 7; return rng ^= rng << 17; }
static double real(double lo, double hi) { return lo + (hi - lo) * (double)(rnd() % 1000000) / 1e6; }

// ---- what lies around the module
unsigned rt_trace;
static uint64_t now, gpu_end;
static int64_t world = 5000000;
static int generating = 1, lines;
static char said[4096];
uint64_t kern_now_ns(void) { return now; }
uint64_t vk_gpu_last_end_ns(void) { return gpu_end; }
int64_t frame_step_world_us(void) { return world; }
int vk_fg_active(void) { return generating; }
void rt_log(const char *f, ...) {
    va_list a;
    va_start(a, f);
    vsnprintf(said, sizeof said, f, a);
    va_end(a);
    lines++;
}

// ---- plain statistics of a list
typedef struct { double v[20000]; int n; } List;
static void put(List *l, double v) { CHECK(l->n < 20000); l->v[l->n++] = v; }
static double mean(const List *l) { double s = 0; for (int i = 0; i < l->n; i++) s += l->v[i]; return l->n ? s / l->n : 0; }
static double spread(const List *l) {
    double m = mean(l), s = 0;
    for (int i = 0; i < l->n; i++) s += (l->v[i] - m) * (l->v[i] - m);
    return l->n ? sqrt(s / l->n) : 0;
}
static int less(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return (x > y) - (x < y); }
static double sorted_at(const List *l, int from_top) {
    static double s[20000];
    memcpy(s, l->v, sizeof *s * (size_t)l->n);
    qsort(s, (size_t)l->n, sizeof *s, less);
    return l->n ? s[l->n - 1 - from_top] : 0;
}
static double high(const List *l) { return sorted_at(l, l->n / 100); }   // so many are longer

static void series(void) {
    static Series s;
    static List l;
    const int sizes[] = {0, 1, 2, 99, 100, 101, 250, 5000};
    for (unsigned k = 0; k < sizeof sizes / sizeof *sizes; k++) {
        memset(&s, 0, sizeof s), l.n = 0;
        for (int i = 0; i < sizes[k]; i++) {
            double v = rnd() % 50 ? real(5, 25) : real(0, 99);
            series_add(&s, v), put(&l, v);
        }
        CHECK(s.n == (uint64_t)l.n);
        NEAR(series_mean(&s), mean(&l), 1e-6);
        NEAR(series_spread(&s), spread(&l), 1e-5);
        NEAR(s.most, sorted_at(&l, 0), 0);
        double up = series_high(&s) - high(&l);   // the bin's upper end
        CHECK(l.n ? up >= 0 && up <= SERIES_BIN_MS + 1e-9 : up == 0);
    }
    memset(&s, 0, sizeof s);
    series_add(&s, -3), series_add(&s, 1e9), series_add(&s, SERIES_BINS * SERIES_BIN_MS);   // outside the bins
    CHECK(s.bin[0] == 1 && s.bin[SERIES_BINS - 1] == 2);
    NEAR(series_high(&s), SERIES_BINS * SERIES_BIN_MS, 1e-9);
}

static void pace(void) {
    PairPace p = {0};
    uint64_t t = 50000000;
    CHECK(pair_second_at(&p, t) == 0);   // nothing is known yet: at once
    t += 16000000;
    CHECK(pair_second_at(&p, t) == t + 8000000);
    t += 26000000;                       // one tenth of what changed
    CHECK(pair_second_at(&p, t) == t + 8500000);
    t += 100000000;                      // a load says nothing about the pace
    CHECK(pair_second_at(&p, t) == t + 8500000);
    p.last = 0;                          // a frame alone came between
    t += 40000000;
    CHECK(pair_second_at(&p, t) == t + 8500000);
    for (int i = 0; i < 200; i++) pair_second_at(&p, t += 20000000);
    t += 20000000;
    NEAR(pair_second_at(&p, t) - t, 10000000, 2);
}

// ---- the pictures shown with frame generation
typedef struct { List each, second, generated; uint64_t first, last, pairs, alone; double gpu, late; } Told;
static void line_is(const Told *t, const char *of) {
    double fps, drawn, seconds, v[9];
    unsigned long long pairs, alone;
    char what[2][32];
    CHECK(sscanf(said, "fg present %31s %31[^:]: %lf fps shown, %lf drawn (%llu frames as pairs, %llu alone) over %lf s; intervals "
                 "mean %lf sd %lf p99 %lf ms; generated to game's %lf sd %lf, game's to generated %lf sd %lf; waited for the "
                 "GPU %lf ms a pair, game's frame late %lf ms a pair (means)", what[0], what[1], &fps, &drawn, &pairs, &alone,
                 &seconds, &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7], &v[8]) == 16);
    CHECK(!strncmp(of, what[0], strlen(what[0])));
    double s = (double)(t->last - t->first) / 1e9;
    NEAR(seconds, s, 0.051);
    NEAR(fps, (t->each.n + 1) / s, 0.051), NEAR(drawn, (double)(t->pairs + t->alone) / s, 0.051);
    CHECK(pairs == t->pairs && alone == t->alone);
    NEAR(v[0], mean(&t->each), 0.0006), NEAR(v[1], spread(&t->each), 0.0006);
    CHECK(v[2] + 0.006 >= high(&t->each) && v[2] - 0.056 <= high(&t->each));
    NEAR(v[3], mean(&t->second), 0.0006), NEAR(v[4], spread(&t->second), 0.0006);
    NEAR(v[5], mean(&t->generated), 0.0006), NEAR(v[6], spread(&t->generated), 0.0006);
    NEAR(v[7], t->gpu / (double)t->pairs, 0.0006), NEAR(v[8], t->late / (double)t->pairs, 0.0006);
}

static void shown(void) {
    static Told lately, run;
    Told *const both[] = {&lately, &run};
    uint64_t before = 0;
    int second = 0;
    now = 77000000000;
    shown_log_run();
    CHECK(!lines);   // nothing was shown
    for (int i = 0; i < 7000; i++) {
        int kind = second ? SHOWN_SECOND : rnd() % 5 ? SHOWN_GENERATED : SHOWN_ALONE;
        second = kind == SHOWN_GENERATED;
        now += (uint64_t)(rnd() % 400 ? real(3e6, 14e6) : real(95e6, 400e6));
        generating = i % 1000 != 500;            // off for a moment: not counted
        world = i % 1500 > 1490 ? -1 : 5000000;  // the title screen
        int had = lines;
        shown_picture(kind, now);
        if (!generating) { CHECK(lines == had); continue; }
        if (world <= 0) { CHECK(lines == had); before = 0; continue; }
        double gpu = real(0, 3), late = real(0, 1);
        for (int k = 0; k < 2; k++) {
            Told *t = both[k];
            if (!t->first) t->first = now;
            double ms = (double)(now - before) / 1e6;
            if (before && ms < 100) {
                put(&t->each, ms);
                if (kind == SHOWN_SECOND) put(&t->second, ms);
                if (kind == SHOWN_GENERATED) put(&t->generated, ms);
            }
            t->last = now, t->pairs += kind == SHOWN_SECOND, t->alone += kind == SHOWN_ALONE;
        }
        before = now;
        if (lately.each.n == 2400) {
            CHECK(lines == had + 1);
            line_is(&lately, "last");
            memset(&lately, 0, sizeof lately);
        } else {
            CHECK(lines == had);
        }
        if (kind == SHOWN_SECOND) {   // told once the pair is out
            shown_pair_waited(gpu, late);
            for (int k = 0; k < 2; k++) both[k]->gpu += gpu, both[k]->late += late;
        }
    }
    CHECK(lines == 2);
    shown_log_run();
    CHECK(lines == 3);
    line_is(&run, "over");
}

// ---- the way of each frame
#define FRAMES 1400
typedef struct { FrameWay w; uint64_t number; } Frame;
static Frame f[FRAMES + 1];

static uint64_t on_screen(int i) { return f[i].w.handed > f[i].w.drawn ? f[i].w.handed : f[i].w.drawn; }
static double ms(uint64_t a, uint64_t b) { return ((double)b - (double)a) / 1e6; }

static void timing_line(int last) {   // the 120 frames up to it
    static List call, show, drawn, step, off, delay;
    List *const all[] = {&call, &show, &drawn, &step, &off, &delay};
    double busy = 0, most = 0;
    for (int i = 0; i < 6; i++) all[i]->n = 0;
    for (int i = last - 119; i <= last; i++) {
        double c = ms(f[i - 1].w.called, f[i].w.called), s = ms(on_screen(i - 1), on_screen(i));
        if (c > 100 || s > 100) continue;
        put(&call, c), put(&show, s), put(&drawn, ms(f[i - 1].w.drawn, f[i].w.drawn)), put(&step, f[i].w.step * 1e3);
        put(&off, fabs(f[i].w.step * 1e3 - s)), put(&delay, ms(f[i].w.called, on_screen(i)));
        int k = 0;
        for (int j = i > 4 ? i - 4 : 1; j < i; j++) k += f[j].w.drawn > f[i].w.called;
        busy += k, most = k > most ? k : most;
    }
    int n, deepest;
    double v[16], o[2], d[2], u, w;
    CHECK(sscanf(said, "present timing: %d presents, mean/sd/p99/max ms: call %lf/%lf/%lf/%lf, shown %lf/%lf/%lf/%lf, gpu done "
                 "%lf/%lf/%lf/%lf, step %lf/%lf/%lf/%lf; |step - shown| mean %lf p99 %lf; call to shown %lf max %lf; unfinished "
                 "at the call %lf max %d; world %lf s", &n, &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7], &v[8], &v[9],
                 &v[10], &v[11], &v[12], &v[13], &v[14], &v[15], &o[0], &o[1], &d[0], &d[1], &u, &deepest, &w) == 24);
    CHECK(n == call.n && n > 100);
    for (int i = 0; i < 4; i++) {
        NEAR(v[4 * i], mean(all[i]), 0.0051), NEAR(v[4 * i + 1], spread(all[i]), 0.0051);
        CHECK(v[4 * i + 2] + 0.006 >= high(all[i]) && v[4 * i + 2] - 0.056 <= fmax(high(all[i]), 0));
        NEAR(v[4 * i + 3], fmax(sorted_at(all[i], 0), 0), 0.0051);
    }
    NEAR(o[0], mean(&off), 0.0051), CHECK(fabs(o[1] - high(&off)) < 0.06);
    NEAR(d[0], mean(&delay), 0.0051), NEAR(d[1], sorted_at(&delay, 0), 0.0051);
    NEAR(u, busy / n, 0.0051), CHECK(deepest == (int)most && most >= 1), NEAR(w, 5, 0.001);
}

static void frame_line(int i) {
    unsigned long long no;
    double v[9];
    CHECK(sscanf(said, "present: frame %llu shown %lf ms after the last, called %lf ms, handed over %lf ms, drawn %lf ms after it; "
                 "step %lf ms; waited %lf ms, %lf ms past its slot, ready wait %lf ms", &no, &v[0], &v[1], &v[2], &v[3], &v[4],
                 &v[5], &v[6], &v[7]) == 9);
    const FrameWay *a = &f[i - 1].w, *b = &f[i].w;
    CHECK(no == b->frame);
    NEAR(v[0], ms(on_screen(i - 1), on_screen(i)), 0.0006), NEAR(v[1], ms(a->called, b->called), 0.0006);
    NEAR(v[2], ms(a->handed, b->handed), 0.0006), NEAR(v[3], ms(a->drawn, b->drawn), 0.0006), NEAR(v[4], b->step * 1e3, 0.0006);
    NEAR(v[5], ms(b->queued, b->handed), 0.0006), NEAR(v[7], ms(b->queued, b->ready), 0.0006);
    NEAR(v[6], b->slot && b->handed > b->slot ? ms(b->slot, b->handed) : 0, 0.0006);
}

static void ways(void) {
    CHECK((rt_trace = 0, !way_wanted()) && (rt_trace = RT_TRACE_PERF, way_wanted()) && (rt_trace = RT_TRACE_PRESENT, way_wanted()));
    world = 5000000;
    uint64_t t = 500000000000;
    for (int i = 1; i <= FRAMES; i++) {
        FrameWay *w = &f[i].w;
        t += (uint64_t)(rnd() % 90 ? real(12e6, 20e6) : 130e6);
        *w = (FrameWay){.frame = 1000 + (uint64_t)i, .slot = rnd() % 4 ? t + 6000000 : 0, .called = t, .step = real(0.012, 0.02)};
        w->queued = t + (uint64_t)real(1e6, 3e6), w->ready = w->queued + (uint64_t)real(0, 2e6);
        w->handed = t + (uint64_t)real(5e6, 9e6);
        w->drawn = t + (uint64_t)(i % 7 ? real(3e6, 12e6) : 25e6);   // some still busy at the next call
        if (w->drawn < f[i - 1].w.drawn) w->drawn = f[i - 1].w.drawn + 1000;
        f[i].number = way_open(&(FrameWay){.frame = w->frame, .slot = w->slot, .called = w->called, .step = w->step,
                                           .handed = 1, .drawn = 1});   // what is left in there does not count
        CHECK(f[i].number == (uint64_t)i);
        // Its hand-over is late where the frame is held for its slot: after its drawing was told, and the next frame's.
        if (i > 1) way_handed(f[i - 1].number, f[i - 1].w.queued, f[i - 1].w.ready, f[i - 1].w.handed);
        rt_trace = i % 3 == 0 ? RT_TRACE_PERF : i % 3 == 1 ? RT_TRACE_PRESENT : RT_TRACE_PERF | RT_TRACE_PRESENT;
        // The GPU's stamp counts when it is of now; else the thread's own clock.
        int stamp = i % 5;
        now = stamp == 0 ? w->drawn : stamp == 4 ? w->drawn : w->drawn + 700000;
        gpu_end = stamp == 0 ? 0 : stamp == 4 ? (i & 8 ? now + 5 : now - 60000000) : w->drawn;
        int had = lines, each = i >= 4 && (rt_trace & RT_TRACE_PRESENT), sum = i % 120 == 0 && i > 122 && (rt_trace & RT_TRACE_PERF);
        way_drawn((void *)(uintptr_t)i);
        CHECK(lines == had + each + sum);
        if (sum) timing_line(i - 2);
        if (each && !sum) frame_line(i - 2);
    }
}

// A frame that was never handed over, or never drawn, is left out, also where an older one had its place.
static void ways_open(void) {
    rt_trace = RT_TRACE_PRESENT;
    uint64_t n = 0;
    int had = lines;
    for (int i = 0; i < 6; i++) {
        n = way_open(&(FrameWay){.frame = 1, .called = 5});
        way_drawn((void *)(uintptr_t)n);
    }
    CHECK(lines <= had + 3);   // of the frames before these
    had = lines;
    for (int i = 0; i < 4; i++) {
        n = way_open(&(FrameWay){.frame = 1, .called = 5});
        way_drawn((void *)(uintptr_t)n);
    }
    CHECK(lines == had);
    for (int i = 0; i < 12; i++) {
        n = way_open(&(FrameWay){.frame = 1, .called = 5, .handed = 1, .drawn = 1});
        if (i < 6) way_drawn((void *)(uintptr_t)n);
        else way_handed(n, 1, 2, 3);
    }
    way_drawn((void *)(uintptr_t)(n + 1));
    CHECK(lines == had);
}

int main(void) {
    series();
    pace();
    shown();
    ways();
    ways_open();
    printf("series, pair spacing, %d lines of the log\n", lines);
    return 0;
}
