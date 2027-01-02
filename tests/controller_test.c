// What the game gets from its controller calls (runtime/ov_input.c): which controller is connected, its buttons, the
// vibration devices and the motion sensor, docked and handheld. The gamepad, the clock and the fusion are stand-ins.
#include "system_host.h"

#include "actor_path.h"
#include "actor_tools.h"
#include "actors.h"
#include "animals_calm.h"
#include "bench_flight.h"
#include "fps_scene.h"
#include "gfx.h"
#include "glue_hide.h"
#include "input.h"
#include "look_presets.h"
#include "map_hints.h"
#include "menu_cam.h"
#include "mirror_world.h"
#include "rumble.h"
#include "spawner.h"
#include "true_pause.h"
#include "world_env.h"
#include "world_state.h"

// ---- the rest of the port. Every feature that runs once per pad read counts up.
static int per_read;
#define ONCE_PER_READ(name) void name(Cpu *c) { (void)c; per_read++; }
ONCE_PER_READ(true_pause_guest) ONCE_PER_READ(quicksave_guest) ONCE_PER_READ(m1_durability_guest) ONCE_PER_READ(map_travel_guest)
ONCE_PER_READ(freecam_subject_guest) ONCE_PER_READ(freecam_warp_guest) ONCE_PER_READ(menu_cam_guest) ONCE_PER_READ(bench_flight_guest)
ONCE_PER_READ(world_env_guest) ONCE_PER_READ(look_auto_guest) ONCE_PER_READ(spawner_guest) ONCE_PER_READ(actor_path_guest)
ONCE_PER_READ(actors_guest) ONCE_PER_READ(actor_tools_guest)
void fps_scene_guest(void) { per_read++; }
void world_state_poll(void) { per_read++; }
void animals_calm_guest(void) { per_read++; }
void map_hints_guest(Cpu *c) { (void)c; }   // map_hints_test.c has its own checks
void glue_hide_guest(void) { per_read++; }
int input_light_hearts_wanted(void) { return 0; }   // controller_check.py has the checks of the light bar's hearts
int game_player_life(int *quarters, int *most) { (void)quarters, (void)most; return 0; }
void input_light_hearts(int quarters, int most) { (void)quarters, (void)most; }
uint64_t vk_reflex_frame(void) { return 77; }
void vk_reflex_marker(int marker, uint64_t frame) { if (marker == 6 && frame == 77) per_read++; }
enum { FEATURES = 19 };

static int handheld;
int ov_handheld(void) { return handheld; }
static uint64_t pad_buttons = 0x5a5;
void input_poll(uint64_t *b, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry) { *b = pad_buttons, *lx = 1, *ly = -2, *rx = 3, *ry = -4; }
static uint64_t clock_ns = 1000000000ull;
uint64_t kern_now_ns(void) { return clock_ns; }

static unsigned version = 1;
unsigned cfg_version(void) { return version; }
double cfg_double(const char *name) { return atof(cfg_get(name) ? cfg_get(name) : !strcmp(name, "TOTK_RUMBLE_CURVE") ? "1" : "100"); }
int cfg_bool(const char *name) { return !cfg_get(name) || strcmp(cfg_get(name), "0"); }
static void live(const char *name, const char *value) { set(name, value); version++; }

int input_rumble_triggers_enabled(void) { return 0; }
static int hd_pad;                               // 1: takes the game's own values, 2: a single Joy-Con
int input_rumble_hd_ready(void) { return hd_pad; }
int input_rumble(uint16_t low, uint16_t high, uint32_t ms) { HAPPENED("motors%u,%u,%u ", (low * 1000 + 32767) / 65535, (high * 1000 + 32767) / 65535, ms); return 1; }
int input_rumble_hd(const uint8_t d[8]) { HAPPENED("hd%d,%d ", !!memcmp(d, rumble_hd_silent, 4), !!memcmp(d + 4, rumble_hd_silent, 4)); return 1; }   // who plays; what: tests/gamepad_check.py

