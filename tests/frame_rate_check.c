// runtime/frame_rate.c, frame_step.c, player_actor.c, png.c and shots.c without the game. frame_rate_check.py builds and runs it.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "garments.h"
#include "gfx.h"
#include "host.h"
#include "input.h"
#include "layout.h"
#include "nvn_api.h"
#include "platform/platform.h"
#ifndef OLD
#include "shots.h"
#endif
#include "png.h"

static int failed;
static void expect(int holds, const char *f, ...) {
    if (holds || failed++ > 20) return;
    va_list a;
    va_start(a, f);
    printf("  wrong: "), vprintf(f, a), putchar('\n');
    va_end(a);
}

// ---------------------------------------------------------------- the rest of the runtime
extern const int rt_game_version;
unsigned rt_trace;
uint64_t rt_guest_start_ns = 5;
static char said[1 << 14];
void rt_log(const char *f, ...) {
    va_list a;
    va_start(a, f);
    size_t n = strlen(said);
    vsnprintf(said + n, sizeof said - n, f, a);
    va_end(a);
    strncat(said, "\n", sizeof said - strlen(said) - 1);
}
void rt_logf(const char *f, ...) {}
void rt_fatal(const char *f, ...) {
    va_list a;
    va_start(a, f);
    printf("FATAL: "), vprintf(f, a), putchar('\n');
    exit(2);
}
static struct { const char *name, *value; } settings[] = {
    {"TOTK_FPS_LIMIT", 0}, {"TOTK_FPS60", 0}, {"TOTK_REFRESH_CAP", 0}, {"TOTK_LOADING_FPS", 0}, {"TOTK_BG_FPS", "0"}, {"TOTK_FREECAM_TIME_SCALE", "100"},
    {"TOTK_FREECAM_TIME_SCOPE", "freecam"}, {"TOTK_SPEED_PROBE", "1"}, {"TOTK_CLOTH_LOOSE", "12.5"}, {"TOTK_GARMENT_MOTION", "1"}, {"TOTK_SHOTS", 0},
};
static unsigned version;
static const char **setting(const char *name) {
    for (size_t i = 0; i < sizeof settings / sizeof *settings; i++) if (!strcmp(settings[i].name, name)) return &settings[i].value;
    static const char *none;
    return none = NULL, &none;
}
static void set(const char *name, const char *value) { *setting(name) = value, version++; }
unsigned cfg_version(void) { return version; }
const char *cfg_get(const char *n) { return *setting(n); }
const char *cfg_value(const char *n) { return *setting(n) ? *setting(n) : ""; }
int cfg_int(const char *n) { return atoi(cfg_value(n)); }
double cfg_double(const char *n) { return atof(cfg_value(n)); }
int cfg_bool(const char *n) { return atoi(cfg_value(n)) != 0; }

enum { REALTIME, CLOTH, CLIMB, FPS60, SETS };
static const char *const set_names[SETS] = {"realtime", "cloth", "climb", "fps60"};
static int sets[SETS] = {1, 0, 1, 1}, no_sets;   // -1: this version has none
static _Alignas(16) uint8_t page[64];
int rt_patch_set(const char *n) {
    for (int i = 0; i < SETS; i++) if (!strcmp(n, set_names[i])) return no_sets || sets[i] < 0 ? -1 : i;
    return -1;
}
int rt_patch_enabled(int s) { return s >= 0 && sets[s] > 0; }
void rt_patch_switch(int s, int on) { if (s >= 0) sets[s] = on; }
void rt_patch_disable(int s) { if (s >= 0) sets[s] = 0; }
void *rt_patch_page(void) { return page; }

static int garments, toggles, loose_calls, cameras, cloths;
static float loose;
void garment_init(_Atomic uint64_t *s) { garments = (void *)s == page; }
void garment_toggle(int on) { toggles += on; }
void garment_loose_set(float p) { loose = p, loose_calls++; }
void inv_cam_live(void) { cameras++; }
void cloth_fixed_init(void) { cloths++; }
static double refresh, scene_limit = 1e9;
static int focused = 1, generated, freecam, loading;
double gfx_window_refresh_hz(void) { return refresh; }
int gfx_window_focused(void) { return focused; }
int gfx_frame_gen_live(void) { return generated; }
int freecam_state(void) { return freecam; }
int loadtime_active(void) { return loading; }
void loadtime_frame(void) {}
double fps_scene_limit(double hz) { return hz < scene_limit ? hz : scene_limit; }
uint64_t kern_now_ns(void) { return 2000000005; }
void rt_oom_request(void) {}

