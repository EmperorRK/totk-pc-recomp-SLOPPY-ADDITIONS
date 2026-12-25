// Benchmark flights: the free camera flies a fixed path over a fixed place at a fixed hour and weather while the
// community benchmark (bench.c) records, so two runs, or two PCs, measure the same picture.
//
// A run goes through these states, on the game thread at each pad read (bench_flight_guest):
//   PLACE    Link is put at the flight's place (the game loads the world around him), the clock is held at the flight's
//            hour, the sky is clear (world_env.c world_env_override) and the free camera takes the flight's first pose
//   SETTLE   SETTLE_NS for the place to load and its shaders to be made. The camera flies the whole path once at a higher
//            speed, so the pictures it will show have been drawn before
//   RUN      the recorder runs; the pose follows the recorder's own clock, so a slow PC sees the same path in the same
//            time, only with fewer frames
//   BACK     Link is put back where he was and held there until the ground around him is loaded again; the camera, the
//            clock and the weather go back to the player
// Then the next place of the list (TOTK_BENCH_FLIGHT = all), or the list again (TOTK_BENCH_LOOP).
//
// The game's input is dropped from start to end (input.c input_poll). The run stops with its menu row, with Ctrl+F11, or
// when the free camera is switched off. Link takes no damage from falls meanwhile, and none of this touches the save: a
// teleport is no fast travel, so the game does not save by itself.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "bench.h"
#include "bench_flight.h"
#include "cfg.h"
#include "cpu.h"
#include "freecam_path.h"
#include "host.h"
#include "input.h"
#include "platform/platform.h"
#include "ui_text.h"
#include "world_env.h"

#define SETTLE_NS 20000000000ull
#define PREVIEW_NS 14000000000ull   // of SETTLE_NS, its last part: the path flown once at speed
#define BACK_NS 8000000000ull
#define BACK_MAX_NS 25000000000ull  // Link in the air when the flight began never comes to rest: let go of him then
#define STAND_NS 3000000000ull      // home again once he stood this long without help
#define HOLD_EVERY_NS 100000000ull
#define HOLD_M 3.0f                 // Link further than this from his place is put back,
#define HOLD_SINK_M 0.2f            // or this far below it: the ground is not loaded yet, and once it is he would be in it
#define FLY_S 60.0                  // the speed limits of fcp_plan are for this duration

enum { WEATHER_CLEAR = 0 };
typedef struct {
    const char *id;         // the setting's value and the report's route
    int version;            // raised when anything below changes: results of two versions do not compare
    UiTextId title;
    float link[3];          // where Link stands meanwhile, on the ground and out of the way
    int minute;             // of the day
    int n;
    struct { float eye[3], target[3]; } keys[12];
} Flight;

static const Flight flights[] = {
    {"kakariko", 1, UI_BENCH_PLACE_KAKARIKO, {1838.f, 223.6f, 1000.f}, 10 * 60, 6,
     {{{1780, 275, 1020}, {1850, 222, 990}}, {{1800, 264, 1035}, {1850, 225, 980}}, {{1825, 254, 1045}, {1843, 226, 970}},
      {{1843, 248, 1032}, {1838, 226, 950}}, {{1830, 254, 1008}, {1845, 226, 925}}, {{1798, 268, 1002}, {1850, 224, 960}}}},
    {"lookout-landing", 1, UI_BENCH_PLACE_LANDING, {-248.7f, 124.4f, -52.3f}, 10 * 60, 6,
     {{{-250, 165, 40}, {-250, 125, -100}}, {{-200, 150, -20}, {-255, 125, -110}}, {{-203, 144, -72}, {-275, 128, -120}},
      {{-238, 142, -92}, {-240, 156, -400}}, {{-288, 144, -78}, {-232, 128, -145}}, {{-300, 160, -15}, {-245, 125, -110}}}},
    {"faron-forest", 1, UI_BENCH_PLACE_FOREST, {800.f, 144.1f, 2560.f}, 10 * 60, 6,
     {{{770, 190, 2510}, {800, 152, 2580}}, {{812, 182, 2502}, {842, 155, 2575}}, {{855, 179, 2512}, {850, 152, 2590}},
      {{885, 178, 2550}, {825, 152, 2600}}, {{868, 184, 2600}, {800, 154, 2565}}, {{825, 192, 2632}, {795, 154, 2550}}}},
};
enum { NFLIGHTS = (int)(sizeof flights / sizeof *flights) };

