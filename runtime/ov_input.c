// The controller as the game sees it: the console's nn::hid functions, answered from the player's gamepad, keyboard and
// mouse (input.c), rumble (rumble.c) and motion sensor (motion.h).
//
// One controller is connected. In TV mode that is a Pro Controller as player 1, with operation_mode = handheld the
// console's own buttons, as the game asks for exactly that one there. The layouts are those of libnx's hid.h.
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "actor_path.h"
#include "actor_tools.h"
#include "actors.h"
#include "animals_calm.h"
#include "bench_flight.h"
#include "cfg.h"
#include "fps_scene.h"
#include "gfx.h"
#include "glue_hide.h"
#include "host.h"
#include "input.h"
#include "look_presets.h"
#include "map_hints.h"
#include "menu_cam.h"
#include "mirror_world.h"
#include "ov.h"
#include "platform/platform.h"
#include "rumble.h"
#include "spawner.h"
#include "true_pause.h"
#include "world_env.h"
#include "world_state.h"

typedef struct { int64_t number; uint64_t buttons; int32_t left[2], right[2]; uint32_t connected, unused; } PadState;
typedef struct { int64_t number; int32_t place[2], moved[2], wheel[2]; uint32_t buttons, connected; } MouseState;
typedef struct { int64_t number; uint32_t modifiers, connected; uint64_t keys[4]; } KeyboardState;
typedef struct { uint8_t players, unused[3]; uint32_t player_1; } AppletResult;
typedef struct { uint32_t kind, side; } RumbleDevice;   // kind 1: a linear actuator; side 1 left, 2 right
_Static_assert(sizeof(PadState) == 40 && sizeof(MouseState) == 40 && sizeof(KeyboardState) == 48 && sizeof(AppletResult) == 8 &&
               sizeof(RumbleDevice) == 8 && sizeof(RumbleTones) == 16, "the sizes the game expects");

enum { PRO = 1 << 0, HANDHELD = 1 << 1,      // styles
       PLAYER_1 = 0, CONSOLE = 0x20 };       // ids

static uint32_t our_style(void) { return ov_handheld() ? HANDHELD : PRO; }
static uint32_t our_id(void) { return ov_handheld() ? CONSOLE : PLAYER_1; }

static volatile int32_t started, wanted = 1;   // InitializeNpad was called; our id is one the game takes
static volatile uint32_t styles_wanted = PRO;
static volatile int64_t states_given;
static int64_t next_number(void) { return __atomic_add_fetch(&states_given, 1, __ATOMIC_RELAXED); }

// An argument the game must not leave out.
static void *need(Cpu *c, int i, const char *who) {
    void *p = arg_p(c, i);
    if (!p) rt_fatal("nn::hid::%s: argument %d is null", who, i + 1);
    return p;
}

static void nothing_to_do(Cpu *c) { (void)c; }

// ---- the controllers

static void init_pads(Cpu *c) {
    (void)c;
    plat_xchg32(&started, 1);
    rt_log("hid: controllers initialized (one connected %s controller)", ov_handheld() ? "handheld" : "full-key");
}

// (const id *, count)
static void want_ids(Cpu *c) {
    uint64_t n = arg_x(c, 1);
    if (n > 10) rt_fatal("nn::hid::SetSupportedNpadIdType: %llu ids", (unsigned long long)n);
    const uint32_t *ids = n ? need(c, 0, "SetSupportedNpadIdType") : NULL;
    int ours = 0;
    while (n--) ours |= ids[n] == our_id();
    plat_xchg32(&wanted, ours);
}

static void want_styles(Cpu *c) { __atomic_store_n(&styles_wanted, (uint32_t)arg_x(c, 0), __ATOMIC_RELEASE); }

static uint32_t styles_of(uint32_t id) { return started && wanted && id == our_id() ? styles_wanted & our_style() : 0; }

static void get_styles(Cpu *c) { ret_x(c, styles_of(*(uint32_t *)need(c, 0, "GetNpadStyleSet"))); }

static void disconnect(Cpu *c) {   // in handheld mode the game does this to player 1, who is not there anyway
    if (*(uint32_t *)need(c, 0, "DisconnectNpad") == our_id()) plat_xchg32(&wanted, 0);
}

int game_player_life(int *quarters, int *most);   // player_read.c