static int motion_on = 1, samples_ready;
int input_motion_enabled(void) { return motion_on; }
void mirror_world_motion(MotionState *s, int count) { (void)s, (void)count; }   // off: mirror_world_test.c has its own checks
void mirror_world_pad(int32_t l[2], int32_t r[2]) { (void)l, (void)r; }
void input_motion_start(void) { HAPPENED("sensor "); }
MotionFusion *motion_global(void) { return (MotionFusion *)&samples_ready; }
void motion_restart(MotionFusion *m) { if (m == motion_global()) HAPPENED("restart "); }
int motion_read(MotionFusion *m, MotionState *out, int max, uint64_t now) {
    CHECK(m == motion_global() && now == clock_ns, "reads another sensor or time");
    const int n = samples_ready < max ? samples_ready : max;
    for (int i = 0; i < n; i++) out[i] = (MotionState){.sampling = 100 - i, .attributes = 1};
    return n;
}

#include MODULE

#define HID "_ZN2nn3hid"
#define DETAIL HID "6detail"
#define STYLES "NS_4util10BitFlagSetILi32ENS0_12NpadStyleTagEEE"
#define GET_STATES(state) HID "13GetNpadStatesEPNS0_" state "EiRKj"
static const char *const all_states[] = {GET_STATES("16NpadFullKeyState"), GET_STATES("17NpadHandheldState"), GET_STATES("16NpadJoyDualState"),
                                         GET_STATES("16NpadJoyLeftState"), GET_STATES("17NpadJoyRightState")};
typedef struct { int64_t sampling; uint64_t buttons; int32_t sticks[4]; uint32_t attributes, pad; } Pad;

// The style the game sees for a controller, and whether the overload for full-key (0), handheld (1) or a Joy-Con
// (2..4) reports it connected.
static uint32_t style_of(uint32_t id) { return (uint32_t)CALL(HID "15GetNpadStyleSetERKj", AT(&id)); }
static int connected(int overload, uint32_t id) {
    Pad p[2];
    memset(p, 0xee, sizeof p);
    SAME(CALL(all_states[overload], AT(p), 2, AT(&id)), 1);
    SAME(p[1].buttons, 0xeeeeeeeeeeeeeeeeull);   // only the newest state is written
    const int on = p[0].attributes == 1;
    SAME(p[0].attributes, on); SAME(p[0].pad, 0);
    SAME(p[0].buttons, on ? 0x5a5 : 0);
    for (int i = 0; i < 4; i++) SAME(p[0].sticks[i], on ? ((int[]){1, -2, 3, -4})[i] : 0);
    return on;
}
static int only(uint32_t id, int overload) {     // just this overload for just this controller
    int right = 1;
    for (uint32_t other = 0; other <= 0x20; other++)
        for (int o = 0; o < 5; o++) right &= connected(o, other) == (other == id && o == overload);
    return right;
}

