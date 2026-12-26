// Frame timing: what the threads behind a frame waited for, how many frames took how long, and the log lines about it.
//
// Any thread adds to `live`, totals that only grow. At each present the render thread reads them; the difference to
// the last reading is that frame (PerfFrame), and everything else is made of frames:
//   - the summary, always on: a `frametime:` line for each minute of play and for the rest at exit, with the slowest
//     frames;
//   - TOTK_TRACE=perf: `perf: frame` lines every 60 presents and a line for each slow frame;
//   - the overlay (perfmon.c), the benchmark, the problem report and the flight recorder, which get the frame itself.
// tools/perf_summary.py, tools/ab_summary.py and others read the lines: their wording is a file format.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bench.h"
#include "cfg.h"
#include "flight.h"
#include "frame_stats.h"
#include "gfx.h"
#include "host.h"
#include "perf_frame.h"
#include "perfmon.h"
#include "platform/platform.h"
#include "problem_report.h"
#include "prof.h"
#include "vk_exec.h"

#define MS 1000000u
#define RELAXED(p) __atomic_load_n(p, __ATOMIC_RELAXED)

volatile uint32_t prof_render_tid, prof_main_tid, prof_replay_tid;
void (*perf_gpu_stats)(PerfGpu *out);

static _Alignas(64) PerfSums live;   // its exec part stays empty: vk_exec_frame has those totals
static uint64_t gpu_busy;
static int always_detailed;          // TOTK_TRACE=perf or the flight recorder
static int overlay_mode;             // 0 off, 1 the frame rate only, 2 everything

// Events and fence waits are only counted for someone who shows them
static int detailed(void) { return RELAXED(&always_detailed) || RELAXED(&overlay_mode) == 2; }

static void add(uint64_t *total, uint64_t n) { __atomic_fetch_add(total, n, __ATOMIC_RELAXED); }

// ---- counting, any thread
uint64_t perf_begin(void) { return kern_now_ns(); }

void perf_end(int kind, uint64_t t0) {
    uint32_t me = plat_thread_id();
    if (t0 && (me == prof_render_tid || me == prof_replay_tid)) add(&live.wait[kind], kern_now_ns() - t0);
}

void perf_replay(uint64_t t0) {
    if (t0) add(&live.replay, kern_now_ns() - t0);
}

void perf_gpu_wait(uint64_t t0) {
    if (t0 && detailed()) add(plat_thread_id() == prof_render_tid ? &live.fence_render : &live.fence_else, kern_now_ns() - t0);
}

void perf_count(int kind) {
    if (detailed()) add(&live.count[kind], 1);
}

void perf_gpu_busy(uint64_t ns) { add(&gpu_busy, ns); }
uint64_t perf_gpu_busy_total(void) { return RELAXED(&gpu_busy); }

void perf_set_overlay(int mode) { __atomic_store_n(&overlay_mode, mode, __ATOMIC_RELAXED); }
int perf_gpu_timing(void) { return (rt_trace & RT_TRACE_PERF) || RELAXED(&overlay_mode) == 2; }

// ---- who is who
void perf_main_thread(void) { prof_main_tid = plat_thread_id(); }
void perf_replay_thread(void) { prof_replay_tid = plat_thread_id(); }

void perf_core_thread(int role) {
    static const char *const who[PCORE_N] = {
        [PCORE_MAIN] = "game main",     [PCORE_RENDER] = "game render", [PCORE_REPLAY] = "vk replay",
        [PCORE_RECORDER] = "vk recorder", [PCORE_PRESENT] = "vk present"};
    static uint8_t logged[PCORE_N];
    int done = plat_thread_perf_core();   // -1: nothing to prefer on this CPU
    if (done >= 0 && role >= 0 && role < PCORE_N && !__atomic_exchange_n(&logged[role], 1, __ATOMIC_RELAXED))
        rt_log("power: the %s thread %s the P-cores", who[role], done ? "prefers" : "could not select");
}

// ---- readings
static void sums_take(PerfSums *out, const PerfSums *base) {
    const uint64_t *from = (const uint64_t *)&live, *old = (const uint64_t *)base;
    uint64_t *to = (uint64_t *)out;
    for (size_t i = 0; i < sizeof live / sizeof *to; i++) to[i] = RELAXED(&from[i]) - old[i];
}

static void sums_add(PerfSums *to, const PerfSums *more) {
    for (size_t i = 0; i < sizeof *to / sizeof(uint64_t); i++) ((uint64_t *)to)[i] += ((const uint64_t *)more)[i];
}

