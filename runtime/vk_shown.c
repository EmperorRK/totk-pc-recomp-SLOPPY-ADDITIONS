// When pictures reach the screen: see vk_shown.h.
#include "vk_shown.h"

#include <math.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"
#include "vk.h"
#include "vk_fg.h"

void series_add(Series *s, double ms) {
    double at = ms / SERIES_BIN_MS;
    s->bin[at < 0 ? 0 : at >= SERIES_BINS ? SERIES_BINS - 1 : (int)at]++;
    s->n++, s->sum += ms, s->squares += ms * ms;
    if (ms > s->most) s->most = ms;
}

double series_mean(const Series *s) { return s->n ? s->sum / (double)s->n : 0; }

double series_spread(const Series *s) {
    double m = series_mean(s), v = s->n ? s->squares / (double)s->n - m * m : 0;
    return v > 0 ? sqrt(v) : 0;
}

double series_high(const Series *s) {
    uint64_t over = s->n / 100;   // so many may be longer
    int b = SERIES_BINS - 1;
    for (; b > 0 && s->bin[b] <= over; b--) over -= s->bin[b];
    return s->n ? (b + 1) * SERIES_BIN_MS : 0;
}

uint64_t pair_second_at(PairPace *p, uint64_t now) {
    double since = p->last ? (double)(now - p->last) : 0;
    p->last = now;
    if (since > 0 && since < 100e6)   // a longer one is a load or a hitch
        p->apart = p->apart > 0 ? p->apart * 0.9 + since * 0.1 : since;
    return p->apart > 0 ? now + (uint64_t)(p->apart / 2) : 0;
}

// ---- frame generation

typedef struct {
    Series each, to_second, to_generated;   // between any two pictures; before the game's of a pair; before a generated one
    uint64_t first, last, pairs, alone;
    double gpu_ms, late_ms;
} Shown;
static Shown now_, run;   // since the last line, over the run
static uint64_t before;   // the last picture; 0: none that counts
#define SHOWN_LINE 2400

static void shown_line(const Shown *s, const char *of) {
    double seconds = (double)(s->last - s->first) / 1e9, pairs = s->pairs ? (double)s->pairs : 1;
    if (!s->each.n || s->last <= s->first) return;
    rt_log("fg present %s: %.1f fps shown, %.1f drawn (%llu frames as pairs, %llu alone) over %.1f s; intervals mean %.3f "
           "sd %.3f p99 %.2f ms; generated to game's %.3f sd %.3f, game's to generated %.3f sd %.3f; waited for the GPU "
           "%.3f ms a pair, game's frame late %.3f ms a pair (means)", of, (double)(s->each.n + 1) / seconds,
           (double)(s->pairs + s->alone) / seconds, (unsigned long long)s->pairs, (unsigned long long)s->alone, seconds,
           series_mean(&s->each), series_spread(&s->each), series_high(&s->each), series_mean(&s->to_second),
           series_spread(&s->to_second), series_mean(&s->to_generated), series_spread(&s->to_generated),
           s->gpu_ms / pairs, s->late_ms / pairs);
}

static void shown_add(Shown *s, int kind, uint64_t now) {
    if (!s->first) s->first = now;
    if (before && now - before < 100000000) {
        double ms = (double)(now - before) / 1e6;
        series_add(&s->each, ms);
        if (kind != SHOWN_ALONE) series_add(kind == SHOWN_SECOND ? &s->to_second : &s->to_generated, ms);
    }
    s->last = now;
    s->pairs += kind == SHOWN_SECOND, s->alone += kind == SHOWN_ALONE;
}

void shown_picture(int kind, uint64_t now) {
    if (!vk_fg_active()) return;
    if (frame_step_world_us() <= 0) { before = 0; return; }   // the title screen or the first load
    shown_add(&now_, kind, now), shown_add(&run, kind, now);
    before = now;
    if (now_.each.n >= SHOWN_LINE) shown_line(&now_, "last presents"), memset(&now_, 0, sizeof now_);
}

void shown_pair_waited(double gpu_ms, double late_ms) {
    now_.gpu_ms += gpu_ms, run.gpu_ms += gpu_ms;
    now_.late_ms += late_ms, run.late_ms += late_ms;
}

void shown_log_run(void) { shown_line(&run, "over the run"); }

// ---- the way of each frame

#define WAYS 512   // far more frames than can be on their way
#define WAY_LINE 120
static FrameWay way[WAYS];   // by number; the present thread writes, the completion thread writes drawn and reads
static uint64_t ways;        // the present thread's

int way_wanted(void) { return (rt_trace & (RT_TRACE_PERF | RT_TRACE_PRESENT)) != 0; }

uint64_t way_open(const FrameWay *w) {
    uint64_t number = ++ways;
    way[number % WAYS] = *w;
    __atomic_store_n(&way[number % WAYS].handed, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&way[number % WAYS].drawn, 0, __ATOMIC_RELEASE);
    return number;
}