static void pads(void) {
    const uint32_t both[] = {0, 0x20}, second = 1, first = 0, hand = 0x20;
    SAME(style_of(0), 0);                        // nothing before InitializeNpad
    CHECK(!connected(0, 0), "connected before InitializeNpad");
    CALL(HID "14InitializeNpadEv");
    CALL(HID "22SetSupportedNpadIdTypeEPKjm", AT(both), 2);
    CALL(HID "24SetSupportedNpadStyleSetE" STYLES, 0x1f);
    SAME(style_of(0), 1); SAME(style_of(0x20), 0); SAME(style_of(1), 0);
    CHECK(only(0, 0), "docked: not just player 1 with a full-key controller");
    handheld = 1;
    SAME(style_of(0), 0); SAME(style_of(0x20), 2);
    CHECK(only(0x20, 1), "handheld: not just the handheld controller");

    // the features that follow the game run once for a connected read and not for another
    Pad p;
    per_read = 0;
    CALL(all_states[1], AT(&p), 1, AT(&hand));
    SAME(per_read, FEATURES);
    CALL(all_states[1], AT(&p), 1, AT(&first));
    SAME(per_read, FEATURES);
    const int64_t before = p.sampling;
    CALL(all_states[1], AT(&p), 1, AT(&hand));
    CHECK(p.sampling > before, "a new state is not newer");
    memset(&p, 0xee, sizeof p);
    SAME(CALL(all_states[1], AT(&p), 0, AT(&hand)), 0);
    SAME(CALL(all_states[1], AT(&p), (uint32_t)-1, AT(&hand)), 0);
    SAME(p.attributes, 0xeeeeeeee);

    // a style or a controller the game does not take is not there
    CALL(HID "24SetSupportedNpadStyleSetE" STYLES, 1);
    SAME(style_of(0x20), 0);
    CHECK(!connected(1, 0x20), "connected in a style the game does not support");
    CALL(HID "24SetSupportedNpadStyleSetE" STYLES, 3);
    CALL(HID "22SetSupportedNpadIdTypeEPKjm", AT(&second), 1);
    SAME(style_of(0x20), 0);
    CHECK(!connected(1, 0x20), "connected for a controller the game does not support");
    CALL(HID "22SetSupportedNpadIdTypeEPKjm", AT(both), 2);
    CALL(HID "14DisconnectNpadERKj", AT(&first));   // the game does this in handheld mode
    SAME(style_of(0x20), 2);
    CALL(HID "14DisconnectNpadERKj", AT(&hand));
    SAME(style_of(0x20), 0);
    CHECK(!connected(1, 0x20), "connected after DisconnectNpad");
    CALL(HID "22SetSupportedNpadIdTypeEPKjm", AT(both), 2);
    SAME(style_of(0x20), 2);

    CHECK(FATAL(CALL(HID "15GetNpadStyleSetERKj", 0)), "takes no id");
    CHECK(FATAL(CALL(all_states[0], 0, 1, AT(&first))), "takes no output");
    CHECK(FATAL(CALL(HID "22SetSupportedNpadIdTypeEPKjm", AT(both), 11)), "takes 11 ids");
    CHECK(FATAL(CALL(HID "22SetSupportedNpadIdTypeEPKjm", 0, 1)), "takes no ids");
    CALL(HID "18SetNpadJoyHoldTypeENS0_15NpadJoyHoldTypeE", 0), CALL(HID "18SetNpadJoyHoldTypeENS0_15NpadJoyHoldTypeE", 1);

    // the controller window closes at once with one player
    for (handheld = 0; handheld < 2; handheld++) {
        struct { int8_t players; uint8_t pad[3]; uint32_t selected; } r = {9, {9, 9, 9}, 9};
        SAME(CALL(HID "21ShowControllerSupportEPNS0_27ControllerSupportResultInfoERKNS0_20ControllerSupportArgE", AT(&r), 0), 0);
        SAME(r.players, 1); SAME(r.selected, handheld ? 0x20 : 0);
    }
    SAME(CALL(HID "21ShowControllerSupportEPNS0_27ControllerSupportResultInfoERKNS0_20ControllerSupportArgE", 0, 0), 0);
}

static void mouse_and_keyboard(void) {
    const char *mouse = HID "14GetMouseStatesEPNS0_10MouseStateEi", *keys = HID "16GetKeyboardStateEPNS0_13KeyboardStateE";
    uint8_t out[48], zero[48] = {0};
    CALL(HID "15InitializeMouseEv"), CALL(HID "18InitializeKeyboardEv");
    memset(out, 0xee, sizeof out);
    SAME(CALL(mouse, AT(out), 3), 1);
    CHECK(!memcmp(out + 8, zero, 32) && out[40] == 0xee, "a mouse that is not connected reports something");
    SAME(CALL(mouse, AT(out), 0), 0);
    CALL(keys, AT(out));
    CHECK(!memcmp(out + 8, zero, 40), "a keyboard that is not connected reports something");
    CHECK(FATAL(CALL(mouse, 0, 1)) && FATAL(CALL(keys, 0)), "take no output");
}