// The renderer's counts since the last call. TOTK_TRACE=gfx sets them back to zero after each present
// (vk_exec_frame_log), so they are one frame's already. The replay thread may still count: a submission more or less.
static void exec_take(uint64_t out[PERF_EX_N]) {
    static uint64_t before[PERF_EX_N];
    const VkExecFrame *x = &vk_exec_frame;
    const uint64_t now[PERF_EX_N] = {
        [PERF_EX_SUBMITS] = x->submits, [PERF_EX_PASSES] = x->passes, [PERF_EX_DRAWS] = x->draws,
        [PERF_EX_DRAWS_SEEN] = x->draws_seen, [PERF_EX_CLEARS] = x->clears, [PERF_EX_COPIES] = x->copies,
        [PERF_EX_DISPATCHES] = x->dispatches};
    for (int i = 0; i < PERF_EX_N; i++) out[i] = now[i] - (rt_trace & RT_TRACE_GFX ? 0 : before[i]), before[i] = now[i];
}

// ---- a log line in the making
typedef struct { char text[1900]; size_t n; } Line;

__attribute__((format(printf, 2, 3))) static void put(Line *l, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int k = vsnprintf(l->text + l->n, sizeof l->text - l->n, fmt, ap);
    va_end(ap);
    if (k > 0) l->n = l->n + (size_t)k < sizeof l->text ? l->n + (size_t)k : sizeof l->text - 1;
}

static double ms(uint64_t ns) { return (double)ns / MS; }

// ---- the summary
enum { WORST = 5 };
#define MINUTE_NS 60000000000ull

static struct {
    uint64_t since, time;          // 0: no present yet; the frames' lengths together
    FrameBins bins;
    uint64_t over25, over50, over100;
    PerfFrame worst[WORST];        // slowest first, interval 0: none
} sum;

static void summary_print(uint64_t now, const char *what) {
    if (sum.bins.all && sum.time) {
        uint64_t frames = sum.bins.all;
        rt_log("frametime: %s: %llu frames in %.1f s, mean %.1f fps, 1%% low %.1f fps, over 25 ms %llu, 50 ms %llu, 100 ms %llu",
               what, (unsigned long long)frames, (now - sum.since) / 1e9, frames * 1e9 / sum.time,
               1e9 / frame_bins_low(&sum.bins, 100), (unsigned long long)sum.over25, (unsigned long long)sum.over50,
               (unsigned long long)sum.over100);
        for (const PerfFrame *f = sum.worst; f < sum.worst + WORST && f->interval; f++) {
            const uint64_t *w = f->of.wait;
            rt_log("frametime:   worst frame %llu: %.1f ms; shader translation %.1f, pipeline build %.1f, texture upload %.1f "
                   "(astc %.1f), replay %.1f, fence/present wait %.1f, pacing %.1f",
                   (unsigned long long)f->number, ms(f->interval), ms(w[PERF_XLATE]), ms(w[PERF_PIPE]), ms(w[PERF_TEX]),
                   ms(w[PERF_ASTC]), ms(f->of.replay), ms(w[PERF_FENCE] + w[PERF_DRAIN]), ms(w[PERF_PACE]));
        }
    }
    memset(&sum, 0, sizeof sum);
    sum.since = now;
}

static void summary_frame(const PerfFrame *f) {
    if (!sum.since) {   // the first present ends no frame
        sum.since = f->now;
        return;
    }
    frame_bins_add(&sum.bins, f->interval);
    sum.time += f->interval;
    sum.over25 += f->interval > 25 * MS;
    sum.over50 += f->interval > 50 * MS;
    sum.over100 += f->interval > 100 * MS;
    if (f->interval > 25 * MS && f->interval > sum.worst[WORST - 1].interval) {
        int at = WORST - 1;
        for (; at > 0 && sum.worst[at - 1].interval < f->interval; at--) sum.worst[at] = sum.worst[at - 1];
        sum.worst[at] = *f;
    }
    if (f->now - sum.since >= MINUTE_NS) summary_print(f->now, "60 s");
}

__attribute__((weak)) void gfx_exit_log(void) {}   // for programs linked without vk_backend.c

void perf_summary_flush(void) {
    if (!sum.since) return;
    summary_print(kern_now_ns(), "exit");
    sum.since = 0;
    gfx_exit_log();
}

// ---- TOTK_TRACE=perf
static struct {
    uint64_t begun, frames, time, in_b;   // in_b: frames in a B block of TOTK_AB
    PerfSums of;
    PerfFrame slowest;
} win;