// ---------------------------------------------------------------- the game's memory, for Link
static uint8_t memory[0x8000];
static uint64_t slot_of(int v) { return MOD_MAIN_BASE + (v == 143 ? 0x3add238 : v == 110 ? 0x4630a68 : 0x4728538); }
static uint64_t in_slot;
int plat_mem_read(uint64_t at, void *out, size_t n) {
    if (at == slot_of(rt_game_version) && n == 8) return memcpy(out, &in_slot, 8), 1;
    if (at < 0x100 || at > sizeof memory || n > sizeof memory - at) return 0;
    return memcpy(out, memory + at, n), 1;
}
static void put64(uint64_t at, uint64_t v) { memcpy(memory + at, &v, 8); }
static void put32(uint64_t at, int32_t v) { memcpy(memory + at, &v, 4); }
static void put_link(float x, float y, float z) {
    memset(memory, 0, sizeof memory);
    in_slot = rt_game_version == 110 ? 0x800 : 0x1000;
    put64(0x800, 0x1000), put64(0x11e8, 0x2000);
    put32(0x2050, 14), put64(0x2058, 0x3000), put64(0x3000 + 13 * 8, 0x4000);
    put32(0x4020, 3), put64(0x4028, 0x5000);
    put64(0x5078, 0x5800), put64(0x5840, 0x6000), put64(0x6218, 0x7000), memcpy(memory + 0x7000, "Player_Other", 13);
    put64(0x50e8, 0x5900), put64(0x5940, 0x6800), put64(0x6a18, 0x7100), memcpy(memory + 0x7100, "Player", 7);
    memcpy(memory + 0x6800 + 0x2b4, (float[3]){x, y, z}, 12);
}

static void find_link(void) {
    float p[3];
    put_link(-700, 140, 870);
    expect(frame_player_actor() == 0x6800 && frame_step_player_pos(p) && p[0] == -700 && p[1] == 140 && p[2] == 870, "Link is not found");
    in_slot = 0, expect(!frame_player_actor(), "Link without a scene");
    static const struct { uint64_t at; int32_t v; int found; } counts[] = {{0x2050, 13, 0}, {0x2050, 14, 1}, {0x2050, 256, 1}, {0x2050, 257, 0}, {0x2050, -1, 0}, {0x4020, 0, 0},
        {0x4020, 2, 0}, {0x4020, 64, 1}, {0x4020, 65, 0}, {0x4020, -5, 0}};
    for (size_t i = 0; i < sizeof counts / sizeof *counts; i++)
        put_link(1, 2, 3), put32(counts[i].at, counts[i].v), expect(!!frame_player_actor() == counts[i].found, "a count of %d at %#x", counts[i].v, (int)counts[i].at);
    static const uint64_t pointers[] = {0x11e8, 0x2058, 0x3068, 0x4028, 0x50e8, 0x5940, 0x6a18};
    for (size_t i = 0; i < sizeof pointers / sizeof *pointers; i++)
        for (int k = 0; k < 2; k++) put_link(1, 2, 3), put64(pointers[i], k ? 0x7fffffff0000 : 0), expect(!frame_player_actor() && !frame_step_player_pos(p), "a wrong pointer at %#x", (int)pointers[i]);
    put_link(NAN, 0, 0), expect(frame_player_actor() && !frame_step_player_pos(p), "a place that is no number");
    put_link(0, 0, INFINITY), expect(!frame_step_player_pos(p), "an endless place");
}