#define VIBRATION_HANDLES HID "25GetVibrationDeviceHandlesEPNS0_21VibrationDeviceHandleEiRKj" STYLES
#define SENSOR_HANDLES HID "23GetSixAxisSensorHandlesEPNS0_19SixAxisSensorHandleEiRKj" STYLES
static void handles(void) {
    // {style, how many, the first handle}, as nn::hid::utility makes them; the second handle is the device on the right
    static const struct { uint32_t style, count, first; } vibration[] = {
        {1, 2, 0x3}, {2, 2, 0x4}, {4, 2, 0x5}, {8, 1, 0x6}, {0x10, 1, 0x10007}, {0x20, 1, 0x8}, {0x100, 2, 0x4}, {0x400, 1, 0xd},
        {0x20000000, 2, 0x20}, {0x40000000, 2, 0x21}, {0x40, 0, 0}, {0x80, 0, 0}, {0x200, 0, 0}, {0x80000000, 0, 0},
    }, sensor[] = {
        {1, 1, 0x20003}, {2, 1, 0x20004}, {4, 2, 0x5}, {8, 1, 0x6}, {0x10, 1, 0x10007}, {0x20, 1, 0x20003}, {0x40, 1, 0x20003},
        {0x100, 1, 0x20004}, {3, 1, 0x20003}, {0x80, 0, 0}, {0x200, 0, 0}, {0x20000040, 0, 0}, {0x40000040, 0, 0}, {0x180, 0, 0},
    };
    static const uint32_t ids[] = {0, 1, 7, 0x10, 0x20};
    for (int s = 0; s < 14; s++)
        for (int i = 0; i < 5; i++)
            for (int motion = 0; motion < 2; motion++) {
                const uint32_t style = motion ? sensor[s].style : vibration[s].style, first = motion ? sensor[s].first : vibration[s].first;
                const uint32_t count = motion ? sensor[s].count : vibration[s].count;
                for (uint32_t room = 1; room < 4; room++) {
                    uint32_t h[4] = {9, 9, 9, 9}, n = count < room ? count : room;
                    SAME(CALL(motion ? SENSOR_HANDLES : VIBRATION_HANDLES, AT(h), room, AT(&ids[i]), style), n);
                    for (uint32_t k = 0; k < 4; k++) SAME(h[k], k < n ? (first | ids[i] << 8) + (k << 16) : 9);
                }
            }
    uint32_t h[2], id = 0, bad = 8;
    live("TOTK_RUMBLE", "0");
    live("TOTK_MOTION", "0");
    SAME(CALL(VIBRATION_HANDLES, AT(h), 2, AT(&id), 1), 0);
    SAME(CALL(SENSOR_HANDLES, AT(h), 1, AT(&id), 1), 1);   // stays, so the menu can turn motion on again
    live("TOTK_RUMBLE", NULL);
    live("TOTK_MOTION", NULL);
    CHECK(FATAL(CALL(VIBRATION_HANDLES, AT(h), 2, AT(&bad), 1)) && FATAL(CALL(SENSOR_HANDLES, AT(h), 2, AT(&bad), 1)), "take controller 9");
    CHECK(FATAL(CALL(VIBRATION_HANDLES, AT(h), 0, AT(&id), 1)) && FATAL(CALL(SENSOR_HANDLES, 0, 2, AT(&id), 1)), "no room");
}

typedef struct { float amp_low, freq_low, amp_high, freq_high; } Vibration;
#undef HANDLE   // the module has one of its own
#define HANDLE "RKNS0_21VibrationDeviceHandleE"
static void send(uint32_t handle, Vibration v) {
    SAME(CALL(DETAIL "18SendVibrationValueERKNS0_21VibrationDeviceHandleERKNS0_14VibrationValueE", AT(&handle), AT(&v)), 0);
}
static Vibration actual(uint32_t handle) {
    Vibration v;
    memset(&v, 0xee, sizeof v);
    SAME(CALL(DETAIL "23GetActualVibrationValueEPNS0_14VibrationValueE" HANDLE, AT(&v), AT(&handle)), 0);
    return v;
}
static int is(Vibration a, Vibration b) { return !memcmp(&a, &b, sizeof a); }
static void later(int ms) { clock_ns += (uint64_t)ms * 1000000; }