void way_handed(uint64_t number, uint64_t queued, uint64_t ready, uint64_t now) {
    FrameWay *w = &way[number % WAYS];
    w->queued = queued, w->ready = ready;
    __atomic_store_n(&w->handed, now, __ATOMIC_RELEASE);
}

static uint64_t drawn_at(uint64_t number) { return __atomic_load_n(&way[number % WAYS].drawn, __ATOMIC_ACQUIRE); }

// Frame `number` if it is on the screen: when, and the rest of its way.
static int on_screen(uint64_t number, FrameWay *w, uint64_t *when) {
    const FrameWay *from = &way[number % WAYS];
    uint64_t handed = __atomic_load_n(&from->handed, __ATOMIC_ACQUIRE), drawn = drawn_at(number);
    if (!handed || !drawn) return 0;
    *w = *from;
    *when = handed > drawn ? handed : drawn;
    return 1;
}

static double ms_from(uint64_t a, uint64_t b) { return (double)(int64_t)(b - a) / 1e6; }

static void way_line(uint64_t last) {   // of the 120 frames up to `last`
    static Series call, shown, drawn, step, off, delay;
    Series *const all[] = {&call, &shown, &drawn, &step, &off, &delay};
    double unfinished = 0;
    int most = 0;
    for (unsigned i = 0; i < sizeof all / sizeof *all; i++) memset(all[i], 0, sizeof *all[i]);
    for (uint64_t n = last - WAY_LINE + 1; n <= last; n++) {
        FrameWay a, b;
        uint64_t at, bt;
        if (!on_screen(n - 1, &a, &at) || !on_screen(n, &b, &bt) || b.called <= a.called) continue;
        double calls = ms_from(a.called, b.called), shows = ms_from(at, bt);
        if (calls > 100 || shows > 100) continue;   // a load or a menu's hitch
        series_add(&call, calls), series_add(&shown, shows), series_add(&drawn, ms_from(a.drawn, b.drawn));
        series_add(&step, b.step * 1e3), series_add(&off, fabs(b.step * 1e3 - shows));
        series_add(&delay, ms_from(b.called, bt));
        int waiting = 0;   // frames the GPU was still busy with when the game called
        for (uint64_t k = n > 4 ? n - 4 : 1; k < n; k++) waiting += drawn_at(k) > b.called;
        unfinished += waiting;
        if (waiting > most) most = waiting;
    }
    if (!call.n) return;
#define FOUR(s) series_mean(&(s)), series_spread(&(s)), series_high(&(s)), (s).most
    rt_log("present timing: %d presents, mean/sd/p99/max ms: call %.2f/%.2f/%.2f/%.2f, shown %.2f/%.2f/%.2f/%.2f, gpu done "
           "%.2f/%.2f/%.2f/%.2f, step %.2f/%.2f/%.2f/%.2f; |step - shown| mean %.2f p99 %.2f; call to shown %.2f max %.2f; "
           "unfinished at the call %.2f max %d; world %.1f s", (int)call.n, FOUR(call), FOUR(shown), FOUR(drawn), FOUR(step),
           series_mean(&off), series_high(&off), series_mean(&delay), delay.most, unfinished / (double)call.n, most,
           (double)frame_step_world_us() / 1e6);
#undef FOUR
}

// The reports look two frames back: the hand-over of those is over even when this frame is still held for its slot.
void way_drawn(void *arg) {
    uint64_t number = (uint64_t)(uintptr_t)arg, now = kern_now_ns(), gpu = vk_gpu_last_end_ns();
    // The GPU's own time stamp of its last work, for this thread may wake late. No stamp (0) and one from after now are
    // as far away as an old one.
    __atomic_store_n(&way[number % WAYS].drawn, now - gpu < 50000000 ? gpu : now, __ATOMIC_RELEASE);
    if (number < 4) return;
    FrameWay a, b;
    uint64_t at, bt;
    if ((rt_trace & RT_TRACE_PRESENT) && on_screen(number - 3, &a, &at) && on_screen(number - 2, &b, &bt))
        rt_log("present: frame %llu shown %.3f ms after the last, called %.3f ms, handed over %.3f ms, drawn %.3f ms after "
               "it; step %.3f ms; waited %.3f ms, %.3f ms past its slot, ready wait %.3f ms", (unsigned long long)b.frame,
               ms_from(at, bt), ms_from(a.called, b.called), ms_from(a.handed, b.handed), ms_from(a.drawn, b.drawn),
               b.step * 1e3, ms_from(b.queued, b.handed), b.slot && b.handed > b.slot ? ms_from(b.slot, b.handed) : 0.0,
               ms_from(b.queued, b.ready));
    if ((rt_trace & RT_TRACE_PERF) && number % WAY_LINE == 0 && number > WAY_LINE + 2) way_line(number - 2);
}