// What holds the frame rate back: waiting for the next refresh or the limiter for 15% of the time, else the GPU when it
// is busy for 80% of a frame (without timestamps: when threads wait for it for half of one), else the CPU.
static const char *bound_by(double pace, double frame_ms, const PerfGpu *g, double gpu_ms, double fences_ms) {
    if (pace >= 0.15) return "pace";
    int gpu = g->have_gpu ? gpu_ms >= 0.8 * frame_ms : fences_ms >= 0.5 * frame_ms;
    return gpu ? "gpu" : "cpu";
}

static void window_gpu(uint64_t frame, double frame_ms, double pace) {
    PerfGpu g = {0};
    if (perf_gpu_stats) perf_gpu_stats(&g);
    double n = (double)win.frames, gpu_ms = g.have_gpu ? ms(g.gpu_ns) / n : 0;
    double render = ms(win.of.fence_render) / n, others = ms(win.of.fence_else) / n;
    uint64_t resident, own;
    plat_process_memory(&resident, &own);
    Line l = {.n = 0};
    put(&l, "perf: frame %llu: gpu avg ", (unsigned long long)frame);
    if (g.have_gpu)
        put(&l, "%.2f ms (%llu parts timed, %llu not)", gpu_ms, (unsigned long long)g.gpu_parts, (unsigned long long)g.gpu_missed);
    else put(&l, "n/a");
    put(&l, "; fence wait per frame: render thread %.2f ms, other threads %.2f ms; vram ", render, others);
    if (g.have_vram)
        put(&l, "%.0f of %.0f MiB%s", g.vram_used / 1048576.0, g.vram_budget / 1048576.0,
            g.vram_exact ? "" : " (own allocations of the heap size)");
    else put(&l, "n/a");
    put(&l, "; ram working set %.0f MiB, private %.0f MiB; bound: %s", resident / 1048576.0, own / 1048576.0,
        bound_by(pace, frame_ms, &g, gpu_ms, render + others));
    rt_log("%s", l.text);
    if (!g.have_gpu || !g.have_idle) return;
    // Idle before a part was submitted is the CPU's doing; idle with it queued is untimed work (uploads, presents) or a wait
    rt_log("perf: frame %llu: gpu idle per frame %.2f ms between timed parts: %.2f ms waiting for the next submission, "
           "%.2f ms with it queued (untimed work or waits); %.1f gaps over 0.5 ms, longest %.2f ms; submit to start avg %.2f ms",
           (unsigned long long)frame, ms(g.idle_ns) / n, ms(g.starved_ns) / n, ms(g.idle_ns - g.starved_ns) / n,
           g.idle_gaps / n, ms(g.max_gap_ns), g.gpu_parts ? ms(g.queued_ns) / g.gpu_parts : 0.0);
}

static void window_print(uint64_t frame, uint64_t now) {
    const uint64_t *w = win.of.wait, *slow = win.slowest.of.wait, *c = win.of.count, *x = win.of.exec;
    double n = (double)win.frames, span = (double)(now - win.begun), percent = 100 / span;
    uint64_t keys, translated, main_cpu = 0, workers_cpu = 0;
    gfx_shader_counts(&keys, &translated);
    kern_chain_cpu(&main_cpu, &workers_cpu);
    Line l = {.n = 0};
    put(&l, "perf: frame %llu: interval avg %.2f ms max %.2f ms (%.1f fps); render thread blocked: pacing %.0f%% fence %.0f%% "
            "drain %.0f%% pipeline build %.0f%% shader xlate %.0f%% texture %.0f%% (astc %.0f%%)",
        (unsigned long long)frame, ms(win.time) / n, ms(win.slowest.interval), n * 1e9 / win.time, w[PERF_PACE] * percent,
        w[PERF_FENCE] * percent, w[PERF_DRAIN] * percent, w[PERF_PIPE] * percent, w[PERF_XLATE] * percent,
        w[PERF_TEX] * percent, w[PERF_ASTC] * percent);
    put(&l, "; pipelines built in background %llu, draws skipped pending %llu, waited %llu, waiting for a shader %llu, one-shot "
            "waited %llu; textures uploaded %llu re-uploaded %llu",
        (unsigned long long)c[PERF_CNT_PIPE_ASYNC], (unsigned long long)c[PERF_CNT_PIPE_SKIP],
        (unsigned long long)c[PERF_CNT_PIPE_WAIT], (unsigned long long)c[PERF_CNT_SHADER_SKIP],
        (unsigned long long)c[PERF_CNT_ONESHOT_WAIT], (unsigned long long)c[PERF_CNT_TEX_UP],
        (unsigned long long)c[PERF_CNT_TEX_REUP]);
    put(&l, "; slowest frame: xlate %.1f ms texture %.1f ms (astc %.1f) pipeline %.1f ms fence %.1f ms; shaders: %llu keys, "
            "%llu translated",
        ms(slow[PERF_XLATE]), ms(slow[PERF_TEX]), ms(slow[PERF_ASTC]), ms(slow[PERF_PIPE]), ms(slow[PERF_FENCE]),
        (unsigned long long)keys, (unsigned long long)translated);
    double busy = span > w[PERF_PACE] ? span - w[PERF_PACE] : 0;
    put(&l, "; render busy avg %.2f ms; replay avg %.2f ms; ab %llu/%llu; world %.1f s; main avg %.2f ms; workers avg %.2f ms",
        busy / MS / n, ms(win.of.replay) / n, (unsigned long long)win.in_b, (unsigned long long)win.frames,
        frame_step_world_us() / 1e6, ms(main_cpu) / n, ms(workers_cpu) / n);
    put(&l, "; per frame: draws %.1f (of %.1f seen), passes %.1f, dispatches %.1f, submits %.1f", x[PERF_EX_DRAWS] / n,
        x[PERF_EX_DRAWS_SEEN] / n, x[PERF_EX_PASSES] / n, x[PERF_EX_DISPATCHES] / n, x[PERF_EX_SUBMITS] / n);
    rt_log("%s", l.text);
    window_gpu(frame, ms(win.time) / n, w[PERF_PACE] / span);
}

