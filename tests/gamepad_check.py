"""Check how the port finds, reads and answers gamepads (runtime/gamepad*.c), with a made-up SDL and no controller.

python tests/gamepad_check.py --cc clang
    runs the checks, then plants faults in copies of the sources and expects the checks to notice each one.
python tests/gamepad_check.py --cc clang --against <runtime folder from before gamepad.c>
    instead lets the same controllers come, go, fall silent and be played with under the old code in its input.c, and
    compares what the game sees and what SDL is told in every pass of the gamepad's thread.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'runtime'
FILES = ('gamepad.c', 'gamepad_motion.c', 'gamepad_rumble.c', 'gamepad_dualsense.c', 'gamepad_test.c')

# The part of SDL3 these files use, with its own numbers
SDL = r'''
#pragma once
#include <stdbool.h>
#include <stdint.h>
typedef uint32_t SDL_JoystickID, SDL_PropertiesID;
typedef struct Device SDL_Gamepad, SDL_Joystick;
typedef struct { uint32_t device; } SDL_GUID;
typedef int16_t Sint16; typedef uint16_t Uint16;
typedef enum { SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_NORTH, SDL_GAMEPAD_BUTTON_BACK, SDL_GAMEPAD_BUTTON_GUIDE,
    SDL_GAMEPAD_BUTTON_START, SDL_GAMEPAD_BUTTON_LEFT_STICK, SDL_GAMEPAD_BUTTON_RIGHT_STICK, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, SDL_GAMEPAD_BUTTON_DPAD_UP,
    SDL_GAMEPAD_BUTTON_DPAD_DOWN, SDL_GAMEPAD_BUTTON_DPAD_LEFT, SDL_GAMEPAD_BUTTON_DPAD_RIGHT, SDL_GAMEPAD_BUTTON_MISC1, SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1, SDL_GAMEPAD_BUTTON_LEFT_PADDLE1,
    SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2, SDL_GAMEPAD_BUTTON_LEFT_PADDLE2, SDL_GAMEPAD_BUTTON_TOUCHPAD, SDL_GAMEPAD_BUTTON_COUNT = 26 } SDL_GamepadButton;
typedef enum { SDL_GAMEPAD_BUTTON_LABEL_UNKNOWN, SDL_GAMEPAD_BUTTON_LABEL_A, SDL_GAMEPAD_BUTTON_LABEL_B, SDL_GAMEPAD_BUTTON_LABEL_X, SDL_GAMEPAD_BUTTON_LABEL_Y, SDL_GAMEPAD_BUTTON_LABEL_CROSS,
    SDL_GAMEPAD_BUTTON_LABEL_CIRCLE, SDL_GAMEPAD_BUTTON_LABEL_SQUARE, SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE } SDL_GamepadButtonLabel;
typedef enum { SDL_GAMEPAD_AXIS_LEFTX, SDL_GAMEPAD_AXIS_LEFTY, SDL_GAMEPAD_AXIS_RIGHTX, SDL_GAMEPAD_AXIS_RIGHTY, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, SDL_GAMEPAD_AXIS_COUNT } SDL_GamepadAxis;
typedef enum { SDL_GAMEPAD_TYPE_UNKNOWN, SDL_GAMEPAD_TYPE_XBOXONE = 3, SDL_GAMEPAD_TYPE_PS4 = 5, SDL_GAMEPAD_TYPE_PS5 = 6, SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO, SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT, SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT,
    SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR } SDL_GamepadType;
typedef enum { SDL_POWERSTATE_ERROR = -1, SDL_POWERSTATE_UNKNOWN, SDL_POWERSTATE_ON_BATTERY, SDL_POWERSTATE_NO_BATTERY, SDL_POWERSTATE_CHARGING, SDL_POWERSTATE_CHARGED } SDL_PowerState;
typedef enum { SDL_SENSOR_ACCEL = 1, SDL_SENSOR_GYRO } SDL_SensorType;
typedef struct { const char *name; int type, nbuttons, naxes; void (*Update)(void *); bool (*Rumble)(void *, Uint16, Uint16); } SDL_VirtualJoystickDesc;
enum { SDL_JOYSTICK_TYPE_GAMEPAD = 1, SDL_INIT_GAMEPAD = 0x2000, SDL_HINT_OVERRIDE = 2, SDL_EVENT_GAMEPAD_SENSOR_UPDATE = 0x65c };
#define SDL_INIT_INTERFACE(d) (*(d) = (SDL_VirtualJoystickDesc){0})
#define SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES "SDL_GAMECONTROLLER_IGNORE_DEVICES"
#define SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS "SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS"
#define SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN "SDL.joystick.cap.rumble"
#define SDL_STANDARD_GRAVITY 9.80665f
#define SDL_min(a, b) ((a) < (b) ? (a) : (b))
#define SDL_clamp(x, a, b) (((x) < (a)) ? (a) : (((x) > (b)) ? (b) : (x)))
bool SDL_Init(uint32_t); void SDL_free(void *); const char *SDL_GetError(void); bool SDL_SetHint(const char *, const char *); bool SDL_SetHintWithPriority(const char *, const char *, int); void SDL_SetEventEnabled(uint32_t, bool);
SDL_JoystickID *SDL_GetGamepads(int *); SDL_Gamepad *SDL_OpenGamepad(SDL_JoystickID); void SDL_CloseGamepad(SDL_Gamepad *); bool SDL_GamepadConnected(SDL_Gamepad *); SDL_JoystickID SDL_GetGamepadID(SDL_Gamepad *);
void SDL_UpdateGamepads(void); bool SDL_GetGamepadButton(SDL_Gamepad *, SDL_GamepadButton); Sint16 SDL_GetGamepadAxis(SDL_Gamepad *, SDL_GamepadAxis); SDL_GamepadButtonLabel SDL_GetGamepadButtonLabel(SDL_Gamepad *, SDL_GamepadButton);
const char *SDL_GetGamepadName(SDL_Gamepad *); const char *SDL_GetGamepadSerial(SDL_Gamepad *); const char *SDL_GetGamepadPathForID(SDL_JoystickID); SDL_GUID SDL_GetGamepadGUIDForID(SDL_JoystickID);
void SDL_GetJoystickGUIDInfo(SDL_GUID, Uint16 *, Uint16 *, Uint16 *, Uint16 *); Uint16 SDL_GetGamepadVendor(SDL_Gamepad *); Uint16 SDL_GetGamepadProduct(SDL_Gamepad *); SDL_GamepadType SDL_GetGamepadType(SDL_Gamepad *);
SDL_PropertiesID SDL_GetGamepadProperties(SDL_Gamepad *); bool SDL_GetBooleanProperty(SDL_PropertiesID, const char *, bool); SDL_PowerState SDL_GetGamepadPowerInfo(SDL_Gamepad *, int *);
bool SDL_GamepadHasSensor(SDL_Gamepad *, SDL_SensorType); bool SDL_SetGamepadSensorEnabled(SDL_Gamepad *, SDL_SensorType, bool); float SDL_GetGamepadSensorDataRate(SDL_Gamepad *, SDL_SensorType); bool SDL_GetGamepadSensorData(SDL_Gamepad *, SDL_SensorType, float *, int);
bool SDL_RumbleGamepad(SDL_Gamepad *, Uint16, Uint16, uint32_t); bool SDL_RumbleGamepadTriggers(SDL_Gamepad *, Uint16, Uint16, uint32_t); bool SDL_SendGamepadEffect(SDL_Gamepad *, const void *, int); bool SDL_SetGamepadLED(SDL_Gamepad *, uint8_t, uint8_t, uint8_t);
SDL_JoystickID SDL_AttachVirtualJoystick(const SDL_VirtualJoystickDesc *); SDL_Joystick *SDL_OpenJoystick(SDL_JoystickID); bool SDL_SetJoystickVirtualAxis(SDL_Joystick *, int, Sint16);
'''

HOST = r'''
#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <SDL3/SDL.h>
#include "cfg.h"
#include "host.h"
#include "input.h"
#include "input_map.h"
#include "motion.h"
#include "platform/platform.h"
static uint64_t now = 5000000000ull;
static char did[1 << 15], told[1 << 16];   // what SDL and the motion code were told, each with ';' behind it, and the log
static void act(const char *f, ...) { size_t n = strlen(did); va_list a; va_start(a, f); if (n < sizeof did - 400) vsnprintf(did + n, 399, f, a); va_end(a); }
void rt_log(const char *f, ...) { size_t n = strlen(told); va_list a; va_start(a, f); if (n < sizeof told - 500) { vsnprintf(told + n, 499, f, a); strcat(told, "\n"); } va_end(a); }
_Noreturn void rt_fatal(const char *f, ...) { printf("fatal: %s\n", f); exit(3); }
static struct { char name[40], value[160]; } settings[40];
static unsigned version = 1;
static void set(const char *name, const char *value) { int i = 0; while (*settings[i].name && strcmp(settings[i].name, name)) i++; snprintf(settings[i].name, 40, "%s", name); snprintf(settings[i].value, 160, "%s", value); version++; }
const char *cfg_value(const char *k) { for (int i = 0; i < 40 && *settings[i].name; i++) if (!strcmp(settings[i].name, k + 5)) return settings[i].value; return ""; }
const char *cfg_get(const char *k) { const char *v = cfg_value(k); return *v ? v : NULL; }
int cfg_bool(const char *k) { return !strcmp(cfg_value(k), "1"); }
int cfg_int(const char *k) { return atoi(cfg_value(k)); }
double cfg_double(const char *k) { return atof(cfg_value(k)); }
unsigned cfg_version(void) { return version; }
// Threads: the gamepad's runs as the program itself, the vibration's a turn at a time (shake_thread)
static PlatThreadFn main_fn, shaker; static jmp_buf waits; static void (*ends[4])(void); static int end_count, joined;
int plat_thread_spawn(PlatThreadFn f, void *a, const char *n, size_t s) { (void)a; (void)n; (void)s; main_fn = f; return 1; }
PlatThread *plat_thread_new(PlatThreadFn f, void *a, const char *n) { (void)a; (void)n; shaker = f; return (PlatThread *)&shaker; }
int plat_thread_join_ns(PlatThread *t, uint64_t ns) { joined = t && ns == 300000000 ? 1 : -1; return 1; }
static int note_end(void (*f)(void)) { ends[end_count++ % 4] = f; return 0; }
#define atexit note_end
static int held_count, sdl_locks = 1; static PlatMutex *held[8];
static int bad_lock;
void plat_mutex_lock(PlatMutex *m) { for (int i = 0; i < held_count; i++) if (held[i] == m) bad_lock = 1; if (held_count < 8) held[held_count++] = m; }
void plat_mutex_unlock(PlatMutex *m) { int i = held_count; while (i && held[i - 1] != m) i--; if (!i) { bad_lock = 1; return; } for (; i < held_count; i++) held[i - 1] = held[i]; held_count--; }
void plat_cond_signal(PlatCond *c) { (void)c; }
void plat_cond_wait(PlatCond *c, PlatMutex *m) { (void)c; plat_mutex_unlock(m); longjmp(waits, 1); }
// Time passes while the vibration's thread waits, and the game goes on (meanwhile)
static void (*meanwhile)(void);
int plat_cond_wait_ns(PlatCond *c, PlatMutex *m, uint64_t ns) { (void)c; plat_mutex_unlock(m); int woken = meanwhile != NULL; if (woken) meanwhile(); else now += ns; plat_mutex_lock(m); return woken; }
static void shake_thread(void) { if (shaker && !setjmp(waits)) shaker(NULL); }
uint64_t plat_now_ns(void) { return now; }
uint64_t kern_now_ns(void) { return now; }
// The motion code
static int calib_answer = MOTION_CALIB_DONE;
MotionFusion *motion_global(void) { return NULL; }
void motion_feed(MotionFusion *m, const double a[3], const double g[3], uint64_t t) { (void)m; (void)t; act("feed %.3f %.3f %.3f %.3f %.3f %.3f;", a[0], a[1], a[2], g[0], g[1], g[2]); }
void motion_restart(MotionFusion *m) { (void)m; act("motion restart;"); }
void motion_calibrate_start(MotionFusion *m, const char *id, uint64_t t) { (void)m; (void)t; act("calibrate %s;", id); }
int motion_calib_poll(MotionFusion *m, uint64_t t) { (void)m; (void)t; return calib_answer; }
void motion_bias_load(MotionFusion *m) { (void)m; act("load error;"); }
void motion_bias_reset(MotionFusion *m) { (void)m; act("forget error;"); }
int motion_calibration_enabled(void) { return cfg_bool("TOTK_GYRO_CALIBRATION"); }
#include "input_map.c"

// The made-up SDL. A controller that comes back is a new device.
struct Device {
    SDL_JoystickID id; int connected, handles; uint16_t vendor, product; const char *name, *serial, *path; SDL_GamepadType type;
    int gyro, accel, obeys, starts;      // the sensors: there, can be turned on, how often that has to be done until something comes
    int gyro_on, accel_on, turned_on; float a[3], g[3];
    int motors, takes_hd; uint8_t labels[4], buttons[26]; int16_t axes[6]; int percent; SDL_PowerState power;
};
enum { DEVICES = 3000 };
static struct Device devices[DEVICES]; static int device_count, opens, fail_open, init_fails; static const char *hint_list = "-", *hint_background = "-";
static SDL_VirtualJoystickDesc virtual_desc; static int updates, sensor_events = 1, orders;
static void sdl(void) { if (sdl_locks && held_count > 1) bad_lock = 2; }   // no other lock may wait for SDL
static struct Device *device(SDL_JoystickID id) { static struct Device none; return id && (int)id <= device_count ? &devices[id - 1] : &none; }
bool SDL_Init(uint32_t f) { (void)f; return !init_fails; }
void SDL_free(void *p) { free(p); }
const char *SDL_GetError(void) { return "made up"; }
bool SDL_SetHint(const char *n, const char *v) { if (strstr(n, "BACKGROUND")) hint_background = v; return true; }
bool SDL_SetHintWithPriority(const char *n, const char *v, int p) { if (strstr(n, "IGNORE") && p == SDL_HINT_OVERRIDE) hint_list = v; return true; }
void SDL_SetEventEnabled(uint32_t t, bool on) { if (t == SDL_EVENT_GAMEPAD_SENSOR_UPDATE) sensor_events = on; }
SDL_JoystickID *SDL_GetGamepads(int *n) { sdl(); SDL_JoystickID *ids = malloc(100 * sizeof *ids); *n = 0; for (int i = 0; i < device_count && *n < 99; i++) if (devices[i].connected) ids[(*n)++] = devices[i].id; return ids; }
SDL_Gamepad *SDL_OpenGamepad(SDL_JoystickID id) { sdl(); struct Device *d = device(id); if (!d->connected && !d->handles) return NULL; if (fail_open && !d->handles) return NULL; if (!d->handles) opens++; d->handles++; return d; }
void SDL_CloseGamepad(SDL_Gamepad *g) { sdl(); if (g->handles <= 0) bad_lock = 3; if (!--g->handles) g->gyro_on = g->accel_on = 0; }
bool SDL_GamepadConnected(SDL_Gamepad *g) { if (!g->handles) bad_lock = 3; return g->connected; }
SDL_JoystickID SDL_GetGamepadID(SDL_Gamepad *g) { return g->id; }
void SDL_UpdateGamepads(void) { sdl(); updates++; }
bool SDL_GetGamepadButton(SDL_Gamepad *g, SDL_GamepadButton b) { return g->buttons[b]; }
Sint16 SDL_GetGamepadAxis(SDL_Gamepad *g, SDL_GamepadAxis a) { return g->axes[a]; }
SDL_GamepadButtonLabel SDL_GetGamepadButtonLabel(SDL_Gamepad *g, SDL_GamepadButton b) { return (SDL_GamepadButtonLabel)g->labels[b]; }
const char *SDL_GetGamepadName(SDL_Gamepad *g) { return g->name; }
const char *SDL_GetGamepadSerial(SDL_Gamepad *g) { return g->serial; }
const char *SDL_GetGamepadPathForID(SDL_JoystickID id) { return device(id)->path; }
SDL_GUID SDL_GetGamepadGUIDForID(SDL_JoystickID id) { return (SDL_GUID){id}; }
void SDL_GetJoystickGUIDInfo(SDL_GUID guid, Uint16 *v, Uint16 *p, Uint16 *x, Uint16 *c) { (void)x; (void)c; *v = device(guid.device)->vendor; *p = device(guid.device)->product; }
Uint16 SDL_GetGamepadVendor(SDL_Gamepad *g) { return g->vendor; }
Uint16 SDL_GetGamepadProduct(SDL_Gamepad *g) { return g->product; }
SDL_GamepadType SDL_GetGamepadType(SDL_Gamepad *g) { return g->type; }
SDL_PropertiesID SDL_GetGamepadProperties(SDL_Gamepad *g) { return g->id; }
bool SDL_GetBooleanProperty(SDL_PropertiesID p, const char *n, bool d) { return strstr(n, "rumble") ? device(p)->motors != 0 : d; }
SDL_PowerState SDL_GetGamepadPowerInfo(SDL_Gamepad *g, int *pct) { *pct = g->percent; act("battery asked;"); return g->power; }
bool SDL_GamepadHasSensor(SDL_Gamepad *g, SDL_SensorType s) { return s == SDL_SENSOR_GYRO ? g->gyro : g->accel; }
bool SDL_SetGamepadSensorEnabled(SDL_Gamepad *g, SDL_SensorType s, bool on) { sdl(); orders++; if (!g->obeys) return false; if (s == SDL_SENSOR_GYRO) { if (on && !g->gyro_on) g->turned_on++; g->gyro_on = on; } else g->accel_on = on; act("sensor %d of %u %s;", s, g->id, on ? "on" : "off"); return true; }
float SDL_GetGamepadSensorDataRate(SDL_Gamepad *g, SDL_SensorType s) { (void)g; return s == SDL_SENSOR_GYRO ? 200 : 100; }
bool SDL_GetGamepadSensorData(SDL_Gamepad *g, SDL_SensorType s, float *v, int n) { const int comes = g->turned_on >= g->starts; if (!(s == SDL_SENSOR_GYRO ? g->gyro_on : g->accel_on)) return false; for (int i = 0; i < n; i++) v[i] = !comes ? 0 : s == SDL_SENSOR_GYRO ? g->g[i] : g->a[i]; return true; }
bool SDL_RumbleGamepad(SDL_Gamepad *g, Uint16 l, Uint16 h, uint32_t ms) { if (held_count) bad_lock = 4; if (!g->connected) return false; act("rumble %u %u %u %u;", g->id, l, h, ms); return true; }
bool SDL_RumbleGamepadTriggers(SDL_Gamepad *g, Uint16 l, Uint16 h, uint32_t ms) { if (g->connected) act("triggers %u %u %u %u;", g->id, l, h, ms); return false; }
bool SDL_SendGamepadEffect(SDL_Gamepad *g, const void *data, int n) { const uint8_t *b = data; char s[200] = ""; for (int i = 0; i < n; i++) sprintf(s + 2 * i, "%02x", b[i]); if (g->connected) act("effect %u %s;", g->id, s); if (n == 10 && held_count) bad_lock = 4; return n == 10 ? g->takes_hd : true; }
bool SDL_SetGamepadLED(SDL_Gamepad *g, uint8_t r, uint8_t gr, uint8_t b) { act("light %u %u %u %u;", g->id, r, gr, b); return true; }
static struct Device *add(const char *name, SDL_GamepadType type, uint16_t vendor, uint16_t product) {
    struct Device *d = &devices[device_count++];
    *d = (struct Device){.id = (SDL_JoystickID)device_count, .connected = 1, .vendor = vendor, .product = product, .name = name, .path = "/dev/x", .type = type, .gyro = 1, .accel = 1, .obeys = 1, .starts = 1, .motors = 1, .takes_hd = 1, .percent = 70, .power = SDL_POWERSTATE_ON_BATTERY, .a = {0, 9.80665f, 0}, .labels = {1, 2, 3, 4}};
    if (type >= SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO) memcpy(d->labels, (uint8_t[]){2, 1, 4, 3}, 4);
    if (type == SDL_GAMEPAD_TYPE_PS5) memcpy(d->labels, (uint8_t[]){5, 6, 7, 8}, 4);
    return d;
}
static SDL_JoystickID attached;
SDL_JoystickID SDL_AttachVirtualJoystick(const SDL_VirtualJoystickDesc *d) { virtual_desc = *d; struct Device *v = add(d->name, SDL_GAMEPAD_TYPE_XBOXONE, 1, 1); v->gyro = v->accel = 0; v->motors = d->Rumble != NULL; return attached = v->id; }
SDL_Joystick *SDL_OpenJoystick(SDL_JoystickID id) { return device(id); }
bool SDL_SetJoystickVirtualAxis(SDL_Joystick *j, int a, Sint16 v) { j->axes[a] = v; return true; }
static int off_limits;
'''

CHECKS = HOST + r'''
#include "gamepad.h"
int input_off_limits(void) { return off_limits; }
static uint64_t waited;
void plat_wait_ns(uint64_t ns) { waited += ns; }
SOURCE
static int failed;
#define CHECK(x) do { if (!(x)) { failed++; printf("line %d: %s   (%s)\n", __LINE__, #x, did); } } while (0)
#define SAW(x) CHECK(strstr(did, x))
#define NOT(x) CHECK(!strstr(did, x))
#define TOLD(x) CHECK(strstr(told, x))
static unsigned passes;
static GamepadNow g;
static int on;
static void step(void) { did[0] = 0; pass(passes++); now += 2000000; on = gamepad_read(&g); shake_thread(); CHECK(!bad_lock); bad_lock = 0; }
static void wait_ms(int ms) { static char all[sizeof did]; all[0] = 0; for (; ms > 0; ms -= 2) { step(); if (strlen(all) + strlen(did) < sizeof all) strcat(all, did); } strcpy(did, all); }
static int count(const char *in, const char *what) { int n = 0; for (; (in = strstr(in, what)); in++) n++; return n; }
static int sends;
static void game_sends(void) { now += 10000000; if (sends) { uint8_t b[8] = {0}; b[0] = (uint8_t)sends--; input_rumble_hd(b); } }   // the game goes on as the thread waits
static void fresh(void) {   // nothing is connected and nothing remembered
    for (int i = 0; i < device_count; i++) devices[i].connected = 0;
    wait_ms(1100); for (int i = 0; i < device_count; i++) CHECK(!devices[i].handles);
    free(hidden); hidden = NULL; hidden_count = 0; assigned = NULL; hint_list = "-"; told[0] = did[0] = 0; off_limits = 0; fail_open = 0;
}
static void steam(const char *list) {
    static char line[70000]; snprintf(line, sizeof line, "SDL_GAMECONTROLLER_IGNORE_DEVICES=%s", list); putenv(line);
}
#define STATUS(s) (input_motion_calib_state(pad, sizeof pad) == (s))

int main(void) {
    char pad[128];
    set("MOTION", "1"); set("PAD_BACKGROUND", "auto"); set("PAD_LAYOUT", "auto"); set("GYRO_CALIBRATION", "1"); set("DUALSENSE_LED", "default"); set("DUALSENSE_TRIGGER_STRENGTH", "50"); steam("");
    // The start
    CHECK(!gamepad_read(&g) && input_pad_layout() == -1 && gamepads_state() == GAMEPADS_NOT_STARTED && STATUS(MOTION_CALIB_NONE));
    input_motion_calibrate(); TOLD("calibrate gyro ignored: the gamepad support is still starting"); CHECK(gamepads_state() == GAMEPADS_STARTING && main_fn == run && sensors_wanted()); wanted = 0;
    CHECK(gamepads_start()); init_fails = 1; run(NULL); TOLD("input: SDL gamepad init failed (made up), keyboard only"); CHECK(gamepads_state() == GAMEPADS_FAILED && !held_count);
    input_motion_calibrate(); TOLD("ignored: no SDL gamepad support"); wanted = 0; init_fails = 0; told[0] = 0;
    CHECK(start_sdl()); TOLD("input: no gamepad (keyboard only until one is connected)"); CHECK(!strcmp(hint_background, "1")); state = GAMEPADS_UP;
    hint_background = "-"; set("PAD_BACKGROUND", "0"); start_sdl(); CHECK(!strcmp(hint_background, "-")); TOLD("pauses while the window has no focus (pad_background = 0)"); set("PAD_BACKGROUND", "auto");
#ifndef _WIN32
    setenv("SteamGameId", "5", 1); start_sdl(); CHECK(!strcmp(hint_background, "-")); TOLD("(Steam started the game; pad_background = 1 keeps it)"); unsetenv("SteamGameId");
#endif

    // A Pro Controller comes, is played with, and goes
    fresh();
    struct Device *pro = add("Pro", SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO, 0x57e, 0x2009);
    step(); CHECK(!on); wait_ms(1002); CHECK(on && pro->handles == 1);
    TOLD("input: gamepad \"Pro\" 057e:2009 (rumble, gyro and accelerometer, east button labelled A)");
    CHECK(gamepad_layout() == PAD_LAYOUT_NINTENDO && input_pad_layout() == PAD_LAYOUT_NINTENDO); TOLD("input: gamepad layout nintendo (pad_layout = auto)");
    CHECK(input_pad_label(PAD_SOUTH) == PAD_LABEL_B && input_pad_label(PAD_EAST) == PAD_LABEL_A && input_pad_label(PAD_NORTH) == PAD_LABEL_X && !input_pad_label(PAD_L) && !input_pad_label(0));
    told[0] = 0; gamepad_layout(); set("PAD_LAYOUT", "xbox"); CHECK(gamepad_layout() == PAD_LAYOUT_XBOX && count(told, "gamepad layout") == 1); TOLD("layout xbox (pad_layout = xbox)"); set("PAD_LAYOUT", "auto"); gamepad_layout();
    static const struct { int button, place; } map[] = {{SDL_GAMEPAD_BUTTON_SOUTH, PAD_SOUTH}, {SDL_GAMEPAD_BUTTON_EAST, PAD_EAST}, {SDL_GAMEPAD_BUTTON_WEST, PAD_WEST}, {SDL_GAMEPAD_BUTTON_NORTH, PAD_NORTH}, {SDL_GAMEPAD_BUTTON_LEFT_STICK, PAD_LSTICK},
        {SDL_GAMEPAD_BUTTON_RIGHT_STICK, PAD_RSTICK}, {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, PAD_L}, {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, PAD_R}, {SDL_GAMEPAD_BUTTON_START, PAD_START}, {SDL_GAMEPAD_BUTTON_BACK, PAD_BACK}, {SDL_GAMEPAD_BUTTON_DPAD_LEFT, PAD_DPAD_LEFT},
        {SDL_GAMEPAD_BUTTON_DPAD_UP, PAD_DPAD_UP}, {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, PAD_DPAD_RIGHT}, {SDL_GAMEPAD_BUTTON_DPAD_DOWN, PAD_DPAD_DOWN}, {SDL_GAMEPAD_BUTTON_LEFT_PADDLE1, PAD_LPADDLE1}, {SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1, PAD_RPADDLE1},
        {SDL_GAMEPAD_BUTTON_LEFT_PADDLE2, PAD_LPADDLE2}, {SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2, PAD_RPADDLE2}, {SDL_GAMEPAD_BUTTON_TOUCHPAD, PAD_TOUCHPAD}, {SDL_GAMEPAD_BUTTON_MISC1, PAD_CAPTURE}, {SDL_GAMEPAD_BUTTON_GUIDE, PAD_GUIDE}};
    for (unsigned i = 0; i < sizeof map / sizeof *map; i++) { pro->buttons[map[i].button] = 1; step(); for (int p = 0; p <= PAD_GUIDE; p++) CHECK(!g.held[p] == (p != map[i].place)); pro->buttons[map[i].button] = 0; }
    memcpy(pro->axes, (int16_t[]){1, 2, 3, 4, 16384, 16385}, 12); step(); CHECK(g.left[0] == 1 && g.left[1] == 2 && g.right[0] == 3 && g.right[1] == 4 && g.trigger[0] == 16384 && !g.held[PAD_ZL] && g.held[PAD_ZR] && g.trigger[1] == 16385);
    // Motion, once somebody wants it
    CHECK(!pro->gyro_on); set("GYRO_BIAS_PAD", "Pro #1c5c6fdd"); pro->serial = "aa"; told[0] = 0; set("MOTION", "0"); input_motion_start(); TOLD("input: motion off (TOTK_MOTION=0)"); set("MOTION", "1"); input_motion_start(); CHECK(count(told, "motion off") == 1);
    pro->a[0] = 9.80665f; pro->a[1] = 2 * 9.80665f; pro->a[2] = 3 * 9.80665f; pro->g[0] = 4; pro->g[1] = 5; pro->g[2] = 6; passes &= ~1u; step(); SAW("forget error;"); SAW("motion restart;feed -1.000 3.000 -2.000 4.000 -6.000 5.000;"); CHECK(pro->gyro_on && pro->accel_on && !sensor_events);
    TOLD("input: motion sensors on (gyro 200 Hz, accelerometer 100 Hz)\n"); step(); NOT("feed"); step(); SAW("feed"); NOT("restart"); set("MOTION", "0"); step(); step(); NOT("feed"); set("MOTION", "1");
    // Vibration
    CHECK(input_rumble(1000, 2000, 30)); did[0] = 0; shake_thread(); SAW("rumble 1 1000 2000 30;"); NOT("triggers"); shake_thread(); CHECK(count(did, "rumble") == 1);
    set("RUMBLE_TRIGGERS", "1"); input_rumble(1, 1, 1); input_rumble(5, 6, 7); did[0] = 0; shake_thread(); CHECK(!strcmp(did, "rumble 1 5 6 7;triggers 1 6 6 7;")); set("RUMBLE_TRIGGERS", "0");
    const uint8_t hd[8] = {1, 2, 3, 4, 5, 6, 7, 8}; CHECK(input_rumble_hd_ready() == 1 && input_rumble_hd(hd)); did[0] = 0; shake_thread(); SAW("effect 1 10000102030405060708;");
    wait_ms(200); NOT("effect"); wait_ms(110); CHECK(count(did, "effect 1 10000001404000014040;") == 1); wait_ms(400); NOT("effect");
    input_rumble_hd((const uint8_t[]){0, 1, 0x40, 0x40, 0, 1, 0x40, 0x40}); shake_thread(); wait_ms(400); NOT("effect");
    // A loud report the worker has not told yet when its time is up gives way to the silent one, a wish for the motors does not
    input_rumble_hd(hd); now += 300000000; rumble_tick(); did[0] = 0; shake_thread(); CHECK(!strcmp(did, "effect 1 10000001404000014040;"));
    input_rumble_hd(hd); shake_thread(); input_rumble(3, 4, 5); now += 300000000; rumble_tick(); did[0] = 0; shake_thread(); CHECK(!strcmp(did, "rumble 1 3 4 5;")); rumble_tick(); shake_thread(); SAW("effect 1 10000001404000014040;");
    // SDL reads no buttons until every report is written: they stay 30 ms apart, and the last one of what came meanwhile is told
    wait_ms(100); input_rumble_hd(hd); did[0] = 0; shake_thread(); SAW("effect 1 10000102030405060708;"); uint64_t was = now; sends = 9; meanwhile = game_sends;
    for (int told_now = 1; told_now < 4; told_now++) { game_sends(); did[0] = 0; shake_thread(); CHECK(count(did, "effect") == 1 && now - was == 30000000); was = now; }
    CHECK(sends == 0); SAW("effect 1 10000100000000000000;"); meanwhile = NULL;
    input_rumble_hd((const uint8_t[]){0, 1, 0x40, 0x40, 0, 1, 0x40, 0x40}); did[0] = 0; shake_thread(); CHECK(!strcmp(did, "effect 1 10000001404000014040;") && now - was == 30000000); wait_ms(400); NOT("effect");
    pro->takes_hd = 0; told[0] = 0; input_rumble_hd(hd); shake_thread(); TOLD("input: \"Pro\" refused an HD rumble report (made up)"); CHECK(!input_rumble_hd_ready() && !input_rumble_hd(hd) && input_rumble(1, 2, 3)); shake_thread(); hd_until = 0;
    // The menu's calibration
    did[0] = 0; told[0] = 0; input_motion_calibrate(); SAW("calibrate Pro #"); TOLD("input: gyro calibration started on Pro\n"); CHECK(STATUS(MOTION_CALIB_DONE) && !strcmp(pad, "Pro"));
    set("GYRO_CALIBRATION", "0"); input_motion_calibrate(); TOLD("ignored: gyro_calibration is off"); set("GYRO_CALIBRATION", "1"); set("MOTION", "0"); input_motion_calibrate(); TOLD("ignored: motion is off (TOTK_MOTION=0)"); set("MOTION", "1");
    // Gone
    input_rumble(9, 9, 9); told[0] = 0; pro->connected = 0; step(); CHECK(!on && input_pad_layout() == -1); for (int p = 0; p <= PAD_GUIDE; p++) CHECK(!g.held[p]); CHECK(!g.left[0]);
    input_rumble(9, 9, 9); wait_ms(1100); NOT("rumble"); TOLD("input: gamepad disconnected"); CHECK(count(told, "disconnected") == 1 && !input_rumble(1, 1, 1) && !input_rumble_hd_ready() && !pro->handles && !input_pad_label(PAD_EAST) && STATUS(MOTION_CALIB_DONE) && !*pad);
    input_motion_calibrate(); TOLD("ignored: no gamepad"); CHECK(gamepad_layout() == PAD_LAYOUT_NINTENDO);
    // The next one has its own labels, and nothing of what was meant for this one
    fresh(); pro = add("Pro", SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO, 0x57e, 0x2009); wait_ms(1010); gamepad_layout(); while (now_ms() % 1000 > 500) step(); input_rumble(7, 7, 7); did[0] = 0;
    pro->connected = 0; add("Box", SDL_GAMEPAD_TYPE_XBOXONE, 0x45e, 1); on = 0; for (int i = 0; i < 600 && !on; i++) { pass(passes++); now += 2000000; on = gamepad_read(&g); } CHECK(on && gamepad_layout() == PAD_LAYOUT_XBOX); shake_thread(); NOT("rumble");
    told[0] = 0; set("OTHER", "1"); gamepad_layout(); CHECK(!*told);

    // Whose gyro error it is
    fresh(); struct Device *two = add("Pro", SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO, 0x57e, 0x2009); two->serial = "aa"; char id[128]; two->handles = 1; identify(two, id, sizeof id); two->handles = 0;
    uint32_t h = 2166136261u; for (const char *s = "aa"; *s; s++) h = (h ^ (uint8_t)*s) * 16777619u; char want[128]; snprintf(want, 128, "Pro #%08x", h); CHECK(!strcmp(id, want));
    set("GYRO_BIAS_PAD", want); wait_ms(1010); SAW("forget error;load error;"); TOLD("input: gyro bias loaded from totk.ini for Pro"); CHECK(STATUS(MOTION_CALIB_DONE) && !strcmp(pad, "Pro"));
    fresh(); add("Pro", SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO, 0x57e, 0x2009)->serial = "ab"; wait_ms(1010); SAW("forget"); NOT("load"); CHECK(STATUS(MOTION_CALIB_DONE) && !*pad);
    set("GYRO_BIAS_PAD", ""); char small[8]; copy_name(small, 8, "abcde\xc3\xa9z"); CHECK(!strcmp(small, "abcde\xc3\xa9")); copy_name(small, 8, "abcdef\xc3\xa9"); CHECK(!strcmp(small, "abcdef")); copy_name(small, 8, "abcdefgh"); CHECK(!strcmp(small, "abcdefg")); copy_name(small, 8, NULL); CHECK(!*small);

    // Sensors that come late, do not obey, or say nothing
    fresh(); struct Device *late = add("Late", SDL_GAMEPAD_TYPE_XBOXONE, 0x45e, 1); late->gyro = 0; wait_ms(1010); TOLD("\"Late\" has no gyro and accelerometer (yet)"); TOLD("no motion sensors, east button not labelled A"); input_motion_calibrate(); TOLD("ignored: the gamepad has no gyro and accelerometer");
    late->gyro = 1; late->obeys = 0; wait_ms(1010); CHECK(count(told, "Late\" has") == 1); late->obeys = 1; wait_ms(1010); TOLD("motion sensors on (gyro 200 Hz, accelerometer 100 Hz) after a retry"); CHECK(count(did, "motion restart;") == 1); SAW("feed"); CHECK(gamepad_layout() == PAD_LAYOUT_XBOX);
    fresh(); struct Device *mule = add("Mule", SDL_GAMEPAD_TYPE_XBOXONE, 0x45e, 1); mule->obeys = 0; orders = 0; wait_ms(3000); CHECK(orders >= 4 && orders <= 6); TOLD("\"Mule\" has a gyro and an accelerometer but SDL could not turn them on (made up)");
    fresh(); struct Device *mute = add("Mute", SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO, 0x57e, 0x2009); mute->starts = 3; for (int i = 0; i < 600 && !mute->gyro_on; i++) step(); NOT("feed"); wait_ms(1490); CHECK(!strstr(told, "sends no")); wait_ms(100); TOLD("\"Mute\" sends no motion data 1.5 s after its sensors were turned on: turned them off and on again (1 of 6)\n"); SAW("off;"); NOT("feed");
    wait_ms(1510); TOLD("(2 of 6)"); wait_ms(10); SAW("feed"); TOLD("input: motion data arrives after 2 sensor restart(s)"); mute->starts = 99; wait_ms(4000); CHECK(count(told, "sends no") == 2);
    fresh(); add("Dead", SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO, 0x57e, 0x2009)->starts = 99; wait_ms(14000); CHECK(count(told, "sends no") == 6); TOLD("(6 of 6)");

    // Kinds of controllers
    static const struct { SDL_GamepadType type; int hd; } kinds[] = {{SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT, 2}, {SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT, 2}, {SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR, 0}, {SDL_GAMEPAD_TYPE_XBOXONE, 0}};
    for (int i = 0; i < 4; i++) { fresh(); add("Kind", kinds[i].type, 0x57e, 1); wait_ms(1010); CHECK(input_rumble_hd_ready() == kinds[i].hd && !input_dualsense_connected()); }
    fresh(); add("Virtual", SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO, 0x28de, 0x11ff); wait_ms(1010); CHECK(on && !input_rumble_hd_ready() && input_rumble(1, 1, 1)); shake_thread();
    fresh(); add("Still", SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO, 0x57e, 1)->motors = 0; wait_ms(1010); CHECK(!input_rumble_hd_ready() && !input_rumble(1, 1, 1)); TOLD("(no rumble,");

    // A DualSense
    int percent, power; fresh(); struct Device *ds = add("DualSense", SDL_GAMEPAD_TYPE_PS5, 0x54c, 0xce6); wait_ms(1010); NOT("effect"); NOT("light"); CHECK(input_dualsense_connected() && input_dualsense_battery(&percent, &power) && percent == 70 && power == PAD_POWER_BATTERY && input_pad_label(PAD_SOUTH) == PAD_LABEL_CROSS && input_pad_label(PAD_NORTH) == PAD_LABEL_TRIANGLE);
    ds->power = SDL_POWERSTATE_CHARGING; ds->percent = 71; wait_ms(1990); input_dualsense_battery(&percent, &power); CHECK(percent == 71 && power == PAD_POWER_CHARGING && count(did, "battery") == 1); ds->power = SDL_POWERSTATE_CHARGED; wait_ms(2002); input_dualsense_battery(&percent, &power); CHECK(power == PAD_POWER_CHARGED); ds->power = SDL_POWERSTATE_UNKNOWN; wait_ms(2002); CHECK(!input_dualsense_battery(&percent, NULL) && percent == -1);
    snprintf(want, 128, "effect %u 0c000000000000000000022090800000000000000001284600", ds->id); set("DUALSENSE_TRIGGERS", "1"); step(); SAW(want); step(); NOT("effect"); off_limits = 1; step(); snprintf(want, 128, "effect %u 0c0000000000000000000000000000", ds->id); SAW(want); off_limits = 0; step(); SAW("effect");
    set("DUALSENSE_TRIGGER_STRENGTH", "300"); step(); SAW("022090ff"); set("DUALSENSE_TRIGGER_STRENGTH", "-4"); step(); SAW(want);
    static const struct { const char *name, *does; } lights[] = {{"off", "0 0 0"}, {"Green", "0 180 70"}, {"blue", "30 144 255"}, {"gold", "255 190 20"}, {"crimson", "220 25 40"}};
    for (int i = 0; i < 5; i++) { set("DUALSENSE_LED", lights[i].name); step(); snprintf(want, 128, "light %u %s;", ds->id, lights[i].does); SAW(want); step(); NOT("light"); } set("DUALSENSE_LED", "default"); step(); NOT("light");
    set("DUALSENSE_TRIGGER_STRENGTH", "50"); step(); set("DUALSENSE_LED", "gold"); step(); fresh(); CHECK(!input_dualsense_connected() && !input_dualsense_battery(&percent, &power) && percent == -1); ds = add("DualSense", SDL_GAMEPAD_TYPE_PS5, 0x54c, 0xce6); wait_ms(1010); CHECK(count(did, "effect") == 1 && count(did, "light") == 1);

    // A light bar that shows the hearts, also of a PlayStation 4 controller, which has nothing else here
    static const struct { int life, most; const char *does; } hearts[] = {{12, 12, "0 180 0"}, {20, 12, "0 180 0"}, {9, 12, "110 180 0"}, {6, 12, "220 180 0"}, {4, 12, "220 118 0"}, {0, 0, "0 40 120"}};
    for (int pad = 0; pad < 2; pad++) {
        set("DUALSENSE_LED", "green"); set("DUALSENSE_TRIGGERS", "1"); fresh(); CHECK(!input_light_hearts_wanted()); ds = add("Pad", pad ? SDL_GAMEPAD_TYPE_PS5 : SDL_GAMEPAD_TYPE_PS4, 0x54c, 0x9cc); wait_ms(1010); snprintf(want, 128, "light %u 0 180 70;", ds->id); SAW(want); CHECK(input_dualsense_connected() == pad && !!strstr(did, "effect") == pad && !input_light_hearts_wanted());
        set("DUALSENSE_LED", "hearts"); step(); CHECK(input_light_hearts_wanted());
        for (int i = 0; i < 6; i++) { did[0] = 0; input_light_hearts(hearts[i].life, hearts[i].most); wait_ms(110); snprintf(want, 128, "light %u %s;", ds->id, hearts[i].does); if (i != 1) { SAW(want); CHECK(count(did, "light") == 1); } else NOT("light"); did[0] = 0; wait_ms(500); NOT("light"); }
        input_light_hearts(1, 12); wait_ms(110); did[0] = 0; wait_ms(1000); CHECK(count(did, "light") >= 8 && count(did, "light") <= 11); input_light_hearts(-3, 12); wait_ms(110); did[0] = 0; wait_ms(1000); CHECK(count(did, " 0 0;") == count(did, "light") && count(did, "light") >= 8);
        set("DUALSENSE_LED", "default"); step(); did[0] = 0; wait_ms(500); NOT("light"); CHECK(!input_light_hearts_wanted());
    }
    set("DUALSENSE_LED", "hearts"); fresh(); struct Device *other = add("Box", SDL_GAMEPAD_TYPE_XBOXONE, 0x45e, 1); (void)other; wait_ms(1500); NOT("light"); CHECK(!input_light_hearts_wanted());
    fresh(); ds = add("Pad", SDL_GAMEPAD_TYPE_PS4, 0x54c, 0x9cc); wait_ms(1010); CHECK(input_light_hearts_wanted()); ds->connected = 0; wait_ms(1010); CHECK(!input_light_hearts_wanted()); set("DUALSENSE_LED", "gold");

    // Steam. Its list, broken in every way, and long
    const char *mine = "0x2dc8/0x6012";
    fresh(); steam(mine); set("MOTION", "0"); take_steams_list(); CHECK(!hidden_count && !strcmp(hint_list, "-")); set("MOTION", "1"); steam("bad,,/,0x1/,5"); take_steams_list(); CHECK(!hidden_count && !hidden && !strcmp(hint_list, "-"));
    steam("invalid, 0x2dc8/0x6012, "); take_steams_list(); CHECK(hidden_count == 1 && !*hint_list); TOLD("Steam Input hides 1 controller type(s)"); struct Device *a = add("a", 3, 0x2dc8, 0x6012), *b = add("b", 3, 0x2dc8, 0x6013); CHECK(steam_hides(a->id) && !steam_hides(b->id)); a->connected = b->connected = 0;
    fresh(); static char longer[70000]; for (int i = 0; i < 2000; i++) sprintf(longer + strlen(longer), "0xabcd/0x%x,", i); strcat(longer, "1/2"); steam(longer); take_steams_list(); CHECK(hidden_count == 2001 && steam_hides_any()); a = add("a", 3, 0xabcd, 1999); b = add("b", 3, 1, 2); CHECK(steam_hides(a->id) && steam_hides(b->id)); a->connected = b->connected = 0;
    // The controller is there before Steam's virtual gamepad: its buttons, then the other's, its motion all along
    fresh(); steam("0x54c/0xce6"); take_steams_list(); ds = add("DualSense", SDL_GAMEPAD_TYPE_PS5, 0x54c, 0xce6); ds->buttons[0] = 1; wait_ms(1010); CHECK(on && g.held[PAD_SOUTH] && ds->gyro_on); identify(ds, id, sizeof id); CHECK(!strcmp(id, "DualSense (under Steam)"));
    struct Device *vp = add("DualSense", SDL_GAMEPAD_TYPE_PS5, 0x28de, 0x11ff); vp->gyro = 0; told[0] = 0; wait_ms(1010); TOLD("input: Steam Input's virtual gamepad is up: buttons move to it from \"DualSense\""); TOLD("28de:11ff Steam Input ("); CHECK(on && !g.held[PAD_SOUTH] && vp->handles == 1 && ds->handles == 1 && ds->gyro_on && !input_dualsense_connected()); NOT("restart"); NOT("forget"); SAW("feed");
    vp->gyro = 1; wait_ms(1010); CHECK(!vp->gyro_on && ds->gyro_on); identify(vp, id, sizeof id); CHECK(!strcmp(id, "DualSense (Steam Input)"));   // its motion is not raw
    told[0] = 0; ds->connected = 0; wait_ms(10); TOLD("\"DualSense\" (motion only) disconnected"); SAW("restart"); CHECK(!ds->handles && vp->gyro_on);   // better than none
    ds = add("DualSense", SDL_GAMEPAD_TYPE_PS5, 0x54c, 0xce6); wait_ms(1010); TOLD("input: motion from \"DualSense\" (054c:0ce6), the controller behind Steam Input's virtual gamepad"); CHECK(ds->gyro_on && on && !g.held[PAD_SOUTH]);
    vp->connected = 0; wait_ms(1010); CHECK(on && ds->handles == 1 && ds->gyro_on);   // back to the controller itself
    // Behind the virtual gamepad is one without sensors: it is not opened for ever, one that cannot be opened is
    fresh(); steam("0x1/0x1,0x1/0x2"); take_steams_list(); vp = add("Virtual", SDL_GAMEPAD_TYPE_XBOXONE, 0x28de, 0x11ff); vp->gyro = 0; a = add("a", 3, 1, 1); a->gyro = 0; opens = 0; wait_ms(9000); CHECK(opens == 6 && !a->handles);
    for (int i = 0; i < 7; i++) { a = add("a", 3, 1, 2); a->accel = 0; } opens = 0; wait_ms(9000); CHECK(opens == 35); fail_open = 1; b = add("b", 3, 1, 1); wait_ms(7000); fail_open = 0; wait_ms(1010); CHECK(b->handles == 1 && b->gyro_on);
    // One controller each for two games
    fresh(); steam(""); a = add("other", 3, 1, 1); assigned = "/dev/y"; wait_ms(1010); CHECK(!on && !a->handles); b = add("mine", 3, 1, 1); b->path = "/dev/y"; wait_ms(1010); CHECK(on && b->handles == 1 && !a->handles && b->gyro_on); b->connected = 0; wait_ms(1010); CHECK(!on && !a->handles); a->path = NULL; wait_ms(1010); CHECK(!on);
    fresh(); a = add("mine", 3, 1, 1); a->gyro = 0; assigned = "/dev/x"; wait_ms(1010); CHECK(on); CHECK(!strstr(told, "has no gyro")); fresh();
    putenv("TOTK_PAD_PATH=/dev/x"); start_sdl(); CHECK(assigned && !strcmp(assigned, "/dev/x")); TOLD("input: restricted to the assigned gamepad"); putenv("TOTK_PAD_PATH="); start_sdl(); CHECK(!assigned);
    // The first that can be opened
    fresh(); fail_open = 1; a = add("a", 3, 1, 1); wait_ms(1010); CHECK(!on); fail_open = 0; wait_ms(1010); CHECK(on); b = add("b", 3, 1, 1); wait_ms(1010); CHECK(!b->handles);

    // The test gamepad
    fresh(); set("TEST_PAD", "1,2"); start_sdl(); TOLD("TOTK_TEST_PAD=1,2 is not <lx>,<ly>,<rx>,<ry>"); CHECK(!attached); set("TEST_PAD", "5,-6,40000,-40000"); set("TEST_PAD_RUMBLE_MS", "40"); set("TEST_PAD_STALL", "300,2"); start_sdl(); step(); CHECK(on && g.left[0] == 5 && g.left[1] == -6 && g.right[0] == 32767 && g.right[1] == -32768); TOLD("input: test gamepad attached, sticks at 5,-6 40000,-40000"); CHECK(!strcmp(virtual_desc.name, "TotK test gamepad") && virtual_desc.nbuttons == 26 && virtual_desc.naxes == 6);
    waited = 0; virtual_desc.Rumble(NULL, 1, 1); CHECK(waited == 40000000); waited = 0; virtual_desc.Update(NULL); CHECK(!waited); now += 2000000000; virtual_desc.Update(NULL); CHECK(waited == 300000000); TOLD("test gamepad update stalls 300 ms"); virtual_desc.Update(NULL); CHECK(waited == 300000000);
    set("TEST_PAD", "");

    // The end
    fresh(); ds = add("DualSense", SDL_GAMEPAD_TYPE_PS5, 0x54c, 0xce6); wait_ms(1010); SAW("effect"); did[0] = 0; CHECK(end_count == 2); for (int i = 0; i < 2; i++) ends[i](); snprintf(want, 128, "effect %u 0c0000000000000000000000000000", ds->id); SAW(want); shake_thread(); snprintf(want, 128, "rumble %u 0 0 0;", ds->id); SAW(want); CHECK(joined == 1 && !bad_lock && !held_count); NOT("1000000140");
    fresh(); pro = add("Pro", SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO, 0x57e, 0x2009); wait_ms(1010); input_rumble_hd(hd); did[0] = 0; shake_thread(); snprintf(want, 128, "rumble %u 0 0 0;effect %u 10000001404000014040;", pro->id, pro->id); CHECK(!strcmp(did, want));
    return failed != 0;
}
'''

OFF = HOST + r'''
#include "gamepad.h"
int input_off_limits(void) { return 0; }
void plat_wait_ns(uint64_t ns) { (void)ns; }
SOURCE
int main(void) {
    set("INPUT", "none");
    if (gamepads_start() || gamepads_start() || main_fn || !strstr(told, "input: disabled (TOTK_INPUT=none)")) return 1;
    return gamepads_state() != GAMEPADS_NOT_STARTED;
}
'''

TRACE = HOST + r'''
static uint64_t seed;
static unsigned any(unsigned n) { seed = seed * 6364136223846793005ull + 1442695040888963407ull; return (unsigned)((seed >> 33) % n); }
void plat_wait_ns(uint64_t ns);
SOURCE
static int by_text(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }
static void lines(const char *mark, char *text, const char *end) {
    char *part[600]; int n = 0; for (char *t = strtok(text, end); t && n < 600; t = strtok(NULL, end)) part[n++] = t;
    qsort(part, (size_t)n, sizeof *part, by_text); for (int i = 0; i < n; i++) printf("%s%s;", mark, part[i]);
}
static struct Device *here[4]; static unsigned pass_number;
static void come(int i) {
    static const struct { const char *name, *serial; SDL_GamepadType type; uint16_t v, p; } kinds[] = {{"Virtual", NULL, SDL_GAMEPAD_TYPE_XBOXONE, 0x28de, 0x11ff}, {"DualSense", "s1", SDL_GAMEPAD_TYPE_PS5, 0x54c, 0xce6}, {"Pro", "s2", SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO, 0x57e, 0x2009}, {"Joy", "", SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT, 0x57e, 0x2006}, {"Box", "s3", SDL_GAMEPAD_TYPE_XBOXONE, 0x45e, 0xb12}};
    int k = (int)any(5); if (device_count >= DEVICES - 2) return;
    struct Device *d = here[i] = add(kinds[k].name, kinds[k].type, kinds[k].v, kinds[k].p); d->serial = kinds[k].serial; d->path = any(2) ? "/dev/x" : "/dev/y";
    d->gyro = d->accel = any(4) != 0; d->obeys = any(6) != 0; d->starts = any(4) ? 1 : (int)any(8); d->motors = any(5) != 0; d->takes_hd = any(4) != 0; d->percent = (int)any(101); d->power = (SDL_PowerState)((int)any(6) - 1);
}
// Between two passes of the gamepad's thread: what they gave, and then the world goes on
void plat_wait_ns(uint64_t ns) {
    if (ns != 2000000) return;
    char pad[128]; int percent, power;
    printf("%u ", pass_number); show(); int hd = input_rumble_hd_ready(), ready = input_dualsense_battery(&percent, &power);
    printf(" hd %d ds %d %d %d %d", hd, input_dualsense_connected(), ready, percent, power); for (int p = PAD_SOUTH; p <= PAD_NORTH; p++) printf(" %d", input_pad_label(p));
    int st = input_motion_calib_state(pad, sizeof pad); printf(" %d %s open", st, pad); for (int i = 0; i < device_count; i++) if (devices[i].handles) printf(" %d%s%s", i + 1, devices[i].gyro_on ? "g" : "", devices[i].accel_on ? "a" : "");
    putchar(' '); lines("", did, ";"); lines("log ", told, "\n"); putchar('\n'); did[0] = told[0] = 0;
    if (++pass_number == 40000) { for (int i = 0; i < end_count; i++) ends[i](); shake_thread(); printf("end "); lines("", did, ";"); printf("\nbad %d\n", sdl_locks ? bad_lock : bad_lock & 1); exit(0); }
    now += 2000000 + (any(300) ? any(200000) : any(900000000));
    for (int i = 0; i < 4; i++) {
        if (here[i] && !here[i]->connected) here[i] = NULL;
        if (!here[i]) { if (!any(1500)) come(i); continue; }
        struct Device *d = here[i];
        if (!any(4000)) d->connected = 0;
        if (!any(20)) d->buttons[any(26)] ^= 1; if (!any(5)) d->axes[any(6)] = (int16_t)(any(65536) - 32768);
        for (int k = 0; k < 3; k++) if (!any(10)) d->a[k] = (float)any(2000) / 100 - 10, d->g[k] = (float)any(1000) / 100 - 5;
        if (!any(3000)) d->gyro = d->accel = 1; if (!any(3000)) d->obeys = 1; if (!any(3000)) d->power = (SDL_PowerState)((int)any(6) - 1);
    }
    fail_open = any(200) ? fail_open : any(4) == 0;
    if (!any(3000)) set("MOTION", any(4) ? "1" : "0"); if (!any(3000)) set("GYRO_CALIBRATION", any(4) ? "1" : "0"); if (!any(2000)) set("PAD_LAYOUT", (const char *[]){"auto", "xbox", "nintendo", "western"}[any(4)]);
    if (!any(1500)) set("DUALSENSE_TRIGGERS", any(2) ? "1" : "0"); if (!any(1500)) set("DUALSENSE_LED", (const char *[]){"default", "off", "green", "Blue", "gold", "crimson", "x"}[any(7)]); if (!any(1500)) { char v[8]; snprintf(v, 8, "%d", (int)any(140) - 20); set("DUALSENSE_TRIGGER_STRENGTH", v); }
    if (!any(2000)) set("RUMBLE_TRIGGERS", any(2) ? "1" : "0"); if (!any(3000)) set("GYRO_BIAS_PAD", (const char *[]){"", "Virtual (Steam Input)", "Joy", "Joy (under Steam)", "Box"}[any(5)]);
    if (!any(500)) limits(any(2)); if (!any(3000)) input_motion_start(); if (!any(2500)) input_motion_calibrate();
    if (!any(15)) printf("  rumble %d\n", input_rumble((uint16_t)any(65536), (uint16_t)any(65536), any(100)));
    if (!any(15)) { uint8_t d[8] = {0, 1, 0x40, 0x40, 0, 1, 0x40, 0x40}; if (any(4)) for (int i = 0; i < 8; i++) d[i] = (uint8_t)any(256); printf("  hd %d\n", input_rumble_hd(d)); }
    if (any(3)) shake_thread();
}
int main(int argc, char **argv) {
    (void)argc; seed = strtoull(argv[1], NULL, 10) * 7919; for (int i = 0; i < 20; i++) any(2);
    set("MOTION", "1"); set("PAD_BACKGROUND", "auto"); set("PAD_LAYOUT", "auto"); set("GYRO_CALIBRATION", "1"); set("DUALSENSE_LED", "default"); set("DUALSENSE_TRIGGER_STRENGTH", "50");
    static const char *const lists[] = {"SDL_GAMECONTROLLER_IGNORE_DEVICES=", "SDL_GAMECONTROLLER_IGNORE_DEVICES=0x54c/0xce6,0x57e/0x2006,", "SDL_GAMECONTROLLER_IGNORE_DEVICES=junk, 0x57e/0x2009,0x57e/0x2006,0x45e/0xb12"};
    putenv((char *)lists[any(3)]); if (!any(4)) putenv("TOTK_PAD_PATH=/dev/x");
    begin(); input_motion_start(); main_fn(NULL); return 0;
}
'''

NEW_GLUE = r'''
static void begin(void) { gamepads_start(); }
static void limits(int on) { off_limits = on; }
int input_off_limits(void) { return off_limits; }
static void show(void) {
    GamepadNow g; int on = gamepad_read(&g), layout = gamepad_layout(); printf("on %d layout %d ", on, layout); for (int p = 1; p <= PAD_GUIDE; p++) putchar('0' + g.held[p]);
    printf(" %d %d %d %d %d %d", g.left[0], g.left[1], g.right[0], g.right[1], g.trigger[0], g.trigger[1]);
}
'''
OLD_GLUE = r'''
static void begin(void) { sdl_locks = 0; plat_mutex_lock(&lock); start(); plat_mutex_unlock(&lock); }
static void limits(int on) { g_menu = on; }
static void show(void) {
    plat_mutex_lock(&lock); PadState g = pad_now; int on = pad_now_on, layout = pad_layout_get(); plat_mutex_unlock(&lock); printf("on %d layout %d ", on, layout); for (int p = 1; p <= PAD_GUIDE; p++) putchar('0' + g.pd[p]);
    printf(" %d %d %d %d %d %d", g.axis[0], g.axis[1], g.axis[2], g.axis[3], g.axis[4], g.axis[5]);
}
'''


def old_source(runtime):
    text = (runtime / 'input.c').read_text(encoding='utf-8')

    def part(start, end):
        at = text.index(start)
        return text[at:text.index(end, at)]
    return ('#include <ctype.h>\n#include <math.h>\nstatic void binds_refresh(void) {}\n'
            + part('enum { STICK_MAX = 32767', '// The device the player used last')
            + part('static SDL_Gamepad *pad;', 'static int pad_now_on;') + 'static int pad_now_on;\n'
            + part('static void steam_reveal(void) {', '// The parser\'s bounded prefix')
            + part('static int test_pad_rumble_ms(void) {', 'static void stick_bits(')
            + part('static int pad_sample(PadState *s) {', '// Under lock, state 1: the open gamepad\'s inputs')
            + part('int input_pad_label(int pad_id) {', 'void input_map_snapshot(')
            + part('int input_rumble_triggers_enabled(void) {', '// The rumble worker.')
            + text[text.index('typedef struct { uint16_t low, high; uint32_t ms; int pending'):] + OLD_GLUE)


FAULTS = [
    # gamepad.c
    ('half a trigger is no button', 'PRESSED = 16384', 'PRESSED = 30000'),
    ('the look for gamepads never repeats', 'next_look = now_ms() + LOOK_AGAIN_MS;', 'next_look = ~0ull;'),
    ('the look repeats at every pass', 'next_look = now_ms() + LOOK_AGAIN_MS;', ''),
    ('the list counts without motion', '|| !cfg_bool("TOTK_MOTION")) return;', ') return;'),
    ('the list is short', 'strlen(list) / 4 + 1', '3'),
    ('a bad entry ends the list', "if (end == at || *end != '/') continue;", "if (end == at || *end != '/') break;"),
    ('half an entry counts', 'if (end != second) hidden', 'hidden'),
    ('SDL keeps the list', '    SDL_SetHintWithPriority(', '    if (0) SDL_SetHintWithPriority('),
    ('only the vendor counts', 'memcmp(&hidden[i], &kind, sizeof kind)', 'memcmp(&hidden[i], &kind, 2)'),
    ('any Valve controller is virtual', 'kind.vendor == 0x28de && kind.product == 0x11ff', 'kind.vendor == 0x54c || kind.vendor == 0x28de'),
    ('the other player\'s gamepad is taken', 'return path && !strcmp(path, assigned);', 'return 1;'),
    ('only the first is tried', 'found = try_only || current;', 'found = 1;'),
    ('hidden ones are as good', 'steam_hides(ids[i]) != hidden_ones || ', ''),
    ('hidden ones are never taken', 'open_one(0, 0) || open_one(1, 0)', 'open_one(0, 0)'),
    ('the buttons stay with the controller', 'if (!stand_in || assigned || !open_one(0, 1)) return;', 'return;'),
    ('its motion is lost', '        sensors_keep(current);\n', ''),
    ('the handle is left open', '    SDL_CloseGamepad(current);\n', ''),
    ('two buttons are swapped', 'AT(L, LEFT_SHOULDER), AT(R, RIGHT_SHOULDER)', 'AT(R, LEFT_SHOULDER), AT(L, RIGHT_SHOULDER)'),
    ('Home is lost', ', AT(GUIDE, GUIDE)', ''),
    ('A is wherever', 'labels[PAD_EAST - PAD_SOUTH] == PAD_LABEL_A', 'labels[0] == PAD_LABEL_A'),
    ('the layout stays with the controller before', '    seen.layout = 0;\n', ''),
    ('labels stay', '        memset(seen.labels, PAD_LABEL_NONE, sizeof seen.labels);\n', ''),
    ('the bias stays with nobody', '        leave_current();\n        sensors_forget();', '        leave_current();'),
    ('nobody says it is gone', '        rt_log("input: gamepad disconnected");\n', ''),
    ('left is right', 'now->left[0] = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTX);', 'now->left[0] = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHTX);'),
    ('background input is always on', 'if (input_pad_background_pick(wish, by_steam)) SDL', 'if (1) SDL'),
    ('no gamepad, nothing said', 'if (!current) rt_log("input: no gamepad', 'if (0) rt_log("input: no gamepad'),
    ('motion with every pass', 'number % 2 == 0 && sensors_wanted()', 'sensors_wanted()'),
    ('motion for nobody', 'number % 2 == 0 && sensors_wanted()', 'number % 2 == 0'),
    ('motion while it is off', 'if (moved && input_motion_enabled())', 'if (moved)'),
    ('a hanging game hums on', 'if (number % 25 == 0) rumble_tick();', ''),
    ('none is no input', 'off = input && !strcmp(input, "none");', 'off = 0;'),
    ('a layout without a gamepad', 'return gamepad_read(&now) ? gamepad_layout() : -1;', 'gamepad_read(&now); return gamepad_layout();'),
    ('the setting for the layout counts at the start only', '!seen.layout || seen.layout_version != version', '!seen.layout'),
    ('the layout is told all the time', 'if (seen.layout != before) rt_log', 'if (1) rt_log'),
    # gamepad_test.c
    ('its motors are quick', 'plat_wait_ns(slow_motors_ns);', ''),
    ('it never stalls', '    plat_wait_ns(stall_ns);\n', ''),
    ('it stalls all the time', 'next_stall = plat_now_ns() + stall_every_ns;\n    rt_log', 'rt_log'),
    ('sticks past the end', 'SDL_clamp(at[i], -32768, 32767)', 'at[i]'),
    # gamepad_motion.c
    ('a controller without sensors is asked for ever', 'known < 8 && poor[known].openings >= OPENINGS', '0'),
    ('one chance only', 'OPENINGS = 5', 'OPENINGS = 1'),
    ('one that would not open is given up', 'if (!g) continue;   //', 'if (!g) { poor[7].id = ids[i]; poor[7].openings = 9; continue; }   //'),
    ('one without sensors stays open', '        SDL_CloseGamepad(g);\n        if (known == 8)', '        if (known == 8)'),
    ('a lost one stays open', '(motion only) disconnected", SDL_GetGamepadName(behind));\n        let_go();', '(motion only) disconnected", SDL_GetGamepadName(behind));\n        behind = NULL;'),
    ('the assigned one needs no sensors', 'return played && has_motion(played) ? played : NULL;', 'return played;'),
    ('corrected motion is corrected again', '&& !(steam_hides_any() && steam_made(played))', ''),
    ('the other handle stays', '        let_go();\n        return played;', '        return played;'),
    ('half characters', 'if (end >= cap) break;', 'if (end >= cap) { fits = cap - 1; break; }'),
    ('the serial number does not count', 'if (serial && *serial) {', 'if (0) {'),
    ('another hash', '0x01000193', '0x01000195'),
    ('through Steam is the same', '" (Steam Input)"', '""'),
    ('under Steam is the same', '" (under Steam)"', '""'),
    ('any saved error will do', 'saved && !strcmp(saved, id)', 'saved != NULL'),
    ('the saved error is not used', '    motion_bias_load(motion_global());\n', ''),
    ('the error before stays', 'saved, id);\n    motion_bias_reset(motion_global());', 'saved, id);'),
    ('the menu names nobody', 'show_name(known ? SDL_GetGamepadName(g) : NULL);', 'show_name(NULL);'),
    ('failing is for ever', 'sensors.on || now_ms() < sensors.again_ms', '1'),
    ('failing is tried all the time', 'sensors.on || now_ms() < sensors.again_ms', 'sensors.on'),
    ('events pile up', '        SDL_SetEventEnabled(SDL_EVENT_GAMEPAD_SENSOR_UPDATE, false);', '        //'),
    ('the world frame stays', '        motion_restart(motion_global());', '        //'),
    ('silence is accepted', '        silent(g);\n', ''),
    ('silence is a reading', '        silent(g);\n        return 0;', '        silent(g);'),
    ('no patience', 'SILENT_MS = 1500', 'SILENT_MS = 100'),
    ('restarts without end', 'sensors.restarts >= RESTARTS || ', ''),
    ('restarts after it worked', '        sensors.done = 1;\n', ''),
    ('restarted without turning off', '    turn(g, false);\n', ''),
    ('motion off is not told', '!plat_xchg32(&wanted, 1) && !input_motion_enabled()', '0'),
    ('calibration for nobody', '!ready(g)                     ?', '0                             ?'),
    ('up is down', '{1, 1}}', '{1, -1}}'),
    ('gravity pushes', '= -axis[i].sign * acc', '= axis[i].sign * acc'),
    ('metres are G', ' / SDL_STANDARD_GRAVITY', ''),
    # gamepad_rumble.c
    ('a pair is told as one', 'default: break;   // of a pair', 'default: hd = 1; break;   // of a pair'),
    ('HD through Steam', 'if (has && !steam_made(g)) switch', 'if (has) switch'),
    ('a wish outlives its controller', '        latest.what = NOTHING;   //', '        //'),
    ('triggers without being asked', 'if (cfg_bool("TOTK_RUMBLE_TRIGGERS")) SDL', 'if (1) SDL'),
    ('no triggers', 'if (cfg_bool("TOTK_RUMBLE_TRIGGERS")) SDL', 'if (0) SDL'),
    ('refused HD is tried on', 'plat_xchg32(&hd_kind, 0)', '1'),
    ('a wish is told twice', '        latest.what = NOTHING;\n        plat_mutex_unlock(&lock);\n        if', '        plat_mutex_unlock(&lock);\n        if'),
    ('actuators shake on after the game', 'if (input_rumble_hd_ready()) pass_on(&rest);', ''),
    ('a late loud report is told', '&& latest.what != MOTORS)', '&& latest.what == NOTHING)'),
    ('silence takes the place of the motors', ' && latest.what != MOTORS)', ')'),
    ('a slow controller holds the lock', '    plat_mutex_unlock(&gamepads_lock);\n    if (!g) return;\n    if (w->what', '    if (!g) { plat_mutex_unlock(&gamepads_lock); return; }\n    if (w->what'),
    ('it shakes on after the game', '    pass_on(&(Wish){.what = MOTORS});\n', ''),
    ('actuators hum on', 'if (hd_until && plat_now_ns() > hd_until ', 'if (0 '),
    ('actuators are told too often', 'if (w.what == ACTUATORS) free_at = plat_now_ns() + HD_APART_NS;', ''),
    ('actuators are told a little too often', '#define HD_APART_NS 30000000ull', '#define HD_APART_NS 20000000ull'),
    ('the first of what came meanwhile is told', '        for (uint64_t now; !ending && (now = plat_now_ns()) < free_at;) plat_cond_wait_ns(&news, &lock, free_at - now);\n        int last = ending;\n        Wish w = latest;', '        Wish w = latest;\n        for (uint64_t now; !ending && (now = plat_now_ns()) < free_at;) plat_cond_wait_ns(&news, &lock, free_at - now);\n        int last = ending;'),
    ('silence is renewed', 'memcmp(data, rest.hd, sizeof rest.hd) ?', '1 ?'),
    ('the handle is never given back', '    SDL_CloseGamepad(g);\n}\n\nstatic void pass_all_on', '}\n\nstatic void pass_all_on'),
    # gamepad_dualsense.c
    ('every gamepad is a DualSense', 'type == SDL_GAMEPAD_TYPE_PS5 ? g', 'g ? g'),
    ('triggers are stiff in the menu', 'input_off_limits() ? 0 : strength', 'strength'),
    ('triggers stay stiff after the game', 'applied_strength > 0) send_triggers', '0) send_triggers'),
    ('a new one is not told', '    applied_strength = 0;\n    applied_led = DS_LED_DEFAULT;', ''),
    ('settings count at the start only', '!known || version != cfg_version()', '!known'),
    ('strength without end', 'SDL_clamp(cfg_int("TOTK_DUALSENSE_TRIGGER_STRENGTH"), 0, 100)', 'cfg_int("TOTK_DUALSENSE_TRIGGER_STRENGTH") * 1'),
    ('the battery is read once', 'if (now >= next_battery_ns)', 'if (!next_battery_ns)'),
    ('the battery is read at every pass', 'next_battery_ns = now + 2000000000;', ''),
    ('a full battery is unknown', 'case SDL_POWERSTATE_CHARGED: state = PAD_POWER_CHARGED; break;', ''),
    ('the light blinks', '    applied_led = led;\n', ''),
    ('only a DualSense has a light', 'g_current || type == SDL_GAMEPAD_TYPE_PS4', 'g_current'),
    ('every gamepad has a light', 'g_current || type == SDL_GAMEPAD_TYPE_PS4', 'g_current || type'),
    ('the hearts are shown once', '(led != DS_LED_HEARTS || now < next_hearts_ns)', '1'),
    ('the same hearts are told again', 'if (!changed && !memcmp(rgb, applied_color, sizeof rgb)) return;', ''),
    ('more hearts than the most are another color', 'SDL_min((hearts >> 16) * 100 / most, 100)', '(hearts >> 16) * 100 / most'),
    ('few hearts do not breathe', 'if (part > 25) return;', 'return;'),
    ('the hearts are always asked for', 'plat_xchg32(&hearts_wanted, led == DS_LED_HEARTS);', 'plat_xchg32(&hearts_wanted, 1);'),
    ('the hearts are asked for after the controller has gone', '    plat_xchg32(&hearts_wanted, 0);\n', ''),
]
# What the checks cannot tell from the right code: a strength below 0 loosens the triggers just the same


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--cc', default=os.environ.get('CC', 'clang'))
    parser.add_argument('--against', type=Path)
    args = parser.parse_args()
    env = {k: v for k, v in os.environ.items() if k not in ('TOTK_PAD_PATH', 'SDL_GAMECONTROLLER_IGNORE_DEVICES', 'SteamGameId', 'SteamOverlayGameId')}
    with tempfile.TemporaryDirectory(prefix='totk-gamepad-', ignore_cleanup_errors=True) as temp:
        folder = Path(temp)
        (folder / 'SDL3').mkdir()
        (folder / 'SDL3/SDL.h').write_text(SDL)
        texts = {name: (RUNTIME / name).read_text(encoding='utf-8') for name in FILES}

        def build(name, body, code):
            place = folder / name
            place.mkdir()
            (place / 'main.c').write_text(body.replace('SOURCE\n', code + '\n'), encoding='utf-8')
            exe = place / 'main.exe'
            done = subprocess.run([args.cc, '-std=gnu11', '-O1', '-Wall', '-Wextra', '-Wno-unused', '-Wno-ignored-attributes', '-Wno-misleading-indentation', '-Wno-missing-field-initializers',
                                   '-D_GNU_SOURCE', '-D_CRT_SECURE_NO_WARNINGS', '-D_CRT_NONSTDC_NO_DEPRECATE', '-Dstrcasecmp=_stricmp' if os.name == 'nt' else '-DNO', '-I', str(folder), '-I', str(RUNTIME), str(place / 'main.c'), '-o', str(exe)],
                                  capture_output=True, text=True)
            if done.returncode:
                raise SystemExit(f'{name} does not compile:\n{done.stderr[:3000]}')
            return exe

        def together(parts):
            """The files as one text. Their own names that clash get the file's name in front."""
            out = []
            for name in FILES:
                text, tag = parts[name], name[:-2].replace('gamepad', 'gp')
                for word in ('now_ms', 'connected', 'lock', 'state', 'wanted', 'stop'):
                    if name != 'gamepad.c' and (f'static uint64_t {word}(' in text or f'static int32_t {word}' in text or f'static PlatMutex {word} ' in text or f'static void {word}(' in text):
                        text = f'#define {word} {tag}_{word}\n{text}\n#undef {word}\n' if word != 'wanted' else text
                out.append(text)
            return '\n'.join(out)

        with ThreadPoolExecutor(6) as pool:
            if args.against:
                exes = list(pool.map(lambda a: build(*a), [('old', TRACE, old_source(args.against)), ('new', TRACE, together(texts) + NEW_GLUE)]))
                seeds = range(1, 13)
                outs = list(pool.map(lambda job: subprocess.run([str(job[0]), str(job[1])], check=True, capture_output=True, text=True, timeout=200, env=env).stdout,
                                     [(exe, seed) for seed in seeds for exe in exes]))
                for seed in seeds:
                    a, b = (outs[2 * seed - 2 + i].splitlines() for i in (0, 1))
                    differ = [n for n in range(min(len(a), len(b))) if a[n] != b[n]]
                    print(f'  play {seed}: {len(a)} and {len(b)} lines, {len(differ)} differ')
                    for n in differ[:2]:
                        print(f'    old {a[n][:500]}\n    new {b[n][:500]}')
                return
            source = together(texts)
            for name, body in (('checks', CHECKS), ('off', OFF)):
                done = subprocess.run([str(build(name, body, source))], capture_output=True, text=True, timeout=60, env=env)
                if done.returncode:
                    raise SystemExit(done.stdout[:6000] + f'{name}: stopped with {done.returncode}')

            def noticed(number):
                what, right, wrong = FAULTS[number]
                if source.count(right) != 1:
                    return f'fault "{what}": its text is in the source {source.count(right)} times'
                code = source.replace(right, wrong)
                exes = [build(f'fault{number}', CHECKS, code)] + ([build(f'off{number}', OFF, code)] if what == 'none is no input' else [])
                try:
                    return None if any(subprocess.run([str(exe)], capture_output=True, timeout=10, env=env).returncode for exe in exes) else f'fault not noticed: {what}'
                except subprocess.TimeoutExpired:
                    return None
            missed = [m for m in pool.map(noticed, range(len(FAULTS))) if m]
        if missed:
            raise SystemExit('\n'.join(missed))
        print(f'gamepads: checks passed, {len(FAULTS)} planted faults noticed')


if __name__ == '__main__':
    main()