// ---------------------------------------------------------------- limits
static double hz_now(void) { return 1e9 / (double)frame_step_cap_ns(); }
static int near(double a, double b) { return fabs(a - b) < 0.001 * b; }
static void limits(void) {
    static const struct { const char *limit, *old; double refresh; const char *cap; double paced, told; } cases[] = {
        {0, 0, 0, 0, 60, 60}, {"", 0, 144, 0, 60, 60}, {0, "0", 60, 0, 30, 30}, {0, "1", 60, 0, 60, 60}, {"45", "0", 0, 0, 45, 45}, {"30", 0, 59.94, 0, 29.97, 30},
        {"60", 0, 59.94, 0, 59.94, 60}, {"45", 0, 89.887, 0, 44.9435, 45}, {"40", 0, 119.88, 0, 39.96, 40}, {"239", 0, 240, 0, 239, 239}, {"144", 0, 60, 0, 144, 144},
        {"59", 0, 60, 0, 59, 59}, {"29", 0, 60, 0, 60, 60}, {"abc", 0, 60, 0, 60, 60}, {"60x", 0, 60, 0, 60, 60}, {"300x", 0, 60, 0, 60, 60}, {"240", 0, 0, 0, 240, 240},
        {"241", 0, 0, 0, 240, 240}, {"5000", 0, 0, 0, 240, 240}, {"-90", 0, 0, 0, 60, 60}, {"display", 0, 0, 0, 60, 60}, {"display", 0, 144, 0, 144, 144}, {"display", 0, 360, 0, 240, 240},
        {"display", 0, 59.94, 0, 59.94, 59.94}, {"display", 0, 144, "off", 144, 144}, {"display", 0, 144, "auto", 141, 141}, {"display", 0, 144, "138", 138, 138},
        {"display", 0, 144, "138.5", 138.5, 138.5}, {"display", 0, 144, "144", 141, 141}, {"display", 0, 144, "200", 141, 141}, {"display", 0, 144, "10", 30, 30}, {"display", 0, 144, "x", 141, 141},
        {"display", 0, 32, "auto", 30, 30}, {"60", 0, 60, "50", 60, 60}, {"display", 0, 360, "auto", 240, 240}, {"display", 0, 0, "50", 60, 60},
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
        set("TOTK_FPS_LIMIT", cases[i].limit), set("TOTK_FPS60", cases[i].old), set("TOTK_REFRESH_CAP", cases[i].cap), refresh = cases[i].refresh;
        double paced = hz_now(), told = frame_step_limit_hz();
        expect(near(paced, cases[i].paced) && near(told, cases[i].told), "limit %s on %.2f Hz with cap %s: %.3f and %.3f", cases[i].limit ? cases[i].limit : "none", refresh,
               cases[i].cap ? cases[i].cap : "none", paced, told);
        expect(sets[FPS60] == (fabs(told - 30) > 0.01 || cases[i].cap), "limit %s: the set fps60 is %d", cases[i].limit ? cases[i].limit : "none", sets[FPS60]);
    }
    set("TOTK_REFRESH_CAP", 0), *said = 0, set("TOTK_FPS_LIMIT", "241"), hz_now();
    expect(strstr(said, "=241 is above 240") && strstr(said, "limit 240 fps"), "a limit that is too high goes unsaid");
    set("TOTK_FPS_LIMIT", "90"), refresh = 0;
    scene_limit = 50, expect(near(hz_now(), 50) && near(frame_step_limit_hz(), 50), "a menu's limit"), scene_limit = 1e9;
    static const struct { const char *cap; double hz; } loads[] = {{"60", 60}, {"30", 30}, {"29", 90}, {"100", 90}, {"60x", 90}, {0, 90}};
    for (int i = 0; i < 6; i++) set("TOTK_LOADING_FPS", loads[i].cap), loading = 1, expect(near(hz_now(), loads[i].hz), "a loading screen's limit %d", i), loading = 0, expect(near(hz_now(), 90), "after loading");
    set("TOTK_LOADING_FPS", 0);
    generated = 1, expect(near(hz_now(), 45) && near(frame_step_limit_hz(), 90), "frame generation");
    set("TOTK_FPS_LIMIT", "50"), expect(near(hz_now(), 30), "frame generation below 30");
    refresh = 59.94, set("TOTK_FPS_LIMIT", "60"), expect(near(hz_now(), 29.97), "frame generation at 59.94"), generated = 0, refresh = 0;
    // slow motion: a step is at least 1/240 s
    static const struct { const char *percent, *scope, *limit; int freecam; double hz, speed; } slow[] = {
        {"50", "freecam", "240", 0, 240, 1}, {"50", "freecam", "240", 1, 120, .5}, {"50", "always", "240", 0, 120, .5}, {"15", "always", "60", 0, 36, .15}, {"3", "always", "60", 0, 36, .15},
        {"200", "always", "144", 0, 144, 2}, {"500", "always", "144", 0, 144, 2}, {"100", "always", "240", 0, 240, 1}, {"25.4", "freecam", "240", 2, 60, .25}, {"50", "always", "90", 0, 90, .5}};
    for (size_t i = 0; i < sizeof slow / sizeof *slow; i++) {
        set("TOTK_FREECAM_TIME_SCALE", slow[i].percent), set("TOTK_FREECAM_TIME_SCOPE", slow[i].scope), set("TOTK_FPS_LIMIT", slow[i].limit), freecam = slow[i].freecam;
        expect(near(hz_now(), slow[i].hz), "slow motion %d: %.2f", (int)i, hz_now());
#ifndef OLD
        expect(near(frame_speed(), slow[i].speed), "speed %d", (int)i);
#endif
    }
    freecam = 0, set("TOTK_FREECAM_TIME_SCALE", "100"), set("TOTK_FREECAM_TIME_SCOPE", "freecam");
    static const struct { const char *hz; uint64_t ns; } away[] = {{"0", 0}, {"-4", 0}, {"3", 200000000}, {"10", 100000000}, {"30", 33333333}, {"90", 16666666}};
    for (int i = 0; i < 6; i++) {
        set("TOTK_BG_FPS", away[i].hz);
        focused = 0, expect(frame_bg_period_ns() == away[i].ns, "in the background %d", i), focused = 1, expect(!frame_bg_period_ns(), "in front");
    }
    hz_now();
    int before = loose_calls;
    hz_now(), expect(loose_calls == before && loose == 12.5f && cameras == before, "settings that did not change are read again");
    expect(!toggles == (rt_game_version != 143), "the flowing garments of 1.4.3");
}

