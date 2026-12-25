// The start's clock (start_clock.h).
//
// loading-time.txt, in the profile folder:
//   start_ms <process start to game window>
//   stages_ms <begin> <end> per stage, 0 0 for one that did not run
// A file that cannot be read gives no estimate; one with a broken second line gives the length alone.
#include "start_clock.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define KNEE 0.95   // of a stage's kept length: from there on it is late

static double span_length(Span s) { return s.to - s.from; }

static int read_spans(const char *p, unsigned long long most, Span *out) {
    for (int s = 0; s < LW_STAGES; s++) {
        unsigned long long ms[2];
        for (int k = 0; k < 2; k++) {
            char *end;
            ms[k] = strtoull(p, &end, 10);
            if (end == p) return 0;
            p = end;
        }
        if (ms[1] < ms[0] || ms[1] > most) return 0;
        out[s] = (Span){(double)ms[0] / 1000, (double)ms[1] / 1000};
    }
    return 1;
}

void start_clock_init(StartClock *c, const char *kept) {
    *c = (StartClock){0};
    unsigned long long ms;
    if (!kept || sscanf(kept, "start_ms %llu", &ms) != 1 || !ms || ms >= 3600000) return;
    c->kept_window = (double)ms / 1000;
    static const char key[] = "stages_ms";
    const char *line = strstr(kept, key);
    Span spans[LW_STAGES];
    if (line && read_spans(line + sizeof key - 1, ms, spans)) memcpy(c->kept, spans, sizeof spans);
}

void start_clock_begin(StartClock *c, LwStage s, double now) {
    if (c->state[s] == STAGE_RUNS) return;
    c->state[s] = STAGE_RUNS;
    c->span[s] = (Span){now, now};
    c->work[s] = (Work){0};
}

void start_clock_end(StartClock *c, LwStage s, double now) {
    if (c->state[s] == STAGE_RUNS) c->span[s].to = now;
    c->state[s] = STAGE_OVER;
}

// ---- counted work
void start_clock_count(StartClock *c, LwStage s, uint64_t total, double now) {
    c->work[s] = (Work){.total = total, .since = now, .tick = -1, .left = -1, .asked = now};
}

// The time left at the tempo of the last twelve seconds; negative before two seconds and 3% of the work, which say little
static double at_tempo(const Work *w) {
    if (w->done >= w->total) return 0;
    int64_t first = w->tick - (TEMPO_TICKS - 1);
    if (first < 0) first = 0;
    double span = (double)(w->tick - first) / TEMPO_PER_S;
    uint64_t moved = w->done - w->at[first % TEMPO_TICKS];
    if (span < 2 || !moved || (double)w->done < 0.03 * (double)w->total) return -1;
    return (double)(w->total - w->done) * span / (double)moved;
}

void start_clock_done(StartClock *c, LwStage s, uint64_t done, double now) {
    Work *w = &c->work[s];
    w->done = done < w->total ? done : w->total;
    int64_t tick = (int64_t)((now - w->since) * TEMPO_PER_S);
    if (tick <= w->tick) return;
    // Ticks nobody asked at get the count of now
    int64_t from = w->tick + 1 > tick - TEMPO_TICKS + 1 ? w->tick + 1 : tick - TEMPO_TICKS + 1;
    for (int64_t t = from; t <= tick; t++) w->at[t % TEMPO_TICKS] = w->done;
    w->tick = tick;
    // Shown: the seconds go by, and what is new pulls it over within about three, so a burst of ready items does not
    // make the number jump
    double left = at_tempo(w), passed = now - w->asked;
    w->asked = now;
    if (left > 0 && w->left >= 0) {
        double was = fmax(w->left - passed, 0);
        left = was + (left - was) * fmin(passed / 3, 1);
    }
    w->left = left;
}

// ---- the time to the game window
// What a stage that ran for `ran` still needs: the rest of its kept length. A late one tells nothing about its end (a
// cold file cache, a driver without its cache), so its end moves on, at a quarter of the speed of time: the share then
// still rises, ever more slowly.
static double still_needs(double length, double ran) {
    double knee = KNEE * length;
    return ran < knee ? length - ran : length - knee + (ran - knee) / 4;
}