// Link's hearts for a light bar that shows them (gamepad_dualsense.c). Just after a blow the game's two copies of them
// differ and there is nothing to read: only after a second without any is he taken to be gone.
static void hearts_for_light(void) {
    static uint64_t next, seen;
    uint64_t now = plat_now_ns();
    if (!input_light_hearts_wanted() || now < next) return;
    next = now + 100000000;
    int life, most;
    if (game_player_life(&life, &most)) input_light_hearts(life, most), seen = now;
    else if (now - seen > 1000000000) input_light_hearts(0, 0);
}

// Most of what the port does to the running game it does here: the game's own thread stands between two of its calls,
// at a moment that comes at every step of the world.
static void read_and_work(Cpu *c, PadState *s) {
    true_pause_guest(c);        // first: the pause begins and ends here, before anything below moves Link
    fps_scene_guest();          // what is on screen, for the menu and cutscene frame limits
    input_poll(&s->buttons, &s->left[0], &s->left[1], &s->right[0], &s->right[1]);
    mirror_world_pad(s->left, s->right);
    quicksave_guest(c);         // quick save and load
    m1_durability_guest(c);     // the item under the cursor, for the durability numbers
    map_travel_guest(c);        // the landing after a jump on the map
    map_hints_guest(c);         // hints for places not found yet on the Purah Pad map
    freecam_subject_guest(c);   // who the free camera locks on to
    freecam_warp_guest(c);      // the free camera's teleport of Link
    menu_cam_guest(c);          // how far the settings menu's camera is free of walls
    bench_flight_guest(c);      // the benchmark flight, which moves Link and the camera
    world_env_guest(c);         // the World group's time, weather and sky
    world_state_poll();         // the hour, the weather and the menus, for the particles
    hearts_for_light();         // for the controller's light bar
    look_auto_guest(c);         // where Link is, for the look presets
    spawner_guest(c);           // actors to spawn and to remove
    actor_path_guest(c);        // actors that travel along a path
    actors_guest(c);            // the list of loaded actors, while something shows it
    animals_calm_guest();       // animals that do not notice Link
    glue_hide_guest();          // the green glue of Ultrahand builds, drawn or not
    actor_tools_guest(c);       // what the actor watcher does to one
    vk_reflex_marker(6, vk_reflex_frame());   // VK_LATENCY_MARKER_INPUT_SAMPLE_NV
}

// int (state *out, int room, const id *). Every kind of controller has its own function in the SDK, with one layout. The
// newest state is all there is: the game reads one.
static void read_pad(Cpu *c, uint32_t style) {
    uint32_t id = *(uint32_t *)need(c, 2, "GetNpadStates");
    if ((int32_t)arg_x(c, 1) <= 0) return ret_x(c, 0);
    PadState *out = need(c, 0, "GetNpadStates"), s = {.number = next_number(), .connected = (styles_of(id) & style) != 0};
    if (s.connected) read_and_work(c, &s);
    *out = s;
    ret_x(c, 1);
}
static void read_docked(Cpu *c) { read_pad(c, PRO); }
static void read_handheld(Cpu *c) { read_pad(c, HANDHELD); }
static void read_joycon(Cpu *c) { read_pad(c, 0); }   // never there

// Result (AppletResult *, const args &): the screen to connect controllers has nothing to ask.
static void controller_applet(Cpu *c) {
    AppletResult *out = arg_p(c, 0);
    if (out) *out = (AppletResult){.players = 1, .player_1 = our_id()};
    ret_x(c, 0);
}

// A mouse and a keyboard plugged into the console: none. The player's own act as the controller.
static void read_mouse(Cpu *c) {   // int (state *out, int room)
    if ((int32_t)arg_x(c, 1) <= 0) return ret_x(c, 0);
    *(MouseState *)need(c, 0, "GetMouseStates") = (MouseState){.number = next_number()};
    ret_x(c, 1);
}
static void read_keyboard(Cpu *c) {   // void (state *out)
    *(KeyboardState *)need(c, 0, "GetKeyboardState") = (KeyboardState){.number = next_number()};
}