static void rumble(void) {
    const Vibration none = {0, 160, 0, 320}, low = {0.5f, 160, 0, 320}, high = {0, 160, 0.25f, 320};
    for (handheld = 1; handheld >= 0; handheld--) {
        const uint32_t left = handheld ? 0x2004 : 0x3, wrong[] = {left ^ 7, left ^ 0x100, left + 0x20000};
        for (uint32_t side = 0; side < 2; side++) {
            uint32_t h = left + (side << 16), info[2] = {9, 9};
            uint8_t yes = 9;
            SAME(CALL(DETAIL "25InitializeVibrationDeviceE" HANDLE, AT(&h)), 0);
            SAME(CALL(DETAIL "22GetVibrationDeviceInfoEPNS0_19VibrationDeviceInfoE" HANDLE, AT(info), AT(&h)), 0);
            SAME(info[0], 1); SAME(info[1], side + 1);
            SAME(CALL(DETAIL "24IsVibrationDeviceMountedEPb" HANDLE, AT(&yes), AT(&h)), 0);
            SAME(yes, 1);
            CHECK(is(actual(h), none), "not at rest at the start");
        }
        for (int i = 0; i < 3; i++) {
            uint32_t info[2] = {9, 9};
            uint8_t yes = 9;
            CALL(DETAIL "22GetVibrationDeviceInfoEPNS0_19VibrationDeviceInfoE" HANDLE, AT(info), AT(&wrong[i]));
            SAME(info[0], 0); SAME(info[1], 0);
            CALL(DETAIL "24IsVibrationDeviceMountedEPb" HANDLE, AT(&yes), AT(&wrong[i]));
            SAME(yes, 0);
            send(wrong[i], low);
            CHECK(is(actual(wrong[i]), none) && is(actual(left), none), "plays on a device that is not there");
        }
        CHECK(did(""), "a gamepad motor turned");
    }
    handheld = 0;

    // two motors: a changed value goes out at once but not within 10 ms, an unchanged one every 50 ms, for 250 ms each
    send(3, low);
    CHECK(did("motors500,0,250 "), "the low band is not the heavy motor's");
    send(0x10003, high);
    CHECK(did(""), "sent again within 10 ms");
    CHECK(is(actual(3), low) && is(actual(0x10003), high), "the last value of a side is not kept");
    later(10), send(0x10003, high);
    CHECK(did("motors500,250,250 "), "the high band is not the light motor's");
    later(49), send(3, low);
    CHECK(did(""), "an unchanged value sent within 50 ms");
    later(1), send(3, low);
    CHECK(did("motors500,250,250 "), "an unchanged value not renewed");
    send(3, none);
    CHECK(did(""), "a changed value within 10 ms");
    later(10), send(0x10003, none), send(3, none);
    CHECK(did("motors0,0,0 "), "does not stop");
    later(100), send(3, none);
    CHECK(did(""), "silence is renewed");
    // between the bands' frequencies the motors share it; the stronger side leads; a side left alone for 250 ms is silent
    send(3, (Vibration){0.5f, 160 * sqrtf(2), 0, 320});
    CHECK(did("motors250,250,250 "), "a middle frequency is not shared");
    later(10), send(0x10003, (Vibration){1, 100, 0, 320});
    CHECK(did("motors1000,250,250 "), "the stronger side does not lead");
    later(241), send(0x10003, (Vibration){1, 100, 0, 320});
    CHECK(did("motors1000,0,250 "), "a side the game left alone still plays");
    // off at once, and silent until allowed again
    uint8_t allowed_now = 9;
    CALL(DETAIL "15PermitVibrationEb", 0x100);
    CHECK(did("motors0,0,0 "), "not permitted, still plays");
    CALL(DETAIL "20IsVibrationPermittedEPb", AT(&allowed_now)); SAME(allowed_now, 0);
    later(20), send(3, low);
    CHECK(did(""), "plays without permission");
    CALL(DETAIL "15PermitVibrationEb", 1);
    CHECK(did("motors1000,0,250 "), "permitted, stays silent");
    CALL(DETAIL "20IsVibrationPermittedEPb", AT(&allowed_now)); SAME(allowed_now, 1);
    // the strength follows the menu; values that are not numbers are silence, and too large ones the most there is
    later(300), live("TOTK_RUMBLE_STRENGTH", "200"), send(3, low);
    CHECK(did("motors1000,0,250 "), "the strength is not followed");
    later(10), live("TOTK_RUMBLE_STRENGTH", NULL), send(3, (Vibration){NAN, 160, 0, 320});
    CHECK(did("motors0,0,0 ") && is(actual(3), none), "plays a value that is no number");
    later(10), send(3, (Vibration){7, 160, -3, 320});
    CHECK(did("motors1000,0,250 "), "an amplitude is not limited");

    // a batch, and a controller with the Switch's own actuators
    later(300);
    hd_pad = 1;
    const uint32_t both[2] = {3, 0x10003};
    const Vibration values[2] = {low, high};
    SAME(CALL(DETAIL "19SendVibrationValuesEPKNS0_21VibrationDeviceHandleEPKNS0_14VibrationValueEi", AT(both), AT(values), 2), 0);
    CHECK(is(actual(3), low) && is(actual(0x10003), high), "a batch is not played");
    CHECK(did("hd1,0 "), "the first value of the batch");
    later(10), send(0x10003, high);
    CHECK(did("hd1,1 "), "each side does not get its own value");
    hd_pad = 2, later(10), send(0x10003, (Vibration){0, 160, 1, 320});
    CHECK(did("hd1,1 "), "a single Joy-Con does not get the stronger side");
    live("TOTK_RUMBLE_HD", "0"), later(10), send(0x10003, high);
    CHECK(did("motors500,250,250 "), "HD rumble off still goes to the actuators");
    live("TOTK_RUMBLE_HD", NULL), hd_pad = 0;
    SAME(CALL(DETAIL "19SendVibrationValuesEPKNS0_21VibrationDeviceHandleEPKNS0_14VibrationValueEi", 0, 0, 0), 0);
    CHECK(FATAL(CALL(DETAIL "19SendVibrationValuesEPKNS0_21VibrationDeviceHandleEPKNS0_14VibrationValueEi", AT(both), 0, 1)), "a batch of nothing");
    CHECK(FATAL(CALL(DETAIL "25InitializeVibrationDeviceE" HANDLE, 0)), "takes no handle");
}