// ---------------------------------------------------------------- steps and clocks
static float page_float(int i) {
    float f;
    return memcpy(&f, page + 4 * i, 4), f;
}
static uint64_t shown = 1000000000;
static void model(int realtime) {
    // the step the page has, the clocks, all worked out in another way
    double window[5] = {0}, now = realtime ? (float)(1. / 60) : 0, game = 0, world = -1;
    int have = 0;
    uint32_t r = 12345;
    put_link(0, 105, 0);
    for (int frame = 0; frame < 4000; frame++) {
        r = r * 1103515245 + 12345;
        uint32_t k = r >> 16;
        uint64_t gap = k % 97 == 0 ? 400000000 : k % 89 == 0 ? 500000 : k % 31 == 0 ? 90000000 : k % 1000 < 500 ? 4000000 + k * 50 : 8000000 + k * 400;
        int interval = (int)(k % 5);
        double speed = 1;
        if (frame == 2000 || frame == 3000) set("TOTK_FREECAM_TIME_SCOPE", frame == 2000 ? "always" : "freecam"), set("TOTK_FREECAM_TIME_SCALE", frame == 2000 ? "40" : "100");
        if (frame >= 2000 && frame < 3000) speed = .4;
        if (frame == 50) put_link(300, 105, -20);
        double stepped = realtime ? now : (interval ? interval : 1) / 60., took = frame ? (double)gap / 1e9 : 0;
        shown += gap;
        frame_step_present(shown, interval);
        if (frame && realtime) {
            if (gap > 250000000 || gap < 1000000) have = 0;
            else {
                memmove(window + 1, window, 4 * sizeof *window), window[0] = took > 1. / 15 ? 1. / 15 : took;
                if (have < 5) have++;
                double sum = 0;
                for (int i = have; i--;) sum += window[i];
                double s = sum / have * speed;
                now = (float)(s < 1. / 240 ? 1. / 240 : s > 1. / 15 ? 1. / 15 : s);
            }
        }
        float is = realtime ? (float)now : (float)stepped;
        expect(fabsf(page_float(1) - is) < 1e-7f && fabsf(page_float(0) - is * 30) < 1e-5f && fabsf(page_float(2) - is * 60) < 1e-5f, "frame %d: the page has %f, not %f", frame, page_float(1), is);
        expect(fabs(frame_step_now_s() - (realtime ? is : 1. / 60)) < 1e-7, "frame %d: the step is %f", frame, frame_step_now_s());
        game += floor(stepped * 1e6 + .5);
        expect(frame_step_ticks() == (uint64_t)(game * 60 / 1e6), "frame %d: %llu ticks, not %f", frame, (unsigned long long)frame_step_ticks(), game * 60 / 1e6);
        if (world >= 0) world += floor((realtime ? stepped : took > 1. / 15 ? 1. / 15 : took) * 1e6 + .5);
        else if (frame == 50) world = 0;
        expect(frame_step_world_us() == (int64_t)world, "frame %d: the world's clock has %lld, not %.0f", frame, (long long)frame_step_world_us(), world);
        if (failed > 20) return;
    }
}