// ---- handles of the actuators and the motion sensors
//
// A handle is four bytes: the kind of controller, its id, the device, 0. The SDK makes them in nn::hid::utility without
// asking anybody (sdk+0x4a6e00 actuators, sdk+0x4a6ab0 sensors); the numbers are read from there.
#define HANDLE(kind, device) ((uint32_t)(kind) | (uint32_t)(device) << 16)
typedef struct { uint32_t first; int count; } Devices;
static const struct { uint32_t styles; Devices rumble, sensor; } devices[] = {   // the first row that fits counts
    {1u << 0, {HANDLE(0x03, 0), 2}, {HANDLE(0x03, 2), 1}},    // Pro Controller
    {1u << 1, {HANDLE(0x04, 0), 2}, {HANDLE(0x04, 2), 1}},    // handheld
    {1u << 2, {HANDLE(0x05, 0), 2}, {HANDLE(0x05, 0), 2}},    // two Joy-Cons
    {1u << 3, {HANDLE(0x06, 0), 1}, {HANDLE(0x06, 0), 1}},    // the left one
    {1u << 4, {HANDLE(0x07, 1), 1}, {HANDLE(0x07, 1), 1}},    // the right one
    {1u << 5, {HANDLE(0x08, 0), 1}, {HANDLE(0x03, 2), 1}},
    {1u << 10, {HANDLE(0x0d, 0), 1}, {0, 0}},
    {1u << 7 | 1u << 9 | 1u << 11, {0, 0}, {0, 0}},
    {1u << 8, {HANDLE(0x04, 0), 2}, {HANDLE(0x04, 2), 1}},
    {1u << 30, {HANDLE(0x21, 0), 2}, {0, 0}},
    {1u << 29, {HANDLE(0x20, 0), 2}, {0, 0}},
    {1u << 6, {0, 0}, {HANDLE(0x03, 2), 1}},
};

// int (handle *out, int room, const id *, styles)
static int give_handles(Cpu *c, int sensor, const char *who) {
    uint32_t *out = need(c, 0, who), id = *(uint32_t *)need(c, 2, who), styles = (uint32_t)arg_x(c, 3);
    int room = (int32_t)arg_x(c, 1), n = 0;
    if (id > 7 && id != 0x10 && id != CONSOLE) rt_fatal("nn::hid::%s: there is no controller id %#x", who, id);   // as the SDK
    if (room <= 0) rt_fatal("nn::hid::%s: room for %d handles", who, room);
    for (size_t i = 0; i < sizeof devices / sizeof *devices; i++) {
        if (!(devices[i].styles & styles)) continue;
        Devices d = sensor ? devices[i].sensor : devices[i].rumble;
        for (; n < d.count && n < room; n++) out[n] = d.first + HANDLE(id << 8, n);
        break;
    }
    ret_x(c, (uint64_t)n);
    return n;
}

// Which of our controller's devices a handle means; -1 for anything else, which the log says once for each kind.
static int device_of(const uint32_t *handle, int sensor) {
    uint32_t ours = HANDLE((ov_handheld() ? 0x04 : 0x03) | our_id() << 8, 0), device = (*handle - ours) >> 16;
    if ((uint16_t)*handle == ours && (sensor ? device == 2 : device < 2)) return (int)device;
    static volatile int32_t told[2];
    if (!plat_xchg32(&told[sensor], 1))
        rt_log("hid: %s call for handle %#x, not a device of the connected controller: %s", sensor ? "six-axis" : "vibration", *handle,
               sensor ? "reads at rest" : "ignored");
    return -1;
}

// ---- rumble. The SDK's public functions all end in these of nn::hid::detail. Those that can fail return 0, success.

static void rumble_handles(Cpu *c) {
    const char *on = cfg_get("TOTK_RUMBLE");   // 0: no actuators at all; the strength in the menu can go down to nothing too
    rumble_settings();
    int n = on && !strcmp(on, "0") ? 0 : give_handles(c, 0, "GetVibrationDeviceHandles");
    static volatile int32_t told;
    if (!plat_xchg32(&told, 1)) rt_log("hid: the game asked for its vibration devices and got %d", n);
    ret_x(c, (uint64_t)n);
}

static void rumble_init(Cpu *c) {   // (const handle &)
    device_of(need(c, 0, "InitializeVibrationDevice"), 0);
    ret_x(c, 0);
}

static void feel(const uint32_t *handle, const RumbleTones *tones) {
    int side = device_of(handle, 0);
    if (side >= 0) rumble_play(side, *tones);
}

static void rumble_send(Cpu *c) {   // (const handle &, const tones &)
    feel(need(c, 0, "SendVibrationValue"), need(c, 1, "SendVibrationValue"));
    ret_x(c, 0);
}

static void rumble_send_list(Cpu *c) {   // (const handle *, const tones *, int)
    int n = (int32_t)arg_x(c, 2);
    for (int i = 0; i < n; i++)
        feel((uint32_t *)need(c, 0, "SendVibrationValues") + i, (RumbleTones *)need(c, 1, "SendVibrationValues") + i);
    ret_x(c, 0);
}

