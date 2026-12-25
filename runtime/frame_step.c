// The game's step: how far it goes with each frame, and the clocks that add the steps up.
//
// The game takes a step of one, two or three 60ths of a second, the interval it asked for, so it only runs at the right speed when
// each frame takes exactly that long. With the patch set realtime it reads its step from the patch page instead, and here that is
// the time from one frame to the next on the display, as an average over some of them, since single ones vary. So the speed is right
// at any frame rate. The set cloth gives hair and cloth the same step.
//
// The limits of a step. At most 1/15 s: slower than that the game goes slower, as on the Switch. At least 1/240 s: with shorter
// ones the physics (Havok) of 1.4.3 crashes within seconds after some saves load, "Out of memory" in a buffer that main+0x1261630
// makes larger, or an access violation in main+0x1292560 or main+0x1286870 (issues #29, #92 and #241, on 240 and 280 Hz monitors). In
// the Depths 1/240 s plays and 1/244 s crashes; other places take 1/280 s. The frame limit ends at 240 as well, so the lower limit
// only matters when a few frames in a row come a little early.
//
// Frames count by the time they will be shown at, which the pacer decides (nvn_api_obj.c), not by when they are ready.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "cfg.h"
#include "garments.h"
#include "host.h"
#include "loadtime.h"

#define LONGEST (1.0 / 15)
#define SHORTEST (1.0 / FRAME_LIMIT_HIGH)
#define USUAL (1.0 / 60)
#define TICK (1.0 / 60)   // the unit of the game's intervals

static int real_time;

// ---------------------------------------------------------------- the patch page

// What the patched code reads (recomp/patches-v*.txt). The game's threads read it at any time. They may see the first two of a new
// step with the third of the old one, which does no harm.
typedef struct {
    float in_30ths, seconds;   // the game's own ratio is 1 at 30 frames per second
    float in_60ths;
} StepPage;
static uint8_t *values;         // NULL if nothing reads it
static double step = USUAL;    // that the page has

static void publish(double seconds) {
    float s = (float)seconds;
    step = s;
    StepPage now = {s * 30, s, s * 60};
    uint64_t first;
    uint32_t last;
    memcpy(&first, &now, sizeof first);
    memcpy(&last, &now.in_60ths, sizeof last);
    __atomic_store_n((uint64_t *)values, first, __ATOMIC_RELEASE);
    __atomic_store_n((uint32_t *)(values + sizeof first), last, __ATOMIC_RELEASE);
}

void frame_step_init(void) {
    int realtime = rt_patch_set("realtime"), cloth = rt_patch_set("cloth"), climb = rt_patch_set("climb");
    if (realtime < 0) {
        rt_log("frame rate: no patch table, shipping 30 fps whole-vsync steps");
        return;
    }
    real_time = rt_patch_enabled(realtime);
    if (cloth >= 0) rt_patch_switch(cloth, 1);
    if (climb >= 0 && !real_time && rt_patch_enabled(climb)) {   // it multiplies with the ratio on the page
        rt_patch_disable(climb);
        rt_log("frame rate: climb speed fix off, it needs the real-time step (TOTK_REALTIME=0)");
    }
    if (real_time || cloth >= 0) {
        values = rt_patch_page();
        publish(real_time ? USUAL : 2 * TICK);
    }
    if (cloth >= 0 && rt_game_version != 110) garment_init((void *)values);
    cloth_fixed_init();
    frame_limit_look();
    rt_log("frame rate: present interval %s, %s", rt_patch_enabled(rt_patch_set("fps60")) ? "1..3 (above 30 fps)" : "2..3 (shipping 30 fps)",
           real_time ? "real-time step (5-frame average of display intervals, at most 1/15 s)" : "whole-vsync steps");
}

int frame_step_realtime(void) { return real_time; }
double frame_step_now_s(void) { return real_time ? step : TICK; }

// ---------------------------------------------------------------- the next step

enum { AVERAGED = 5 };
static struct { double took[AVERAGED]; uint64_t count; } recent;

// took: seconds from the frame before to this one. 0 if there is no new step: the first frames after a pause say nothing about those
// that follow, so the last step stays until there are two again.
static double next_step(double took) {
    const double pause = 0.25, twice_at_once = 0.001;
    if (took > pause || took < twice_at_once) {
        recent.count = 0;
        return 0;
    }
    recent.took[recent.count++ % AVERAGED] = fmin(took, LONGEST);
    uint64_t n = recent.count < AVERAGED ? recent.count : AVERAGED;
    double sum = 0;
    for (uint64_t i = 0; i < n; i++) sum += recent.took[i];
    return fmin(fmax(sum / (double)n * frame_speed(), SHORTEST), LONGEST);
}