static int by_value(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

// How slow this start is against the kept ones, 1 to 2: the median over the stages that are over. A PC busy with other
// things slows them all; one slow stage alone (files not in the cache, pipelines built anew) says nothing about the rest.
static double slowness(const StartClock *c) {
    double factor[LW_STAGES];
    int n = 0;
    for (int s = 0; s < LW_GAME; s++) {
        double length = span_length(c->kept[s]);
        if (c->state[s] == STAGE_OVER && length >= 0.05) factor[n++] = span_length(c->span[s]) / length;
    }
    if (!n) return 1;
    qsort(factor, n, sizeof *factor, by_value);
    return fmin(fmax(factor[(n - 1) / 2], 1), 2);
}

static int game_waits_for(const StartClock *c, int s) {
    return s < LW_GAME && !(c->overlap && (s == LW_SHADERS || s == LW_PIPELINES));
}

// When a stage before the game's own start ends, as far as can be said now
static double end_of(const StartClock *c, int s, double now, double slow) {
    double length = span_length(c->kept[s]);
    switch (c->state[s]) {
    case STAGE_OVER: return c->span[s].to;
    case STAGE_RUNS: {
        double ran = now - c->span[s].from;
        const Work *w = &c->work[s];
        return now + (ran >= KNEE * length && w->total && w->left >= 0 ? w->left : still_needs(length, ran));
    }
    default: return c->kept[s].to > 0 ? fmax(c->kept[s].from, now) + length * slow : 0;
    }
}

// The game starts once the last of the stages it waits for is over, and the window comes a whole LW_GAME later. It is
// the latest end that counts, not each stage's kept distance to the window: a stage that was done long before the game
// started, beside a slow one, would else claim that the window is far.
static double to_window(const StartClock *c, double now) {
    if (c->kept[LW_GAME].to <= 0) return still_needs(c->kept_window, now);   // the length alone is known
    double slow = slowness(c), game = span_length(c->kept[LW_GAME]) * slow;
    if (c->state[LW_GAME] != STAGE_AHEAD) return still_needs(game, now - c->span[LW_GAME].from);
    double ready = now, kept_ready = 0;
    for (int s = 0; s < LW_GAME; s++)
        if (game_waits_for(c, s)) {
            ready = fmax(ready, end_of(c, s, now, slow));
            kept_ready = fmax(kept_ready, c->kept[s].to);
        }
    return ready - now + fmax(c->kept[LW_GAME].from - kept_ready, 0) + game;
}

// Without a kept start: every stage has a fixed share, filled by its count, or within a few seconds without one
static double share_of_stages(const StartClock *c, double now) {
    static const double part[LW_STAGES] = {
        [LW_START] = 0.05, [LW_GPU] = 0.05, [LW_FILES] = 0.15, [LW_SHADERS] = 0.35, [LW_PIPELINES] = 0.25, [LW_GAME] = 0.15};
    double sum = 0;
    for (int s = 0; s < LW_STAGES; s++) {
        double in = c->state[s] == STAGE_OVER;
        if (c->state[s] == STAGE_RUNS)
            in = c->work[s].total ? (double)c->work[s].done / (double)c->work[s].total : 1 - exp((c->span[s].from - now) / 4);
        sum += part[s] * in;
    }
    return sum;
}

StartView start_clock_view(StartClock *c, double now) {
    StartView v = {.stage = -1, .task_left_s = -1, .other = -1, .game_left_s = -1};
    // The furthest stage that runs is the one to name; the next one with a count goes beside it
    for (int s = LW_STAGES - 1; s >= 0; s--) {
        if (c->state[s] != STAGE_RUNS) continue;
        if (v.stage < 0) v.stage = s;
        else if (v.other < 0 && c->work[s].total) v.other = s;
    }
    if (v.stage < 0) v.stage = LW_GAME;
    const Work *w = &c->work[v.stage];
    if (w->total) v.done = w->done, v.total = w->total, v.task_left_s = w->left;
    if (v.other >= 0) v.other_done = c->work[v.other].done, v.other_total = c->work[v.other].total;

    double share;
    if (c->kept_window > 0) {
        double left = to_window(c, now);
        share = now / (now + left + 0.05);
        // The player waits for a counted stage at least as long as that says itself
        int waits = (v.stage == LW_SHADERS || v.stage == LW_PIPELINES) && game_waits_for(c, v.stage);
        v.game_left_s = waits ? fmax(left, v.task_left_s) : left;
    } else {
        share = share_of_stages(c, now);
    }
    // Never back and never still: behind what was shown, half of what is missing comes in twice the time the start has
    // taken so far. The end is the game window's.
    double passed = c->viewed > 0 ? now - c->viewed : 0;
    double creep = 1 - (1 - c->share) * exp2(-passed / (2 * fmax(now, 5)));
    c->viewed = now;
    v.share = c->share = fmin(fmax(share, creep), 0.995);
    return v;
}

// ---- the end
void start_clock_window(StartClock *c, double now) {
    c->window = now;
    for (int s = 0; s < LW_STAGES; s++)
        if (c->state[s] != STAGE_AHEAD) start_clock_end(c, s, now);
}

size_t start_clock_keep(const StartClock *c, char *out, size_t room) {
    if (c->window <= 0) return 0;
    double window = c->kept_window > 0 ? (c->window + c->kept_window) / 2 : c->window;
    int n = snprintf(out, room, "start_ms %llu\nstages_ms", (unsigned long long)(window * 1000));
    for (int s = 0; s < LW_STAGES; s++) {
        Span k = c->kept[s];
        if (c->state[s] == STAGE_OVER) {
            Span mine = c->span[s];
            k = k.to > 0 ? (Span){(mine.from + k.from) / 2, (mine.to + k.to) / 2} : mine;
        }
        k.to = fmin(k.to, window), k.from = fmin(k.from, k.to);
        if ((size_t)n < room)
            n += snprintf(out + n, room - n, " %llu %llu", (unsigned long long)(k.from * 1000), (unsigned long long)(k.to * 1000));
    }
    if ((size_t)n + 1 >= room) return 0;
    out[n++] = '\n', out[n] = 0;
    return (size_t)n;
}