static void rumble_actual(Cpu *c) {   // (tones *, const handle &)
    RumbleTones *out = need(c, 0, "GetActualVibrationValue");
    int side = device_of(need(c, 1, "GetActualVibrationValue"), 0);
    *out = side < 0 ? (RumbleTones){0, 160, 0, 320} : rumble_last(side);
    ret_x(c, 0);
}

static void rumble_info(Cpu *c) {   // (RumbleDevice *, const handle &)
    RumbleDevice *out = need(c, 0, "GetVibrationDeviceInfo");
    uint32_t side = (uint32_t)device_of(need(c, 1, "GetVibrationDeviceInfo"), 0) + 1;
    *out = (RumbleDevice){side != 0, side};
    ret_x(c, 0);
}

static void rumble_mounted(Cpu *c) {   // (bool *, const handle &)
    *(uint8_t *)need(c, 0, "IsVibrationDeviceMounted") = device_of(need(c, 1, "IsVibrationDeviceMounted"), 0) >= 0;
    ret_x(c, 0);
}

static void rumble_is_permitted(Cpu *c) {   // (bool *)
    *(uint8_t *)need(c, 0, "IsVibrationPermitted") = (uint8_t)rumble_permitted();
    ret_x(c, 0);
}

static void rumble_set_permitted(Cpu *c) {   // (bool)
    rumble_permit((uint8_t)arg_x(c, 0) != 0);
    ret_x(c, 0);
}

// ---- the motion sensor

static volatile int32_t sensor_on;

static void sensor_handles(Cpu *c) {   // also with motion off: the menu can turn it on while the game runs
    int n = give_handles(c, 1, "GetSixAxisSensorHandles");
    static volatile int32_t told;
    if (!plat_xchg32(&told, 1)) rt_log("hid: the game asked for its six-axis sensor and got %d", n);
}

static void sensor_start(Cpu *c) {   // (const handle &); the game does this when the bow is drawn
    if (device_of(need(c, 0, "StartSixAxisSensor"), 1) >= 0) {
        motion_restart(motion_global());
        input_motion_start();
        plat_xchg32(&sensor_on, 1);
    }
    ret_x(c, 0);
}

static void sensor_stop(Cpu *c) {   // (const handle &)
    if (device_of(need(c, 0, "StopSixAxisSensor"), 1) >= 0) plat_xchg32(&sensor_on, 0);
    ret_x(c, 0);
}

// Fills all room there is, as the game asks for sixteen and looks at all of them whatever the count (main+0x2a268e0):
// with the oldest state again, or without any motion with a controller that lies on a table and is not connected.
static void sensor_fill(MotionState *out, int room, const uint32_t *handle) {
    static const MotionState at_rest = {.acc = {0, 0, -1}, .dir = {1, 0, 0, 0, 1, 0, 0, 0, 1}};
    int on = device_of(handle, 1) >= 0 && sensor_on, n = 0;
    if (on && input_motion_enabled()) n = motion_read(motion_global(), out, room, kern_now_ns());
    mirror_world_motion(out, n);
    for (int i = n; i < room; i++) out[i] = n ? out[n - 1] : at_rest;
    static volatile int32_t told[2];
    if (on && !told[n > 0] && !plat_xchg32(&told[n > 0], 1))
        rt_log(n ? "hid: first six-axis read with live motion" : "hid: six-axis read with no motion samples: at rest");
}

static void sensor_states(Cpu *c) {   // (int *count, state *out, int room, const handle &)
    int32_t *count = need(c, 0, "GetSixAxisSensorStates"), room = (int32_t)arg_x(c, 2);
    if (room > 0) sensor_fill(need(c, 1, "GetSixAxisSensorStates"), room, need(c, 3, "GetSixAxisSensorStates"));
    *count = room > 0 ? room : 0;
    ret_x(c, 0);
}

static void sensor_state(Cpu *c) {   // (state *out, const handle &)
    sensor_fill(need(c, 0, "GetSixAxisSensorState"), 1, need(c, 1, "GetSixAxisSensorState"));
    ret_x(c, 0);
}