enum { IDLE, PLACE, SETTLE, RUN, BACK };
static PlatMutex lock = PLAT_MUTEX_INIT;   // everything below; the camera thread, the pad thread and the menu meet here
static _Atomic int state;
static struct {
    int list[NFLIGHTS], n, at, round, loop;
    uint64_t since, next_hold, put;
    float home[3];
    int stop;               // asked to stop: back home after this pad read
    unsigned runs;          // bench_runs() when the recorder was started
    FcKey keys[12];
    FcPlan plan;
} R;

int bench_flight_supported(void) { return world_env_supported() && freecam_available(); }
int bench_flight_active(void) { return state != IDLE; }

static int damage_set = -2;
static void safe_falls(int on) {
    if (damage_set == -2) damage_set = rt_patch_set("native_fall_damage");
    if (damage_set >= 0) rt_patch_switch(damage_set, on || cfg_bool("TOTK_CHEAT_FALL_DAMAGE"));
}

static void go(int to, uint64_t now) {
    R.since = now;
    state = to;
}

static void prepare(const Flight *f) {
    for (int i = 0; i < f->n; i++) {
        double d[3], len = 0;
        for (int k = 0; k < 3; k++) {
            d[k] = (double)f->keys[i].target[k] - f->keys[i].eye[k];
            len += d[k] * d[k];
            R.keys[i].pos[k] = f->keys[i].eye[k];
        }
        R.keys[i].yaw = atan2(d[0], d[2]);
        R.keys[i].pitch = asin(d[1] / sqrt(len));
        R.keys[i].roll = R.keys[i].fov_deg = 0;
    }
    fcp_plan(R.keys, f->n, FLY_S, &R.plan);
}

int bench_flight_toggle(void) {
    plat_mutex_lock(&lock);
    int ok = 1;
    if (state != IDLE) {
        R.stop = 1;
    } else if (!bench_flight_supported() || frame_step_world_us() < 0 || !frame_step_player_pos(R.home)) {
        rt_log("bench flight: needs a loaded save on 1.2.1 or 1.4.3, with the free camera's patch on");
        menu_toast(UI_BENCH_FLIGHT_NEEDS_SAVE, 4000);
        ok = 0;
    } else {
        const char *want = cfg_value("TOTK_BENCH_FLIGHT");
        R.n = R.at = R.round = R.stop = 0;
        for (int i = 0; i < NFLIGHTS; i++)
            if (!strcmp(want, "all") || !strcmp(want, flights[i].id)) R.list[R.n++] = i;
        if (!R.n) R.list[R.n++] = 0;
        R.loop = cfg_bool("TOTK_BENCH_LOOP");
        go(PLACE, plat_now_ns());
        rt_log("bench flight: %d place(s)%s; Link is at %.1f %.1f %.1f", R.n, R.loop ? ", over and over" : "", R.home[0],
               R.home[1], R.home[2]);
    }
    plat_mutex_unlock(&lock);
    return ok;
}

void bench_flight_status(char *out, size_t cap) {
    out[0] = 0;
    int s = state;
    if (s == IDLE) return;
    plat_mutex_lock(&lock);
    const char *title = ui_text(flights[R.list[R.at]].title);
    if (s == RUN) snprintf(out, cap, "%s %d/%d, %.0f/%.0f s", title, R.at + 1, R.n, bench_elapsed_s(), bench_target_s());
    else if (s == BACK) snprintf(out, cap, "...");
    else snprintf(out, cap, "%s %d/%d ...", title, R.at + 1, R.n);
    plat_mutex_unlock(&lock);
}