static void window_frame(const PerfFrame *f, int b) {
    static uint64_t slow_ns;
    if (!slow_ns) {
        const char *e = cfg_get("TOTK_PERF_SLOW_MS");
        int v = e ? atoi(e) : 0;
        slow_ns = (uint64_t)(v > 0 ? v : 50) * MS;
    }
    if (!win.begun) win.begun = f->now;
    win.in_b += (unsigned)b;
    if (f->interval) {
        win.frames++;
        win.time += f->interval;
        sums_add(&win.of, &f->of);
        if (f->interval > win.slowest.interval) win.slowest = *f;
        if (f->interval >= slow_ns) {
            const uint64_t *w = f->of.wait;
            rt_log("perf: slow frame %llu: %.1f ms; blocked pipeline %.1f xlate %.1f texture %.1f astc %.1f fence %.1f pacing %.1f",
                   (unsigned long long)f->number, ms(f->interval), ms(w[PERF_PIPE]), ms(w[PERF_XLATE]), ms(w[PERF_TEX]),
                   ms(w[PERF_ASTC]), ms(w[PERF_FENCE]), ms(w[PERF_PACE]));
        }
    }
    if (f->number % 60) return;
    if (win.frames && f->now > win.begun) window_print(f->number, f->now);
    memset(&win, 0, sizeof win);
    win.begun = f->now;
}

// ---- every present, on the render thread
void perf_present(uint64_t frame) {
    static PerfSums taken;   // the totals at the present before
    static uint64_t last;
    prof_render_tid = plat_thread_id();
    if (rt_trace & RT_TRACE_SCHED) kern_sched_report(frame);
    PerfFrame f = {.number = frame, .now = kern_now_ns()};
    if (last) f.interval = f.now - last;
    last = f.now;
    prof_sampler_frame(frame, f.now, f.interval);
    sums_take(&f.of, &taken);
    sums_add(&taken, &f.of);
    int trace = (rt_trace & RT_TRACE_PERF) != 0;
    if (trace || flight_on) exec_take(f.of.exec);

    summary_frame(&f);
    int b = rt_ab();
    perf_one_per_core();
    if (RELAXED(&overlay_mode)) perfmon_frame(&f);
    bench_frame(frame, f.now, f.interval, f.of.wait);
    problem_report_frame(frame, f.now, f.interval, f.of.wait);
    kern_core_diag_frame(frame, f.interval);
    if (flight_on) flight_frame(&f);
    if (trace) window_frame(&f, b);
}

// ---- start and end
#ifndef _WIN32
int prof_sampler_start(void) {
    if (cfg_get("TOTK_PROFILE")) rt_log("prof: TOTK_PROFILE: no sampling profiler on this OS");
    return 0;
}
void prof_sampler_write(void) {}
void prof_sampler_frame(uint64_t frame, uint64_t now, uint64_t interval) { (void)frame, (void)now, (void)interval; }
#endif

void prof_start(void) {
    flight_init();
    always_detailed = (rt_trace & RT_TRACE_PERF) || flight_on;
    prof_sampler_start();
    atexit(prof_write);   // the ends that skip atexit call prof_write themselves (boot.c, window_state.c, svc.c)
}

void prof_write(void) {
    perf_summary_flush();
    prof_sampler_write();
    flight_end();
}