#define SENSOR "RKNS0_19SixAxisSensorHandleE"
static void sensor(void) {
    static const MotionState rest = {.acc = {0, 0, -1}, .dir = {1, 0, 0, 0, 1, 0, 0, 0, 1}};
    const uint32_t docked = 0x20003, hand = 0x22004;
    MotionState s[17];
    int32_t count;
    // `live` newest samples, then the oldest again; none: all at rest
#define READ(handle, max, live_) do { \
        memset(s, 0xee, sizeof s), count = -1; \
        SAME(CALL(DETAIL "22GetSixAxisSensorStatesEPiPNS0_18SixAxisSensorStateEi" SENSOR, AT(&count), AT(s), max, AT(&handle)), 0); \
        SAME(count, max); \
        for (int i_ = 0; i_ < max; i_++) \
            CHECK(live_ ? s[i_].sampling == 100 - (i_ < live_ ? i_ : live_ - 1) : !memcmp(&s[i_], &rest, sizeof rest), "state %d of %d", i_, max); \
        SAME(s[max].attributes, 0xeeeeeeee); \
    } while (0)
    happened[0] = 0;
    samples_ready = 16;
    READ(docked, 16, 0);                         // not started
    SAME(CALL(DETAIL "18StartSixAxisSensorE" SENSOR, AT(&hand)), 0);   // the handheld sensor, docked: not ours
    CHECK(did(""), "started a sensor that is not there");
    READ(docked, 16, 0);
    SAME(CALL(DETAIL "18StartSixAxisSensorE" SENSOR, AT(&docked)), 0);
    CHECK(did("restart sensor "), "the sensor does not start over");
    READ(docked, 16, 16);
    READ(hand, 16, 0);
    samples_ready = 3;
    READ(docked, 16, 3);
    READ(docked, 1, 1);
    SAME(CALL(DETAIL "21GetSixAxisSensorStateEPNS0_18SixAxisSensorStateE" SENSOR, AT(s), AT(&docked)), 0);
    SAME(s[0].sampling, 100);
    samples_ready = 0;
    READ(docked, 16, 0);
    samples_ready = 16, motion_on = 0;
    READ(docked, 16, 0);
    motion_on = 1, handheld = 1;
    READ(hand, 16, 16);
    READ(docked, 16, 0);
    handheld = 0;
    CALL(DETAIL "17StopSixAxisSensorE" SENSOR, AT(&hand));
    READ(docked, 16, 16);
    CALL(DETAIL "17StopSixAxisSensorE" SENSOR, AT(&docked));
    READ(docked, 16, 0);
    SAME(CALL(DETAIL "22GetSixAxisSensorStatesEPiPNS0_18SixAxisSensorStateEi" SENSOR, AT(&count), 0, 0, AT(&docked)), 0);
    SAME(count, 0);
    CHECK(FATAL(CALL(DETAIL "22GetSixAxisSensorStatesEPiPNS0_18SixAxisSensorStateEi" SENSOR, AT(&count), 0, 1, AT(&docked))), "takes no output");
}

int main(void) {
    pads();
    mouse_and_keyboard();
    handheld = 0;
    handles();
    rumble();
    sensor();
    SAME(locked, 0);
    DONE("controller");
}