// ---------------------------------------------------------------- clocks

static uint64_t game_us;        // since the first frame
static int64_t world_us = -1;   // since a world is there

static uint64_t in_us(double seconds) { return (uint64_t)llround(seconds * 1e6); }

int64_t frame_step_world_us(void) { return __atomic_load_n(&world_us, __ATOMIC_RELAXED); }
uint64_t frame_step_ticks(void) { return __atomic_load_n(&game_us, __ATOMIC_RELAXED) * 60 / 1000000; }

// The world is there once Link is anywhere but at the middle of the map, where the title screen has him. Recorded input is played
// back by this clock (input.c), so that it does not matter how long the first world took to load. Later loads do count.
static void begin_world(uint64_t frames) {
    float at[3];
    if (!frame_step_player_pos(at) || fabsf(at[0]) + fabsf(at[2]) < 1) return;
    double since = rt_guest_start_ns ? (double)(kern_now_ns() - rt_guest_start_ns) / 1e9 : 0;
    rt_log("frame step: world clock starts at present %llu, %.2f s after the guest started (the player at %.1f %.1f %.1f)", (unsigned long long)frames,
           since, at[0], at[1], at[2]);
    __atomic_store_n(&world_us, 0, __ATOMIC_RELAXED);
}

static void advance_clocks(double stepped, double took) {   // this thread is the only one that writes them
    static uint64_t frames;
    frames++;
    __atomic_store_n(&game_us, game_us + in_us(stepped), __ATOMIC_RELAXED);
    if (world_us < 0) begin_world(frames);
    // With whole steps, time that passed is closer to what a run is meant to cover
    else __atomic_store_n(&world_us, world_us + (int64_t)in_us(real_time ? stepped : fmin(took, LONGEST)), __ATOMIC_RELAXED);
}

// ---------------------------------------------------------------- TOTK_TRACE=perf

// Link runs as fast at any frame rate, if the step is right. With TOTK_SPEED_PROBE=1 the line has his speed over the ground.
static void describe_run(char *out, size_t size, uint64_t now) {
    static struct { float x, z; uint64_t at; } before;
    float p[3];
    *out = 0;
    if (!frame_step_player_pos(p)) return;
    double metres = before.at ? hypot(p[0] - before.x, p[2] - before.z) : 0, seconds = before.at ? (double)(now - before.at) / 1e9 : 0;
    snprintf(out, size, "; player %.1f %.1f %.1f, %.2f m in %.3f s = %.2f m/s", p[0], p[1], p[2], metres, seconds, seconds > 0 ? metres / seconds : 0);
    before.x = p[0], before.z = p[2], before.at = now;
}

static void report(uint64_t now, double stepped, int interval) {
    enum { FRAMES = 120 };
    static struct { uint64_t since; double game; unsigned frames, intervals[3]; } span;
    if (!span.since) {
        span.since = now;
        return;
    }
    span.game += stepped;
    span.intervals[interval <= 1 ? 0 : interval == 2 ? 1 : 2]++;
    if (++span.frames < FRAMES) return;
    double wall = (double)(now - span.since) / 1e9;
    char steps[80] = "whole-vsync steps", run[160] = "";
    if (real_time) snprintf(steps, sizeof steps, "%.3f s game stepped, speed %.3f", span.game, span.game / wall);
    const char *probe = cfg_get("TOTK_SPEED_PROBE");
    if (probe && !strcmp(probe, "1")) describe_run(run, sizeof run, now);
    rt_log("fps: %u frames in %.3f s (%.1f fps), %s; interval 1/2/3+ %u/%u/%u%s", span.frames, wall, span.frames / wall, steps, span.intervals[0],
           span.intervals[1], span.intervals[2], run);
    memset(&span, 0, sizeof span);
    span.since = now;
}

// ----------------------------------------------------------------

void frame_step_present(uint64_t display_ns, int interval) {
    static uint64_t shown;   // when the frame before was
    frame_limit_look();
    loadtime_frame();
    double took = shown ? (double)(int64_t)(display_ns - shown) / 1e9 : 0;
    // This frame went as far as the page said while it was made. Only then comes the step for the next
    double stepped = real_time ? step : (interval > 0 ? interval : 1) * TICK;
    if (!real_time && values) publish(stepped);   // for cloth
    else if (real_time && shown) {
        double next = next_step(took);
        if (next) publish(next);
    }
    shown = display_ns;
    advance_clocks(stepped, took);
    if (rt_trace & RT_TRACE_PERF) report(display_ns, stepped, interval);
}
