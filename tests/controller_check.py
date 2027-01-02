"""Check the controller the game sees (runtime/ov_input.c) and its vibration (runtime/rumble.c) without a game: every
nn::hid function is called the way the game calls it.

python tests/controller_check.py --cc clang
    runs the checks, then plants faults in copies of the sources and expects the checks to notice each one.
python tests/controller_check.py --cc clang --against <another runtime folder>
    instead makes the same random calls to both versions and compares every answer and everything the controller got.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'runtime'

HOST = r'''
#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cfg.h"
#include "host.h"
#include "input.h"
#include "ov.h"
#include "platform/platform.h"
static struct { const char *name; GuestFn fn; } functions[64];
static int nfunctions;
#undef HOST_OVERRIDE
#define JOIN_(a, b) a##b
#define JOIN(a, b) JOIN_(a, b)
#define HOST_OVERRIDE(sym, fn) HOST_OVERRIDE_(sym, fn, __COUNTER__)
#define HOST_OVERRIDE_(sym, fn_, n) __attribute__((constructor)) static void JOIN(add_, n)(void) { functions[nfunctions].name = sym; functions[nfunctions++].fn = fn_; }

static uint64_t now = 1000000000ull;
static int handheld, hd_ready, motion_on = 1, restarts, starts, logs, polls, live;
static char order[4096];
static struct { int hd; unsigned low, high, ms; uint8_t d[8]; } got;
static int sends, version = 1;
static double strength = 130, curve = 0.6;
static int hd_set = 1;
static const char *rumble_set;
static jmp_buf fatal; static int fatal_ok;
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
void plat_mutex_lock_shared(PlatMutex *m) { (void)m; }
void plat_mutex_unlock_shared(PlatMutex *m) { (void)m; }
uint64_t kern_now_ns(void) { return now; }
int ov_handheld(void) { return handheld; }
unsigned cfg_version(void) { return (unsigned)version; }
double cfg_double(const char *n) { return strstr(n, "CURVE") ? curve : strength; }
int cfg_bool(const char *n) { return !strcmp(n, "TOTK_RUMBLE_HD") && hd_set; }
const char *cfg_get(const char *n) { return !strcmp(n, "TOTK_RUMBLE") ? rumble_set : NULL; }
void rt_log(const char *f, ...) { (void)f; logs++; }
void rt_fatal(const char *f, ...) {
    if (fatal_ok) longjmp(fatal, 1);
    va_list a; va_start(a, f); vprintf(f, a); puts(""); fflush(stdout); _Exit(3);
}
int input_rumble(uint16_t low, uint16_t high, uint32_t ms) { got.hd = 0, got.low = low, got.high = high, got.ms = ms, sends++; return 1; }
int input_rumble_hd_ready(void) { return hd_ready; }
int input_rumble_hd(const uint8_t d[8]) { got.hd = 1, memcpy(got.d, d, 8), sends++; return 1; }
int input_rumble_triggers_enabled(void) { return 0; }
int input_motion_enabled(void) { return motion_on; }
void input_motion_start(void) { starts++; }
MotionFusion *motion_global(void) { return NULL; }
void motion_restart(MotionFusion *m) { (void)m, restarts++; }
int motion_read(MotionFusion *m, MotionState *s, int max, uint64_t t) {
    (void)m, (void)t;
    int n = live < max ? live : max;
    for (int i = 0; i < n; i++) s[i] = (MotionState){.sampling = 100 - i, .attributes = 1};
    return n;
}
void input_poll(uint64_t *b, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry) { strcat(order, "input "), polls++, *b = 0x123, *lx = 1, *ly = -2, *rx = 3, *ry = -4; }
#define HOOK(name) void name(struct Cpu *c) { (void)c; strcat(order, #name " "); }
HOOK(true_pause_guest) HOOK(quicksave_guest) HOOK(m1_durability_guest) HOOK(map_travel_guest) HOOK(map_hints_guest) HOOK(freecam_subject_guest)
HOOK(freecam_warp_guest) HOOK(menu_cam_guest) HOOK(bench_flight_guest) HOOK(world_env_guest) HOOK(look_auto_guest) HOOK(spawner_guest)
HOOK(actor_path_guest) HOOK(actors_guest) HOOK(actor_tools_guest)
void fps_scene_guest(void) { strcat(order, "fps_scene "); }
void world_state_poll(void) { strcat(order, "world_state "); }
void animals_calm_guest(void) { strcat(order, "animals "); }
void glue_hide_guest(void) { strcat(order, "glue "); }
uint64_t plat_now_ns(void) { return now; }
static int light_wanted, there = 1, life_reads, lights, light_quarters, light_most;   // Link's hearts for the light bar
int input_light_hearts_wanted(void) { return light_wanted; }
int game_player_life(int *quarters, int *most) { life_reads++; if (there) *quarters = 7, *most = 24; return there; }
void input_light_hearts(int quarters, int most) { lights++, light_quarters = quarters, light_most = most; }
void mirror_world_pad(int32_t l[2], int32_t r[2]) { (void)l, (void)r; }   // off: mirror_world_test.c has its own checks
void mirror_world_motion(MotionState *s, int count) { (void)s, (void)count; }
void vk_reflex_marker(int m, uint64_t id) { if (m == 6 && id == 9) strcat(order, "reflex"); }
uint64_t vk_reflex_frame(void) { return 9; }

#include "ov_input.c"
#ifdef HAVE_RUMBLE
#include RUMBLE
#endif
#undef MS

static uint64_t call(const char *part, uint64_t a, uint64_t b, uint64_t d, uint64_t e) {
    static Cpu c;
    GuestFn fn = NULL;
    for (int i = 0; i < nfunctions; i++) if (strstr(functions[i].name, part)) { if (fn) printf("two functions for %s\n", part), _Exit(4); fn = functions[i].fn; }
    if (!fn) printf("no function %s\n", part), _Exit(4);
    c.x[0] = a, c.x[1] = b, c.x[2] = d, c.x[3] = e;
    fatal_ok = 1;
    if (setjmp(fatal)) { fatal_ok = 0; return 0xfa7a1; }
    fn(&c);
    fatal_ok = 0;
    return c.x[0];
}
#define P(x) (uint64_t)(uintptr_t)(x)
#define STYLES "SetSupportedNpadStyleSet"
#define SEND "18SendVibrationValueE"
static const char *const pads[] = {"16NpadFullKeyState", "17NpadHandheldState", "16NpadJoyDualState", "16NpadJoyLeftState", "17NpadJoyRightState"};
'''

CHECKS = HOST + r'''
static int failed;
#define CHECK(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); failed = 1; } } while (0)
#define FATAL 0xfa7a1
typedef struct { float v[4]; } Tones;
static uint32_t hl = 0x3, hr = 0x10003;
static void feel_(int side, float al, float fl, float ah, float fh) { Tones t = {{al, fl, ah, fh}}; call(SEND, P(side ? &hr : &hl), P(&t), 0, 0); }
static void quiet(void) { feel_(0, 0, 160, 0, 320), feel_(1, 0, 160, 0, 320), now += 1000000000; }
int main(void) {
    struct { int64_t number; uint64_t buttons; int32_t s[4]; uint32_t on, pad; } s, before;
    uint32_t player = 0, console = 0x20, ids[3] = {5, 0, 7}, h[3];
    CHECK(nfunctions == 30);
    memset(&s, 0xee, sizeof s), before = s;
    CHECK(call(pads[0], P(&s), 1, P(&player), 0) == 1 && !s.on && !s.buttons && !polls);   // before InitializeNpad
    call("InitializeNpad", 0, 0, 0, 0);
    int64_t first = s.number;
    order[0] = 0;
    CHECK(call(pads[0], P(&s), 16, P(&player), 0) == 1 && s.on == 1 && s.number == first + 1 && s.buttons == 0x123 && s.s[0] == 1 && s.s[1] == -2 && s.s[2] == 3 && s.s[3] == -4);
    CHECK(!strcmp(order, "true_pause_guest fps_scene input quicksave_guest m1_durability_guest map_travel_guest map_hints_guest freecam_subject_guest freecam_warp_guest "
                         "menu_cam_guest bench_flight_guest world_env_guest world_state look_auto_guest spawner_guest actor_path_guest actors_guest animals glue actor_tools_guest reflex"));

    // Link's hearts for the light bar: read only when it shows them, ten times a second; gone after a second without any
    #define READ() call(pads[0], P(&s), 1, P(&player), 0)
    CHECK(!life_reads && !lights);
    light_wanted = 1, READ(); CHECK(life_reads == 1 && lights == 1 && light_quarters == 7 && light_most == 24);
    now += 99999999, READ(); CHECK(life_reads == 1); now += 1, READ(); CHECK(life_reads == 2 && lights == 2);
    there = 0, now += 100000000, READ(); CHECK(life_reads == 3 && lights == 2);
    now += 900000000, READ(); CHECK(life_reads == 4 && lights == 2);
    now += 100000000, READ(); CHECK(life_reads == 5 && lights == 3 && !light_quarters && !light_most);
    there = 1, now += 100000000, READ(); CHECK(lights == 4 && light_most == 24);
    there = 0, now += 1000000000, READ(); CHECK(lights == 4);   // the second counts from the last hearts
    light_wanted = 0, there = 1, now += 1000000000, READ(); CHECK(life_reads == 7 && lights == 4);

    polls = 0;
    for (int i = 1; i < 5; i++) CHECK(call(pads[i], P(&s), 1, P(&player), 0) == 1 && !s.on && !s.buttons);
    CHECK(call(pads[0], P(&s), 1, P(&console), 0) == 1 && !s.on && !polls);
    s = before;
    CHECK(call(pads[0], P(&s), 0, P(&player), 0) == 0 && call(pads[0], P(&s), (uint32_t)-1, P(&player), 0) == 0 && !memcmp(&s, &before, sizeof s));
    CHECK(call(pads[0], 0, 1, P(&player), 0) == FATAL && call(pads[0], P(&s), 1, 0, 0) == FATAL);

    // which controllers the game takes
    CHECK(call("GetNpadStyleSet", P(&player), 0, 0, 0) == 1 && call("GetNpadStyleSet", P(&console), 0, 0, 0) == 0);
    call(STYLES, 6, 0, 0, 0); CHECK(call("GetNpadStyleSet", P(&player), 0, 0, 0) == 0); order[0] = 0; call(pads[0], P(&s), 1, P(&player), 0); CHECK(!s.on);
    call(STYLES, 7, 0, 0, 0); CHECK(call("GetNpadStyleSet", P(&player), 0, 0, 0) == 1);
    call("SetSupportedNpadIdType", P(ids), 1, 0, 0); CHECK(call("GetNpadStyleSet", P(&player), 0, 0, 0) == 0);
    call("SetSupportedNpadIdType", P(ids), 3, 0, 0); CHECK(call("GetNpadStyleSet", P(&player), 0, 0, 0) == 1);
    call("SetSupportedNpadIdType", 0, 0, 0, 0); CHECK(call("GetNpadStyleSet", P(&player), 0, 0, 0) == 0);
    CHECK(call("SetSupportedNpadIdType", P(ids), 11, 0, 0) == FATAL && call("SetSupportedNpadIdType", 0, 1, 0, 0) == FATAL);
    call("SetSupportedNpadIdType", P(ids), 3, 0, 0);
    call("DisconnectNpad", P(&console), 0, 0, 0); CHECK(call("GetNpadStyleSet", P(&player), 0, 0, 0) == 1);
    call("DisconnectNpad", P(&player), 0, 0, 0); CHECK(call("GetNpadStyleSet", P(&player), 0, 0, 0) == 0);
    call("SetSupportedNpadIdType", P(ids), 3, 0, 0);
    uint32_t applet[2] = {9, 9};
    CHECK(call("ShowControllerSupport", P(applet), 0, 0, 0) == 0 && applet[0] == 1 && applet[1] == 0 && call("ShowControllerSupport", 0, 0, 0, 0) == 0);
    handheld = 1, ids[1] = 0x20, call("SetSupportedNpadIdType", P(ids), 3, 0, 0);
    call("ShowControllerSupport", P(applet), 0, 0, 0); CHECK(applet[1] == 0x20 && call("GetNpadStyleSet", P(&console), 0, 0, 0) == 2);
    order[0] = 0; CHECK(call(pads[1], P(&s), 1, P(&console), 0) == 1 && s.on); call(pads[0], P(&s), 1, P(&console), 0); CHECK(!s.on);
    CHECK(call("GetVibrationDeviceHandles", P(h), 2, P(&console), 2) == 2 && h[0] == 0x2004 && h[1] == 0x12004);
    uint8_t yes = 9; CHECK(call("IsVibrationDeviceMounted", P(&yes), P(&h[1]), 0, 0) == 0 && yes == 1); call("IsVibrationDeviceMounted", P(&yes), P(&hr), 0, 0); CHECK(!yes);
    handheld = 0;

    // no mouse, no keyboard
    call("InitializeMouse", 0, 0, 0, 0), call("InitializeKeyboard", 0, 0, 0, 0), call("SetNpadJoyHoldType", 1, 0, 0, 0);
    int64_t m[6]; memset(m, 0xee, sizeof m); CHECK(call("GetMouseStates", P(m), 1, 0, 0) == 1 && m[0] > 0 && !m[1] && !m[4] && m[5] != 0 && !call("GetMouseStates", P(m), 0, 0, 0));
    int64_t k[7]; memset(k, 0xee, sizeof k); call("GetKeyboardState", P(k), 0, 0, 0); CHECK(k[0] == m[0] + 1 && !k[1] && !k[5] && k[6] != 0);

    // handles
    static const struct { uint32_t styles; int n; uint32_t a, b; int sn; uint32_t sa, sb; } want[] = {
        {1, 2, 0x3, 0x10003, 1, 0x20003, 0}, {2, 2, 0x4, 0x10004, 1, 0x20004, 0}, {4, 2, 0x5, 0x10005, 2, 0x5, 0x10005}, {8, 1, 0x6, 0, 1, 0x6, 0},
        {16, 1, 0x10007, 0, 1, 0x10007, 0}, {32, 1, 0x8, 0, 1, 0x20003, 0}, {64, 0, 0, 0, 1, 0x20003, 0}, {128, 0, 0, 0, 0, 0, 0}, {256, 2, 4, 0x10004, 1, 0x20004, 0},
        {512, 0, 0, 0, 0, 0, 0}, {1024, 1, 0xd, 0, 0, 0, 0}, {2048, 0, 0, 0, 0, 0, 0}, {4096, 0, 0, 0, 0, 0, 0}, {1u << 29, 2, 0x20, 0x10020, 0, 0, 0}, {1u << 30, 2, 0x21, 0x10021, 0, 0, 0}};
    uint32_t seven = 7, ten = 0x10, bad = 8;
    for (size_t i = 0; i < sizeof want / sizeof *want; i++) {
        h[0] = h[1] = 0; CHECK(call("GetVibrationDeviceHandles", P(h), 3, P(&player), want[i].styles) == (uint64_t)want[i].n && h[0] == want[i].a && h[1] == want[i].b);
        h[0] = h[1] = 0; CHECK(call("GetSixAxisSensorHandles", P(h), 3, P(&player), want[i].styles) == (uint64_t)want[i].sn && h[0] == want[i].sa && h[1] == want[i].sb);
    }
    CHECK(call("GetSixAxisSensorHandles", P(h), 3, P(&player), 0x40000040) == 0 && call("GetSixAxisSensorHandles", P(h), 3, P(&player), 0x180) == 0);
    h[1] = 77; CHECK(call("GetVibrationDeviceHandles", P(h), 1, P(&seven), 1) == 1 && h[0] == 0x703 && h[1] == 77 && call("GetSixAxisSensorHandles", P(h), 1, P(&ten), 4) == 1 && h[0] == 0x1005 && h[1] == 77);
    CHECK(call("GetVibrationDeviceHandles", P(h), 2, P(&bad), 1) == FATAL && call("GetSixAxisSensorHandles", P(h), 0, P(&player), 1) == FATAL);
    rumble_set = "0"; CHECK(call("GetVibrationDeviceHandles", P(h), 2, P(&player), 1) == 0); rumble_set = NULL;

    // the sensor
    MotionState st[4]; int32_t count = 9; uint32_t sensor = 0x20003, other = 0x20103;
    #define REST(x) ((x).sampling == 0 && (x).acc[2] == -1 && (x).dir[0] == 1 && (x).dir[4] == 1 && (x).dir[8] == 1 && !(x).attributes)
    live = 2; memset(st, 0xee, sizeof st);
    CHECK(call("GetSixAxisSensorStatesE", P(&count), P(st), 3, P(&sensor)) == 0 && count == 3 && REST(st[0]) && REST(st[2]) && st[3].attributes == 0xeeeeeeee);   // not started
    call("StartSixAxisSensor", P(&other), 0, 0, 0); CHECK(!starts); call("StartSixAxisSensor", P(&hl), 0, 0, 0); CHECK(!starts); call("StartSixAxisSensor", P(&sensor), 0, 0, 0); CHECK(starts == 1 && restarts == 1);
    call("GetSixAxisSensorStatesE", P(&count), P(st), 4, P(&sensor)); CHECK(count == 4 && st[0].sampling == 100 && st[1].sampling == 99 && st[2].sampling == 99 && st[3].sampling == 99);
    call("GetSixAxisSensorStateE", P(st), P(&sensor), 0, 0); CHECK(st[0].sampling == 100 && st[1].sampling == 99);
    call("GetSixAxisSensorStateE", P(st), P(&other), 0, 0); CHECK(REST(st[0]));
    motion_on = 0, call("GetSixAxisSensorStateE", P(st), P(&sensor), 0, 0); CHECK(REST(st[0])); motion_on = 1;
    live = 0, call("GetSixAxisSensorStateE", P(st), P(&sensor), 0, 0); CHECK(REST(st[0])); live = 2;
    call("StopSixAxisSensor", P(&other), 0, 0, 0), call("GetSixAxisSensorStateE", P(st), P(&sensor), 0, 0); CHECK(!REST(st[0]));
    call("StopSixAxisSensor", P(&sensor), 0, 0, 0), call("GetSixAxisSensorStateE", P(st), P(&sensor), 0, 0); CHECK(REST(st[0]));
    call("GetSixAxisSensorStatesE", P(&count), P(st), 0, P(&sensor)); CHECK(count == 0);

    // rumble: what the game may ask
    uint32_t info[2]; float t[4]; Tones two[2] = {{{0, 100, 0, 400}}, {{0, 150, 0, 300}}}; uint32_t both[2] = {hr, hl};
    call("GetActualVibrationValue", P(t), P(&hl), 0, 0); CHECK(t[0] == 0 && t[1] == 160 && t[2] == 0 && t[3] == 320);
    CHECK(call("InitializeVibrationDevice", P(&hl), 0, 0, 0) == 0 && call("InitializeVibrationDevice", 0, 0, 0, 0) == FATAL);
    CHECK(call("SendVibrationValues", P(both), P(two), 2, 0) == 0); call("GetActualVibrationValue", P(t), P(&hl), 0, 0); CHECK(t[1] == 150); call("GetActualVibrationValue", P(t), P(&hr), 0, 0); CHECK(t[1] == 100);
    call("GetActualVibrationValue", P(t), P(&sensor), 0, 0); CHECK(t[1] == 160);
    call("GetVibrationDeviceInfo", P(info), P(&hr), 0, 0); CHECK(info[0] == 1 && info[1] == 2); call("GetVibrationDeviceInfo", P(info), P(&hl), 0, 0); CHECK(info[1] == 1);
    call("GetVibrationDeviceInfo", P(info), P(&sensor), 0, 0); CHECK(!info[0] && !info[1]);
    CHECK(!sends);
    logs = 0, feel_(0, NAN, 1, 1, 1); call("GetActualVibrationValue", P(t), P(&hl), 0, 0); CHECK(t[0] == 0 && t[1] == 160 && !sends);

    // rumble: two motors. The low tone is the heavy motor's, the high one the light one's, and between them they share.
    now += 1000000000;
    feel_(0, 0.5f, 160, 0, 320); CHECK(sends == 1 && !got.hd && got.low == rumble_motor(0.5f, 0.6f, 1.3f) && !got.high && got.ms == 250); quiet();
    CHECK(got.low == 0 && got.high == 0 && got.ms == 0);
    feel_(1, 0, 160, 0.2f, 320); CHECK(!got.low && got.high == rumble_motor(0.2f, 0.6f, 1.3f)); quiet();
    curve = 1, strength = 100, version++;
    feel_(0, 0.6f, 226.274f, 0, 320); CHECK(abs((int)got.low - 19661) < 4 && abs((int)got.high - 19661) < 4); quiet();
    feel_(0, 0.3f, 100, 0.4f, 100); CHECK(abs((int)got.low - 32768) < 3 && !got.high); quiet();    // as energies
    feel_(0, 0.3f, 100, 0, 320), now += 20000000, feel_(1, 0.2f, 100, 0, 320); CHECK(abs((int)got.low - 19661) < 3); quiet();
    feel_(0, 9, 100, 0, 320); CHECK(got.low == 65535); quiet();
    strength = 0, version++, sends = 0, feel_(0, 1, 160, 1, 320); CHECK(!sends); strength = 900, version++, now += 20000000, feel_(0, 0.2f, 160, 0, 320); CHECK(abs((int)got.low - 39321) < 3); quiet();
    strength = 100, version++;

    // when: a change after 10 ms at the earliest, the same again after 50, silence at once and once, a side for 250 ms
    feel_(0, 0.5f, 160, 0, 320), sends = 0;
    now += 9000000, feel_(0, 0.6f, 160, 0, 320); CHECK(!sends); now += 1000000, feel_(0, 0.6f, 160, 0, 320); CHECK(sends == 1);
    now += 49000000, feel_(0, 0.6f, 160, 0, 320); CHECK(sends == 1); now += 1000000, feel_(0, 0.6f, 160, 0, 320); CHECK(sends == 2);
    now += 1000000, feel_(0, 0, 160, 0, 320); CHECK(sends == 3 && !got.low && !got.ms); now += 90000000, feel_(0, 0, 160, 0, 320); CHECK(sends == 3);
    feel_(0, 0.5f, 160, 0, 320), now += 250000000, feel_(1, 0, 160, 0, 320); CHECK(got.low); now += 1000000, feel_(1, 0, 160, 0, 320); CHECK(!got.low);
    feel_(0, 0.5f, 160, 0, 320); uint8_t may = 9; call("PermitVibration", 0x100, 0, 0, 0); CHECK(!got.low && call("IsVibrationPermitted", P(&may), 0, 0, 0) == 0 && may == 0);
    now += 90000000, feel_(0, 0.5f, 160, 0, 320); CHECK(!got.low); call("PermitVibration", 1, 0, 0, 0); CHECK(got.low); call("IsVibrationPermitted", P(&may), 0, 0, 0); CHECK(may == 1); quiet();

    // rumble on a Switch controller
    uint8_t d[8];
    strength = 130, version++, hd_ready = 1, sends = 0;
    feel_(0, 0, 160, 0, 320); CHECK(sends == 1 && got.hd && !memcmp(got.d, "\0\1@@\0\1@@", 8)); feel_(0, 0, 160, 0, 320); CHECK(sends == 1); now += 90000000;
    feel_(0, 0.5f, 170, 0.1f, 330); rumble_hd_encode(0.5f, 170, 0.1f, 330, d), rumble_hd_encode(0, 160, 0, 320, d + 4); CHECK(!memcmp(got.d, d, 8)); now += 20000000;
    feel_(1, 0.7f, 180, 0, 320); rumble_hd_encode(0.7f, 180, 0, 320, d + 4); CHECK(!memcmp(got.d, d, 8)); now += 20000000;
    hd_ready = 2, feel_(0, 0.5f, 170, 0.1f, 330); memcpy(d, d + 4, 4); CHECK(!memcmp(got.d, d, 8)); now += 20000000;
    hd_set = 0, version++, feel_(0, 0.5f, 160, 0, 320); CHECK(!got.hd && got.low); hd_set = 1, version++, now += 20000000;
    strength = 65, version++, feel_(1, 0, 160, 0, 320), feel_(0, 0.5f, 170, 0, 320); now += 60000000, feel_(0, 0.5f, 170, 0, 320); rumble_hd_encode(0.25f, 170, 0, 320, d); CHECK(got.hd && !memcmp(got.d, d, 4));
    CHECK(logs < 12);

    // the two forms by themselves
    CHECK(rumble_motor(0, 0.6f, 1.3f) == 0 && rumble_motor(0.5f, 0.6f, 0) == 0 && rumble_motor(NAN, 1, 1) == 0 && rumble_motor(1, 0.6f, 3) == 65535 && rumble_motor(0.25f, 1, 1) == 16384);
    rumble_hd_encode(1, 160, 1, 320, d); CHECK(d[0] == 0 && d[1] == 0xc9 && d[2] == 0x40 && d[3] == 0x72);
    rumble_hd_encode(0.007843f, 160, 0, 320, d); CHECK(d[1] == 1 && d[2] == 0xc0 && d[3] == 0x40);
    rumble_hd_encode(0.016720f, 41, 0.016720f, 1253, d); CHECK(d[0] == 0xfc && d[1] == 9 && d[2] == 1 && d[3] == 0x42);
    return failed;
}
'''

# The calls a game could make, at random, on a controller that changes its mind.
TRACE = HOST + r'''
static unsigned seed;
static int any(int n) { seed = seed * 1103515245u + 12345u; return (int)(seed >> 16 & 0x7fff) % n; }
static uint32_t some_id(void) { static const uint32_t t[] = {0, 0, 0, 0x20, 0x20, 1, 7, 0x10}; return t[any(8)]; }
static uint32_t some_handle(void) {
    static const uint32_t t[] = {3, 0x10003, 3, 0x10003, 3, 0x10003, 0x20003, 0x2004, 0x12004, 0x22004, 0x103, 0x5, 0x30003};
    return t[any(13)];
}
int main(int argc, char **argv) {
    (void)argc;
    seed = (unsigned)atoi(argv[1]);
    call("InitializeMouse", 0, 0, 0, 0), call("InitializeKeyboard", 0, 0, 0, 0);
    for (int i = 0; i < 400000; i++) {
        uint32_t out[32], id = some_id(), h = some_handle(), ids[3] = {some_id(), some_id(), some_id()};
        int32_t count = 0;
        float t[2][4];
        uint64_t r = 0;
        int what = any(40);
        memset(out, 0, sizeof out);
        now += any(3) ? (uint64_t)any(12) * 1000000 : (uint64_t)any(30000) * 10000;
        for (int s = 0; s < 2; s++)
            for (int j = 0; j < 4; j++) t[s][j] = j & 1 ? 60 + (float)any(600) : any(3) ? (float)any(1100) / 1000 : 0;
        if (!any(50)) t[0][any(4)] = NAN;
        if (!any(4)) memset(t, 0, sizeof t);
        switch (what) {
        case 0: r = call(any(2) ? "InitializeNpad" : "SetNpadJoyHoldType", 0, 0, 0, 0) * 0; break;
        case 1: call("SetSupportedNpadIdType", P(ids), (uint64_t)any(4), 0, 0); break;
        case 2: call(STYLES, (uint64_t)any(8) | 1, 0, 0, 0); break;
        case 3: r = call("GetNpadStyleSet", P(&id), 0, 0, 0); break;
        case 4: if (!any(8)) call("DisconnectNpad", P(&id), 0, 0, 0); break;
        case 5: r = call("ShowControllerSupport", P(out), 0, 0, 0); break;
        case 6: r = call("GetMouseStates", P(out), (uint64_t)any(3), 0, 0); break;
        case 7: call("GetKeyboardState", P(out), 0, 0, 0); break;
        case 8: r = call("GetVibrationDeviceHandles", P(out), 1 + (uint64_t)any(3), P(&id), 1u << any(31)); break;
        case 9: r = call("GetSixAxisSensorHandles", P(out), 1 + (uint64_t)any(3), P(&id), any(2) ? 1u << any(31) : (unsigned)any(32768) << any(17)); break;
        case 10: r = call("InitializeVibrationDevice", P(&h), 0, 0, 0); break;
        case 11: r = call("GetActualVibrationValue", P(out), P(&h), 0, 0); break;
        case 12: r = call("GetVibrationDeviceInfo", P(out), P(&h), 0, 0); break;
        case 13: r = call("IsVibrationDeviceMounted", P(out), P(&h), 0, 0); break;
        case 14: r = call("IsVibrationPermitted", P(out), 0, 0, 0); break;
        case 15: r = call("PermitVibration", (uint64_t)(any(4) != 0), 0, 0, 0); break;
        case 16: r = call("StartSixAxisSensor", P(&h), 0, 0, 0); break;
        case 17: if (!any(3)) r = call("StopSixAxisSensor", P(&h), 0, 0, 0); break;
        case 18: { static MotionState st[6]; memset(st, 0, sizeof st); r = call("GetSixAxisSensorStatesE", P(&count), P(st), (uint64_t)any(6), P(&h));
                   for (int s = 0; s < 6; s++) out[s] = (uint32_t)st[s].sampling + st[s].attributes * 7 + (uint32_t)(int)(st[s].acc[2] * 5 + st[s].dir[4] * 11); break; }
        case 19: r = call("GetSixAxisSensorStateE", P(out), P(&h), 0, 0); break;
        case 20: switch (any(7)) {
                 case 0: if (!any(10)) handheld = !handheld; break;
                 case 1: if (!any(3)) hd_ready = any(3); break;
                 case 2: motion_on = any(4) != 0; break;
                 case 3: live = any(5); break;
                 case 4: strength = any(330), version++; break;
                 case 5: curve = any(20) / 10.0, version++; break;
                 default: hd_set = any(4) != 0, version++;
                 } break;
        case 21: case 22: case 23: case 24: case 25: order[0] = 0, r = call(pads[any(5)], P(out), (uint64_t)any(3), P(&id), 0); break;
        case 26: case 27: { uint32_t hs[2] = {h, some_handle()}; r = call("SendVibrationValues", P(hs), P(t), (uint64_t)any(3), 0); break; }
        default: r = call(SEND, P(&h), P(t), 0, 0);
        }
        unsigned sum = 0;
        for (int j = 0; j < 32; j++) sum = sum * 31 + out[j];
        printf("%d %d: %llx %x %d | %d %d %u %u %u", i, what, (unsigned long long)r, sum, count, sends, got.hd, got.low, got.high, got.ms);
        for (int j = 0; j < 8; j++) printf(" %02x", got.d[j]);
        printf(" | %d %d %d\n", starts, restarts, polls);
    }
    return 0;
}
'''

FAULTS = [   # file, what is broken, the text, its replacement
    ('ov_input', 'a controller before the game asks', 'started && wanted', 'wanted'),
    ('ov_input', 'the game cannot refuse player 1', 'plat_xchg32(&wanted, ours);', ''),
    ('ov_input', 'the last id of the list decides', 'ours |=', 'ours ='),
    ('ov_input', 'a style nobody wants', '? styles_wanted & our_style()', '? our_style()'),
    ('ov_input', 'every id is ours', 'wanted && id == our_id()', 'wanted'),
    ('ov_input', 'any controller can be disconnected', 'if (*(uint32_t *)need(c, 0, "DisconnectNpad") == our_id()) ', ''),
    ('ov_input', 'every kind of controller has the state', '(styles_of(id) & style) != 0', 'styles_of(id) != 0'),
    ('ov_input', 'the pause comes late', '    true_pause_guest(c);        // first: the pause begins and ends here, before anything below moves Link\n    fps_scene_guest(); ',
     '    fps_scene_guest(); true_pause_guest(c);'),
    ('ov_input', 'hearts read for no light', '!input_light_hearts_wanted() || ', ''),
    ('ov_input', 'hearts read at every call', ' || now < next', ''),
    ('ov_input', 'hearts read too seldom', 'next = now + 100000000;', 'next = now + 100000001;'),
    ('ov_input', 'a failed read takes the hearts away', 'else if (now - seen > 1000000000)', 'else'),
    ('ov_input', 'the hearts stay when Link is gone', 'else if (now - seen > 1000000000) input_light_hearts(0, 0);', ''),
    ('ov_input', 'the second does not start again', ', seen = now;', ', seen = seen ? seen : now;'),
    ('ov_input', 'states have no number', '{.number = next_number(), .connected', '{.connected'),
    ('ov_input', 'nothing asked, one state given', 'if ((int32_t)arg_x(c, 1) <= 0) return ret_x(c, 0);\n    PadState', 'PadState'),
    ('ov_input', 'the applet knows only player 1', '.player_1 = our_id()', '.player_1 = 0'),
    ('ov_input', 'more handles than room', 'n < d.count && n < room', 'n < d.count'),
    ('ov_input', 'handles without their id', 'HANDLE(id << 8, n)', 'HANDLE(0, n)'),
    ('ov_input', 'the wrong row first', '{1u << 7 | 1u << 9 | 1u << 11, {0, 0}, {0, 0}},', ''),
    ('ov_input', 'rumble = 0 has actuators', 'on && !strcmp(on, "0") ? 0 :', ''),
    ('ov_input', 'the sensor is an actuator', ': device < 2)', ': device < 3)'),
    ('ov_input', 'an actuator is the sensor', '(sensor ? device == 2 :', '(sensor ? device < 3 :'),
    ('ov_input', 'handheld has the other handles', 'HANDLE((ov_handheld() ? 0x04 : 0x03) |', 'HANDLE(0x03 |'),
    ('ov_input', 'both sides are left', 'rumble_play(side, *tones)', 'rumble_play(0, *tones)'),
    ('ov_input', 'the list plays its first', '"SendVibrationValues") + i);', '"SendVibrationValues"));'),
    ('ov_input', 'permission looks at too much', '(uint8_t)arg_x(c, 0) != 0', 'arg_x(c, 0) != 0'),
    ('ov_input', 'the sensor starts for anybody', 'if (device_of(need(c, 0, "StartSixAxisSensor"), 1) >= 0) {', '{'),
    ('ov_input', 'a stopped sensor goes on', 'plat_xchg32(&sensor_on, 0)', '(void)0'),
    ('ov_input', 'the bow keeps its last angle', 'motion_restart(motion_global());', ''),
    ('ov_input', 'motion off is not at rest', 'if (on && input_motion_enabled())', 'if (on)'),
    ('ov_input', 'old states stay in the rest of the room', 'n ? out[n - 1] : at_rest', 'n ? out[i] : at_rest'),
    ('rumble', 'a hanging game buzzes on', '&& now - sides[i].at <= HOLD_MS * MS ', ''),
    ('rumble', 'silence waits', 'if (silent) return news;', ''),
    ('rumble', 'silence is sent again', 'if (silent) return news;', 'if (silent) return 1;'),
    ('rumble', 'changes come too close', '(news ? APART_MS : RENEW_MS)', '(news ? 0 : RENEW_MS)'),
    ('rumble', 'nothing is renewed', '(news ? APART_MS : RENEW_MS)', '(news ? APART_MS : 5000)'),
    ('rumble', 'permission is not asked', 'permitted && sides[i].at', 'sides[i].at'),
    ('rumble', 'taking permission is not felt at once', 'permitted = on;\n    send(kern_now_ns());', 'permitted = on;'),
    ('rumble', 'the settings are read once', 'if (set.known == cfg_version() + 1) return;', 'if (set.known) return;'),
    ('rumble', 'any strength goes', 'fmin(fmax(cfg_double("TOTK_RUMBLE_STRENGTH"), 0), 300)', 'cfg_double("TOTK_RUMBLE_STRENGTH")'),
    ('rumble', 'the motors are swapped', 'energy[0] += powf(amp[tone] * (1 - light), 2);\n            energy[1] += powf(amp[tone] * light, 2);',
     'energy[1] += powf(amp[tone] * (1 - light), 2);\n            energy[0] += powf(amp[tone] * light, 2);'),
    ('rumble', 'tones add up as numbers', 'powf(amp[tone] * (1 - light), 2)', 'amp[tone] * (1 - light)'),
    ('rumble', 'the later side counts', 'fmaxf(most[m], sqrtf(energy[m]))', 'sqrtf(energy[m])'),
    ('rumble', 'a broken number is played', 'if (!isfinite(t.amp_low + t.freq_low + t.amp_high + t.freq_high)) t = still;', ''),
    ('rumble', 'one Joy-Con gets its left side', 'single ? loud[1] > loud[0] : i', 'single ? 0 : i'),
    ('rumble', 'HD ignores the strength', 'float by = set.strength / 1.3f;', 'float by = 1;'),
    ('rumble', 'HD cannot be turned off', 'set.hd ? input_rumble_hd_ready() : 0', 'input_rumble_hd_ready()'),
    ('rumble', 'a controller new to HD is not silenced', 'memset(playing.what, 0, 8);', 'if (hd) memcpy(playing.what, "\\0\\1@@\\0\\1@@", 8); else memset(playing.what, 0, 8);'),
    ('rumble', 'the log fills up', 'if (heard < news && plat_xchg32(&heard, news) < news)', 'if (1)'),
]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--cc', default=os.environ.get('CC', 'clang'))
    parser.add_argument('--against', type=Path)
    args = parser.parse_args()
    args.against = args.against and args.against.resolve()
    with tempfile.TemporaryDirectory(prefix='totk-controller-') as temp:
        folder = Path(temp)

        def build(name, body, runtime=RUNTIME, changed=None):
            files = {f: runtime / f'{f}.c' for f in ('ov_input', 'rumble')} | (changed or {})
            body = body.replace('#include "ov_input.c"', f'#include "{files["ov_input"].as_posix()}"')
            if files['rumble'].exists():
                body = body.replace('#ifdef HAVE_RUMBLE', '#if 1').replace('#include RUMBLE', f'#include "{files["rumble"].as_posix()}"')
            else:   # before it was a file of its own, input.c held these two
                text = (runtime / 'input.c').read_text(encoding='utf-8')
                hd = text.index('static int hd_amp_code')
                motor = text.index('uint16_t rumble_motor(')
                body = body.replace('#undef MS', 'static const uint8_t hd_silent[4] = {0, 1, 0x40, 0x40};\n' + text[hd:text.index('\n}\n', text.index('void rumble_hd_encode')) + 3]
                                    + text[motor:text.index('\n}\n', motor) + 3])
            main, exe = folder / f'{name}.c', folder / f'{name}.exe'
            main.write_text(body, encoding='utf-8')
            done = subprocess.run([args.cc, '-std=gnu11', '-O1', '-march=x86-64-v3', '-Wall', '-Wextra', '-Wno-unused-parameter', '-Wno-ignored-attributes',
                                   '-Wno-unused-function', '-Wno-missing-field-initializers', '-D_GNU_SOURCE', '-D_CRT_SECURE_NO_WARNINGS', '-D_USE_MATH_DEFINES',
                                   '-I', str(runtime), str(main), '-o', str(exe), *([] if os.name == 'nt' else ['-lm', '-lpthread'])], capture_output=True, text=True)
            if done.returncode:
                raise SystemExit(f'{name} does not compile:\n{done.stderr[:3000]}')
            return exe

        if args.against:
            with ThreadPoolExecutor(6) as pool:
                pair = list(pool.map(lambda a: build(*a), [('old', TRACE, args.against), ('new', TRACE)]))
                outs = list(pool.map(lambda job: subprocess.run([str(job[0]), str(job[1])], check=True, capture_output=True, text=True, timeout=300).stdout.splitlines(),
                                     [(exe, seed) for seed in (1, 2, 3) for exe in pair]))
            for i in range(0, len(outs), 2):
                differ = [(a, b) for a, b in zip(outs[i], outs[i + 1]) if a != b]
                rounding = len(differ)   # a motor's drive, one step of 65535 apart
                differ = [(a, b) for a, b in differ if any(x != y and not (n in (8, 9) and abs(int(x) - int(y)) == 1)
                                                           for n, (x, y) in enumerate(zip(a.split(), b.split())))]
                rounding -= len(differ)
                print(f'  {len(outs[i])} calls, {len(differ)} answers differ, {rounding} by the rounding of a motor')
                for a, b in differ[:4]:
                    print(f'    old {a}\n    new {b}')
            return
        subprocess.run([str(build('checks', CHECKS))], check=True, timeout=60)

        def noticed(number):
            which, what, good, bad = FAULTS[number]
            text = (RUNTIME / f'{which}.c').read_text(encoding='utf-8')
            if text.count(good) != 1:
                return f'fault "{what}": its text is in the source {text.count(good)} times'
            broken = folder / f'broken{number}.c'
            broken.write_text(text.replace(good, bad), encoding='utf-8')
            exe = build(f'fault{number}', CHECKS, changed={which: broken})
            return None if subprocess.run([str(exe)], capture_output=True, timeout=60).returncode else f'fault not noticed: {what}'

        with ThreadPoolExecutor(6) as pool:
            missed = [m for m in pool.map(noticed, range(len(FAULTS))) if m]
        if missed:
            raise SystemExit('\n'.join(missed))
        print(f'controller: checks passed, {len(FAULTS)} planted faults noticed')


if __name__ == '__main__':
    main()