static void begin(int realtime) {
    sets[REALTIME] = realtime, sets[CLIMB] = 1, sets[CLOTH] = 0;
    set("TOTK_FPS_LIMIT", realtime ? "144" : "30");
    expect(frame_step_limit_hz() == 0, "a limit before the start");
    frame_step_init();
    expect(frame_step_realtime() == realtime && sets[CLIMB] == realtime && sets[CLOTH] == 1 && sets[FPS60] == realtime && cloths == 1, "the sets at the start");
    expect(page_float(1) == (realtime ? 1.f / 60 : 1.f / 30), "the first step is %f", page_float(1));
    expect(garments == (rt_game_version != 110), "garments");
    if (!realtime) set("TOTK_FPS_LIMIT", "144"), refresh = 0, frame_step_cap_ns(), expect(near(frame_step_limit_hz(), 60) && strstr(said, "above 60 need"), "more than 60 without the real-time step");
}

static void trace(int realtime) {   // tools read these lines
    rt_trace = RT_TRACE_PERF, *said = 0;
    put_link(0, 0, 0);
    for (int i = 0; i <= 240; i++) {
        if (i == 240) memcpy(memory + 0x6800 + 0x2b4, (float[3]){3, 0, 4}, 12);
        frame_step_present(shown += 10000000, 1 + i % 4);
    }
    const char *last = strstr(said, "\nfps: ");
    const char *want = realtime ? "\nfps: 120 frames in 1.200 s (100.0 fps), 1.200 s game stepped, speed 1.000; interval 1/2/3+ 30/30/60; player 3.0 0.0 4.0, 5.00 m in 1.200 s = 4.17 m/s"
                                : "\nfps: 120 frames in 1.200 s (100.0 fps), whole-vsync steps; interval 1/2/3+ 30/30/60; player 3.0 0.0 4.0, 5.00 m in 1.200 s = 4.17 m/s";
    expect(last && !strncmp(last, want, strlen(want)), "the line is %s", last ? last : said);
    rt_trace = 0;
}