HOST_OVERRIDE("_ZN2nn3hid14InitializeNpadEv", init_pads);
HOST_OVERRIDE("_ZN2nn3hid22SetSupportedNpadIdTypeEPKjm", want_ids);
HOST_OVERRIDE("_ZN2nn3hid24SetSupportedNpadStyleSetENS_4util10BitFlagSetILi32ENS0_12NpadStyleTagEEE", want_styles);
HOST_OVERRIDE("_ZN2nn3hid15GetNpadStyleSetERKj", get_styles);
HOST_OVERRIDE("_ZN2nn3hid13GetNpadStatesEPNS0_16NpadFullKeyStateEiRKj", read_docked);
HOST_OVERRIDE("_ZN2nn3hid13GetNpadStatesEPNS0_16NpadJoyDualStateEiRKj", read_joycon);
HOST_OVERRIDE("_ZN2nn3hid13GetNpadStatesEPNS0_16NpadJoyLeftStateEiRKj", read_joycon);
HOST_OVERRIDE("_ZN2nn3hid13GetNpadStatesEPNS0_17NpadJoyRightStateEiRKj", read_joycon);
HOST_OVERRIDE("_ZN2nn3hid13GetNpadStatesEPNS0_17NpadHandheldStateEiRKj", read_handheld);
HOST_OVERRIDE("_ZN2nn3hid18SetNpadJoyHoldTypeENS0_15NpadJoyHoldTypeE", nothing_to_do);
HOST_OVERRIDE("_ZN2nn3hid14DisconnectNpadERKj", disconnect);
HOST_OVERRIDE("_ZN2nn3hid21ShowControllerSupportEPNS0_27ControllerSupportResultInfoERKNS0_20ControllerSupportArgE",
              controller_applet);
HOST_OVERRIDE("_ZN2nn3hid15InitializeMouseEv", nothing_to_do);
HOST_OVERRIDE("_ZN2nn3hid18InitializeKeyboardEv", nothing_to_do);
HOST_OVERRIDE("_ZN2nn3hid14GetMouseStatesEPNS0_10MouseStateEi", read_mouse);
HOST_OVERRIDE("_ZN2nn3hid16GetKeyboardStateEPNS0_13KeyboardStateE", read_keyboard);
HOST_OVERRIDE("_ZN2nn3hid25GetVibrationDeviceHandlesEPNS0_21VibrationDeviceHandleEiRKjNS_4util10BitFlagSetILi32ENS0_12NpadStyleTagEEE",
              rumble_handles);
HOST_OVERRIDE("_ZN2nn3hid23GetSixAxisSensorHandlesEPNS0_19SixAxisSensorHandleEiRKjNS_4util10BitFlagSetILi32ENS0_12NpadStyleTagEEE",
              sensor_handles);
HOST_OVERRIDE("_ZN2nn3hid6detail25InitializeVibrationDeviceERKNS0_21VibrationDeviceHandleE", rumble_init);
HOST_OVERRIDE("_ZN2nn3hid6detail18SendVibrationValueERKNS0_21VibrationDeviceHandleERKNS0_14VibrationValueE",
              rumble_send);
HOST_OVERRIDE("_ZN2nn3hid6detail19SendVibrationValuesEPKNS0_21VibrationDeviceHandleEPKNS0_14VibrationValueEi",
              rumble_send_list);
HOST_OVERRIDE("_ZN2nn3hid6detail23GetActualVibrationValueEPNS0_14VibrationValueERKNS0_21VibrationDeviceHandleE",
              rumble_actual);
HOST_OVERRIDE("_ZN2nn3hid6detail22GetVibrationDeviceInfoEPNS0_19VibrationDeviceInfoERKNS0_21VibrationDeviceHandleE",
              rumble_info);
HOST_OVERRIDE("_ZN2nn3hid6detail24IsVibrationDeviceMountedEPbRKNS0_21VibrationDeviceHandleE", rumble_mounted);
HOST_OVERRIDE("_ZN2nn3hid6detail20IsVibrationPermittedEPb", rumble_is_permitted);
HOST_OVERRIDE("_ZN2nn3hid6detail15PermitVibrationEb", rumble_set_permitted);
HOST_OVERRIDE("_ZN2nn3hid6detail18StartSixAxisSensorERKNS0_19SixAxisSensorHandleE", sensor_start);
HOST_OVERRIDE("_ZN2nn3hid6detail17StopSixAxisSensorERKNS0_19SixAxisSensorHandleE", sensor_stop);
HOST_OVERRIDE("_ZN2nn3hid6detail22GetSixAxisSensorStatesEPiPNS0_18SixAxisSensorStateEiRKNS0_19SixAxisSensorHandleE",
              sensor_states);
HOST_OVERRIDE("_ZN2nn3hid6detail21GetSixAxisSensorStateEPNS0_18SixAxisSensorStateERKNS0_19SixAxisSensorHandleE",
              sensor_state);