// Keeps Link at place: at once with now_too, then whenever he sank or was pushed away from it
static void hold(Cpu *c, const float place[3], int now_too, uint64_t now) {
    float at[3];
    if (!now_too && now < R.next_hold) return;
    R.next_hold = now + HOLD_EVERY_NS;
    if (!now_too && frame_step_player_pos(at)) {
        float dx = at[0] - place[0], dy = at[1] - place[1], dz = at[2] - place[2];
        if (dy > -HOLD_SINK_M && dx * dx + dy * dy + dz * dz < HOLD_M * HOLD_M) return;
    }
    R.put = now;
    freecam_put_link(c, place);
}

static void end(Cpu *c, uint64_t now) {
    if (bench_is_active()) bench_cancel();
    freecam_set_state(FREECAM_OFF);
    hold(c, R.home, 1, now);
    go(BACK, now);
}

void bench_flight_guest(Cpu *c) {
    if (state == IDLE || !plat_mutex_trylock(&lock)) return;
    uint64_t now = plat_now_ns();
    const Flight *f = &flights[R.list[R.at]];
    int s = state;
    if (s != BACK && s != IDLE && (R.stop || (s != PLACE && freecam_state() == FREECAM_OFF))) {
        rt_log("bench flight: stopped");
        menu_toast(UI_BENCH_TOAST_CANCELLED, 3000);
        R.stop = 0;
        end(c, now);
    } else switch (s) {
    case PLACE:
        prepare(f);
        safe_falls(1);
        world_env_override(f->minute, WEATHER_CLEAR);
        freecam_set_state(FREECAM_MOVE);
        hold(c, f->link, 1, now);
        rt_log("bench flight: %s, version %d: loading the place for %llu s", f->id, f->version, SETTLE_NS / 1000000000ull);
        go(SETTLE, now);
        break;
    case SETTLE:
        hold(c, f->link, 0, now);
        if (now - R.since < SETTLE_NS) break;
        {
            float at[3] = {0};
            frame_step_player_pos(at);
            rt_log("bench flight: %s starts, Link at %.1f %.1f %.1f", f->id, at[0], at[1], at[2]);
        }
        R.runs = bench_runs();
        bench_start_route(f->id, f->version);
        go(RUN, now);
        break;
    case RUN:
        hold(c, f->link, 0, now);
        if (bench_runs() == R.runs) {
            if (now - R.since > 2000000000ull && !bench_is_active()) R.stop = 1;   // the recorder was cancelled
            break;
        }
        if (++R.at == R.n) {
            R.at = 0;
            R.round++;
            if (!R.loop) {
                R.at = R.n - 1;
                rt_log("bench flight: done");
                end(c, now);
                break;
            }
        }
        go(PLACE, now);
        break;
    case BACK:
        hold(c, R.home, 0, now);
        if (now - R.since < BACK_NS / 4) break;
        world_env_override(-1, -1);   // once Link is back, so the place he left does not flash in another light
        if (now - R.since < BACK_NS || (now - R.put < STAND_NS && now - R.since < BACK_MAX_NS)) break;
        {
            float at[3] = {0};
            frame_step_player_pos(at);
            rt_log("bench flight: Link is back at %.1f %.1f %.1f", at[0], at[1], at[2]);
        }
        safe_falls(0);
        go(IDLE, now);
        break;
    }
    plat_mutex_unlock(&lock);
}

int bench_flight_pose(double pos[3], double *yaw, double *pitch) {
    int s = state;
    if (s != SETTLE && s != RUN) return 0;
    plat_mutex_lock(&lock);
    double t;
    if (state == RUN) {
        t = bench_progress();
    } else {
        uint64_t gone = plat_now_ns() - R.since, still = SETTLE_NS - PREVIEW_NS;
        t = gone <= still ? 0 : fmod((double)(gone - still) / (PREVIEW_NS - 1000000000ull), 1.0);
        if (gone > SETTLE_NS - 1000000000ull) t = 0;
    }
    FcKey k;
    fcp_even_eval(R.keys, &R.plan, t < 0 ? 0 : t > 1 ? 1 : t, &k);
    memcpy(pos, k.pos, sizeof k.pos);
    *yaw = k.yaw, *pitch = k.pitch;
    plat_mutex_unlock(&lock);
    return 1;
}