// ---------------------------------------------------------------- pictures
#ifndef OLD
static void series(void) {
    static const struct { const char *text; int by_clock; double first, last, step; } good[] = {{"5-20:5", 0, 5, 20, 5}, {"0-0:1", 0, 0, 0, 1}, {"w1.5-3:0.5", 1, 1.5e6, 3e6, .5e6}, {"w0-1:0.000001", 1, 0, 1e6, 1}};
    static const char *const bad[] = {"5-20", "5-20:0", "w3-1:1", "w0-1:0.0000001", "w-1-3:1", "w0-1:1x", "wnan-1:1", "w0-1:-1", "w0-1e30:1", "x"};
    const char *wrong;
    for (int i = 0; i < 4; i++) {
        ShotSeries s = shot_series(good[i].text, &wrong);
        expect(!wrong && s.by_clock == good[i].by_clock && s.first == good[i].first && s.last == good[i].last && s.step == good[i].step, "the series %s", good[i].text);
    }
    for (int i = 0; i < 10; i++) expect(!shot_series(bad[i], &wrong).step && wrong, "%s passed", bad[i]);
    expect(!shot_series(NULL, &wrong).step && !wrong, "no series");
    ShotSeries s = shot_series("5-20:5", &wrong);
    for (uint64_t n = 1; n < 40; n++) expect(shot_due(&s, n, -1) == (n >= 5 && n <= 20 && n % 5 == 0), "present %d", (int)n);
    s = shot_series("7-20:5", &wrong);
    for (uint64_t n = 9; n < 40; n++) expect(shot_due(&s, n, -1) == (n == 12 || n == 17), "present %d of 7", (int)n);
    s = shot_series("w1-3:0.5", &wrong);
    static const struct { int64_t us; int due; } times[] = {{-1, 0}, {0, 0}, {999999, 0}, {1000000, 1}, {1000001, 0}, {1499999, 0}, {1510000, 1}, {2700000, 1}, {2990000, 0}, {3100000, 1}, {3600000, 0}};
    for (int i = 0; i < 11; i++) expect(shot_due(&s, 1, times[i].us) == times[i].due, "at %d us", (int)times[i].us);
    uint8_t in[7 * 5 * 4], out[3 * 2 * 4], up[14 * 5 * 4];
    for (int i = 0; i < 35; i++) in[4 * i] = (uint8_t)(i % 7 * 10), in[4 * i + 1] = (uint8_t)(i / 7 * 10), in[4 * i + 2] = 255, in[4 * i + 3] = 9;
    shot_shrink(in, 7, 5, out, 3, 2);   // columns 0-1, 2-3, 4-6 and rows 0-1, 2-4
    static const uint8_t want[] = {5, 5, 255, 255, 25, 5, 255, 255, 50, 5, 255, 255, 5, 30, 255, 255, 25, 30, 255, 255, 50, 30, 255, 255};
    expect(!memcmp(out, want, sizeof out), "a smaller picture");
    shot_shrink(in, 7, 5, up, 14, 5), expect(up[4 * 13] == 60 && up[4 * 2] == 10 && up[4 * (14 * 4) + 1] == 40, "a larger one");
}
#endif
static void pictures(const char *folder) {
    static const int sizes[][2] = {{1, 1}, {3, 2}, {127, 129}, {16383, 1}, {16384, 1}, {640, 333}, {1, 13107}};   // 16383 x 1 fills a block but for two
    for (int i = 0; i < 7; i++) {
        int w = sizes[i][0], h = sizes[i][1];
        uint8_t *p = malloc(4 * (size_t)w * h);
        for (int k = 0; k < 4 * w * h; k++) p[k] = i == 5 ? 255 : (uint8_t)(k * 7 + k / 251);
        char path[400];
        snprintf(path, sizeof path, "%s/%dx%d.png", folder, w, h);
        expect(rt_write_png_try(path, p, (uint32_t)w, (uint32_t)h), "%s cannot be written", path);
        free(p);
    }
    char path[400];
    snprintf(path, sizeof path, "%s/none/x.png", folder);
    expect(!rt_write_png_try(path, page, 1, 1), "a picture in no folder");
}

int main(int argc, char **argv) {
    int realtime = atoi(argv[1]);
    if (realtime == 2) {   // a version without the sets
        no_sets = 1, frame_step_init();
        frame_step_present(1000, 3), frame_step_present(50001000, 3);
        expect(!frame_step_realtime() && frame_step_ticks() == 6 && frame_step_now_s() == 1. / 60 && page_float(1) == 0, "without a patch table");
    } else {
        find_link();
        begin(realtime);
        model(realtime);
        trace(realtime);
        if (realtime) limits(), pictures(argv[2]);
#ifndef OLD
        series();
#endif
    }
    if (failed && getenv("SHOW")) puts(said);
    printf("version %d, step %d: %d failed\n", rt_game_version, realtime, failed);
    return failed != 0;
}
