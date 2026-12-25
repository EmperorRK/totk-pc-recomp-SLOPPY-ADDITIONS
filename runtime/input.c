// Host input for nn::hid (runtime/ov_input.c): an SDL3 gamepad (no SDL window needed), the keyboard and the mouse,
// merged into Switch npad button bits and stick axes. Button order follows libnx HidNpadButton (ISC). The key and pad
// bindings are the tables in input_map.c (totk.ini overrides them). The keyboard and the mouse come from the window
// system's back end (input_wsys.h: input_win.c with Win32, input_sdl.c with SDL), which also owns the cursor capture.
// Keys and their map: docs/controls.md.
// The gamepad also rumbles (input_rumble) and, when it has a gyro and an accelerometer, feeds the six-axis sensor from a
// thread of its own (input_motion_start).
//
// Every SDL gamepad call runs on the gamepad thread (pad_main) or under sdl_lock, never on a thread that waits for it:
// SDL_UpdateGamepads runs SDL's device detection, and a controller that connects or drops makes it open the device and
// talk to it (a Switch Pro Controller's handshake, HID enumeration) for hundreds of milliseconds, under SDL's joystick
// lock, which every other SDL gamepad call takes too. The game polls nn::hid on its own threads every frame, so it
// reads the state the gamepad thread last published (pad_now) under `lock`, which nothing holds across an SDL call. The
// rumble writes run on their own thread (rumble_main).
#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <SDL3/SDL.h>

#include "bench_flight.h"
#include "cfg.h"
#include "coop_core.h"
#include "coop_chat.h"
#include "descend.h"
#include "host.h"
#include "input.h"
#include "armor_sets.h"
#include "inv_cam.h"
#include "ui_layout.h"
#include "first_person.h"
#include "ragdoll.h"
#include "teleport.h"
#include "true_pause.h"
#include "anim_player.h"
#include "input_map.h"
#include "freecam_press.h"
#include "map_chests.h"
#include "input_wsys.h"
#include "nvn_api.h"
#include "ui/menu.h"
#include "vk.h"
#include "vk_itemtype.h"
#include "vk_matlayer.h"
#include "platform/platform.h"
#include "gameplay_tweaks.h"
#include "problem_report.h"
#include "screenshot.h"
#include "actor_tools.h"
#include "player_cheats.h"
#include "spawner.h"
#include "ui_text.h"
#include "zgw_play.h"
#include "zgw_wheel.h"

enum { STICK_MAX = 32767, STICK_DIR = 16384, TRIGGER_ON = 16384, RESCAN_MS = 1000 };

static PlatMutex lock = PLAT_MUTEX_INIT;
// The gamepad's SDL objects and every SDL gamepad call (pad, motion_extra, pad_hidden, next_scan, next_motion_scan,
// sensor_pad, sensor_ok, pad_rumble). Taken before `lock`, never while holding it: a thread that holds `lock` never waits
// for SDL.
static PlatMutex sdl_lock = PLAT_MUTEX_INIT;
// 0 not started, 3 SDL starting on the gamepad thread (keyboard only until it is up), 1 running, 2 keyboard only (SDL
// failed), -1 disabled. Written under `lock` (and sdl_lock from 3 on).
static int state;
static volatile int32_t g_block, g_menu;   // text entry / host menu: 0 off, 1 open, 2 waiting for release
// The device the player used last (input_kbm_last): 1 keyboard and mouse, 0 the gamepad. A pad counts once a button is
// down or a stick is past half way (a drifting stick never switches), the mouse once it moved MOUSE_USED raw counts
// within one poll (a slow deliberate move does; a desk bump does not), the keyboard with any key or mouse button.
enum { PAD_USED = 16384, MOUSE_USED = 6 };
static volatile int32_t g_kbm_last = 1;
static int pad_only;
static int gamepad_only(void) { return __atomic_load_n(&pad_only, __ATOMIC_RELAXED); }
int input_kbm_last(void) { return __atomic_load_n(&g_kbm_last, __ATOMIC_RELAXED); }
enum { MCAM_ON, MCAM_OFF, MCAM_AUTO };   // TOTK_MOUSE_CAMERA (mouse_camera_mode)
static int mouse_camera_mode(void);
static volatile int32_t g_auto_free;   // mouse_camera = auto and the gamepad was used last: the cursor is free
int input_gameplay_active(void) { return !gamepad_only() && !g_menu && !g_block && ikb_foreground() && ikb_captured(); }
static SDL_Gamepad *pad;
static uint64_t next_scan;
static volatile int32_t rumble_ready;   // the open gamepad has rumble motors (what input_rumble returns)
static void rumble_cancel(void);
static int pad_rumble;               // the open gamepad has rumble motors
static int pad_dualsense;            // the open gamepad is a PS5 DualSense (not Steam Input's virtual pad)
static volatile int32_t pad_hd;      // the open gamepad takes Switch HD rumble packets: 1 a Pro Controller, 2 a single
                                     // Joy-Con, 0 neither or it refused one (input_rumble_hd_ready); any thread
static volatile int32_t ds_connected;          // pad_dualsense for any thread (input_dualsense_connected)
static volatile int32_t ds_bat_pct = -1;       // last polled DualSense battery % (-1 unknown)
static volatile int32_t ds_bat_state;          // last polled DualSense PAD_POWER_* state
static int ds_applied_strength = -1;           // -1 untouched, 0 cleared, 1..100 active trigger resistance
static int ds_applied_led = -1;                // -1 untouched, or DS_LED_* last sent to this pad
static uint64_t ds_next_bat_ns;                // next SDL_GetGamepadPowerInfo poll time
static int ds_exit_registered;
static void dualsense_reset_state(void);
static volatile int32_t pad_labels[4];  // ... and the labels of its south, east, west, north buttons (PAD_LABEL_*), any thread
static int pad_east_a;               // ... and labels its east face button A (Nintendo layout under TOTK_PAD_LAYOUT=auto)
static int pad_layout = -1;          // PAD_LAYOUT_* in effect for the open gamepad, -1 to pick again; live (cfg_version)
static unsigned pad_layout_seen;
static volatile int32_t pad_layout_shown = -1;   // pad_layout for the menu (any thread), -1 without a gamepad
// Steam Input: a game Steam starts gets SDL_GAMECONTROLLER_IGNORE_DEVICES, the vendor/product pairs of the controllers
// Steam reads itself, and sees Steam's virtual gamepad in their place. That pad has no motion sensors, so a Steam
// Controller, a Steam Deck or a DualSense under Steam Input gives no gyro. steam_reveal keeps the list here and clears
// the hint: the buttons and sticks still come from the virtual pad (scan_pads skips the listed devices, so Steam's
// remapping holds and nothing is read twice), and only the sensors come from the real controller (motion_source).
static uint16_t (*steam_hidden)[2];   // vendor, product
static int steam_hidden_n;
static SDL_Gamepad *motion_extra;    // the hidden controller opened for its sensors only, NULL none
static int pad_hidden;               // the open gamepad is a controller Steam hid (scan_pads' fallback)
static uint64_t next_motion_scan;
static SDL_JoystickID sensor_pad;    // the gamepad whose sensors the motion thread set up, 0 none
static int sensor_ok;                // ... and it has both sensors, enabled
static uint64_t sensor_on_ms;        // ... when they were last turned on (sensors_stalled)
static int sensor_kicks;             // ... how often sensors_stalled turned them off and on again
static int motion_want;              // the game started the six-axis sensor (or the menu calibrates): the gamepad thread
                                     // reads the sensors; under lock
static char calib_pad_name[128];     // the controller the bias belongs to; empty when there is none

// SDL buttons of the gamepad inputs (input_map.h PAD_*), by position; PAD_ZL and PAD_ZR are the triggers (axes).
static const SDL_GamepadButton pad_sdl[PAD_COUNT] = {
    [PAD_SOUTH] = SDL_GAMEPAD_BUTTON_SOUTH, [PAD_EAST] = SDL_GAMEPAD_BUTTON_EAST, [PAD_WEST] = SDL_GAMEPAD_BUTTON_WEST,
    [PAD_NORTH] = SDL_GAMEPAD_BUTTON_NORTH, [PAD_LSTICK] = SDL_GAMEPAD_BUTTON_LEFT_STICK,
    [PAD_RSTICK] = SDL_GAMEPAD_BUTTON_RIGHT_STICK, [PAD_L] = SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,
    [PAD_R] = SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, [PAD_START] = SDL_GAMEPAD_BUTTON_START, [PAD_BACK] = SDL_GAMEPAD_BUTTON_BACK,
    [PAD_DPAD_LEFT] = SDL_GAMEPAD_BUTTON_DPAD_LEFT, [PAD_DPAD_UP] = SDL_GAMEPAD_BUTTON_DPAD_UP,
    [PAD_DPAD_RIGHT] = SDL_GAMEPAD_BUTTON_DPAD_RIGHT, [PAD_DPAD_DOWN] = SDL_GAMEPAD_BUTTON_DPAD_DOWN,
    [PAD_LPADDLE1] = SDL_GAMEPAD_BUTTON_LEFT_PADDLE1, [PAD_RPADDLE1] = SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1,
    [PAD_LPADDLE2] = SDL_GAMEPAD_BUTTON_LEFT_PADDLE2, [PAD_RPADDLE2] = SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2,
    [PAD_TOUCHPAD] = SDL_GAMEPAD_BUTTON_TOUCHPAD, [PAD_CAPTURE] = SDL_GAMEPAD_BUTTON_MISC1,
};

// The open gamepad as the gamepad thread last read it (pad_sample): inputs by position (pd[PAD_*] != 0 held),
// [PAD_GUIDE] the Home / Guide button (no Switch button), and every axis. Under lock.
#define PAD_GUIDE PAD_COUNT
typedef struct { uint8_t pd[PAD_COUNT + 1]; int16_t axis[SDL_GAMEPAD_AXIS_COUNT]; } PadState;
static PadState pad_now;
static int pad_now_on;               // a gamepad is open and connected; under lock

// TOTK_INPUT_SCRIPT=<file>: lines "<frame> <button> [hold]", "<frame> LSTICK|RSTICK <x> <y> [hold]", "<frame> MOUSE
// <dx> <dy>" or "<frame> WHEEL <notches>" (+ away from the player), ORed into the real input. Two lines place things
// by world coordinates, for a test that needs one exact view: "<frame> TELEPORT <x> <y> <z>" puts Link there and
// "<frame> CAMERA <x> <y> <z> <tx> <ty> <tz>" puts the free camera at x y z looking at tx ty tz, switching it on
// (freecam.c freecam_teleport, freecam_place).
// <frame> and its hold are 60 Hz ticks of game time since the first present (frame_step_ticks: presents at 60 fps), so
// the title menus get the presses at the same game time at any frame limit. A line "@<ms> ..." is timed instead: <ms>
// and its hold are milliseconds of the world clock (frame_step_world_us, game time since the loaded save's first
// frame), so it lands at the same game time at any frame rate and load length. A timed event shorter than a frame is
// applied once. In a script with timed lines (a recording) the untimed ones belong before the world clock: they stop
// when it starts, as the load ends at another tick in each run.
// at, hold: ticks, or microseconds of the world clock when timed.
// stick: 0 a button, 1 and 2 the sticks, 3 MOUSE, 4 WHEEL, 5 and 6 QUICKSAVE and QUICKLOAD, 7 TELEPORT, 8 CAMERA, 9 SPAWN and ACTOR,
// 10 PAUSE, 11 GOTO (east, north, height), 12 PATH, 13 ANIM, 14 CHEAT, 15 FLIGHT, 16 SET, 17 GLOSS (x: the type of item, y: percent), 18 GLOSSPICK
// (v: the position, then the camera's target).
typedef struct { uint64_t at, hold; int bit, stick, timed; int32_t x, y; int logged; double v[6]; char text[400]; } ScriptEv;
static const struct { const char *name; int bit; } script_buttons[] = {
    {"A", B_A}, {"B", B_B}, {"X", B_X}, {"Y", B_Y}, {"LCLICK", B_STICK_L}, {"RCLICK", B_STICK_R}, {"L", B_L}, {"R", B_R},
    {"ZL", B_ZL}, {"ZR", B_ZR}, {"PLUS", B_PLUS}, {"MINUS", B_MINUS}, {"LEFT", B_LEFT}, {"UP", B_UP}, {"RIGHT", B_RIGHT}, {"DOWN", B_DOWN},
};
static ScriptEv *script_ev;
static int script_n, script_state;   // 0 not loaded, 1 loaded
static int script_mixed;             // the script has timed lines: its untimed ones end where the world clock starts
static int32_t script_mouse[2];      // one-shot raw counts, consumed by the camera hook; under lock
static int32_t script_wheel;         // one-shot wheel notches, taken with the real ones (wheel_stick); under lock

static void script_load(void) {
    script_state = 1;
    const char *path = cfg_get("TOTK_INPUT_SCRIPT");
    if (!path || !*path) return;
    FILE *f = fopen(path, "r");
    if (!f) { rt_log("input: cannot open TOTK_INPUT_SCRIPT %s", path); return; }
    char line[256];
    int cap = 0, ln = 0;
    while (fgets(line, sizeof line, f)) {
        ln++;
        // Editors may save the script as UTF-8 with a BOM; it is not part of the first event's time.
        if (ln == 1 && !strncmp(line, "\xef\xbb\xbf", 3)) memmove(line, line + 3, strlen(line + 3) + 1);
        char *h = strchr(line, '#');
        if (h) *h = 0;
        char name[32];
        double at;
        int off = 0, timed = line[0] == '@';
        if (sscanf(line + timed, "%lf %31s%n", &at, name, &off) < 2 || at < 0) continue;
        off += timed;
        double unit = timed ? 1000.0 : 1.0;   // ms to us, or presents
        ScriptEv e = {.at = (uint64_t)(at * unit + 0.5), .hold = timed ? 66667 : 4, .bit = -1, .timed = timed};
        long a, b;
        double c;
        // SPAWN <actor> [key=value...]: the actor spawner (spawner.c spawner_command); ACTOR <verb> <name> [x y z]: the
        // actor watcher's tools on the nearest such actor (actor_tools.c actor_tools_command)
        if (!strcmp(name, "SPAWN") || !strcmp(name, "ACTOR")) {
            const char *rest = line + off;
            while (*rest == ' ' || *rest == '\t') rest++;
            if (!*rest || *rest == '\n' || *rest == '\r') { rt_log("input: script line %d: %s needs an actor", ln, name); continue; }
            e.stick = 9, e.hold = 1;
            snprintf(e.text, sizeof e.text, "%s %s", name, rest);
            e.text[strcspn(e.text, "\r\n")] = 0;
        } else if (!strcmp(name, "GOTO")) {   // east north height, as the Teleport page (teleport.c)
            if (sscanf(line + off, "%lf %lf %lf", &e.v[0], &e.v[1], &e.v[2]) != 3) { rt_log("input: script line %d: GOTO needs east north height", ln); continue; }
            e.stick = 11, e.hold = 1;
            snprintf(e.text, sizeof e.text, "%s %.1f %.1f %.1f", name, e.v[0], e.v[1], e.v[2]);
        } else if (!strcmp(name, "PATH")) {   // a step on the camera path or the actors' (freecam_seq.inc freecam_path_command)
            e.stick = 12, e.hold = 1;
            snprintf(e.text, sizeof e.text, "PATH %s", line + off + strspn(line + off, " \t"));
            e.text[strcspn(e.text, "\r\n")] = 0;
        } else if (!strcmp(name, "PAUSE")) {   // as a press of the pause key (true_pause.c)
            e.stick = 10, e.hold = 1;
            snprintf(e.text, sizeof e.text, "%s", name);
        } else if (!strcmp(name, "ANIM")) {   // ANIM play|face <name>, stop, pause, ...: the animation player (anim_player.c)
            const char *rest = line + off;
            while (*rest == ' ' || *rest == '\t') rest++;
            e.stick = 13, e.hold = 1;
            snprintf(e.text, sizeof e.text, "ANIM %s", rest);
            e.text[strcspn(e.text, "\r\n")] = 0;
        } else if (!strcmp(name, "CHEAT")) {   // CHEAT heal | kill | enemies | life <n> ...: player_cheats_command
            e.stick = 14, e.hold = 1;
            snprintf(e.text, sizeof e.text, "CHEAT%s", line + off);
            e.text[strcspn(e.text, "\r\n")] = 0;
        } else if (!strcmp(name, "FLIGHT")) {   // the benchmark flight's start or stop (bench_flight.c)
            e.stick = 15, e.hold = 1;
            snprintf(e.text, sizeof e.text, "%s", name);
        } else if (!strcmp(name, "SET")) {   // SET key=value or SET <setting> <value>: a live setting
            char key[64], value[96];
            if (sscanf(line + off, " %63[^= \t]=%95s", key, value) != 2 &&
                sscanf(line + off, " %63s %95s", key, value) != 2) {
                rt_log("input: script line %d: SET needs key=value or <setting> <value>", ln);
                continue;
            }
            for (char *k = key; *k; k++) *k = (char)toupper((unsigned char)*k);
            e.stick = 16, e.hold = 1;
            snprintf(e.text, sizeof e.text, "SET %s=%s", strncmp(key, "TOTK_", 5) ? key : key + 5, value);
        } else if (!strcmp(name, "GLOSS")) {   // GLOSS <type> <percent>: the Materials page's gloss of a type of item
            char type[32];
            if (sscanf(line + off, " %31s %ld", type, &a) != 2 || (e.x = vk_itemtype_key_of(type)) < 0) {
                rt_log("input: script line %d: GLOSS needs <type> <percent>", ln);
                continue;
            }
            e.stick = 17, e.hold = 1, e.y = (int32_t)a;
            snprintf(e.text, sizeof e.text, "GLOSS %s %d", type, e.y);
        } else if (!strcmp(name, "GLOSSPICK")) {   // the gloss key: the surface in the middle of the picture
            e.stick = 18, e.hold = 1;
            snprintf(e.text, sizeof e.text, "GLOSSPICK");
        } else if (!strcmp(name, "QUICKSAVE") || !strcmp(name, "QUICKLOAD")) {
            e.stick = name[5] == 'S' ? 5 : 6, e.hold = 1;   // once, as quicksave's keys
            snprintf(e.text, sizeof e.text, "%s", name);
        } else if (!strcmp(name, "TELEPORT") || !strcmp(name, "CAMERA")) {
            int want = name[0] == 'T' ? 3 : 6;
            if (sscanf(line + off, "%lf %lf %lf %lf %lf %lf", &e.v[0], &e.v[1], &e.v[2], &e.v[3], &e.v[4], &e.v[5]) != want) {
                rt_log("input: script line %d: %s needs %s", ln, name, want == 3 ? "x y z" : "x y z and the target's x y z");
                continue;
            }
            e.stick = want == 3 ? 7 : 8, e.hold = 1;   // once
            if (want == 3) snprintf(e.text, sizeof e.text, "%s %.1f %.1f %.1f", name, e.v[0], e.v[1], e.v[2]);
            else snprintf(e.text, sizeof e.text, "%s %.1f %.1f %.1f to %.1f %.1f %.1f", name, e.v[0], e.v[1], e.v[2], e.v[3], e.v[4], e.v[5]);
        } else if (!strcmp(name, "WHEEL")) {
            if (sscanf(line + off, "%ld", &a) != 1) { rt_log("input: script line %d: WHEEL needs notches", ln); continue; }
            e.stick = 4, e.x = (int32_t)a, e.hold = 1;   // one turn, never held
            snprintf(e.text, sizeof e.text, "WHEEL %d", e.x);
        } else if (!strcmp(name, "MOUSE") || !strcmp(name, "LSTICK") || !strcmp(name, "RSTICK")) {
            int n = sscanf(line + off, "%ld %ld %lf", &a, &b, &c);
            if (n < 2) { rt_log("input: script line %d: %s needs x y [hold]", ln, name); continue; }
            e.stick = name[0] == 'M' ? 3 : name[0] == 'L' ? 1 : 2; e.x = (int32_t)a; e.y = (int32_t)b;
            if (e.stick == 3) e.hold = 1;   // a displacement, never a held speed
            if (n >= 3 && c > 0) e.hold = (uint64_t)(c * unit + 0.5);
            snprintf(e.text, sizeof e.text, "%s %d %d", name, e.x, e.y);
        } else {
            for (size_t i = 0; i < sizeof script_buttons / sizeof *script_buttons; i++)
                if (!strcmp(name, script_buttons[i].name)) e.bit = script_buttons[i].bit;
            if (e.bit < 0) { rt_log("input: script line %d: unknown button %s", ln, name); continue; }
            if (sscanf(line + off, "%lf", &c) == 1 && c > 0) e.hold = (uint64_t)(c * unit + 0.5);
            snprintf(e.text, sizeof e.text, "%s", name);
        }
        if (script_n == cap) {
            cap = cap ? cap * 2 : 32;
            script_ev = realloc(script_ev, (size_t)cap * sizeof *script_ev);
            if (!script_ev) { script_n = 0; fclose(f); return; }
        }
        script_ev[script_n++] = e;
        script_mixed |= timed;
    }
    fclose(f);
    rt_log("input: script %s, %d events", path, script_n);
}

// Under lock: the Switch buttons the input script pressed in the last poll, apart from the keys' and the gamepad's, so
// a gamepad combo can count a scripted press as the gamepad's without counting the keys bound to the same buttons
static uint64_t script_seen;

static void script_apply(uint64_t *b, int32_t sl[2], int32_t sr[2]) {
    if (!script_state) script_load();
    if (!script_n) return;
    uint64_t fr = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED), tick = frame_step_ticks();
    int64_t w = frame_step_world_us();
    for (int i = 0; i < script_n; i++) {
        ScriptEv *e = &script_ev[i];
        if (e->timed ? w < 0 : script_mixed && w >= 0) continue;
        uint64_t now = e->timed ? (uint64_t)w : tick;
        // A one-shot (MOUSE, WHEEL) goes in at the first poll at or after its time: a poll that skips a tick (the
        // game below 60 fps) would otherwise lose it
        if (e->stick >= 3 ? e->logged || now < e->at
                          : now < e->at || (now >= e->at + e->hold && (e->logged || !e->timed))) continue;
        if (!e->logged) {
            e->logged = 1;
            if (e->timed) rt_log("input: script frame %llu at %.1f ms: %s", (unsigned long long)fr, w / 1000.0, e->text);
            else rt_log("input: script frame %llu tick %llu: %s", (unsigned long long)fr, (unsigned long long)tick, e->text);
        }
        if (e->stick == 7) freecam_teleport(e->v);
        else if (e->stick == 8) freecam_place(e->v, e->v + 3);
        else if (e->stick == 13) anim_command(e->text + 5);
        else if (e->stick == 15) bench_flight_toggle();
        else if (e->stick == 16) {
            char key[80];
            const char *eq = strchr(e->text, '=');
            snprintf(key, sizeof key, "TOTK_%.*s", (int)(eq - e->text - 4), e->text + 4);
            cfg_set(key, eq + 1);
        } else if (e->stick == 17) vk_matlayer_type_set(e->x, (float)e->y / 100.0f);
        else if (e->stick == 18) vk_itempick_hotkey();
        else if (e->stick == 9) {
            int ok = e->text[0] == 'A' ? actor_tools_command(e->text + 6) : spawner_command(e->text + 6);
            if (!ok) rt_log("input: script: refused %s", e->text);
        } else if (e->stick == 14) {
            if (!player_cheats_command(e->text + 5)) rt_log("input: script: unknown %s", e->text);
        } else if (e->stick == 10) true_pause_toggle();
        else if (e->stick == 12) freecam_path_command(e->text + 5);
        else if (e->stick == 11) teleport_to((float[3]){(float)e->v[0], (float)e->v[1], (float)e->v[2]});
        else if (e->stick >= 5) quicksave_request(e->stick == 6);
        else if (e->stick == 4) script_wheel += e->x;
        else if (e->stick == 3) {
            int64_t x = (int64_t)script_mouse[0] + e->x, y = (int64_t)script_mouse[1] + e->y;
            script_mouse[0] = (int32_t)(x < INT32_MIN ? INT32_MIN : x > INT32_MAX ? INT32_MAX : x);
            script_mouse[1] = (int32_t)(y < INT32_MIN ? INT32_MIN : y > INT32_MAX ? INT32_MAX : y);
        } else if (e->stick) { int32_t *s = e->stick == 1 ? sl : sr; s[0] = e->x; s[1] = e->y; }
        else *b |= 1ull << e->bit;
    }
}

// TOTK_INPUT_RECORD=<file>: writes the merged input as TOTK_INPUT_SCRIPT lines, one per button press and per stick
// segment, so a played session replays as a script. A stick segment ends when an axis moves by more than REC_STICK_STEP.
// An event that begins on the world clock is written timed ("@<ms>", hold in ms), one before it in ticks
// (frame_step_ticks). When the world clock starts, held buttons and sticks are cut there and go on as timed events.
enum { REC_STICK_STEP = 2048 };
static FILE *rec;
static int rec_state;                // 0 not opened, 1 recording, -1 off
static uint64_t rec_down[16];        // tick + 1 at which each button went down, 0 while up
static int64_t rec_down_w[16];       // the world clock then, -1 before it started
static uint64_t rec_stick_from[2];   // tick + 1 at which the current non-zero stick segment began
static int64_t rec_stick_w[2];
static int32_t rec_stick[2][2];
static int64_t rec_last_w = -1;      // the world clock at the previous apply

// "<tick> <what> <hold>" or "@<ms> <what> <hold ms>": from tick from and world clock from_w to now.
static void rec_line(uint64_t from, int64_t from_w, uint64_t fr, int64_t w, const char *what) {
    if (from_w >= 0 && w >= from_w)
        fprintf(rec, "@%.1f %s %.1f\n", from_w / 1000.0, what, (w > from_w ? w - from_w : 1000) / 1000.0);
    else
        fprintf(rec, "%llu %s %llu\n", (unsigned long long)from, what, (unsigned long long)(fr > from ? fr - from : 1));
}

static void rec_close_stick(int s, uint64_t fr, int64_t w) {
    if (!rec_stick_from[s]) return;
    char what[48];
    snprintf(what, sizeof what, "%s %d %d", s ? "RSTICK" : "LSTICK", rec_stick[s][0], rec_stick[s][1]);
    rec_line(rec_stick_from[s] - 1, rec_stick_w[s], fr, w, what);
    rec_stick_from[s] = 0;
}

static void rec_flush_all(void) {
    if (rec_state != 1) return;
    uint64_t fr = frame_step_ticks() + 1;
    int64_t w = frame_step_world_us();
    for (int i = 0; i < 16; i++)
        if (rec_down[i]) { rec_line(rec_down[i] - 1, rec_down_w[i], fr, w, script_buttons[i].name); rec_down[i] = 0; }
    rec_close_stick(0, fr, w);
    rec_close_stick(1, fr, w);
    fflush(rec);
}

// Normal shutdown uses plat_exit, which bypasses atexit. Close under the poll lock so late input cannot add tails.
void input_record_save(void) {
    plat_mutex_lock(&lock);
    rec_flush_all();
    if (rec) fclose(rec), rec = NULL;
    rec_state = -1;
    plat_mutex_unlock(&lock);
}

static void rec_apply(uint64_t b, const int32_t sl[2], const int32_t sr[2]) {
    if (!rec_state) {
        const char *path = cfg_get("TOTK_INPUT_RECORD");   // no default: not recording when unset
        rec = path && *path ? fopen(path, "w") : NULL;
        rec_state = rec ? 1 : -1;
        if (path && *path && !rec) rt_log("input: cannot open TOTK_INPUT_RECORD %s", path);
        if (rec) { fprintf(rec, "# Recorded input (TOTK_INPUT_RECORD); frame = 60 Hz ticks of game time, @ms = world clock.\n"); atexit(input_record_save);
                   rt_log("input: recording to %s", path); }
    }
    if (rec_state != 1) return;
    uint64_t fr = frame_step_ticks();
    int64_t w = frame_step_world_us();
    int wrote = 0;
    if (w >= 0 && rec_last_w < 0) {   // the world clock starts: what is held goes on as timed events from @0
        for (int i = 0; i < 16; i++)
            if (rec_down[i]) {
                rec_line(rec_down[i] - 1, -1, fr, -1, script_buttons[i].name);
                rec_down[i] = fr + 1, rec_down_w[i] = w;
                wrote = 1;
            }
        for (int s = 0; s < 2; s++)
            if (rec_stick_from[s]) {
                rec_close_stick(s, fr, -1);
                rec_stick_from[s] = fr + 1, rec_stick_w[s] = w;
                wrote = 1;
            }
    }
    rec_last_w = w;
    for (int i = 0; i < 16; i++) {
        int bit = script_buttons[i].bit, down = (b >> bit & 1) != 0;
        if (down && !rec_down[i]) rec_down[i] = fr + 1, rec_down_w[i] = w;
        else if (!down && rec_down[i]) {
            rec_line(rec_down[i] - 1, rec_down_w[i], fr, w, script_buttons[i].name);
            rec_down[i] = 0;
            wrote = 1;
        }
    }
    const int32_t *st[2] = {sl, sr};
    for (int s = 0; s < 2; s++) {
        int moved = abs(st[s][0] - rec_stick[s][0]) > REC_STICK_STEP || abs(st[s][1] - rec_stick[s][1]) > REC_STICK_STEP ||
                    ((st[s][0] || st[s][1]) != (rec_stick[s][0] || rec_stick[s][1]));
        if (!moved) continue;
        if (rec_stick_from[s]) { rec_close_stick(s, fr, w); wrote = 1; }
        rec_stick[s][0] = st[s][0]; rec_stick[s][1] = st[s][1];
        if (st[s][0] || st[s][1]) rec_stick_from[s] = fr + 1, rec_stick_w[s] = w;
    }
    if (wrote) fflush(rec);
}

void input_direct_mouse_sample(int enabled, int32_t *dx, int32_t *dy) {
    plat_mutex_lock(&lock);
    // the moving free camera takes the mouse (freecam_gate)
    enabled = enabled && !g_block && !g_menu && freecam_state() != FREECAM_MOVE;
    *dx = script_mouse[0]; *dy = script_mouse[1];
    script_mouse[0] = script_mouse[1] = 0;
    if (!enabled) { *dx = *dy = 0; }
    else if (ikb_captured() && ikb_foreground() && input_cursor_allowed()) {
        int32_t x, y;
        ikb_mouse_take(&x, &y);
        int64_t sx = (int64_t)*dx + x, sy = (int64_t)*dy + y;
        *dx = (int32_t)(sx < INT32_MIN ? INT32_MIN : sx > INT32_MAX ? INT32_MAX : sx);
        *dy = (int32_t)(sy < INT32_MIN ? INT32_MIN : sy > INT32_MAX ? INT32_MAX : sy);
    }
    if (enabled && (*dx || *dy) && rec_state == 1) {
        char what[80];
        snprintf(what, sizeof what, "MOUSE %d %d", *dx, *dy);
        int64_t w = frame_step_world_us();
        uint64_t tick = frame_step_ticks();
        rec_line(tick, w, tick + 1, w, what);
        fflush(rec);
    }
    plat_mutex_unlock(&lock);
}

// A turn of the real wheel as a WHEEL line of the recording (one-shot, as a MOUSE line). Under lock.
static void rec_wheel(int32_t notches) {
    if (rec_state != 1) return;
    char what[32];
    snprintf(what, sizeof what, "WHEEL %d", notches);
    int64_t w = frame_step_world_us();
    uint64_t tick = frame_step_ticks();
    rec_line(tick, w, tick + 1, w, what);
    fflush(rec);
}

static float mouse_sens = -1;              // TOTK_MOUSE_SENS, 0 = mouse camera off; live (cfg_version)
static unsigned mouse_sens_seen;

static float mouse_sens_get(void) {
    unsigned ver = cfg_version();
    if (mouse_sens >= 0 && ver == mouse_sens_seen) return mouse_sens;
    mouse_sens_seen = ver;
    double v = cfg_double("TOTK_MOUSE_SENS");
    mouse_sens = (float)(v < 0 ? 0 : v > 10 ? 10 : v);
    return mouse_sens;
}


// ---- walk key: the keyboard's stick samples scaled down while a key is held (TOTK_WALK_KEY, TOTK_WALK_SCALE)
// A keyboard key is all or nothing, so every keyboard-driven stick sample is +/-32767 and the game only ever sees a
// full tilt. Holding this key scales those two samples, which gives the half tilt a gamepad gets from its analog range,
// so the keyboard can walk as well as run. yuzu and eden do the same with their modifier and modifier_scale settings.
// Only the keyboard is scaled: the gamepad's axes and the mouse camera sample their own values.
static int walk_key = KEY_NONE;        // TOTK_WALK_KEY as a KEY_*, KEY_NONE = off; live (cfg_version)
static float walk_scale = 0.51f;       // TOTK_WALK_SCALE, 0.2 to 0.9; live (cfg_version)
static unsigned walk_seen = ~0u;

// The ini takes the key names the Controls tab writes; a hand-written line may spell them in any case.
static int name_matches(const char *name, const char *key) {
    for (; *name && *key; name++, key++) {
        unsigned char a = (unsigned char)*name, b = (unsigned char)*key;
        if (a >= 'A' && a <= 'Z') a = (unsigned char)(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = (unsigned char)(b - 'A' + 'a');
        if (a != b) return 0;
    }
    return *name == *key;
}

static void walk_get(void) {
    unsigned ver = cfg_version();
    if (ver == walk_seen) return;
    walk_seen = ver;
    const char *name = cfg_value("TOTK_WALK_KEY");   // "none" (the default) turns the key off
    int key = KEY_NONE;
    if (*name && !name_matches(name, "none")) {
        for (int k = KEY_A; k < KEY_COUNT && key == KEY_NONE; k++)
            if (input_key_name(k) && name_matches(name, input_key_name(k))) key = k;
        if (key == KEY_NONE) rt_log("input: walk_key: unknown key '%s', the keyboard sticks keep their full tilt", name);
    }
    // 0.51 rather than 0.5: a keyboard sample is 32767, and 32767 * 0.5 = 16383 falls one short of stick_bits'
    // STICK_DIR (16384), which would leave the game's stick-direction bits clear while the walk key is held. The value
    // in the settings table carries that default; this code only rejects what the table's range does not allow.
    const char *sv = cfg_value("TOTK_WALK_SCALE");
    char *end;
    double d = strtod(sv, &end);
    double s = end == sv || *end || !(d >= 0.2 && d <= 0.9) ? strtod(cfg_meta("TOTK_WALK_SCALE")->def, NULL) : d;
    if (key != walk_key || (float)s != walk_scale) {
        walk_key = key;
        walk_scale = (float)s;
        rt_log("input: walk key %s, keyboard sticks at %.0f%% of their tilt (mouse and gamepad unchanged)",
               key != KEY_NONE ? input_key_name(key) : "off", s * 100);
    }
}

static int mouse_selector;
int input_direct_mouse_selector_active(void) { return __atomic_load_n(&mouse_selector, __ATOMIC_RELAXED) != 0; }

// A script's MOUSE line within the last 100 ms (under `lock`): mouse_camera then makes a stick of it
static uint64_t script_mouse_at;
static int input_script_mouse_recent(void) {
    uint64_t now = plat_now_ns();
    if (script_mouse[0] || script_mouse[1]) script_mouse_at = now;
    return script_mouse_at && now - script_mouse_at < 100000000ull;
}

// Selector 1 is a radial wheel, 2..4 are distinct horizontal quick lists; only a wheel retains a virtual cursor.
// Under `lock`.
static void mouse_camera(int32_t out[2], int selector) {
    static uint64_t frame = ~0ull, t0;
    static int32_t held[2];
    static int was_selector;
    static float cursor[2];
    static InputMouseRow row;
    uint64_t now = plat_now_ns();
    int32_t dx, dy;
    if (!input_direct_mouse_enabled() || !ikb_captured()) selector = 0;
    __atomic_store_n(&mouse_selector, selector, __ATOMIC_RELAXED);
    if (selector) {
        if (was_selector != selector) cursor[0] = cursor[1] = 0, row = (InputMouseRow){0};
        was_selector = selector;
        ikb_mouse_take(&dx, &dy);
        if (selector == 1) input_direct_mouse_radial(dx, dy, mouse_sens_get(), cursor, out);
        else input_direct_mouse_row(dx, mouse_sens_get(), now, &row, out);
        held[0] = held[1] = 0; frame = ~0ull;
        return;
    }
    if (was_selector) {
        was_selector = 0; cursor[0] = cursor[1] = 0; row = (InputMouseRow){0};
        ikb_mouse_take(&dx, &dy);   // release the wheel without sending its last movement to the camera
        held[0] = held[1] = out[0] = out[1] = 0; frame = ~0ull;
        return;
    }
    if (input_direct_mouse_active()) {
        held[0] = held[1] = out[0] = out[1] = 0;
        frame = ~0ull;
        return;   // the camera update takes the raw counts itself, once, outside the HID stick path
    }
    // A script's MOUSE lines move the stick as the mouse does, captured or not (in direct mode the camera hook takes
    // them, input_direct_mouse_sample): for 100 ms after one the stick is the mouse's, as while captured
    int scripted = input_script_mouse_recent();
    if (!ikb_captured() && !scripted) {
        ikb_mouse_take(&dx, &dy);
        held[0] = held[1] = 0;
        frame = ~0ull;
    } else {
        uint64_t fr = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
        double age = frame == ~0ull ? 0 : (double)(now - t0) / 1e9;
        if (fr != frame) {
            double dt = age < 0.004 ? 0.004 : age > 0.1 ? 0.1 : age;
            ikb_mouse_take(&dx, &dy);
            if (gamepad_only() || !ikb_captured()) dx = dy = 0;
            dx += script_mouse[0], dy += script_mouse[1];
            script_mouse[0] = script_mouse[1] = 0;
            input_mouse_stick(dx, dy, dt, mouse_sens_get(), held);
            frame = fr;
            t0 = now;
        } else if (age > 0.1) {
            held[0] = held[1] = 0;   // frames stopped: do not hold a deflection
        }
    }
    double k = cam_speed_applied(), x = held[0] / k, y = held[1] / k, len = sqrt(x * x + y * y);
    if (len > STICK_MAX) x *= STICK_MAX / len, y *= STICK_MAX / len;
    out[0] = (int32_t)lround(x);
    out[1] = (int32_t)lround(y);
}

static float stick_dead[2] = {-1, -1};     // input_pad_deadzone of the left and right stick; live (cfg_version)
static unsigned stick_dead_seen;

static float stick_dead_get(int s) {
    unsigned ver = cfg_version();
    if (stick_dead[0] < 0 || ver != stick_dead_seen) {
        stick_dead_seen = ver;
        stick_dead[0] = input_pad_deadzone(0);
        stick_dead[1] = input_pad_deadzone(1);
    }
    return stick_dead[s];
}

// One gamepad stick through the dead zone; SDL's Y grows downwards, the Switch's upwards. Under lock.
static void stick(SDL_GamepadAxis ax, SDL_GamepadAxis ay, float dead, int32_t out[2]) {
    input_pad_stick(pad_now.axis[ax], -(int32_t)pad_now.axis[ay], dead, out);
}

// Before SDL_Init: keep the controllers Steam hid (steam_hidden) and let SDL open them. The list is
// "0xVVVV/0xPPPP,..." (SDL's own format). With motion off (TOTK_MOTION=0 at start) Steam's list stays in force.
static void steam_reveal(void) {
    const char *e = getenv("SDL_GAMECONTROLLER_IGNORE_DEVICES");
    if (!e || !*e || !cfg_bool("TOTK_MOTION")) return;
    // Clearing SDL's hint exposes the whole list. Keep every pair for the lifetime of the gamepad thread,
    // or leave the hint intact so Steam still owns the buttons if allocation fails.
    if (steam_hidden) return;
    size_t count = 1;
    for (const char *s = e; *s; s++)
        if (*s == ',') count++;
    steam_hidden = calloc(count, sizeof *steam_hidden);
    if (!steam_hidden) return;
    for (const char *s = e; *s;) {
        unsigned v, p;
        int used = 0;
        if (sscanf(s, " %x/%x%n", &v, &p, &used) == 2 && used > 0) {
            steam_hidden[steam_hidden_n][0] = (uint16_t)v;
            steam_hidden[steam_hidden_n][1] = (uint16_t)p;
            steam_hidden_n++;
            s += used;
        }
        const char *c = strchr(s, ',');
        if (!c) break;
        s = c + 1;
    }
    if (!steam_hidden_n) {
        free(steam_hidden);
        steam_hidden = NULL;
        return;
    }
    // The environment outranks a hint of normal priority, so this one overrides it
    SDL_SetHintWithPriority(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES, "", SDL_HINT_OVERRIDE);
    rt_log("input: Steam Input hides %d controller type(s); buttons stay on Steam's virtual gamepad, motion is read "
           "from the controller itself", steam_hidden_n);
}

// The ids the device itself reports. SDL_GetGamepadVendorForID and ...ProductForID give a Steam virtual pad the ids of
// the controller behind it, which would make it look like a controller Steam hid; the GUID keeps the device's own.
static void raw_ids(SDL_JoystickID id, uint16_t *v, uint16_t *p) {
    SDL_GetJoystickGUIDInfo(SDL_GetGamepadGUIDForID(id), v, p, NULL, NULL);
}

static int steam_hidden_id(SDL_JoystickID id) {
    uint16_t v, p;
    raw_ids(id, &v, &p);
    for (int i = 0; i < steam_hidden_n; i++)
        if (steam_hidden[i][0] == v && steam_hidden[i][1] == p) return 1;
    return 0;
}


// Steam's virtual gamepad: Valve's vendor id with product 0x11ff in the device's own ids (raw_ids; SDL's
// SDL_IsJoystickSteamVirtualGamepad is not public)
static int steam_virtual(SDL_Gamepad *g) {
    uint16_t v, p;
    raw_ids(SDL_GetGamepadID(g), &v, &p);
    return v == 0x28de && p == 0x11ff;
}

static int has_motion(SDL_Gamepad *g) {
    return SDL_GamepadHasSensor(g, SDL_SENSOR_GYRO) && SDL_GamepadHasSensor(g, SDL_SENSOR_ACCEL);
}

// A gamepad Steam did not hide is connected (Steam's virtual pad, or another controller).
static int unhidden_pad_present(void) {
    int n = 0, found = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&n);
    for (int i = 0; ids && i < n && !found; i++) found = !steam_hidden_id(ids[i]);
    SDL_free(ids);
    return found;
}

static const char *pad_path;  // Optional SDL device path shared by the input and motion threads under sdl_lock.

// Open the first gamepad when none is open or the open one went away; logs once per change. A controller Steam hid
// (steam_hidden) is taken only when no other gamepad is there, e.g. while Steam's virtual pad is not up yet, and gives
// way to the virtual pad once it is (pad_physical looks again every RESCAN_MS while pad_hidden): otherwise Steam's
// remapping would be lost for the session. The hidden controller then stays open for its sensors (motion_extra), so
// its bias and orientation go on. Under sdl_lock.
static void scan_pads(void) {
    if (pad && SDL_GamepadConnected(pad)) {
        if (pad_path || !pad_hidden || !unhidden_pad_present()) return;
        rt_log("input: Steam Input's virtual gamepad is up: buttons move to it from \"%s\"", SDL_GetGamepadName(pad));
        if (!motion_extra && has_motion(pad)) motion_extra = pad;
        else SDL_CloseGamepad(pad);
        pad = NULL;
        pad_hidden = 0;
        dualsense_reset_state();
        plat_xchg32(&rumble_ready, 0);
        plat_xchg32(&pad_hd, 0);
        rumble_cancel();
    }
    if (pad) {
        plat_xchg32(&rumble_ready, 0);
        plat_xchg32(&pad_hd, 0);
        rumble_cancel();
        dualsense_reset_state();
        SDL_CloseGamepad(pad); pad = NULL; sensor_pad = 0; sensor_ok = 0;
        // Its bias and an attempt collecting from it go with it; the next pad gets its own in pad_bias_select.
        motion_bias_reset(motion_global());
        plat_mutex_lock(&lock);
        calib_pad_name[0] = 0;
        plat_mutex_unlock(&lock);
        plat_xchg32(&pad_layout_shown, -1);
        for (int i = 0; i < 4; i++) plat_xchg32(&pad_labels[i], PAD_LABEL_NONE);
        rt_log("input: gamepad disconnected");
    }
    int n = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&n);
    for (int pass = 0; pass < 2 && !pad; pass++)
        for (int i = 0; ids && i < n && !pad; i++)
            if (steam_hidden_id(ids[i]) == pass) {
                // Two local games share the device list. Never take the other player's pad after a disconnect.
                if (pad_path) {
                    const char *path = SDL_GetGamepadPathForID(ids[i]);
                    if (!path || strcmp(path, pad_path)) continue;
                }
                // The controller motion_source holds for its sensors serves as the pad too: one open handle
                if (motion_extra && SDL_GetGamepadID(motion_extra) == ids[i]) { pad = motion_extra; motion_extra = NULL; }
                else pad = SDL_OpenGamepad(ids[i]);
            }
    SDL_free(ids);
    if (!pad) return;
    pad_hidden = steam_hidden_n && steam_hidden_id(SDL_GetGamepadID(pad));
    pad_rumble = SDL_GetBooleanProperty(SDL_GetGamepadProperties(pad), SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN, false);
    pad_dualsense = SDL_GetGamepadType(pad) == SDL_GAMEPAD_TYPE_PS5 && !steam_virtual(pad);
    ds_applied_strength = -1;
    ds_applied_led = -1;
    ds_next_bat_ns = 0;
    plat_xchg32(&ds_bat_pct, -1);
    plat_xchg32(&ds_bat_state, PAD_POWER_NONE);
    plat_xchg32(&ds_connected, pad_dualsense);
    plat_xchg32(&rumble_ready, pad_rumble);
    // SDL's HIDAPI Switch driver takes a raw rumble report through SDL_SendGamepadEffect (HIDAPI_DriverSwitch_SendJoystickEffect
    // in SDL_hidapi_switch.c). A combined Joy-Con pair is left out: SDL hands the effect to one of its two Joy-Cons only.
    SDL_GamepadType gtype = SDL_GetGamepadType(pad);
    int hd = !pad_rumble || steam_virtual(pad)                         ? 0
           : gtype == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO              ? 1
           : gtype == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT ||
                     gtype == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT ? 2
                                                                        : 0;
    plat_xchg32(&pad_hd, hd);
    int east_a = SDL_GetGamepadButtonLabel(pad, SDL_GAMEPAD_BUTTON_EAST) == SDL_GAMEPAD_BUTTON_LABEL_A;
    plat_mutex_lock(&lock);
    pad_east_a = east_a;
    pad_layout = -1;
    plat_mutex_unlock(&lock);
    for (int i = 0; i < 4; i++) {
        SDL_GamepadButtonLabel lb = SDL_GetGamepadButtonLabel(pad, pad_sdl[PAD_SOUTH + i]);
        plat_xchg32(&pad_labels[i], lb == SDL_GAMEPAD_BUTTON_LABEL_A          ? PAD_LABEL_A
                                            : lb == SDL_GAMEPAD_BUTTON_LABEL_B        ? PAD_LABEL_B
                                            : lb == SDL_GAMEPAD_BUTTON_LABEL_X        ? PAD_LABEL_X
                                            : lb == SDL_GAMEPAD_BUTTON_LABEL_Y        ? PAD_LABEL_Y
                                            : lb == SDL_GAMEPAD_BUTTON_LABEL_CROSS    ? PAD_LABEL_CROSS
                                            : lb == SDL_GAMEPAD_BUTTON_LABEL_CIRCLE   ? PAD_LABEL_CIRCLE
                                            : lb == SDL_GAMEPAD_BUTTON_LABEL_SQUARE   ? PAD_LABEL_SQUARE
                                            : lb == SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE ? PAD_LABEL_TRIANGLE
                                                                                      : PAD_LABEL_NONE);
    }
    int motion = SDL_GamepadHasSensor(pad, SDL_SENSOR_GYRO) && SDL_GamepadHasSensor(pad, SDL_SENSOR_ACCEL);
    uint16_t rv, rp;
    raw_ids(SDL_GetGamepadID(pad), &rv, &rp);
    rt_log("input: gamepad \"%s\" %04x:%04x%s (%s, %s, east button %s)", SDL_GetGamepadName(pad), rv, rp,
           steam_virtual(pad) ? " Steam Input" : "", pad_rumble ? "rumble" : "no rumble",
           motion ? "gyro and accelerometer" : "no motion sensors", east_a ? "labelled A" : "not labelled A");
}

// Under lock: the layout of the open gamepad, picked again when a setting or the gamepad changed; logs each change.
static int pad_layout_get(void) {
    unsigned ver = cfg_version();
    if (pad_layout >= 0 && ver == pad_layout_seen) return pad_layout;
    pad_layout_seen = ver;
    int was = pad_layout;
    const char *set = cfg_value("TOTK_PAD_LAYOUT");
    pad_layout = input_pad_layout_pick(set, pad_east_a);
    if (pad_layout != was)
        rt_log("input: gamepad layout %s (pad_layout = %s)",
               pad_layout == PAD_LAYOUT_XBOX ? "xbox" : pad_layout == PAD_LAYOUT_WESTERN ? "western" : "nintendo", set);
    plat_xchg32(&pad_layout_shown, pad_layout);
    return pad_layout;
}

// The parser's bounded prefix of each TOTK_BIND_* value last applied; the tables are built again when one changes
// (the menu's remapping rows write them while the game runs). Under lock.
static unsigned binds_seen = ~0u;
static int binds_ready;
static char binds_applied[ACTION_COUNT][INPUT_BINDING_TEXT_MAX];

// Keep the text buffer off the unchanged configuration's polling stack.
static __attribute__((noinline)) void binds_refresh_changed(void) {
    char now[INPUT_BINDING_TEXT_MAX];
    int changed = !binds_ready;
    for (int a = 0; a < ACTION_COUNT; a++) {
        char var[32];
        snprintf(var, sizeof var, "TOTK_BIND_%s", input_action_name(a));
        const char *s = cfg_get(var);
        snprintf(now, sizeof now, "%s", s ? s : "");
        if (strcmp(now, binds_applied[a])) {
            memcpy(binds_applied[a], now, strlen(now) + 1);
            changed = 1;
        }
    }
    if (!changed) return;
    binds_ready = 1;
    input_map_configure();
}

static void binds_refresh(void) {
    unsigned v = cfg_version();
    if (binds_ready && v == binds_seen) return;
    binds_seen = v;
    binds_refresh_changed();
}

// TOTK_TEST_PAD=<lx>,<ly>,<rx>,<ry> (test runs): an SDL virtual gamepad whose sticks rest at these raw SDL axis values
// (-32768..32767, down is +y), attached before the first scan so it is the gamepad the game reads: drift and full
// deflection go through the same mapping and dead zone as a real pad.
// TOTK_TEST_PAD_RUMBLE_MS=<n>: the test gamepad has rumble and each write to it takes n ms (a slow Bluetooth HID write),
// to show that input_rumble does not wait for it. Read with cfg_get, as TOTK_TEST_PAD is: a test variable has no row in
// the settings table, and cfg_int stops the game on a name without one.
static int test_pad_rumble_ms(void) {
    const char *e = cfg_get("TOTK_TEST_PAD_RUMBLE_MS");
    return e ? atoi(e) : 0;
}

static bool test_pad_rumble(void *userdata, Uint16 low, Uint16 high) {
    (void)userdata; (void)low; (void)high;
    plat_wait_ns((uint64_t)test_pad_rumble_ms() * 1000000ull);
    return true;
}

// TOTK_TEST_PAD_STALL=<ms>,<s>: every <s> seconds one update of the test gamepad (inside SDL_UpdateGamepads, under SDL's
// joystick lock) takes <ms> ms, as SDL's device detection does when a controller connects or drops (a Switch Pro
// Controller's handshake), to show that the game's poll does not wait for it.
static void test_pad_update(void *userdata) {
    (void)userdata;
    static int ms = -1, every;
    static uint64_t next;
    if (ms < 0) {
        const char *e = cfg_get("TOTK_TEST_PAD_STALL");
        if (!e || sscanf(e, "%d,%d", &ms, &every) != 2 || every <= 0) ms = 0;
        next = plat_now_ns() + (uint64_t)every * 1000000000ull;
    }
    if (ms <= 0 || plat_now_ns() < next) return;
    next = plat_now_ns() + (uint64_t)every * 1000000000ull;
    rt_log("input: test gamepad update stalls %d ms", ms);
    plat_wait_ns((uint64_t)ms * 1000000ull);
}

// Under sdl_lock, on the gamepad thread.
static void test_pad_attach(void) {
    static SDL_Joystick *joy;   // kept open: a virtual joystick's axes are set through an open handle
    const char *e = cfg_get("TOTK_TEST_PAD");
    int v[4];
    if (!e || !*e) return;
    if (sscanf(e, "%d,%d,%d,%d", &v[0], &v[1], &v[2], &v[3]) != 4) {
        rt_log("input: TOTK_TEST_PAD=%s is not <lx>,<ly>,<rx>,<ry>; no test gamepad", e);
        return;
    }
    SDL_VirtualJoystickDesc d;
    SDL_INIT_INTERFACE(&d);
    d.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    d.naxes = SDL_GAMEPAD_AXIS_COUNT;
    d.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    d.name = "TotK test gamepad";
    if (test_pad_rumble_ms() > 0) d.Rumble = test_pad_rumble;
    d.Update = test_pad_update;
    SDL_JoystickID id = SDL_AttachVirtualJoystick(&d);
    joy = id ? SDL_OpenJoystick(id) : NULL;
    if (!joy) {
        rt_log("input: test gamepad not attached (%s)", SDL_GetError());
        return;
    }
    static const SDL_GamepadAxis axes[4] = {SDL_GAMEPAD_AXIS_LEFTX, SDL_GAMEPAD_AXIS_LEFTY, SDL_GAMEPAD_AXIS_RIGHTX,
                                            SDL_GAMEPAD_AXIS_RIGHTY};
    for (int i = 0; i < 4; i++)
        SDL_SetJoystickVirtualAxis(joy, axes[i], (Sint16)(v[i] < -32768 ? -32768 : v[i] > 32767 ? 32767 : v[i]));
    rt_log("input: test gamepad attached, sticks at %d,%d %d,%d", v[0], v[1], v[2], v[3]);
}

static void pad_main(void *arg);

// Under lock, from the first poll: SDL starts on the gamepad thread, so the game's thread does not wait for SDL_Init
// and the first device scan; the keyboard works meanwhile.
static void start(void) {
    binds_refresh();
    const char *e = cfg_get("TOTK_INPUT");
    if (e && !strcmp(e, "none")) { state = -1; rt_log("input: disabled (TOTK_INPUT=none)"); return; }
    state = 3;
    if (!plat_thread_spawn(pad_main, NULL, "gamepad", 0)) rt_fatal("input: cannot start the gamepad thread");
}

// Under sdl_lock, on the gamepad thread: SDL's gamepad support; 1 if it is up.
static int sdl_start(void) {
    pad_path = getenv("TOTK_PAD_PATH");
    if (pad_path && !*pad_path) pad_path = NULL;
    if (pad_path) rt_log("input: restricted to the assigned gamepad");
    steam_reveal();
    // SDL drops gamepad button presses and stick movements (and leaves the polled state unchanged) while its own
    // window lacks keyboard focus (SDL_PrivateJoystickShouldIgnoreEvent in SDL_joystick.c; centring and releases
    // pass). That applies where the window is SDL's (Linux); the Win32 window on Windows is not an SDL window. The
    // game keeps running out of focus by default (TOTK_ASSUME_FOCUS, sys_applet.c oe_set_focus), so the gamepad has to
    // keep working there (#971). With the setting off the game's main thread waits while unfocused and reads no input,
    // so the hint can stay on for the whole run. A game Steam started is the exception (input_pad_background_pick):
    // Steam's overlay and menus take the focus while they are open, and the presses meant for them reached the game
    // too (#1462). Steam sets SteamGameId for its own games and for non-Steam shortcuts, SteamOverlayGameId with the
    // overlay. TOTK_PAD_BACKGROUND = 1 or 0 decides it either way. On Windows the game window is not SDL's, so SDL never
    // drops events for focus there and the Steam check is left out: the hint stays as it was.
#ifdef _WIN32
    int under_steam = 0;
#else
    const char *gid = getenv("SteamGameId"), *ogid = getenv("SteamOverlayGameId");
    int under_steam = (gid && *gid) || (ogid && *ogid);
#endif
    const char *bg = cfg_value("TOTK_PAD_BACKGROUND");
    if (input_pad_background_pick(bg, under_steam)) SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    else
        rt_log("input: the gamepad pauses while the window has no focus (%s)",
               strcmp(bg, "0") ? "Steam started the game; pad_background = 1 keeps it" : "pad_background = 0");
    if (!SDL_Init(SDL_INIT_GAMEPAD)) {
        rt_log("input: SDL gamepad init failed (%s), keyboard only", SDL_GetError());
        return 0;
    }
    test_pad_attach();
    scan_pads();
    if (!pad) rt_log("input: no gamepad (keyboard only until one is connected)");
    return 1;
}

static void stick_bits(uint64_t *b, int32_t x, int32_t y, int first) {
    if (x < -STICK_DIR) *b |= 1ull << (first + 0);
    if (y > STICK_DIR) *b |= 1ull << (first + 1);
    if (x > STICK_DIR) *b |= 1ull << (first + 2);
    if (y < -STICK_DIR) *b |= 1ull << (first + 3);
}

static void pick(int32_t *x, int32_t *y, int32_t kx, int32_t ky) {
    int64_t a = (int64_t)*x * *x + (int64_t)*y * *y, b = (int64_t)kx * kx + (int64_t)ky * ky;
    if (b > a) { *x = kx; *y = ky; }
}

// The shake key (B_SHAKE): the game detaches a part fused to what Ultrahand holds when the right stick swings left and
// right a few times. A press swings it for SHAKE_NS, holding keeps it swinging; each side lasts SHAKE_SIDE_NS, two
// frames at the game's 30 fps, so every side is read even at 20 fps. Returns the stick x, 0 while not shaking.
// Under lock.
#define SHAKE_NS 800000000ull
#define SHAKE_SIDE_NS 66666667ull
static int32_t shake_stick(int held) {
    static int was;
    static uint64_t from, until;
    uint64_t now = plat_now_ns();
    if (held && !was && now >= until) from = now;
    if (held && !was) until = now + SHAKE_NS;
    if (held && until < now) until = now;
    was = held;
    if (now >= until && !held) return 0;
    return (now - from) / SHAKE_SIDE_NS % 2 ? STICK_MAX : -STICK_MAX;
}

// The scroll wheel (ikb_wheel_take, and an input script's WHEEL lines) as the stick a gamepad player would move:
//  - on the Purah Pad's map it zooms: the right stick's y, away from the player zooming in;
//  - while a D-pad strip (weapons, shields, bows, materials) is held open it steps the choice: the right stick's x, away
//    from the player to the left, towards the player to the right;
//  - in a menu with the game's focus box (the inventory, shops, Options, the save list; menu_cursor_menu) it steps the
//    focus: the left stick's y, away from the player up;
//  - in the Purah Pad's camera (menu_cursor_camera) it zooms: the D-pad's up (away from the player, in) or down, the
//    buttons its guide shows for the zoom.
// Each notch is a full-tilt pulse with neutral after it (wheel_timing), so the game sees one notch as one step, and a
// fast scroll's notches wait their turn (at most WHEEL_QUEUE); a turn the other way drops them. A strip's pulse is the
// mouse's (input_direct_mouse_row: 32 ms each way); a menu takes the stick on its own update, a frame of the game's
// 30 Hz or less, so its pulse covers two. Elsewhere, and while the settings menu is open, the notches are dropped.
enum { WHEEL_NONE, WHEEL_MAP, WHEEL_STRIP, WHEEL_MENU, WHEEL_CAMERA };
static const struct { uint64_t pulse_ns, gap_ns; } wheel_timing[] = {
    [WHEEL_MAP] = {100000000ull, 50000000ull}, [WHEEL_STRIP] = {32000000ull, 32000000ull},
    [WHEEL_MENU] = {70000000ull, 50000000ull}, [WHEEL_CAMERA] = {100000000ull, 50000000ull}};
#define WHEEL_QUEUE 4
#define WHEEL_GAP_NS 300000000ull   // a menu's focus gap (a tab switch): queued notches wait this long for its next screen

// The stick value for this poll at the place `where` (WHEEL_*): -STICK_MAX, 0 or STICK_MAX. Under lock.
static int32_t wheel_stick(int32_t notches, int where) {
    static int32_t queued, dir;
    static int place;
    static uint64_t until, none_since;   // until: the end of the pulse (dir != 0) or of the neutral after it
    uint64_t now = plat_now_ns();
    static int previous_only;
    int only = gamepad_only();
    if (only != previous_only) {
        queued = dir = place = 0;
        until = none_since = 0;
        previous_only = only;
    }
    if (where == WHEEL_NONE) {
        if (!none_since) none_since = now;
        if (now - none_since > WHEEL_GAP_NS) queued = 0, place = WHEEL_NONE;
        dir = 0;
        return 0;
    }
    none_since = 0;
    if (where != place) queued = dir = 0, until = 0, place = where;
    if (notches) {
        if (queued && (notches > 0) != (queued > 0)) queued = 0;
        queued += notches;
        queued = queued > WHEEL_QUEUE ? WHEEL_QUEUE : queued < -WHEEL_QUEUE ? -WHEEL_QUEUE : queued;
    }
    if (dir) {
        if (now < until) return dir * STICK_MAX;
        dir = 0, until = now + wheel_timing[where].gap_ns;
        return 0;
    }
    if (now < until || !queued) return 0;
    dir = queued > 0 ? 1 : -1;
    queued -= dir;
    until = now + wheel_timing[where].pulse_ns;
    return dir * STICK_MAX;
}

// After the keys, the gamepad and the script: where the wheel goes this poll (b holds the script's D-pad too, so a
// scripted strip takes scripted notches). Under lock.
static void wheel_route(uint64_t *bp, int32_t sl[2], int32_t sr[2]) {
    uint64_t b = *bp;
    int32_t real = state > 0 ? ikb_wheel_take() : 0;
    if (gamepad_only()) real = 0;
    int32_t notches = real + script_wheel;
    script_wheel = 0;
    if (menu_is_open()) notches = 0;
    if (notches && freecam_state() == FREECAM_MOVE) {
        freecam_wheel(notches);
        return;
    }
    if (real && notches) {
        __atomic_store_n(&g_kbm_last, 1, __ATOMIC_RELAXED);   // the pointer comes to a menu the wheel turns in
        rec_wheel(real);
    }
    // A strip is its D-pad direction held with its screen open; with the menu cursor off (the screens not read,
    // menu_cursor_shortcut -1) the buttons alone decide, as for the mouse's selectors
    int sc = b & (1ull << B_UP | 1ull << B_LEFT | 1ull << B_RIGHT) && !(b & 1ull << B_L) ? menu_cursor_shortcut() : 0;
    int strip = sc == -1 || sc == 1 || (sc == 0 && menu_cursor_strip());
    int where = menu_cursor_map()      ? WHEEL_MAP
                : strip                ? WHEEL_STRIP
                : menu_cursor_camera() ? WHEEL_CAMERA
                : menu_cursor_menu()   ? WHEEL_MENU
                                       : WHEEL_NONE;
    if (where == WHEEL_MAP && gameplay_tweaks_map_zoom()) where = WHEEL_NONE;
    else if (where == WHEEL_STRIP && gameplay_tweaks_strip_wheel(b)) where = WHEEL_NONE;
    int32_t v = wheel_stick(notches, where);
    if (!v) return;
    if (where == WHEEL_CAMERA) *bp |= 1ull << (v > 0 ? B_UP : B_DOWN);
    else if (where == WHEEL_MAP) pick(&sr[0], &sr[1], 0, v);
    else if (where == WHEEL_STRIP) pick(&sr[0], &sr[1], -v, 0);
    else pick(&sl[0], &sl[1], 0, v);
}

// Under sdl_lock, on the gamepad thread: the open gamepad read into s (scanning for one when none is open, or while the
// open one is a controller Steam hid); 0 without a connected gamepad.
static int pad_sample(PadState *s) {
    if ((!pad || !SDL_GamepadConnected(pad) || pad_hidden) && plat_now_ns() / 1000000u >= next_scan) { next_scan = plat_now_ns() / 1000000u + RESCAN_MS; scan_pads(); }
    SDL_UpdateGamepads();
    if (!pad || !SDL_GamepadConnected(pad)) return 0;
    for (int a = 0; a < SDL_GAMEPAD_AXIS_COUNT; a++) s->axis[a] = SDL_GetGamepadAxis(pad, (SDL_GamepadAxis)a);
    for (int p = PAD_SOUTH; p < PAD_ZL; p++) s->pd[p] = SDL_GetGamepadButton(pad, pad_sdl[p]);
    s->pd[PAD_ZL] = s->axis[SDL_GAMEPAD_AXIS_LEFT_TRIGGER] > TRIGGER_ON;
    s->pd[PAD_ZR] = s->axis[SDL_GAMEPAD_AXIS_RIGHT_TRIGGER] > TRIGGER_ON;
    for (int p = PAD_ZR + 1; p < PAD_COUNT; p++) s->pd[p] = SDL_GetGamepadButton(pad, pad_sdl[p]);   // false without paddles or touchpad
    s->pd[PAD_GUIDE] = SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_GUIDE);
    return 1;
}

// Under lock, state 1: the open gamepad's inputs by position (pd[PAD_*] != 0 held), as the gamepad thread last read
// them; 0 without a connected gamepad.
static int pad_physical(uint8_t pd[PAD_COUNT]) {
    if (!pad_now_on) return 0;
    memcpy(pd, pad_now.pd, PAD_COUNT);
    return 1;
}

// Under lock, state 1: the open gamepad's buttons (Switch bits after TOTK_PAD_LAYOUT and the TOTK_BIND_* lines) and
// sticks; 0 without a connected gamepad.
// Under lock: the last pad_read's inputs by position, [PAD_GUIDE] the Home / Guide button (no Switch button), and its
// left and right trigger axes, 0..32767: what the gamepad combos and the free camera read
static uint8_t pad_seen[PAD_COUNT + 1];
static int16_t trigger_seen[2];

static int pad_read(uint64_t *b, int32_t sl[2], int32_t sr[2]) {
    uint8_t pd[PAD_COUNT] = {0};
    if (!pad_physical(pd)) {
        memset(pad_seen, 0, sizeof pad_seen);
        memset(trigger_seen, 0, sizeof trigger_seen);
        return 0;
    }
    memcpy(pad_seen, pd, sizeof pd);
    pad_seen[PAD_GUIDE] = pad_now.pd[PAD_GUIDE];
    trigger_seen[0] = pad_now.axis[SDL_GAMEPAD_AXIS_LEFT_TRIGGER];
    trigger_seen[1] = pad_now.axis[SDL_GAMEPAD_AXIS_RIGHT_TRIGGER];
    *b |= input_map_pad_buttons(pd, pad_layout_get());
    stick(SDL_GAMEPAD_AXIS_LEFTX, SDL_GAMEPAD_AXIS_LEFTY, stick_dead_get(0), sl);
    stick(SDL_GAMEPAD_AXIS_RIGHTX, SDL_GAMEPAD_AXIS_RIGHTY, stick_dead_get(1), sr);
    return 1;
}

uint32_t input_pad_combo(const char *env, const char *s) {
    uint32_t mask = 0;
    char name[32];
    size_t n = 0;
    for (const char *c = s;; c++) {
        if (*c && *c != '+' && *c != ' ') {
            if (n < sizeof name - 1) name[n++] = *c;
            continue;
        }
        if (n) {
            name[n] = 0;
            int p = !strcasecmp(name, "guide") || !strcasecmp(name, "home") ? PAD_GUIDE : input_pad_id(name);
            if (p == PAD_NONE) {
                rt_log("input: %s=%s: %s is not a gamepad button (south east west north lstick rstick "
                       "l r zl zr start back guide dpad_*, paddles, touchpad, capture)", env, s, name);
                return 0;
            }
            mask |= 1u << p;
            n = 0;
        }
        if (!*c) break;
    }
    return mask;
}

// TOTK_FREECAM_PAD (live): the combo that switches the free camera (a tap: on, then flying and locked in turns) and
// leaves it (held; freecam_press.h), "capture" by default (or e.g.
// zl+zr+lstick); none for no combo. Under lock.
static uint32_t freecam_pad_mask(void) {
    static unsigned seen;
    static int read;
    static uint32_t mask;
    unsigned v = cfg_version();
    if (read && v == seen) return mask;
    read = 1, seen = v;
    const char *s = cfg_value("TOTK_FREECAM_PAD");
    mask = *s && strcasecmp(s, "none") ? input_pad_combo("TOTK_FREECAM_PAD", s) : 0;
    return mask;
}

// TOTK_FREECAM_KEY (live): the key that switches the free camera; none, the default (the settings table), for no key.
// Under lock.
static int freecam_key(void) {
    static unsigned seen;
    static int read, key;
    unsigned v = cfg_version();
    if (read && v == seen) return key;
    read = 1, seen = v;
    const char *s = cfg_value("TOTK_FREECAM_KEY");
    key = !*s || !strcasecmp(s, "none") ? KEY_NONE : input_key_id(s);
    if (key == KEY_NONE && *s && strcasecmp(s, "none"))
        rt_log("input: TOTK_FREECAM_KEY=%s is not a key name (docs/controls.md)", s);
    return key;
}

// TOTK_FREECAM_WARP_PAD (live): the combo that teleports Link to the flying free camera (freecam.c
// freecam_warp_request), "zl+zr+south" by default: hold both triggers, press the bottom face button. The triggers also
// fly the camera up and down, which cancel while both are held. None for no combo. Under lock.
static uint32_t freecam_warp_pad_mask(void) {
    static unsigned seen;
    static int read;
    static uint32_t mask;
    unsigned v = cfg_version();
    if (read && v == seen) return mask;
    read = 1, seen = v;
    const char *s = cfg_value("TOTK_FREECAM_WARP_PAD");
    mask = *s && strcasecmp(s, "none") ? input_pad_combo("TOTK_FREECAM_WARP_PAD", s) : 0;
    return mask;
}

// TOTK_FREECAM_WARP_KEY (live): the key that does the same, "t" by default (Y in play; the flying camera keeps every
// key from the game). None for no key. Under lock.
static int freecam_warp_key(void) {
    static unsigned seen;
    static int read, key;
    unsigned v = cfg_version();
    if (read && v == seen) return key;
    read = 1, seen = v;
    const char *s = cfg_value("TOTK_FREECAM_WARP_KEY");
    key = !*s || !strcasecmp(s, "none") ? KEY_NONE : input_key_id(s);
    if (key == KEY_NONE && *s && strcasecmp(s, "none"))
        rt_log("input: TOTK_FREECAM_WARP_KEY=%s is not a key name (docs/controls.md)", s);
    return key;
}

// TOTK_FREECAM_SLOW_PAD (live): the button or combo that slows the flying free camera down while it is held (freecam.c
// SLOW_MUL), "lstick" by default: the left stick's click does nothing else in flight, and both sticks stay in reach.
// None for no button. Under lock.
static uint32_t freecam_slow_pad_mask(void) {
    static unsigned seen;
    static int read;
    static uint32_t mask;
    unsigned v = cfg_version();
    if (read && v == seen) return mask;
    read = 1, seen = v;
    const char *s = cfg_value("TOTK_FREECAM_SLOW_PAD");
    mask = *s && strcasecmp(s, "none") ? input_pad_combo("TOTK_FREECAM_SLOW_PAD", s) : 0;
    return mask;
}

// TOTK_FREECAM_SLOW_KEY (live): the key that does the same, "lshift" by default (B in play, which does nothing in
// flight). None for no key. Under lock.
static int freecam_slow_key(void) {
    static unsigned seen;
    static int read, key;
    unsigned v = cfg_version();
    if (read && v == seen) return key;
    read = 1, seen = v;
    const char *s = cfg_value("TOTK_FREECAM_SLOW_KEY");
    key = !*s || !strcasecmp(s, "none") ? KEY_NONE : input_key_id(s);
    if (key == KEY_NONE && *s && strcasecmp(s, "none"))
        rt_log("input: TOTK_FREECAM_SLOW_KEY=%s is not a key name (docs/controls.md)", s);
    return key;
}

// The flying free camera's other hotkeys, each a gamepad combo (TOTK_FREECAM_<name>_PAD) and a key (_KEY), both live.
// FCH_EXIT, none by default, works while it is locked as well.
enum { FCH_BACK, FCH_UNDO, FCH_PATH_ADD, FCH_PATH_PLAY, FCH_VIEW_NEXT, FCH_VIEW_SAVE, FCH_LOCK, FCH_FLIGHT_REC, FCH_FLIGHT_PLAY, FCH_EXIT, FCH_COUNT };
static const char *const fch_pads[FCH_COUNT] = {
    "TOTK_FREECAM_BACK_PAD", "TOTK_FREECAM_UNDO_PAD", "TOTK_FREECAM_PATH_ADD_PAD",
    "TOTK_FREECAM_PATH_PLAY_PAD", "TOTK_FREECAM_VIEW_NEXT_PAD", "TOTK_FREECAM_VIEW_SAVE_PAD",
    "TOTK_FREECAM_LOCK_PAD", "TOTK_FREECAM_FLIGHT_REC_PAD", "TOTK_FREECAM_FLIGHT_PLAY_PAD", "TOTK_FREECAM_EXIT_PAD"};
static const char *const fch_keys[FCH_COUNT] = {
    "TOTK_FREECAM_BACK_KEY", "TOTK_FREECAM_UNDO_KEY", "TOTK_FREECAM_PATH_ADD_KEY",
    "TOTK_FREECAM_PATH_PLAY_KEY", "TOTK_FREECAM_VIEW_NEXT_KEY", "TOTK_FREECAM_VIEW_SAVE_KEY",
    "TOTK_FREECAM_LOCK_KEY", "TOTK_FREECAM_FLIGHT_REC_KEY", "TOTK_FREECAM_FLIGHT_PLAY_KEY", "TOTK_FREECAM_EXIT_KEY"};
static uint32_t fch_mask[FCH_COUNT];
static int fch_key[FCH_COUNT];

static void freecam_hotkeys_read(void) {   // under lock
    static unsigned seen;
    static int read;
    unsigned v = cfg_version();
    if (read && v == seen) return;
    read = 1, seen = v;
    for (int i = 0; i < FCH_COUNT; i++) {
        const char *s = cfg_value(fch_pads[i]);
        fch_mask[i] = *s && strcasecmp(s, "none") ? input_pad_combo(fch_pads[i], s) : 0;
        s = cfg_value(fch_keys[i]);
        fch_key[i] = !*s || !strcasecmp(s, "none") ? KEY_NONE : input_key_id(s);
        if (fch_key[i] == KEY_NONE && *s && strcasecmp(s, "none"))
            rt_log("input: %s=%s is not a key name (docs/controls.md)", fch_keys[i], s);
    }
}

// TOTK_SCREENSHOT_PAD (live): the combo that takes a screenshot, buttons by position joined with '+' as the free
// camera's combo is (guide/home counts), "guide" by default; none, no combo. Under lock.
static uint32_t screenshot_pad_mask(void) {
    static unsigned seen;
    static int read;
    static uint32_t mask;
    unsigned v = cfg_version();
    if (read && v == seen) return mask;
    read = 1, seen = v;
    const char *s = cfg_value("TOTK_SCREENSHOT_PAD");
    mask = *s && strcasecmp(s, "none") ? input_pad_combo("TOTK_SCREENSHOT_PAD", s) : 0;
    return mask;
}

// TOTK_SCREENSHOT_KEY (live): a key that takes a screenshot, a key name of input_map.c or none, the default. Under lock.
static int screenshot_key(void) {
    static unsigned seen;
    static int read, key;
    unsigned v = cfg_version();
    if (read && v == seen) return key;
    read = 1, seen = v;
    const char *s = cfg_value("TOTK_SCREENSHOT_KEY");
    key = !*s || !strcasecmp(s, "none") ? KEY_NONE : input_key_id(s);
    if (key == KEY_NONE && *s && strcasecmp(s, "none"))
        rt_log("input: TOTK_SCREENSHOT_KEY=%s is not a key name (docs/controls.md)", s);
    return key;
}

// TOTK_COLOR_BYPASS_PAD (live): gamepad combo that toggles color_bypass (A/B compare), none by default. Under lock.
static uint32_t color_bypass_pad_mask(void) {
    static unsigned seen;
    static int read;
    static uint32_t mask;
    unsigned v = cfg_version();
    if (read && v == seen) return mask;
    read = 1, seen = v;
    const char *s = cfg_value("TOTK_COLOR_BYPASS_PAD");
    mask = *s && strcasecmp(s, "none") ? input_pad_combo("TOTK_COLOR_BYPASS_PAD", s) : 0;
    return mask;
}

// TOTK_COLOR_BYPASS_KEY (live): key or mouse button that toggles color_bypass (A/B compare), none by default. Under lock.
static int color_bypass_key(void) {
    static unsigned seen;
    static int read, key;
    unsigned v = cfg_version();
    if (read && v == seen) return key;
    read = 1, seen = v;
    const char *s = cfg_value("TOTK_COLOR_BYPASS_KEY");
    key = !*s || !strcasecmp(s, "none") ? KEY_NONE : input_key_id(s);
    if (key == KEY_NONE && *s && strcasecmp(s, "none"))
        rt_log("input: TOTK_COLOR_BYPASS_KEY=%s is not a key name (docs/controls.md)", s);
    return key;
}

// TOTK_EFFECTS_BYPASS_PAD (live): gamepad combo that switches every picture effect off and back, none by default. Under lock.
static uint32_t effects_bypass_pad_mask(void) {
    static unsigned seen;
    static int read;
    static uint32_t mask;
    unsigned v = cfg_version();
    if (read && v == seen) return mask;
    read = 1, seen = v;
    const char *s = cfg_value("TOTK_EFFECTS_BYPASS_PAD");
    mask = *s && strcasecmp(s, "none") ? input_pad_combo("TOTK_EFFECTS_BYPASS_PAD", s) : 0;
    return mask;
}

// TOTK_EFFECTS_BYPASS_KEY (live): the key or mouse button for the same, none by default. Under lock.
static int effects_bypass_key(void) {
    static unsigned seen;
    static int read, key;
    unsigned v = cfg_version();
    if (read && v == seen) return key;
    read = 1, seen = v;
    const char *s = cfg_value("TOTK_EFFECTS_BYPASS_KEY");
    key = !*s || !strcasecmp(s, "none") ? KEY_NONE : input_key_id(s);
    if (key == KEY_NONE && *s && strcasecmp(s, "none"))
        rt_log("input: TOTK_EFFECTS_BYPASS_KEY=%s is not a key name (docs/controls.md)", s);
    return key;
}

// TOTK_HUD_TOGGLE_PAD (live): gamepad combo that flips the manual HUD hide, none by default. Under lock.
static uint32_t hud_toggle_pad_mask(void) {
    static unsigned seen;
    static int read;
    static uint32_t mask;
    unsigned v = cfg_version();
    if (read && v == seen) return mask;
    read = 1, seen = v;
    const char *s = cfg_value("TOTK_HUD_TOGGLE_PAD");
    mask = *s && strcasecmp(s, "none") ? input_pad_combo("TOTK_HUD_TOGGLE_PAD", s) : 0;
    return mask;
}

// TOTK_HUD_TOGGLE_KEY (live): key that flips the manual HUD hide, f12 by default; none for no key. Under lock.
static int hud_toggle_key(void) {
    static unsigned seen;
    static int read, key;
    unsigned v = cfg_version();
    if (read && v == seen) return key;
    read = 1, seen = v;
    const char *s = cfg_value("TOTK_HUD_TOGGLE_KEY");
    key = !*s || !strcasecmp(s, "none") ? KEY_NONE : input_key_id(s);
    if (key == KEY_NONE && *s && strcasecmp(s, "none"))
        rt_log("input: TOTK_HUD_TOGGLE_KEY=%s is not a key name (docs/controls.md)", s);
    return key;
}

// TOTK_FIRST_PERSON_PAD (live): gamepad combo that turns the first-person camera on or off, none by default. Under
// lock.
static uint32_t first_person_pad_mask(void) {
    static unsigned seen;
    static int read;
    static uint32_t mask;
    unsigned v = cfg_version();
    if (read && v == seen) return mask;
    read = 1, seen = v;
    const char *s = cfg_value("TOTK_FIRST_PERSON_PAD");
    mask = *s && strcasecmp(s, "none") ? input_pad_combo("TOTK_FIRST_PERSON_PAD", s) : 0;
    return mask;
}

// TOTK_FIRST_PERSON_KEY (live): key that turns the first-person camera on or off, none by default. Under lock.
static int first_person_key(void) {
    static unsigned seen;
    static int read, key;
    unsigned v = cfg_version();
    if (read && v == seen) return key;
    read = 1, seen = v;
    const char *s = cfg_value("TOTK_FIRST_PERSON_KEY");
    key = !*s || !strcasecmp(s, "none") ? KEY_NONE : input_key_id(s);
    if (key == KEY_NONE && *s && strcasecmp(s, "none"))
        rt_log("input: TOTK_FIRST_PERSON_KEY=%s is not a key name (docs/controls.md)", s);
    return key;
}

// TOTK_RAGDOLL_PAD (live): gamepad combo that makes Link go limp, none by default. Under lock.
static uint32_t ragdoll_pad_mask(void) {
    static unsigned seen;
    static int read;
    static uint32_t mask;
    unsigned v = cfg_version();
    if (read && v == seen) return mask;
    read = 1, seen = v;
    const char *s = cfg_value("TOTK_RAGDOLL_PAD");
    mask = *s && strcasecmp(s, "none") ? input_pad_combo("TOTK_RAGDOLL_PAD", s) : 0;
    return mask;
}

// TOTK_RAGDOLL_KEY (live): key that makes Link go limp, none by default. Under lock.
static int ragdoll_key(void) {
    static unsigned seen;
    static int read, key;
    unsigned v = cfg_version();
    if (read && v == seen) return key;
    read = 1, seen = v;
    const char *s = cfg_value("TOTK_RAGDOLL_KEY");
    key = !*s || !strcasecmp(s, "none") ? KEY_NONE : input_key_id(s);
    if (key == KEY_NONE && *s && strcasecmp(s, "none"))
        rt_log("input: TOTK_RAGDOLL_KEY=%s is not a key name (docs/controls.md)", s);
    return key;
}

// The keys of online chat (coop_chat.c coop_chat_keys): type a message, local on/off, private on/off, team on/off. Live, under lock.
static int chat_key(int which) {
    static const char *const names[CHAT_KEYS] = {"TOTK_COOP_CHAT_KEY", "TOTK_COOP_LOCAL_KEY", "TOTK_COOP_PRIVATE_KEY", "TOTK_COOP_TEAM_KEY", NULL};   // the ready-made messages have only a combo
    static unsigned seen;
    static int read, keys[CHAT_KEYS];
    unsigned v = cfg_version();
    if (read && v == seen) return keys[which];
    read = 1, seen = v;
    for (int i = 0; i < CHAT_KEYS; i++) {
        const char *s = names[i] ? cfg_value(names[i]) : "";
        keys[i] = !*s || !strcasecmp(s, "none") ? KEY_NONE : input_key_id(s);
        if (keys[i] == KEY_NONE && *s && strcasecmp(s, "none"))
            rt_log("input: %s=%s is not a key name (docs/controls.md)", names[i], s);
    }
    return keys[which];
}

// The same by gamepad combo, none by default; typing has none, the list of ready-made messages stands in. Live, under lock.
static uint32_t chat_pad_mask(int which) {
    static const char *const names[CHAT_KEYS] = {NULL, "TOTK_COOP_LOCAL_PAD", "TOTK_COOP_PRIVATE_PAD", "TOTK_COOP_TEAM_PAD", "TOTK_COOP_QUICK_PAD"};
    static unsigned seen;
    static int read;
    static uint32_t mask[CHAT_KEYS];
    unsigned v = cfg_version();
    if (read && v == seen) return mask[which];
    read = 1, seen = v;
    for (int i = 0; i < CHAT_KEYS; i++) {
        const char *s = names[i] ? cfg_value(names[i]) : "";
        mask[i] = *s && strcasecmp(s, "none") ? input_pad_combo(names[i], s) : 0;
    }
    return mask[which];
}

// TOTK_HOOD_PAD (live): gamepad combo that puts the hood up or down, none by default. Under lock.
static uint32_t hood_pad_mask(void) {
    static unsigned seen;
    static int read;
    static uint32_t mask;
    unsigned v = cfg_version();
    if (read && v == seen) return mask;
    read = 1, seen = v;
    const char *s = cfg_value("TOTK_HOOD_PAD");
    mask = *s && strcasecmp(s, "none") ? input_pad_combo("TOTK_HOOD_PAD", s) : 0;
    return mask;
}

// TOTK_HOOD_KEY (live): key that puts the hood up or down, none by default. Under lock.
static int hood_key(void) {
    static unsigned seen;
    static int read, key;
    unsigned v = cfg_version();
    if (read && v == seen) return key;
    read = 1, seen = v;
    const char *s = cfg_value("TOTK_HOOD_KEY");
    key = !*s || !strcasecmp(s, "none") ? KEY_NONE : input_key_id(s);
    if (key == KEY_NONE && *s && strcasecmp(s, "none"))
        rt_log("input: TOTK_HOOD_KEY=%s is not a key name (docs/controls.md)", s);
    return key;
}

// TOTK_PAUSE_PAD (live): gamepad combo that pauses the world (true_pause.c), none by default. Under lock.
static uint32_t pause_pad_mask(void) {
    static unsigned seen;
    static int read;
    static uint32_t mask;
    unsigned v = cfg_version();
    if (read && v == seen) return mask;
    read = 1, seen = v;
    const char *s = cfg_value("TOTK_PAUSE_PAD");
    mask = *s && strcasecmp(s, "none") ? input_pad_combo("TOTK_PAUSE_PAD", s) : 0;
    return mask;
}

// TOTK_PAUSE_KEY (live): key that pauses the world, none by default. Under lock.
static int pause_key(void) {
    static unsigned seen;
    static int read, key;
    unsigned v = cfg_version();
    if (read && v == seen) return key;
    read = 1, seen = v;
    const char *s = cfg_value("TOTK_PAUSE_KEY");
    key = !*s || !strcasecmp(s, "none") ? KEY_NONE : input_key_id(s);
    if (key == KEY_NONE && *s && strcasecmp(s, "none"))
        rt_log("input: TOTK_PAUSE_KEY=%s is not a key name (docs/controls.md)", s);
    return key;
}

// TOTK_ANIM_PAD (live): gamepad combo that plays the favorite animation or stops it, none by default. Under lock.
static uint32_t anim_pad_mask(void) {
    static unsigned seen;
    static int read;
    static uint32_t mask;
    unsigned v = cfg_version();
    if (read && v == seen) return mask;
    read = 1, seen = v;
    const char *s = cfg_value("TOTK_ANIM_PAD");
    mask = *s && strcasecmp(s, "none") ? input_pad_combo("TOTK_ANIM_PAD", s) : 0;
    return mask;
}

// TOTK_ANIM_KEY (live): key that plays the favorite animation or stops it, none by default. Under lock.
static int anim_key(void) {
    static unsigned seen;
    static int read, key;
    unsigned v = cfg_version();
    if (read && v == seen) return key;
    read = 1, seen = v;
    const char *s = cfg_value("TOTK_ANIM_KEY");
    key = !*s || !strcasecmp(s, "none") ? KEY_NONE : input_key_id(s);
    if (key == KEY_NONE && *s && strcasecmp(s, "none"))
        rt_log("input: TOTK_ANIM_KEY=%s is not a key name (docs/controls.md)", s);
    return key;
}

// TOTK_ZGW_POSE_PAD and TOTK_ZGW_POSE_KEY (live): the combo and the key of the next ZGW pose, none by default. Under lock.
static uint32_t zgw_pose_pad_mask(void) {
    static unsigned seen;
    static int read;
    static uint32_t mask;
    unsigned v = cfg_version();
    if (read && v == seen) return mask;
    read = 1, seen = v;
    const char *s = cfg_value("TOTK_ZGW_POSE_PAD");
    mask = *s && strcasecmp(s, "none") ? input_pad_combo("TOTK_ZGW_POSE_PAD", s) : 0;
    return mask;
}

static int zgw_pose_key(void) {
    static unsigned seen;
    static int read, key;
    unsigned v = cfg_version();
    if (read && v == seen) return key;
    read = 1, seen = v;
    const char *s = cfg_value("TOTK_ZGW_POSE_KEY");
    key = !*s || !strcasecmp(s, "none") ? KEY_NONE : input_key_id(s);
    if (key == KEY_NONE && *s && strcasecmp(s, "none"))
        rt_log("input: TOTK_ZGW_POSE_KEY=%s is not a key name (docs/controls.md)", s);
    return key;
}

// TOTK_DOF_MEASURE_PAD (live): gamepad combo that locks the depth of field focus on the centre of the frame, none by
// default. Under lock.
static uint32_t dof_measure_pad_mask(void) {
    static unsigned seen;
    static int read;
    static uint32_t mask;
    unsigned v = cfg_version();
    if (read && v == seen) return mask;
    read = 1, seen = v;
    const char *s = cfg_value("TOTK_DOF_MEASURE_PAD");
    mask = *s && strcasecmp(s, "none") ? input_pad_combo("TOTK_DOF_MEASURE_PAD", s) : 0;
    return mask;
}

// TOTK_DOF_MEASURE_KEY (live): key that locks the depth of field focus, f5 by default; none for no key. Under lock.
static int dof_measure_key(void) {
    static unsigned seen;
    static int read, key;
    unsigned v = cfg_version();
    if (read && v == seen) return key;
    read = 1, seen = v;
    const char *s = cfg_value("TOTK_DOF_MEASURE_KEY");
    key = !*s || !strcasecmp(s, "none") ? KEY_NONE : input_key_id(s);
    if (key == KEY_NONE && *s && strcasecmp(s, "none"))
        rt_log("input: TOTK_DOF_MEASURE_KEY=%s is not a key name (docs/controls.md)", s);
    return key;
}

// TOTK_GLOSS_PICK_PAD (live): gamepad combo that steps the gloss of the surface in the middle of the picture
// (vk_itempick.c), none by default. Under lock.
static uint32_t gloss_pick_pad_mask(void) {
    static unsigned seen;
    static int read;
    static uint32_t mask;
    unsigned v = cfg_version();
    if (read && v == seen) return mask;
    read = 1, seen = v;
    const char *s = cfg_value("TOTK_GLOSS_PICK_PAD");
    mask = *s && strcasecmp(s, "none") ? input_pad_combo("TOTK_GLOSS_PICK_PAD", s) : 0;
    return mask;
}

// TOTK_GLOSS_PICK_KEY (live): the key that does the same, none by default. Under lock.
static int gloss_pick_key(void) {
    static unsigned seen;
    static int read, key;
    unsigned v = cfg_version();
    if (read && v == seen) return key;
    read = 1, seen = v;
    const char *s = cfg_value("TOTK_GLOSS_PICK_KEY");
    key = !*s || !strcasecmp(s, "none") ? KEY_NONE : input_key_id(s);
    if (key == KEY_NONE && *s && strcasecmp(s, "none"))
        rt_log("input: TOTK_GLOSS_PICK_KEY=%s is not a key name (docs/controls.md)", s);
    return key;
}

// TOTK_SPAWN_AGAIN_PAD (live): gamepad combo that spawns the actor spawner's last setup again, none by default. Under
// lock.
static uint32_t spawn_again_pad_mask(void) {
    static unsigned seen;
    static int read;
    static uint32_t mask;
    unsigned v = cfg_version();
    if (read && v == seen) return mask;
    read = 1, seen = v;
    const char *s = cfg_value("TOTK_SPAWN_AGAIN_PAD");
    mask = *s && strcasecmp(s, "none") ? input_pad_combo("TOTK_SPAWN_AGAIN_PAD", s) : 0;
    return mask;
}

// TOTK_SPAWN_AGAIN_KEY (live): key that spawns the actor spawner's last setup again, insert by default; none for no
// key. Under lock.
static int spawn_again_key(void) {
    static unsigned seen;
    static int read, key;
    unsigned v = cfg_version();
    if (read && v == seen) return key;
    read = 1, seen = v;
    const char *s = cfg_value("TOTK_SPAWN_AGAIN_KEY");
    key = !*s || !strcasecmp(s, "none") ? KEY_NONE : input_key_id(s);
    if (key == KEY_NONE && *s && strcasecmp(s, "none"))
        rt_log("input: TOTK_SPAWN_AGAIN_KEY=%s is not a key name (docs/controls.md)", s);
    return key;
}

// TOTK_WORLD_LIGHT_PAD (live): gamepad combo that sets down or takes away a placed light, none by default. Under lock.
static uint32_t world_light_pad_mask(void) {
    static unsigned seen;
    static int read;
    static uint32_t mask;
    unsigned v = cfg_version();
    if (read && v == seen) return mask;
    read = 1, seen = v;
    const char *s = cfg_value("TOTK_WORLD_LIGHT_PAD");
    mask = *s && strcasecmp(s, "none") ? input_pad_combo("TOTK_WORLD_LIGHT_PAD", s) : 0;
    return mask;
}

// TOTK_WORLD_LIGHT_KEY (live): key that sets down or takes away a placed light, f3 by default; none for no key. Under
// lock.
static int world_light_key(void) {
    static unsigned seen;
    static int read, key;
    unsigned v = cfg_version();
    if (read && v == seen) return key;
    read = 1, seen = v;
    const char *s = cfg_value("TOTK_WORLD_LIGHT_KEY");
    key = !*s || !strcasecmp(s, "none") ? KEY_NONE : input_key_id(s);
    if (key == KEY_NONE && *s && strcasecmp(s, "none"))
        rt_log("input: TOTK_WORLD_LIGHT_KEY=%s is not a key name (docs/controls.md)", s);
    return key;
}

// TOTK_EMITTER_PAD, TOTK_EMITTER_KEY (live): the same for a particle emitter, none by default. Under lock.
static uint32_t emitter_pad_mask(void) {
    static unsigned seen;
    static int read;
    static uint32_t mask;
    unsigned v = cfg_version();
    if (read && v == seen) return mask;
    read = 1, seen = v;
    const char *s = cfg_value("TOTK_EMITTER_PAD");
    mask = *s && strcasecmp(s, "none") ? input_pad_combo("TOTK_EMITTER_PAD", s) : 0;
    return mask;
}

static int emitter_key(void) {
    static unsigned seen;
    static int read, key;
    unsigned v = cfg_version();
    if (read && v == seen) return key;
    read = 1, seen = v;
    const char *s = cfg_value("TOTK_EMITTER_KEY");
    key = !*s || !strcasecmp(s, "none") ? KEY_NONE : input_key_id(s);
    if (key == KEY_NONE && *s && strcasecmp(s, "none"))
        rt_log("input: TOTK_EMITTER_KEY=%s is not a key name (docs/controls.md)", s);
    return key;
}

// TOTK_ARMOR_NEXT_PAD / TOTK_ARMOR_BACK_PAD (live): the gamepad combos of the armor sets (armor_sets.c), none by
// default. back: 0 the next set, 1 the outfit before. Under lock.
static uint32_t armor_pad_mask(int back) {
    static unsigned seen[2];
    static int read[2];
    static uint32_t mask[2];
    const char *name = back ? "TOTK_ARMOR_BACK_PAD" : "TOTK_ARMOR_NEXT_PAD";
    unsigned v = cfg_version();
    if (read[back] && v == seen[back]) return mask[back];
    read[back] = 1, seen[back] = v;
    const char *s = cfg_value(name);
    mask[back] = *s && strcasecmp(s, "none") ? input_pad_combo(name, s) : 0;
    return mask[back];
}

// TOTK_ARMOR_NEXT_KEY (f4) / TOTK_ARMOR_BACK_KEY (f2) (live): the armor sets' keys; none for no key. Under lock.
static int armor_key(int back) {
    static unsigned seen[2];
    static int read[2], key[2];
    const char *name = back ? "TOTK_ARMOR_BACK_KEY" : "TOTK_ARMOR_NEXT_KEY";
    unsigned v = cfg_version();
    if (read[back] && v == seen[back]) return key[back];
    read[back] = 1, seen[back] = v;
    const char *s = cfg_value(name);
    key[back] = !*s || !strcasecmp(s, "none") ? KEY_NONE : input_key_id(s);
    if (key[back] == KEY_NONE && *s && strcasecmp(s, "none"))
        rt_log("input: %s=%s is not a key name (docs/controls.md)", name, s);
    return key[back];
}

static float trigger_unit(int16_t v) {   // 0..1 past a 5 % dead zone
    float t = v / 32767.0f;
    return t < 0.05f ? 0 : (t - 0.05f) / 0.95f;
}

// The free camera combo, latched like Minus+Plus (input_map.c, chord): once every button of it is down (on the gamepad,
// or pressed by an input script) the free camera steps once (off, move, lock), and the buttons stay hidden from the
// game until all are released; the free camera key steps it on its press. While the free camera moves it gets the
// input and the game gets nothing, so Link stands still: the sticks (the keys' sticks merged into sl and sr), the
// trigger axes or else ZL and ZR as buttons, a press of L or R as a speed click, and the mouse's motion, which
// input_direct_mouse_sample then keeps from the game's camera. ZL, ZR, L and R are the merged Switch buttons, so the
// keys bound to them count. Locked, the game gets the input as it is (freecam.c: the game steers Link by the camera it
// draws). Off for other updates and with the freecam patch set off. Under lock.
// The positions of a gamepad combo's mask that are down. A position counts as down on the gamepad or when the input
// script presses the Switch buttons it stands for, as a gamepad would; the keys bound to those buttons do not (the
// free camera's keys are theirs). Home has no Switch button: gamepad only. Under lock.
static uint32_t pad_combo_down(uint32_t mask, int layout) {
    uint32_t raw = 0;
    for (int p = PAD_SOUTH; p <= PAD_GUIDE; p++) {
        if (!(mask >> p & 1)) continue;
        uint8_t one[PAD_COUNT] = {0};
        if (p < PAD_COUNT) one[p] = 1;
        if (pad_seen[p] || (p < PAD_COUNT && script_seen & input_map_pad_buttons(one, layout))) raw |= 1u << p;
    }
    return raw;
}

// The photo buttons of the flying free camera (TOTK_FREECAM_PHOTO_BUTTONS): A takes a picture (screenshot.c), Y puts
// the next colour look on (vk_color_grade.c) and X shows the next framing guide. They are the merged Switch buttons, so
// the keys bound to them count. With ZL or ZR held they do nothing: the teleport combo presses a face button too.
// Fresh presses collect in g_photo_press; what they do runs once the input lock is let go (freecam_photo_act). Under lock.
void vk_color_look_next(void);
static uint64_t g_photo_press;
static void freecam_photo_gate(uint64_t b, int flying) {
    static uint64_t held = ~0ull;   // a button held as the flight starts waits for its release
    const uint64_t mask = 1ull << B_A | 1ull << B_X | 1ull << B_Y;
    if (!flying) {
        held = ~0ull;
        return;
    }
    if (!(b >> B_ZL & 1) && !(b >> B_ZR & 1) && cfg_bool("TOTK_FREECAM_PHOTO_BUTTONS")) g_photo_press |= b & mask & ~held;
    held = b & mask;
}

static void freecam_photo_act(uint64_t press) {
    if (press >> B_A & 1) screenshot_request();
    if (press >> B_Y & 1) vk_color_look_next();
    if (press >> B_X & 1) {
        static const char *const guides[] = {"off", "thirds", "golden", "cross"};
        const char *cur = cfg_value("TOTK_FREECAM_GUIDES");
        int i = 0;
        while (i < 3 && strcmp(cur, guides[i])) i++;
        cfg_set("TOTK_FREECAM_GUIDES", guides[(i + 1) % 4]);
        cfg_save();
    }
}

// Fresh presses of the flying camera's hotkeys collect in g_fch_press, bit FCH_*, and run once the input lock is let go
// (freecam_hotkey_act). The undo key also works in play, for the moment right after a teleport; its combo does not, as
// its buttons are the game's there. act: no menu or text entry is open. Under lock.
static unsigned g_fch_press;
static void freecam_hotkeys_gate(int layout, int act) {
    static unsigned pad_held, key_held;
    int flying = freecam_state() == FREECAM_MOVE, on = freecam_state() != FREECAM_OFF;
    int keys = !gamepad_only() && ikb_foreground();
    freecam_hotkeys_read();
    for (int i = 0; i < FCH_COUNT; i++) {
        unsigned bit = 1u << i;
        int combo = fch_mask[i] && pad_combo_down(fch_mask[i], layout) == fch_mask[i];
        int key = keys && fch_key[i] != KEY_NONE && ikb_down(fch_key[i]);
        int fresh_pad = combo && !(pad_held & bit), fresh_key = key && !(key_held & bit);
        // Set to the free camera's own button or key, the exit would leave at the press that is to lock the view
        if (i == FCH_EXIT && fch_mask[i] == freecam_pad_mask()) fresh_pad = 0;
        if (i == FCH_EXIT && fch_key[i] == freecam_key()) fresh_key = 0;
        pad_held = combo ? pad_held | bit : pad_held & ~bit;
        key_held = key ? key_held | bit : key_held & ~bit;
        if (act && (((i == FCH_EXIT ? on : flying) && (fresh_pad || fresh_key)) || (i == FCH_UNDO && fresh_key))) g_fch_press |= bit;
    }
}

static void freecam_hotkey_act(unsigned press) {
    int flying = freecam_state() == FREECAM_MOVE, n;
    if (press >> FCH_BACK & 1) freecam_back();
    if (press >> FCH_UNDO & 1 && !freecam_warp_undo() && flying) menu_toast(UI_FREECAM_UNDO_NONE, 2000);
    if (press >> FCH_PATH_ADD & 1 && !freecam_path_playing()) {   // a key added to a path under way would bend it
        if ((n = freecam_path_add_key())) menu_toast_value(UI_FREECAM_KEY_ADDED, n, 1500);
        else if (freecam_path_count()) menu_toast(UI_FREECAM_PATH_FULL, 2500);
    }
    if (press >> FCH_PATH_PLAY & 1) {   // no note when it starts: it would be in a recording of the path
        int play = !freecam_path_playing();
        if (play && freecam_path_count() < 2) menu_toast(UI_FREECAM_PATH_SHORT, 2500);
        else freecam_path_play(play);
    }
    if (press >> FCH_VIEW_NEXT & 1) {
        if ((n = freecam_view_next()) >= 0) menu_toast_value(UI_FREECAM_VIEW_NOW, n + 1, 1500);
        else menu_toast(UI_FREECAM_VIEW_NONE, 2500);
    }
    if (press >> FCH_VIEW_SAVE & 1) {
        if ((n = freecam_view_save_free()) >= 0) menu_toast_value(UI_FREECAM_VIEW_KEPT, n + 1, 1500);
        else menu_toast(UI_FREECAM_VIEW_FULL, 2500);
    }
    FreecamFlightInfo f;
    if (press >> FCH_LOCK & 1) freecam_subject_toggle();
    if (press >> FCH_FLIGHT_REC & 1) {
        freecam_flight_info(&f);
        freecam_flight_record(!f.recording);
    }
    if (press >> FCH_FLIGHT_PLAY & 1) {
        freecam_flight_info(&f);
        if (!freecam_flight_play(!f.playing)) menu_toast(UI_FREECAM_FLIGHT_NONE, 2500);
    }
}

static void freecam_gate(uint64_t *b, int32_t sl[2], int32_t sr[2], int blocked) {
    static int held, let_go, available = -1, shoulder[2], warp_held, warp_key_held, warp_mute, exit_mute;
    static FcPress pad_press, key_press;
    if (available < 0) available = freecam_available();
    uint32_t mask = available ? freecam_pad_mask() : 0;
    int layout = pad_layout_get();
    uint32_t raw = pad_combo_down(mask, layout);
    if (!mask) held = 0;
    else if (held) held = raw != 0;
    else held = raw == mask;
    // A combo counts as down until its first button is let go, and again only after all of them were
    if (!held) let_go = 0;
    else if (raw != mask) let_go = 1;
    int key = available ? freecam_key() : KEY_NONE;
    int key_down = key != KEY_NONE && !gamepad_only() && ikb_down(key);
    // Tap or hold (freecam_press.h), the combo and the key each on their own
    uint64_t now = plat_now_ns();
    for (int k = 0; k < 2; k++) {
        int what = k ? fcb_step(&key_press, key_down && ikb_foreground(), freecam_state() != FREECAM_OFF, blocked || !ikb_foreground(), now)
                     : fcb_step(&pad_press, held && !let_go, freecam_state() != FREECAM_OFF, blocked, now);
        if (what == FCB_SWITCH) freecam_switch();
        else if (what == FCB_LEAVE) freecam_leave();
    }
    if (available) freecam_hotkeys_gate(layout, !blocked);
    if (g_fch_press >> FCH_EXIT & 1) {
        g_fch_press &= ~(1u << FCH_EXIT);
        exit_mute = freecam_leave();
        pad_press.armed = key_press.armed = 0;   // the exit may share buttons with the combo: its release is no tap now
    }
    // Track shortcut edges through the menu and text entry, including their release wait. Leave their inputs
    // intact and stop the last flight command until play resumes.
    if (blocked) {
        if (available && freecam_state() == FREECAM_MOVE) freecam_pad(&(FreecamPad){0});
        shoulder[0] = shoulder[1] = 1;
        freecam_photo_gate(*b, 0);
        return;
    }
    // The teleport combo and key, each on its fresh press while the camera flies (a combo held when the flight
    // starts waits for its release). The request switches the camera off, so the flight's steering below is skipped.
    {
        uint32_t wmask = available ? freecam_warp_pad_mask() : 0;
        int wkey = available ? freecam_warp_key() : KEY_NONE;
        uint32_t wraw = pad_combo_down(wmask, layout);
        int wkey_down = wkey != KEY_NONE && !gamepad_only() && ikb_foreground() && ikb_down(wkey);
        int combo = wmask && wraw == wmask, fresh = (combo && !warp_held) || (wkey_down && !warp_key_held);
        warp_held = combo || (warp_held && wraw != 0);
        warp_key_held = wkey_down;
        if (fresh && freecam_state() == FREECAM_MOVE && freecam_warp_request()) warp_mute = 1;
        // Until the combo and the key are let go, the game gets no buttons: they would act on Link (ZL, ZR and A of
        // the combo; Y for the default key) as soon as the camera is back on him.
        if (warp_mute && !warp_held && !wkey_down) warp_mute = 0;
        if (warp_mute) {
            freecam_photo_gate(*b, 0);
            *b = 0;
            sl[0] = sl[1] = sr[0] = sr[1] = 0;
            return;
        }
    }
    // The same for the exit combo and key: they left the camera, and the game gets nothing until they are let go
    if (exit_mute) {
        exit_mute = pad_combo_down(fch_mask[FCH_EXIT], layout) != 0 || (fch_key[FCH_EXIT] != KEY_NONE && ikb_down(fch_key[FCH_EXIT]));
        if (exit_mute) {
            freecam_photo_gate(*b, 0);
            *b = 0;
            sl[0] = sl[1] = sr[0] = sr[1] = 0;
            return;
        }
    }
    if (available && freecam_state() == FREECAM_MOVE) {
        float lt = trigger_unit(trigger_seen[0]), rt = trigger_unit(trigger_seen[1]);
        if (*b >> B_ZL & 1) lt = 1;
        if (*b >> B_ZR & 1) rt = 1;
        // D-pad left / right roll and up / down zoom. b already holds the keyboard's binds (1 to 4 by default), so the
        // keyboard needs no keys of its own: Q and E roll used to, and Q is also L, the speed halving below.
        float roll = 0.0f, fov = 0.0f;
        if (*b >> B_LEFT & 1) roll -= 1.0f;
        if (*b >> B_RIGHT & 1) roll += 1.0f;
        if (*b >> B_UP & 1) fov -= 1.0f;
        if (*b >> B_DOWN & 1) fov += 1.0f;
        if (*b >> B_ZL & 1 && *b >> B_ZR & 1) roll = fov = 0.0f;   // both triggers held: the D-pad presses hotkeys
        // Held, not pressed: the slow button or key scales the whole flight for as long as it is down
        uint32_t smask = freecam_slow_pad_mask();
        int skey = freecam_slow_key();
        int slow = (smask && pad_combo_down(smask, layout) == smask) ||
                   (skey != KEY_NONE && !gamepad_only() && ikb_foreground() && ikb_down(skey));
        FreecamPad fp = {sl[0] / (float)STICK_MAX, sl[1] / (float)STICK_MAX, sr[0] / (float)STICK_MAX,
                         sr[1] / (float)STICK_MAX, lt, rt, roll, fov, slow};
        freecam_pad(&fp);
        freecam_photo_gate(*b, 1);
        for (int k = 0; k < 2; k++) {
            int down = (int)(*b >> (k ? B_R : B_L) & 1);
            if (down && !shoulder[k]) freecam_speed_click(k);
            shoulder[k] = down;
        }
        if (ikb_captured() && ikb_foreground() && input_cursor_allowed()) {
            int32_t x, y;
            ikb_mouse_take(&x, &y);   // what the stick emulation left (none in that mode: it is in sr already)
            float deg = 0.08f * mouse_sens_get();   // the game camera's rate a count (mouse_direct.c DEG_PER_COUNT)
            if (x || y) freecam_mouse(x * deg, y * deg);
        }
        *b = 0;
        sl[0] = sl[1] = sr[0] = sr[1] = 0;
        return;
    }
    shoulder[0] = shoulder[1] = 1;   // a shoulder held when the free camera starts is no click
    freecam_photo_gate(*b, 0);
    if (!held) return;
    uint8_t sub[PAD_COUNT] = {0};
    for (int p = PAD_SOUTH; p < PAD_COUNT; p++) sub[p] = mask >> p & 1;
    *b &= ~input_map_pad_buttons(sub, pad_layout_get());
}

// The screenshot key and combo (screenshot.c): a press of either asks for the next presented frame, in play and in the
// free camera. The key reaches no binding while it is set (cleared in the foreground keyboard poll); the combo is the
// gamepad's as the free camera's is (Home counts) and the buttons keep their own function, unlike the free camera's.
// The free camera's own button, and while it is on the one that leaves it, take no picture: Home can be all of them.
// act: no menu or text entry is open. Under lock.
static void input_screenshot_gate(int key_down, int act) {
    static int key_held, combo_held;
    key_down = act && key_down;
    if (key_down && !key_held) screenshot_request();
    key_held = key_down;
    uint32_t mask = screenshot_pad_mask(), raw = 0;
    for (int p = PAD_SOUTH; mask && p <= PAD_GUIDE; p++) {
        if (!(mask >> p & 1)) continue;
        if (pad_seen[p]) raw |= 1u << p;   // Home has no Switch button; the input script cannot press any of them
    }
    int combo = act && mask && raw == mask;
    freecam_hotkeys_read();
    int freecam_takes = freecam_available() &&
                        (mask == freecam_pad_mask() || (mask == fch_mask[FCH_EXIT] && freecam_state() != FREECAM_OFF));
    if (combo && !combo_held && !freecam_takes) screenshot_request();
    combo_held = combo;
}

// Color grade A/B bypass toggle (vk_color_grade.c): returns 1 on a fresh press of TOTK_COLOR_BYPASS_KEY or
// TOTK_COLOR_BYPASS_PAD while act is set (no menu or text entry open). Called under lock; caller invokes
// vk_color_bypass_toggle() after unlocking.
void vk_color_bypass_toggle(void);
void fx_bypass_toggle(void);
static int input_color_bypass_gate(int key_down, int act) {
    static int key_held, combo_held;
    int fire = 0;
    key_down = act && key_down;
    if (key_down && !key_held) fire = 1;
    key_held = key_down;
    uint32_t mask = color_bypass_pad_mask(), raw = 0;
    for (int p = PAD_SOUTH; mask && p <= PAD_GUIDE; p++) {
        if (!(mask >> p & 1)) continue;
        if (pad_seen[p]) raw |= 1u << p;
    }
    int combo = act && mask && raw == mask;
    if (combo && !combo_held) fire = 1;
    combo_held = combo;
    return fire;
}

// The manual HUD hide toggle (freecam.c freecam_hud_toggle): a fresh press of TOTK_HUD_TOGGLE_KEY or
// TOTK_HUD_TOGGLE_PAD hides or shows the game HUD for clean screenshots, in play and in the free camera, with or
// without the free camera's own auto-follow. Not while the menu or a text entry is open. Under lock; the caller
// invokes freecam_hud_toggle() after unlocking.
static int input_hud_toggle_gate(int key_down, int act) {
    static int key_held, combo_held;
    int fire = 0;
    key_down = act && key_down;
    if (key_down && !key_held) fire = 1;
    key_held = key_down;
    uint32_t mask = hud_toggle_pad_mask(), raw = 0;
    for (int p = PAD_SOUTH; mask && p <= PAD_GUIDE; p++) {
        if (!(mask >> p & 1)) continue;
        if (pad_seen[p]) raw |= 1u << p;
    }
    int combo = act && mask && raw == mask;
    if (combo && !combo_held) fire = 1;
    combo_held = combo;
    return fire;
}

// The first-person toggle (first_person.c first_person_toggle): a fresh press of TOTK_FIRST_PERSON_KEY or
// TOTK_FIRST_PERSON_PAD, in play, not while the menu or a text entry is open. From the moment the whole combo is
// held until its last button is let go, none of its buttons reaches the game, as input_armor_gate. Under lock; the
// caller acts after unlocking.
static int input_first_person_gate(int key_down, int act, uint64_t *b) {
    static int key_held, combo_held, latched;
    int fire = 0;
    key_down = act && key_down;
    if (key_down && !key_held) fire = 1;
    key_held = key_down;
    uint32_t mask = first_person_pad_mask(), raw = 0;
    int layout = pad_layout_get();
    uint64_t mask_buttons = 0;
    for (int p = PAD_SOUTH; mask && p <= PAD_GUIDE; p++) {
        if (!(mask >> p & 1)) continue;
        // as freecam_gate: the input script presses a position through the Switch buttons it stands for
        uint8_t one[PAD_COUNT] = {0};
        if (p < PAD_COUNT) one[p] = 1, mask_buttons |= input_map_pad_buttons(one, layout);
        if (pad_seen[p] || (p < PAD_COUNT && script_seen & input_map_pad_buttons(one, layout))) raw |= 1u << p;
    }
    int combo = act && mask && raw == mask;
    if (combo && !combo_held) fire = 1;
    combo_held = combo;
    if (combo) latched = 1;
    else if (!raw) latched = 0;
    if (latched) *b &= ~mask_buttons;
    return fire;
}

// The ragdoll button (ragdoll.c ragdoll_request): a fresh press of TOTK_RAGDOLL_KEY or TOTK_RAGDOLL_PAD, in play, not
// while the menu or a text entry is open. The combo's buttons stay from the game as in input_first_person_gate. Under
// lock; the caller acts after unlocking.
static int input_ragdoll_gate(int key_down, int act, uint64_t *b) {
    static int key_held, combo_held, latched;
    int fire = 0;
    key_down = act && key_down;
    if (key_down && !key_held) fire = 1;
    key_held = key_down;
    uint32_t mask = ragdoll_pad_mask(), raw = 0;
    int layout = pad_layout_get();
    uint64_t mask_buttons = 0;
    for (int p = PAD_SOUTH; mask && p <= PAD_GUIDE; p++) {
        if (!(mask >> p & 1)) continue;
        // as freecam_gate: the input script presses a position through the Switch buttons it stands for
        uint8_t one[PAD_COUNT] = {0};
        if (p < PAD_COUNT) one[p] = 1, mask_buttons |= input_map_pad_buttons(one, layout);
        if (pad_seen[p] || (p < PAD_COUNT && script_seen & input_map_pad_buttons(one, layout))) raw |= 1u << p;
    }
    int combo = act && mask && raw == mask;
    if (combo && !combo_held) fire = 1;
    combo_held = combo;
    if (combo) latched = 1;
    else if (!raw) latched = 0;
    if (latched) *b &= ~mask_buttons;
    return fire;
}

// The favorite animation (anim_player.c anim_hotkey) and the next ZGW pose (zgw_play.c), pressed as the ragdoll button is
typedef struct { int key_held, combo_held, latched; } Press;
static int input_pose_gate(Press *s, uint32_t mask, int key_down, int act, uint64_t *b) {
    int fire = 0;
    key_down = act && key_down;
    if (key_down && !s->key_held) fire = 1;
    s->key_held = key_down;
    uint32_t raw = 0;
    int layout = pad_layout_get();
    uint64_t mask_buttons = 0;
    for (int p = PAD_SOUTH; mask && p <= PAD_GUIDE; p++) {
        if (!(mask >> p & 1)) continue;
        // as freecam_gate: the input script presses a position through the Switch buttons it stands for
        uint8_t one[PAD_COUNT] = {0};
        if (p < PAD_COUNT) one[p] = 1, mask_buttons |= input_map_pad_buttons(one, layout);
        if (pad_seen[p] || (p < PAD_COUNT && script_seen & input_map_pad_buttons(one, layout))) raw |= 1u << p;
    }
    int combo = act && mask && raw == mask;
    if (combo && !s->combo_held) fire = 1;
    s->combo_held = combo;
    if (combo) s->latched = 1;
    else if (!raw) s->latched = 0;
    if (s->latched) *b &= ~mask_buttons;
    return fire;
}

// The combos of online chat: which are held whole. Their buttons stay from the game as in input_first_person_gate. Under lock;
// coop_chat_keys tells a fresh press.
static void input_chat_gate(uint8_t down[CHAT_KEYS], int act, uint64_t *b) {
    static int latched[CHAT_KEYS];
    int layout = pad_layout_get();
    for (int k = 0; k < CHAT_KEYS; k++) {
        uint32_t mask = chat_pad_mask(k), raw = 0;
        uint64_t mask_buttons = 0;
        for (int p = PAD_SOUTH; mask && p <= PAD_GUIDE; p++) {
            if (!(mask >> p & 1)) continue;
            // as freecam_gate: the input script presses a position through the Switch buttons it stands for
            uint8_t one[PAD_COUNT] = {0};
            if (p < PAD_COUNT) one[p] = 1, mask_buttons |= input_map_pad_buttons(one, layout);
            if (pad_seen[p] || (p < PAD_COUNT && script_seen & input_map_pad_buttons(one, layout))) raw |= 1u << p;
        }
        if (act && mask && raw == mask) latched[k] = down[k] = 1;
        else if (!raw) latched[k] = 0;
        if (latched[k]) *b &= ~mask_buttons;
    }
}

// The hood button (armor_sets.c armor_hood_request): a fresh press of TOTK_HOOD_KEY or TOTK_HOOD_PAD, in play, not
// while the menu or a text entry is open. The combo's buttons stay from the game as in input_first_person_gate. Under
// lock; the caller acts after unlocking.
static int input_hood_gate(int key_down, int act, uint64_t *b) {
    static int key_held, combo_held, latched;
    int fire = 0;
    key_down = act && key_down;
    if (key_down && !key_held) fire = 1;
    key_held = key_down;
    uint32_t mask = hood_pad_mask(), raw = 0;
    int layout = pad_layout_get();
    uint64_t mask_buttons = 0;
    for (int p = PAD_SOUTH; mask && p <= PAD_GUIDE; p++) {
        if (!(mask >> p & 1)) continue;
        // as freecam_gate: the input script presses a position through the Switch buttons it stands for
        uint8_t one[PAD_COUNT] = {0};
        if (p < PAD_COUNT) one[p] = 1, mask_buttons |= input_map_pad_buttons(one, layout);
        if (pad_seen[p] || (p < PAD_COUNT && script_seen & input_map_pad_buttons(one, layout))) raw |= 1u << p;
    }
    int combo = act && mask && raw == mask;
    if (combo && !combo_held) fire = 1;
    combo_held = combo;
    if (combo) latched = 1;
    else if (!raw) latched = 0;
    if (latched) *b &= ~mask_buttons;
    return fire;
}

// The depth of field focus lock (vk_dof.c vk_dof_measure_hotkey): a fresh press of TOTK_DOF_MEASURE_KEY or
// TOTK_DOF_MEASURE_PAD, in play and in the free camera, not while the menu or a text entry is open (the menu has its
// own Measure row). Under lock; the caller acts after unlocking.
static int input_dof_measure_gate(int key_down, int act) {
    static int key_held, combo_held;
    int fire = 0;
    key_down = act && key_down;
    if (key_down && !key_held) fire = 1;
    key_held = key_down;
    uint32_t mask = dof_measure_pad_mask(), raw = 0;
    int layout = pad_layout_get();
    for (int p = PAD_SOUTH; mask && p <= PAD_GUIDE; p++) {
        if (!(mask >> p & 1)) continue;
        // as freecam_gate: the input script presses a position through the Switch buttons it stands for
        uint8_t one[PAD_COUNT] = {0};
        if (p < PAD_COUNT) one[p] = 1;
        if (pad_seen[p] || (p < PAD_COUNT && script_seen & input_map_pad_buttons(one, layout))) raw |= 1u << p;
    }
    int combo = act && mask && raw == mask;
    if (combo && !combo_held) fire = 1;
    combo_held = combo;
    return fire;
}

// The gloss key (vk_itempick.c vk_itempick_hotkey): a fresh press of TOTK_GLOSS_PICK_KEY or TOTK_GLOSS_PICK_PAD, where the
// focus lock above acts. Under lock; the caller acts after unlocking.
static int input_gloss_pick_gate(int key_down, int act) {
    static int key_held, combo_held;
    int fire = 0;
    key_down = act && key_down;
    if (key_down && !key_held) fire = 1;
    key_held = key_down;
    uint32_t mask = gloss_pick_pad_mask(), raw = 0;
    int layout = pad_layout_get();
    for (int p = PAD_SOUTH; mask && p <= PAD_GUIDE; p++) {
        if (!(mask >> p & 1)) continue;
        // as freecam_gate: the input script presses a position through the Switch buttons it stands for
        uint8_t one[PAD_COUNT] = {0};
        if (p < PAD_COUNT) one[p] = 1;
        if (pad_seen[p] || (p < PAD_COUNT && script_seen & input_map_pad_buttons(one, layout))) raw |= 1u << p;
    }
    int combo = act && mask && raw == mask;
    if (combo && !combo_held) fire = 1;
    combo_held = combo;
    return fire;
}

// The placed lights' key (vk_wlight.c vk_wlight_hotkey): a fresh press of TOTK_WORLD_LIGHT_KEY or
// TOTK_WORLD_LIGHT_PAD, in play and in the free camera, not while the menu or a text entry is open. Under lock; the
// caller acts after unlocking.
static int input_press_gate(int key_down, int act, uint32_t mask, int *key_held_p, int *combo_held_p);
static int input_world_light_gate(int key_down, int act) {
    static int key_held, combo_held;
    return input_press_gate(key_down, act, world_light_pad_mask(), &key_held, &combo_held);
}

// The particle emitters' key (vk_emitters.c vk_emitters_hotkey), as the placed lights'
static int input_emitter_gate(int key_down, int act) {
    static int key_held, combo_held;
    return input_press_gate(key_down, act, emitter_pad_mask(), &key_held, &combo_held);
}

// The effects bypass (fx_bypass.c fx_bypass_toggle): as the placed lights' key.
static int input_effects_bypass_gate(int key_down, int act) {
    static int key_held, combo_held;
    return input_press_gate(key_down, act, effects_bypass_pad_mask(), &key_held, &combo_held);
}

// The spawn-again key (spawner.c spawner_again): a fresh press of TOTK_SPAWN_AGAIN_KEY or TOTK_SPAWN_AGAIN_PAD, as the
// placed lights' key. Under lock; the caller acts after unlocking.
static int input_spawn_again_gate(int key_down, int act) {
    static int key_held, combo_held;
    return input_press_gate(key_down, act, spawn_again_pad_mask(), &key_held, &combo_held);
}

// The pause key (true_pause.c true_pause_toggle): a fresh press of TOTK_PAUSE_KEY or TOTK_PAUSE_PAD, in play and in the
// free camera. While the world is paused, and from the combo until every button is let go, the game gets no buttons and
// no left stick: Link must not act on them when it goes on. The right stick stays, as the game's camera still turns.
// Under lock; the caller acts after unlocking.
static int input_pause_gate(int key_down, int act, uint64_t *b, int32_t sl[2]) {
    static int key_held, combo_held, latched;
    int fire = input_press_gate(key_down, act, pause_pad_mask(), &key_held, &combo_held);
    int paused = true_pause_active();
    if (paused || combo_held) latched = 1;
    else if (!*b) latched = 0;
    if (latched) *b = 0;
    if (paused) sl[0] = sl[1] = 0;
    return fire;
}

// A fresh press of a key (key_down) or of the whole gamepad combo mask, while act. Under lock.
static int input_press_gate(int key_down, int act, uint32_t mask, int *key_held_p, int *combo_held_p) {
    int key_held = *key_held_p, combo_held = *combo_held_p;
    int fire = 0;
    key_down = act && key_down;
    if (key_down && !key_held) fire = 1;
    *key_held_p = key_down;
    uint32_t raw = 0;
    int layout = pad_layout_get();
    for (int p = PAD_SOUTH; mask && p <= PAD_GUIDE; p++) {
        if (!(mask >> p & 1)) continue;
        // as freecam_gate: the input script presses a position through the Switch buttons it stands for
        uint8_t one[PAD_COUNT] = {0};
        if (p < PAD_COUNT) one[p] = 1;
        if (pad_seen[p] || (p < PAD_COUNT && script_seen & input_map_pad_buttons(one, layout))) raw |= 1u << p;
    }
    int combo = act && mask && raw == mask;
    if (combo && !combo_held) fire = 1;
    *combo_held_p = combo;
    return fire;
}

// The armor sets' key or combo (armor_sets_hotkey): a fresh press, in play and not while the menu or a text entry is
// open. From the moment the whole combo is held until its last button is let go, none of its buttons reaches the game
// (TotK would otherwise take L or R alone). Under lock; the caller acts after unlocking.
static int input_armor_gate(int back, int key_down, int act, uint64_t *b) {
    static int key_held[2], combo_held[2], latched[2];
    int fire = 0;
    key_down = act && key_down;
    if (key_down && !key_held[back]) fire = 1;
    key_held[back] = key_down;
    uint32_t mask = armor_pad_mask(back), raw = 0;
    int layout = pad_layout_get();
    uint8_t all[PAD_COUNT] = {0};
    for (int p = PAD_SOUTH; mask && p <= PAD_GUIDE; p++) {
        if (!(mask >> p & 1)) continue;
        // as freecam_gate: the input script presses a position through the Switch buttons it stands for
        uint8_t one[PAD_COUNT] = {0};
        if (p < PAD_COUNT) one[p] = all[p] = 1;
        if (pad_seen[p] || (p < PAD_COUNT && script_seen & input_map_pad_buttons(one, layout))) raw |= 1u << p;
    }
    int combo = act && mask && raw == mask;
    if (combo && !combo_held[back]) fire = 1;
    combo_held[back] = combo;
    latched[back] = combo || (latched[back] && raw);
    if (latched[back]) *b &= ~input_map_pad_buttons(all, layout);
    return fire;
}

int input_pad_stick_percent(double pct[2]) {
    int ok = 0;
    pct[0] = pct[1] = 0;
    plat_mutex_lock(&lock);
    if (state == 1 && pad_now_on) {   // the gamepad thread keeps the state fresh
        pct[0] = input_stick_percent(pad_now.axis[SDL_GAMEPAD_AXIS_LEFTX], pad_now.axis[SDL_GAMEPAD_AXIS_LEFTY]);
        pct[1] = input_stick_percent(pad_now.axis[SDL_GAMEPAD_AXIS_RIGHTX], pad_now.axis[SDL_GAMEPAD_AXIS_RIGHTY]);
        ok = 1;
    }
    plat_mutex_unlock(&lock);
    return ok;
}

static uint64_t g_buttons_last;   // the merged buttons of the last poll (input_buttons_last)

static void poll_merged(uint64_t *buttons, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry) {
    int keyboard_items = 0;
    uint64_t b = 0;
    int32_t sl[2] = {0, 0}, sr[2] = {0, 0};
    int color_bypass = 0, fx_bypass = 0, fx_key_down = 0;
    int hud_toggle = 0, dof_measure = 0, dof_key_down = 0, gloss_pick = 0, gloss_key_down = 0, world_light = 0, wl_key_down = 0;
    int emitter = 0, em_key_down = 0;
    int armor_fire[2] = {0, 0}, armor_down[2] = {0, 0};
    int fp_toggle = 0, fp_key_down = 0;
    int ragdoll = 0, rag_key_down = 0;
    int anim = 0, anim_key_down = 0;
    uint8_t chat_down[CHAT_KEYS] = {0};
    int hood = 0, hood_key_down = 0;
    int zgw_pose = 0, zgw_pose_down = 0;
    int spawn_again = 0, sa_key_down = 0;
    int pause = 0, pa_key_down = 0;
    plat_mutex_lock(&lock);
    if (!state) start();
    // Use the same connected snapshot as pad_read. A disconnected pad must never lock out keyboard play.
    static unsigned seen;
    static int requested = -1;
    unsigned version = cfg_version();
    if (requested < 0 || version != seen) {
        requested = cfg_bool("TOTK_GAMEPAD_ONLY");
        seen = version;
    }
    int only = requested && state == 1 && pad_now_on;
    int changed = only != gamepad_only();
    if (changed) {
        __atomic_store_n(&pad_only, only, __ATOMIC_RELAXED);
        __atomic_store_n(&mouse_selector, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&g_kbm_last, !only, __ATOMIC_RELAXED);
        gameplay_tweaks_reset();
    }
    if (state > 0) {
        binds_refresh();
        if (state == 1) pad_read(&b, sl, sr);
        int pad_used = b || abs(sl[0]) > PAD_USED || abs(sl[1]) > PAD_USED || abs(sr[0]) > PAD_USED ||
                       abs(sr[1]) > PAD_USED, kbm_used = 0, kbm_press = 0, shot_key_down = 0, bypass_key_down = 0,
            hud_key_down = 0;
        if (ikb_foreground()) {
            uint8_t down[KEY_COUNT] = {0};
            // Mouse buttons count only while the cursor is captured, and a button already held when the capture began
            // (the click that refocused the window) is ignored until it is released. While a game menu has the pointer
            // (menu_cursor.c) and it is over the window, the left and right buttons are that menu's A and B, and the
            // middle and side buttons keep their bindings: bound to L and R they turn the menu's tabs.
            // Focus can leave and return between polls, so the backend reports each capture rather than its state alone.
            static unsigned capture_seen;
            static uint8_t mouse_ignore[KEY_COUNT];
            int cap = ikb_captured();
            unsigned capture = ikb_capture_generation();
            float pointer_x, pointer_y;
            int menu_pointer = !cap && menu_cursor_pointer() && ikb_pointer(&pointer_x, &pointer_y);
            for (int k = 1; k < KEY_COUNT; k++) {
                down[k] = ikb_down(k);
                kbm_used |= down[k];
                static uint8_t was_down[KEY_COUNT];   // kbm_press: a key or mouse button that went down this poll
                if (down[k] && !was_down[k]) kbm_press = 1;
                was_down[k] = down[k];
                if (k < KEY_MOUSE_L || k > KEY_MOUSE_X2) continue;
                if (cap && capture != capture_seen) mouse_ignore[k] = down[k];
                if (!down[k]) mouse_ignore[k] = 0;
                int counts = cap || (menu_pointer && k != KEY_MOUSE_L && k != KEY_MOUSE_R);
                if (!counts || mouse_ignore[k]) down[k] = 0;
            }
            if (!g_menu && !g_block && !only) inv_armor_keys(down);
            // A complete focus transition can also race the button reads above. Do not use that mixed snapshot
            // or consume its generation: the next stable captured poll will suppress any activation buttons.
            if (cap != ikb_captured() || capture != ikb_capture_generation()) {
                for (int k = KEY_MOUSE_L; k <= KEY_MOUSE_X2; k++) down[k] = 0;
            } else if (cap) capture_seen = capture;
            // On the Purah Pad's map (menu_cursor.c finds it, TOTK_MAP_CLICK) the left mouse button presses A at the
            // map's cursor, which the mouse moves there, instead of its binding (Y by default). A press is one or the
            // other from the moment it goes down until it is released, so a button held as the map opens or closes
            // keeps what it pressed.
            static int map_held, map_a;
            if (!down[KEY_MOUSE_L]) map_held = map_a = 0;
            else if (!map_held) map_held = 1, map_a = menu_cursor_map() && cfg_bool("TOTK_MAP_CLICK");
            if (map_a) down[KEY_MOUSE_L] = 0, b |= 1ull << B_A;
            // While a dialogue box is on screen (menu_cursor.c, TOTK_DIALOGUE_CLICK) the left mouse button presses B,
            // which advances the text and also shows the rest of a line at once, and the right one presses A, instead
            // of their bindings: Y by default, which opens the dialogue log there, and ZL. A press is one or the other
            // from the moment it goes down until it is released, so a click that closes the last box does not turn
            // into an attack while it is still held, and a button held as the box opens does not skip its first line.
            // Dialogue choices have the pointer, and their clicks are menu_cursor.c's: a left click there is A.
            static const uint8_t click_key[2] = {KEY_MOUSE_L, KEY_MOUSE_R}, click_btn[2] = {B_B, B_A};
            static int click_held[2], click_talk[2];
            for (int i = 0; i < 2; i++) {
                int key = click_key[i];
                if (!down[key]) click_held[i] = click_talk[i] = 0;
                else if (!click_held[i]) click_held[i] = 1, click_talk[i] = menu_cursor_dialogue();
                if (click_talk[i]) down[key] = 0, b |= 1ull << click_btn[i];
            }
            // The cursor key belongs to the window while it is set (input_win.c, input_sdl.c): it frees or captures
            // the cursor and reaches no binding. A mouse button as the key is zeroed too, so the click that frees the
            // cursor cannot also press its button.
            int cursor_key = input_cursor_key();
            if (cursor_key) down[cursor_key] = 0;
            // The screenshot key reaches no binding while it is set; checked with the gamepad combo below
            int shot_key = screenshot_key();
            if (shot_key != KEY_NONE) { shot_key_down = down[shot_key]; down[shot_key] = 0; }
            // The color bypass key reaches no binding while it is set; checked with the gamepad combo below
            int bypass_key = color_bypass_key();
            if (bypass_key != KEY_NONE) { bypass_key_down = down[bypass_key]; down[bypass_key] = 0; }
            // The effects bypass key reaches no binding while it is set; checked with its combo below
            int fx_key = effects_bypass_key();
            if (fx_key != KEY_NONE) { fx_key_down = down[fx_key]; down[fx_key] = 0; }
            // The HUD toggle key reaches no binding while it is set; checked with the gamepad combo below
            int hud_key = hud_toggle_key();
            if (hud_key != KEY_NONE) { hud_key_down = down[hud_key]; down[hud_key] = 0; }
            // The first-person key reaches no binding while it is set; checked with its combo below
            int fp_key = first_person_key();
            if (fp_key != KEY_NONE) { fp_key_down = down[fp_key]; down[fp_key] = 0; }
            // The ragdoll key reaches no binding while it is set; checked with its combo below
            int rag_key = ragdoll_key();
            if (rag_key != KEY_NONE) { rag_key_down = down[rag_key]; down[rag_key] = 0; }
            // The favorite animation's key reaches no binding while it is set; checked with its combo below
            int an_key = anim_key();
            if (an_key != KEY_NONE) { anim_key_down = down[an_key]; down[an_key] = 0; }
            // and the key of the next ZGW pose
            int zp_key = zgw_pose_key();
            if (zp_key != KEY_NONE) { zgw_pose_down = down[zp_key]; down[zp_key] = 0; }
            // The chat keys reach no binding while there is somebody to talk to (coop_chat.c)
            for (int k = 0; k < CHAT_KEYS && coop_chat_ready(); k++) {
                int ck = chat_key(k);
                if (ck != KEY_NONE) { chat_down[k] = down[ck]; down[ck] = 0; }
            }
            // The hood key reaches no binding while it is set; checked with its combo below
            int hd_key = hood_key();
            if (hd_key != KEY_NONE) { hood_key_down = down[hd_key]; down[hd_key] = 0; }
            // The depth of field focus lock key reaches no binding while it is set; checked with its combo below
            int dof_key = dof_measure_key();
            if (dof_key != KEY_NONE) { dof_key_down = down[dof_key]; down[dof_key] = 0; }
            int gl_key = gloss_pick_key();   // the gloss key, likewise
            if (gl_key != KEY_NONE) { gloss_key_down = down[gl_key]; down[gl_key] = 0; }
            // The placed lights' key reaches no binding while it is set; checked with its combo below
            int wl_key = world_light_key();
            if (wl_key != KEY_NONE) { wl_key_down = down[wl_key]; down[wl_key] = 0; }
            int em_key = emitter_key();   // the particle emitters', likewise
            if (em_key != KEY_NONE) { em_key_down = down[em_key]; down[em_key] = 0; }
            // The armor sets' keys reach no binding while they are set; checked with their combos below
            for (int k = 0; k < 2; k++) {
                int ak = armor_key(k);
                if (ak != KEY_NONE) { armor_down[k] = down[ak]; down[ak] = 0; }
            }
            // The spawn-again key reaches no binding while it is set; checked with its combo below
            int sa_key = spawn_again_key();
            if (sa_key != KEY_NONE) { sa_key_down = down[sa_key]; down[sa_key] = 0; }
            // The pause key reaches no binding while it is set; checked with its combo below
            int pa_key = pause_key();
            if (pa_key != KEY_NONE) { pa_key_down = down[pa_key]; down[pa_key] = 0; }
            // Gamepad only (TOTK_GAMEPAD_ONLY) with a pad connected: past the screenshot, colour bypass and HUD keys
            // above, no key or mouse button reaches the game, quick save and the walk key included
            if (only) {
                memset(down, 0, sizeof down);
                kbm_used = kbm_press = 0;
            }
            // The quick save and quick load keys are quicksave's while it is on (quicksave.c): they reach no binding
            // then, and do nothing while the settings menu or a text entry is open
            if (quicksave_on()) quicksave_keys(down, !g_menu && !g_block);
            // With the camera and wheel controls off, A/D item selection still works without grabbing the mouse.
            keyboard_items = !cap && !g_menu && !g_block && mouse_sens_get() == 0 && !gameplay_tweaks_capture_needed();
            if (keyboard_items || (cap && !g_menu && !g_block)) gameplay_tweaks_prepare_keys(down, b);
            else gameplay_tweaks_reset();
            b |= input_map_buttons(down);
            int32_t k[2];
            walk_get();
            int walk = walk_key != KEY_NONE && down[walk_key];
            input_map_stick(down, 0, k);
            if (walk) k[0] = (int32_t)(k[0] * walk_scale), k[1] = (int32_t)(k[1] * walk_scale);
            pick(&sl[0], &sl[1], k[0], k[1]);
            input_map_stick(down, 1, k);
            if (walk) k[0] = (int32_t)(k[0] * walk_scale), k[1] = (int32_t)(k[1] * walk_scale);
            pick(&sr[0], &sr[1], k[0], k[1]);
            int selector = b & (1ull << B_L) ? 1 : b & (1ull << B_UP) ? 2 :
                           b & (1ull << B_LEFT) ? 3 : b & (1ull << B_RIGHT) ? 4 : 0;
            // Only while the wheel or a strip is on screen (menu_cursor.c reads the focused screen): L also soothes the
            // horse and turns menu tabs, the D-pad does other things too, and then the mouse stays on the camera.
            // Before the screens were read (the menu cursor off) the buttons alone decide, as before.
            if (selector && menu_cursor_shortcut() == 0) selector = 0;
            mouse_camera(k, selector);
            // On the map the left stick moves the cursor and the right one zooms: the mouse moves the cursor there
            // (the scroll wheel zooms, wheel_route)
            if (menu_cursor_map()) pick(&sl[0], &sl[1], k[0], k[1]);
            else pick(&sr[0], &sr[1], k[0], k[1]);
            int32_t shake = shake_stick(input_map_held(down, B_SHAKE));
            if (shake) sr[0] = shake, sr[1] = 0;
            // A mouse shake (mouse_direct.c) moves the stick with the mouse, side by side, and lets go when it rests
            else if (input_direct_mouse_shake()) sr[0] = input_direct_mouse_shake() * STICK_MAX, sr[1] = 0;
            static uint32_t travel_seen;
            uint32_t travel = ikb_mouse_travel();
            if (!only && travel - travel_seen >= MOUSE_USED) kbm_used = 1;
            travel_seen = travel;
        }
        // The screenshot key and combo: a press of either saves the next presented frame (screenshot.c). In play and
        // in the free camera; not while the settings menu or a text entry is open
        input_screenshot_gate(shot_key_down, !g_menu && !g_block);
        // Color grade A/B bypass toggle: live in play and in free camera; not while menu or text entry is open
        color_bypass = input_color_bypass_gate(bypass_key_down, !g_menu && !g_block);
        // The manual HUD hide toggle: live in play and in free camera; not while menu or text entry is open
        hud_toggle = input_hud_toggle_gate(hud_key_down, !g_menu && !g_block);
        // A press or a full-way stick on the pad wins over keys held in the same poll: the player picked it up
        if (pad_used) __atomic_store_n(&g_kbm_last, 0, __ATOMIC_RELAXED);
        else if (kbm_used) __atomic_store_n(&g_kbm_last, 1, __ATOMIC_RELAXED);
        // TOTK_MOUSE_CAMERA=auto: the gamepad frees the cursor, a key or mouse button pressed in the window captures it
        // again (the click itself never reaches the game: a button held when the capture begins is ignored above).
        // Mouse motion alone does not capture, so the pointer can travel across the window to another program.
        int auto_free = __atomic_load_n(&g_auto_free, __ATOMIC_RELAXED);
        if (mouse_camera_mode() == MCAM_AUTO) {
            if (!auto_free && pad_used) {
                __atomic_store_n(&g_auto_free, 1, __ATOMIC_RELAXED);
                rt_log("input: mouse_camera = auto: the gamepad is in use, the cursor is free");
                ikb_cursor_update();
            } else if (auto_free && kbm_press && !pad_used) {
                __atomic_store_n(&g_auto_free, 0, __ATOMIC_RELAXED);
                rt_log("input: mouse_camera = auto: a key or mouse button, the mouse camera has the cursor again");
                ikb_cursor_update();
            }
        } else if (auto_free) __atomic_store_n(&g_auto_free, 0, __ATOMIC_RELAXED), ikb_cursor_update();
    }
    // Without the keyboard and mouse poll above (TOTK_INPUT=none in scripted runs, or the window in the background), a
    // script's MOUSE lines still move the right stick wherever the mouse would (mouse_camera)
    if ((only || !(state > 0 && ikb_foreground())) && input_script_mouse_recent() && !input_direct_mouse_active()) {
        int32_t k[2];
        mouse_camera(k, 0);
        pick(&sr[0], &sr[1], k[0], k[1]);
    }
    script_seen = 0;
    script_apply(&script_seen, sl, sr);
    b |= script_seen;
    wheel_route(&b, sl, sr);
    gameplay_tweaks_apply(__atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED), keyboard_items || input_gameplay_active(),
                          &b, &sl[0], &sl[1], &sr[0], &sr[1]);
    rec_apply(b, sl, sr);
    problem_report_input(b, sl, sr);   // what a problem report lists as the last seconds' input
    // Track L3+R3 before the menu clears the buttons. A hold through menu close is not a new press.
    static int overlay_held;
    int overlay = input_overlay_gate(&overlay_held, &b);
    // Minus and Plus held together (gamepad or keys) open or close the menu and never reach the game
    static int combo_held;
    int32_t st[4] = {sl[0], sl[1], sr[0], sr[1]};
    int toggle = input_menu_gate(&combo_held, menu_is_open(), &b, st);
    if (toggle || g_menu || g_block) overlay = 0;
    sl[0] = st[0], sl[1] = st[1], sr[0] = st[2], sr[1] = st[3];
    freecam_gate(&b, sl, sr, toggle || g_menu || g_block);   // TOTK_FREECAM_PAD steps the free camera, which takes the pad while moving (freecam.c)
    // The depth of field focus lock, beside the free camera's gate so the input script reaches its combo with the
    // keyboard and pad off (TOTK_INPUT=none) too; not while the menu or a text entry is open
    dof_measure = input_dof_measure_gate(dof_key_down, !toggle && !g_menu && !g_block);
    gloss_pick = input_gloss_pick_gate(gloss_key_down, !toggle && !g_menu && !g_block);
    fx_bypass = input_effects_bypass_gate(fx_key_down, !toggle && !g_menu && !g_block);
    world_light = input_world_light_gate(wl_key_down, !toggle && !g_menu && !g_block);
    emitter = input_emitter_gate(em_key_down, !toggle && !g_menu && !g_block);
    for (int k = 0; k < 2; k++) armor_fire[k] = input_armor_gate(k, armor_down[k], !toggle && !g_menu && !g_block, &b);
    inv_armor_input(&b, sl);
    fp_toggle = input_first_person_gate(fp_key_down, !toggle && !g_menu && !g_block, &b);
    ragdoll = input_ragdoll_gate(rag_key_down, !toggle && !g_menu && !g_block, &b);
    static Press anim_press, zgw_press;
    anim = input_pose_gate(&anim_press, anim_pad_mask(), anim_key_down, !toggle && !g_menu && !g_block, &b);
    zgw_pose = input_pose_gate(&zgw_press, zgw_pose_pad_mask(), zgw_pose_down, !toggle && !g_menu && !g_block, &b);
    hood = input_hood_gate(hood_key_down, !toggle && !g_menu && !g_block, &b);
    spawn_again = input_spawn_again_gate(sa_key_down, !toggle && !g_menu && !g_block);
    pause = input_pause_gate(pa_key_down, !toggle && !g_menu && !g_block, &b, sl);
    int may_chat = !toggle && !g_menu && !g_block;
    input_chat_gate(chat_down, may_chat && coop_chat_ready(), &b);
    int quick = (b >> B_UP & 1 || sl[1] > 20000 ? QUICK_UP : 0) | (b >> B_DOWN & 1 || sl[1] < -20000 ? QUICK_DOWN : 0) |
                (b >> B_A & 1 ? QUICK_SEND : 0) | (b >> B_B & 1 ? QUICK_LEAVE : 0);
    zgw_wheel_input(&b, !toggle && !g_menu && !g_block);
    uint64_t photo = g_photo_press;
    g_photo_press = 0;
    unsigned fch_press = g_fch_press;
    g_fch_press = 0;
    plat_mutex_unlock(&lock);
    if (photo) freecam_photo_act(photo);
    if (fch_press) freecam_hotkey_act(fch_press);
    if (changed) ikb_cursor_update();
    if (toggle) menu_toggle();
    if (overlay) menu_perf_cycle();
    if (color_bypass) vk_color_bypass_toggle();
    if (fx_bypass) fx_bypass_toggle();
    if (hud_toggle) freecam_hud_toggle();
    if (dof_measure) vk_dof_measure_hotkey();
    if (gloss_pick) vk_itempick_hotkey();
    if (world_light) vk_wlight_hotkey();
    if (emitter) vk_emitters_hotkey();
    if (fp_toggle) first_person_toggle();
    if (ragdoll) ragdoll_request();
    coop_chat_quick_keys(quick);   // before the keys: what opens the list does not also act in it
    coop_chat_keys(chat_down, may_chat);
    if (hood) armor_hood_request();
    if (pause) true_pause_toggle();
    if (anim) anim_hotkey();
    if (zgw_pose) zgw_pose_next();
    zgw_play_step(b != 0);
    anim_live();
    // the setting moves the armor sets' patch set (armor_sets_live), so it is looked at every poll
    if (armor_sets_live()) {
        if (armor_fire[0]) armor_sets_hotkey(0);
        if (armor_fire[1]) armor_sets_hotkey(1);
    }
    if (spawn_again && !spawner_again()) rt_log("input: spawn again: nothing was spawned yet");
    if (coop_down_token()) b = 0, sl[0] = sl[1] = sr[0] = sr[1] = 0;
    stick_bits(&b, sl[0], sl[1], B_SL_LEFT);
    stick_bits(&b, sr[0], sr[1], B_SR_LEFT);
    __atomic_store_n(&g_buttons_last, b, __ATOMIC_RELAXED);
    *buttons = b; *lx = sl[0]; *ly = sl[1]; *rx = sr[0]; *ry = sr[1];
}

uint64_t input_buttons_last(void) { return __atomic_load_n(&g_buttons_last, __ATOMIC_RELAXED); }

// Text entry (textentry_*.c): while it is open the game reads no input, as behind the keyboard applet; after it closes
// the game reads none until every button and stick direction is released, so the press that closed it stays there.
// g_block: 0 off, 1 text entry open, 2 closed, waiting for the release. The cursor is released while it is open.
// When g_block and g_menu last went to 2 (plat_now_ns). The wait for the release ends after RELEASE_WAIT_NS even with
// something held: an input that never reads as released (a button another program holds down, a key whose release
// went to another window, a stick that rests outside its dead zone) would otherwise keep the game deaf until restart
// (#462, #494). A press that closed the menu is let go well within the wait; one still held after it is meant.
static volatile uint64_t g_block_closed, g_menu_closed;
#define RELEASE_WAIT_NS 1000000000ull

// TOTK_MOUSE_CAMERA (live): on (the default) captures the cursor for the mouse camera while mouse_sens is above 0;
// off never captures it, whatever mouse_sens and the gameplay tweaks ask (a controller player's cursor stays free for
// other programs); auto captures it while keyboard and mouse are in use and frees it once the gamepad is
// (g_auto_free, set in the poll).
static int mouse_camera_mode(void) {
    static unsigned seen = ~0u;
    static int mode;
    unsigned v = cfg_version();
    if (__atomic_load_n(&seen, __ATOMIC_ACQUIRE) != v) {
        const char *e = cfg_value("TOTK_MOUSE_CAMERA");
        int m = e && !strcasecmp(e, "off") ? MCAM_OFF : e && !strcasecmp(e, "auto") ? MCAM_AUTO : MCAM_ON;
        __atomic_store_n(&mode, m, __ATOMIC_RELAXED);
        __atomic_store_n(&seen, v, __ATOMIC_RELEASE);
    }
    return __atomic_load_n(&mode, __ATOMIC_RELAXED);
}

int input_cursor_allowed(void) {
    const char *in = cfg_get("TOTK_INPUT");
    int mode = mouse_camera_mode();
    if (mode == MCAM_OFF || (mode == MCAM_AUTO && __atomic_load_n(&g_auto_free, __ATOMIC_RELAXED))) return 0;
    return !gamepad_only() && g_block != 1 && g_menu != 1 && (gameplay_tweaks_capture_needed() || mouse_sens_get() > 0) &&
           !(in && !strcmp(in, "none")) && !menu_cursor_pointer();
}

// TOTK_CURSOR_KEY (live): the key that frees the cursor without opening the settings menu and captures it again on
// its next press; a key name of input_map.c, f9 by default, none for no key. The window back ends toggle the capture
// on it (input_win.c, input_sdl.c) and poll_merged keeps it from pressing its binding. Under lock.
int input_cursor_key(void) {
    static unsigned seen;
    static int read, key;
    unsigned v = cfg_version();
    if (read && v == seen) return key;
    read = 1, seen = v;
    const char *s = cfg_value("TOTK_CURSOR_KEY");
    key = !*s || !strcasecmp(s, "none") ? KEY_NONE : input_key_id(s);
    if (key == KEY_NONE && *s && strcasecmp(s, "none"))
        rt_log("input: TOTK_CURSOR_KEY=%s is not a key name (docs/controls.md)", s);
    return key;
}

void input_block(int on) {
    if (on) gameplay_tweaks_reset();
    if (!on) __atomic_store_n(&g_block_closed, plat_now_ns(), __ATOMIC_RELEASE);
    plat_xchg32(&g_block, on ? 1 : 2);
    ikb_cursor_update();
}

// The in-game menu (ui/menu.cpp) blocks the game's input the same way: g_menu 0 closed, 1 open, 2 closed, waiting for
// the release. The cursor is released while it is open, for the menu's mouse.
void input_menu(int open) {
    if (open) gameplay_tweaks_reset();
    if (!open) __atomic_store_n(&g_menu_closed, plat_now_ns(), __ATOMIC_RELEASE);
    plat_xchg32(&g_menu, open ? 1 : 2);
    if (!open) ikb_menu_closed();   // the capture before Esc comes back
    ikb_cursor_update();
}

// 1 while flag (g_block, g_menu) blocks the game's input; state 2 ends at the first poll with nothing held, or with
// something still held RELEASE_WAIT_NS after closed. A stick axis counts as held as well: with the walk key the
// keyboard's sticks move part way without setting a direction bit, so a gate that watched the buttons alone would let
// that movement through the moment the menu or the text entry closes.
static int blocked(volatile int32_t *flag, volatile uint64_t *closed, const char *what, uint64_t buttons,
                   const int32_t *axes) {
    int32_t k = *flag;
    if (k != 2) return k != 0;
    int held = buttons != 0;
    for (int i = 0; i < 4; i++) held |= axes[i] != 0;
    if (held && plat_now_ns() - __atomic_load_n(closed, __ATOMIC_ACQUIRE) < RELEASE_WAIT_NS) return 1;
    if (plat_cas32(flag, 0, 2) != 2) return *flag != 0;   // reopened meanwhile
    if (held)
        rt_log("input: the %s closed 1 s ago and input is still held (buttons %#llx, sticks %d %d %d %d); the game "
               "gets it from now on", what, (unsigned long long)buttons, axes[0], axes[1], axes[2], axes[3]);
    return 0;
}

void input_poll(uint64_t *buttons, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry) {
    poll_merged(buttons, lx, ly, rx, ry);
    map_chests_poll();   // ZGW chests on the map: whether the world map is open, and the opened chests
    // While quick load drives the game's load menu the pointer leaves it alone and the game gets only its presses
    if (!gamepad_only() && !g_block && !g_menu && !quicksave_busy()) menu_cursor_poll(buttons);
    ui_layout_frame();
    menu_ui_over_poll();
    if (!g_block && !g_menu) descend_input(buttons);   // a left-stick click while Ascend aims switches it up / down
    // A quick load under way goes on while the settings menu or a text entry opens: the held picture ends with it
    if ((quicksave_busy() || (!g_block && !g_menu)) && quicksave_poll(buttons, lx, ly, rx, ry)) return;
    const int32_t axes[4] = {*lx, *ly, *rx, *ry};
    int text = blocked(&g_block, &g_block_closed, "text entry", *buttons, axes),
        menu = blocked(&g_menu, &g_menu_closed, "menu", *buttons, axes);
    if (!text && !menu && !bench_flight_active()) return;   // a benchmark flight takes no input
    *buttons = 0; *lx = *ly = *rx = *ry = 0;
}

void input_poll_ui(uint64_t *buttons, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry) {
    poll_merged(buttons, lx, ly, rx, ry);
}

int input_pad_read(uint64_t *buttons, int32_t *lx, int32_t *ly) {
    uint64_t b = 0;
    int32_t sl[2] = {0, 0}, sr[2] = {0, 0};
    plat_mutex_lock(&lock);
    if (!state) start();
    if (state > 0) binds_refresh();
    int ok = state == 1 && pad_read(&b, sl, sr);
    plat_mutex_unlock(&lock);
    *buttons = b;
    *lx = sl[0];
    *ly = sl[1];
    return ok;
}

uint16_t rumble_motor(float a, float curve, float strength) {
    if (!(a > 0) || !(strength > 0)) return 0;
    float v = powf(a > 1 ? 1 : a, curve) * strength * 65535.0f + 0.5f;
    return v >= 65535.0f ? 65535 : (uint16_t)v;
}

int input_pad_layout(void) {
    return (int)plat_cas32(&pad_layout_shown, 0, 0);
}

int input_pad_label(int pad_id) {
    if (pad_id < PAD_SOUTH || pad_id > PAD_NORTH) return PAD_LABEL_NONE;
    return (int)plat_cas32(&pad_labels[pad_id - PAD_SOUTH], 0, 0);
}

void input_map_snapshot(InputMap *m) {
    plat_mutex_lock(&lock);
    if (!state) start();
    if (state > 0) binds_refresh();
    *m = input_map;
    plat_mutex_unlock(&lock);
}

int input_capture(int reset, int *id) {
    static uint8_t prev_k[KEY_COUNT], prev_p[PAD_COUNT];
    static int prev_esc;
    uint8_t k[KEY_COUNT] = {0}, p[PAD_COUNT] = {0};
    int fg = ikb_foreground();
    for (int i = 1; i < KEY_COUNT; i++) k[i] = fg && ikb_down(i);
    int esc = fg && ikb_escape();
    plat_mutex_lock(&lock);
    if (!state) start();
    if (state == 1) pad_physical(p);
    plat_mutex_unlock(&lock);
    int got = INPUT_CAPTURE_NONE;
    if (!reset) {
        if (esc && !prev_esc) got = INPUT_CAPTURE_CANCEL;
        for (int i = 1; i < KEY_COUNT && !got; i++)
            if (k[i] && !prev_k[i]) got = INPUT_CAPTURE_KEY, *id = i;
        for (int i = 1; i < PAD_COUNT && !got; i++)
            if (p[i] && !prev_p[i]) got = INPUT_CAPTURE_PAD, *id = i;
    }
    memcpy(prev_k, k, sizeof k);
    memcpy(prev_p, p, sizeof p);
    prev_esc = esc;
    return got;
}

int input_rumble_triggers_enabled(void) {
    return cfg_bool("TOTK_RUMBLE_TRIGGERS");
}

// ---- DualSense (PS5): adaptive triggers, lightbar LED and battery status (SDL3 only, no raw HID) ----
// Sony's public 47-byte DualSense output report payload (as documented in SDL3's testcontroller.c; SDL_SendGamepadEffect
// adds the USB 0x02 or Bluetooth 0x31 framing and checksum). Only trigger effect bits are set here; speaker and audio
// fields remain zero so game audio is never routed to the controller speaker.
typedef struct {
    uint8_t enable_bits1;            // 0x04 right trigger (ZR/R2), 0x08 left trigger (ZL/L2)
    uint8_t enable_bits2;
    uint8_t rumble_right;
    uint8_t rumble_left;
    uint8_t headphone_volume;
    uint8_t speaker_volume;
    uint8_t mic_volume;
    uint8_t audio_enable_bits;
    uint8_t mic_light_mode;
    uint8_t audio_mute_bits;
    uint8_t right_trigger_effect[11];
    uint8_t left_trigger_effect[11];
    uint8_t reserved1[6];
    uint8_t enable_bits3;
    uint8_t reserved2[2];
    uint8_t lightbar_setup;
    uint8_t led_brightness;
    uint8_t player_leds;
    uint8_t led_red;
    uint8_t led_green;
    uint8_t led_blue;
} DualSenseEffect;
_Static_assert(sizeof(DualSenseEffect) == 47, "DualSense output effect payload is 47 bytes");

enum {
    DS_LED_DEFAULT = 0,
    DS_LED_OFF,
    DS_LED_GREEN,
    DS_LED_BLUE,
    DS_LED_GOLD,
    DS_LED_CRIMSON,
};

// Under sdl_lock: clear cached DualSense state on disconnect or switch to Steam's virtual pad.
static void dualsense_reset_state(void) {
    pad_dualsense = 0;
    ds_applied_strength = -1;
    ds_applied_led = -1;
    ds_next_bat_ns = 0;
    plat_xchg32(&ds_connected, 0);
    plat_xchg32(&ds_bat_pct, -1);
    plat_xchg32(&ds_bat_state, PAD_POWER_NONE);
}

// Under sdl_lock: send adaptive trigger modes to a connected DualSense. strength 1..100 configures bow-draw section
// resistance (mode 0x02) on ZR/R2 and lighter continuous resistance (mode 0x01) on ZL/L2; 0 clears both motors.
static void dualsense_send_triggers(SDL_Gamepad *g, int strength) {
    DualSenseEffect fx = {0};
    fx.enable_bits1 = 0x04 | 0x08;
    if (strength > 0) {
        if (strength > 100) strength = 100;
        uint8_t zr_force = (uint8_t)((strength * 255 + 50) / 100);
        uint8_t zl_force = (uint8_t)((strength * 140 + 50) / 100);
        fx.right_trigger_effect[0] = 0x02;   // section resistance (bow draw + release snap)
        fx.right_trigger_effect[1] = 0x20;   // start position
        fx.right_trigger_effect[2] = 0x90;   // end position
        fx.right_trigger_effect[3] = zr_force;
        fx.left_trigger_effect[0] = 0x01;    // continuous resistance (shield feel)
        fx.left_trigger_effect[1] = 0x28;    // start position
        fx.left_trigger_effect[2] = zl_force;
    }
    SDL_SendGamepadEffect(g, &fx, (int)sizeof fx);
}

static int dualsense_led_mode(void) {
    const char *s = cfg_value("TOTK_DUALSENSE_LED");
    if (!strcasecmp(s, "off")) return DS_LED_OFF;
    if (!strcasecmp(s, "green")) return DS_LED_GREEN;
    if (!strcasecmp(s, "blue")) return DS_LED_BLUE;
    if (!strcasecmp(s, "gold")) return DS_LED_GOLD;
    if (!strcasecmp(s, "crimson")) return DS_LED_CRIMSON;
    return DS_LED_DEFAULT;
}

static void dualsense_exit(void) {
    plat_mutex_lock(&sdl_lock);
    if (state == 1 && pad && pad_dualsense && ds_applied_strength > 0) {
        dualsense_send_triggers(pad, 0);
        ds_applied_strength = 0;
    }
    plat_mutex_unlock(&sdl_lock);
}

// Under sdl_lock, on the gamepad thread: keep DualSense battery, adaptive triggers and lightbar LED in sync with the
// live settings. Sends HID reports only when the desired state changes (and never when defaults are untouched).
static void dualsense_update(void) {
    if (!pad || !pad_dualsense) return;
    static unsigned ds_cfg_seen = ~0u;
    static int ds_cfg_triggers, ds_cfg_strength, ds_cfg_led;
    unsigned ver = cfg_version();
    if (ver != ds_cfg_seen) {
        ds_cfg_seen = ver;
        ds_cfg_triggers = cfg_bool("TOTK_DUALSENSE_TRIGGERS");
        int s = cfg_int("TOTK_DUALSENSE_TRIGGER_STRENGTH");
        ds_cfg_strength = s < 0 ? 0 : s > 100 ? 100 : s;
        ds_cfg_led = dualsense_led_mode();
    }

    uint64_t now = plat_now_ns();
    if (now >= ds_next_bat_ns) {
        ds_next_bat_ns = now + 2000000000ull;
        int pct = -1;
        SDL_PowerState ps = SDL_GetGamepadPowerInfo(pad, &pct);
        int st = ps == SDL_POWERSTATE_ON_BATTERY ? PAD_POWER_BATTERY
               : ps == SDL_POWERSTATE_CHARGING   ? PAD_POWER_CHARGING
               : ps == SDL_POWERSTATE_CHARGED    ? PAD_POWER_CHARGED
                                                 : PAD_POWER_NONE;
        plat_xchg32(&ds_bat_pct, st != PAD_POWER_NONE ? pct : -1);
        plat_xchg32(&ds_bat_state, st);
    }

    int want_strength = ds_cfg_triggers && !g_menu && !g_block ? ds_cfg_strength : 0;
    if (want_strength != ds_applied_strength) {
        if (want_strength > 0 || ds_applied_strength > 0) {
            if (want_strength > 0 && !ds_exit_registered) {
                ds_exit_registered = 1;
                atexit(dualsense_exit);
            }
            dualsense_send_triggers(pad, want_strength);
            ds_applied_strength = want_strength;
        }
    }

    if (ds_cfg_led != ds_applied_led) {
        ds_applied_led = ds_cfg_led;
        if (ds_cfg_led != DS_LED_DEFAULT) {
            static const uint8_t rgb[][3] = {
                [DS_LED_OFF] = {0, 0, 0},
                [DS_LED_GREEN] = {0, 180, 70},
                [DS_LED_BLUE] = {30, 144, 255},
                [DS_LED_GOLD] = {255, 190, 20},
                [DS_LED_CRIMSON] = {220, 25, 40},
            };
            SDL_SetGamepadLED(pad, rgb[ds_cfg_led][0], rgb[ds_cfg_led][1], rgb[ds_cfg_led][2]);
        }
    }
}

int input_dualsense_connected(void) {
    return (int)plat_cas32(&ds_connected, 0, 0);
}

int input_dualsense_battery(int *percent, int *power_state) {
    int st = (int)plat_cas32(&ds_bat_state, 0, 0);
    int pct = (int)plat_cas32(&ds_bat_pct, 0, 0);
    if (percent) *percent = pct;
    if (power_state) *power_state = st;
    return st != PAD_POWER_NONE;
}

// The rumble worker. input_rumble only stores the newest request (rq) and wakes the worker; the worker sends it to the
// gamepad. A Bluetooth HID write can block for tens of milliseconds, and the callers are the guest thread that runs
// SendVibrationValue and the gamepad thread, so no SDL rumble call is made on them. Requests that pile up
// while the worker is in a write are dropped except the newest (Savage Wind Recomp, commit a8ad674, does the same for
// issue #730).
//
// The worker takes its own handle on the open gamepad under sdl_lock (SDL_OpenGamepad of an open pad's id returns the
// same object with its reference count raised) and releases sdl_lock before the write, so a scan_pads close of `pad`
// meanwhile only drops one reference and the object lives until the worker's SDL_CloseGamepad. SDL itself serialises
// the write with its other joystick calls (SDL_RumbleJoystick runs under the joystick lock), so the gamepad thread's
// SDL_UpdateGamepads that lands inside a slow write still waits for it; the thread that sends rumble and the game's
// poll, which reads pad_now, do not.
typedef struct { uint16_t low, high; uint32_t ms; int pending, hd; uint8_t hd_data[8]; } RumbleReq;
static PlatMutex rq_lock = PLAT_MUTEX_INIT;   // guards rq, rumble_stop and rumble_thread; taken after `lock` or sdl_lock,
                                              // never before them
static PlatCond rq_cond = PLAT_COND_INIT;
static RumbleReq rq;
static int rumble_stop;
static PlatThread *rumble_thread;
static uint64_t hd_live_until;   // rq_lock: plat_now_ns when the last HD send that was not silent runs out, 0 none
#define RUMBLE_HD_STALE_NS 250000000ull
static const uint8_t hd_silent[8] = {0x00, 0x01, 0x40, 0x40, 0x00, 0x01, 0x40, 0x40};   // both actuators at rest

static void rumble_write(uint16_t low, uint16_t high, uint32_t ms) {
    SDL_Gamepad *g = NULL;
    int triggers = input_rumble_triggers_enabled();
    plat_mutex_lock(&sdl_lock);
    if (state == 1 && pad && pad_rumble) g = SDL_OpenGamepad(SDL_GetGamepadID(pad));
    plat_mutex_unlock(&sdl_lock);
    if (!g) return;
    SDL_RumbleGamepad(g, low, high, ms);
    if (triggers) SDL_RumbleGamepadTriggers(g, high, high, ms);   // unsupported pads return false: ignored
    SDL_CloseGamepad(g);
}

// One Switch rumble output report (SDL's SwitchCommonOutputPacket_t: report 0x10, a packet number SDL fills in, then the
// left and the right actuator's four bytes) through SDL_SendGamepadEffect. A refusal (a controller SDL does not read
// through its HIDAPI driver, e.g. with the HIDAPI hints off) turns HD rumble off for this gamepad: SDL's two-motor rumble
// takes over.
static void rumble_write_hd(const uint8_t d[8]) {
    SDL_Gamepad *g = NULL;
    plat_mutex_lock(&sdl_lock);
    if (state == 1 && pad && pad_rumble) g = SDL_OpenGamepad(SDL_GetGamepadID(pad));
    plat_mutex_unlock(&sdl_lock);
    if (!g) return;
    uint8_t pkt[10] = {0x10, 0};
    memcpy(pkt + 2, d, 8);
    if (!SDL_SendGamepadEffect(g, pkt, (int)sizeof pkt) && plat_xchg32(&pad_hd, 0))
        rt_log("input: \"%s\" refused an HD rumble report (%s): rumble goes through SDL's two-motor rumble",
               SDL_GetGamepadName(g), SDL_GetError());
    SDL_CloseGamepad(g);
}

static void rumble_main(void *arg) {
    (void)arg;
    plat_mutex_lock(&rq_lock);
    for (;;) {
        while (!rq.pending && !rumble_stop) plat_cond_wait(&rq_cond, &rq_lock);
        if (!rq.pending) break;
        RumbleReq r = rq;
        rq.pending = 0;
        plat_mutex_unlock(&rq_lock);
        if (r.hd) rumble_write_hd(r.hd_data);
        else rumble_write(r.low, r.high, r.ms);
        plat_mutex_lock(&rq_lock);
    }
    plat_mutex_unlock(&rq_lock);
}

// Stops the motors and the worker at exit: a pad keeps its last request running for its duration otherwise.
static void rumble_exit(void) {
    plat_mutex_lock(&rq_lock);
    PlatThread *t = rumble_thread;
    rq = (RumbleReq){0, 0, 0, 1};
    rumble_stop = 1;
    plat_cond_signal(&rq_cond);
    plat_mutex_unlock(&rq_lock);
    if (t) plat_thread_join_ns(t, 300000000ull);   // a write stuck past this is left to the exit
}

// Drops the request that has not been sent yet (the gamepad it was for went away). A request in flight holds its own
// handle and ends by itself. Under lock.
static void rumble_cancel(void) {
    plat_mutex_lock(&rq_lock);
    rq.pending = 0;
    plat_mutex_unlock(&rq_lock);
}

// Under rq_lock: the worker, started with the first request.
static void rumble_thread_start(void) {
    if (rumble_thread || rumble_stop) return;
    rumble_thread = plat_thread_new(rumble_main, NULL, "rumble");
    if (!rumble_thread) rt_fatal("input: cannot start the rumble thread");
    atexit(rumble_exit);
}

int input_rumble(uint16_t low, uint16_t high, uint32_t ms) {
    int ok = __atomic_load_n(&rumble_ready, __ATOMIC_ACQUIRE);
    if (!ok) return 0;
    plat_mutex_lock(&rq_lock);
    rumble_thread_start();
    rq = (RumbleReq){low, high, ms, 1};
    plat_cond_signal(&rq_cond);
    plat_mutex_unlock(&rq_lock);
    return ok;
}

int input_rumble_hd_ready(void) {
    return __atomic_load_n(&rumble_ready, __ATOMIC_ACQUIRE) ? (int)plat_cas32(&pad_hd, 0, 0) : 0;
}

int input_rumble_hd(const uint8_t data[8]) {
    if (!input_rumble_hd_ready()) return 0;
    plat_mutex_lock(&rq_lock);
    rumble_thread_start();
    rq = (RumbleReq){0, 0, 0, 1, 1, {0}};
    memcpy(rq.hd_data, data, 8);
    hd_live_until = memcmp(data, hd_silent, 8) ? plat_now_ns() + RUMBLE_HD_STALE_NS : 0;
    plat_cond_signal(&rq_cond);
    plat_mutex_unlock(&rq_lock);
    return 1;
}

// The gamepad thread, a few times a second: an HD send that has not been renewed in time is silenced. The two-motor
// rumble carries its own duration; an HD report plays until the next one.
static void rumble_hd_watch(void) {
    plat_mutex_lock(&rq_lock);
    if (hd_live_until && plat_now_ns() > hd_live_until) {
        hd_live_until = 0;
        if (!rq.pending) {   // a newer request is on its way anyway
            rq = (RumbleReq){0, 0, 0, 1, 1, {0}};
            memcpy(rq.hd_data, hd_silent, 8);
            plat_cond_signal(&rq_cond);
        }
    }
    plat_mutex_unlock(&rq_lock);
}

// The Switch HD rumble encoding, written from the table and formulas in dekuNukem's Nintendo_Switch_Reverse_Engineering
// (rumble_data_table.md). Amplitude code k (0..100, 0xC8 / 2 is 1.0, the safe maximum): 2^(k/32) / 8.7 above 0.23,
// 2^(k/16) / 17 from 0.12, and a quarter octave per step below, 0.011823 at k = 2. Frequency code: 32 * log2(f / 10),
// the high band (k - 0x60) * 4 over nine bits (0x004..0x1FC, about 81..1253 Hz), the low band k - 0x40 over seven
// (0x01..0x7F, about 41..626 Hz). The low band's amplitude is (k >> 1) + 0x40 with k's low bit as bit 15, so it lends
// its top bit to the frequency byte, as the high band's frequency lends its ninth bit to the amplitude byte.
static int hd_amp_code(float a) {
    if (!(a > 0)) return 0;
    if (a > 1) a = 1;
    float k = a > 0.23f ? 32 * log2f(8.7f * a) : a > 0.12f ? 16 * log2f(17 * a) : 2 + 4 * log2f(a / 0.011823f);
    int c = (int)lroundf(k);
    return c < 1 ? (a >= 0.005f) : c > 100 ? 100 : c;
}

static int hd_freq_code(float f, int lo, int hi) {
    int c = f > 10 ? (int)lroundf(32 * log2f(f / 10)) : lo;
    return c < lo ? lo : c > hi ? hi : c;
}

void rumble_hd_encode(float amp_low, float freq_low, float amp_high, float freq_high, uint8_t out[4]) {
    int al = hd_amp_code(amp_low), ah = hd_amp_code(amp_high);
    if (!al && !ah) {
        memcpy(out, hd_silent, 4);
        return;
    }
    int hf = (hd_freq_code(freq_high, 0x61, 0xdf) - 0x60) * 4;
    int lf = hd_freq_code(freq_low, 0x41, 0xbf) - 0x40;
    int lf_amp = (al >> 1) + 0x40 + (al & 1 ? 0x8000 : 0);
    out[0] = (uint8_t)(hf & 0xff);
    out[1] = (uint8_t)(ah * 2 + (hf >> 8 & 1));
    out[2] = (uint8_t)(lf + (lf_amp >> 8 & 0x80));
    out[3] = (uint8_t)(lf_amp & 0xff);
}

// SDL gamepad sensor axes (SDL_sensor.h, a gamepad held in front of you): x to the right, y up out of the face (lying
// flat face up, +y points at the ceiling), z toward the player (out of the bottom edge). The accelerometer reads the
// push against gravity in m/s^2 (lying flat: y = +9.81); the gyro reads rad/s, counter-clockwise positive (right hand).
// Switch six-axis axes (nn::hid, as MacNativeGames' GCMotion feed and its Pro Controller HID path use them): x to the
// right, y toward the top edge (away from the player), z out of the face; acceleration as gravity reads (lying flat:
// z = -1 G). So Switch x = SDL x, Switch y = -SDL z, Switch z = SDL y: a rotation (right-handed to right-handed), so the
// gyro keeps its sense, while the acceleration is also negated (push -> gravity) and scaled to G.
void input_motion_axes(const float a[3], const float g[3], double acc[3], double gyro[3]) {
    acc[0] = -a[0] / SDL_STANDARD_GRAVITY;
    acc[1] = a[2] / SDL_STANDARD_GRAVITY;
    acc[2] = -a[1] / SDL_STANDARD_GRAVITY;
    gyro[0] = g[0];
    gyro[1] = -g[2];
    gyro[2] = g[1];
}

// Copy a controller name into cap bytes without splitting a UTF-8 sequence: a name cut mid-character would show as
// garbage in the menu and be written to totk.ini the same way.
static void copy_name(char *dst, size_t cap, const char *src) {
    if (!src) src = "";
    size_t n = strlen(src);
    if (n >= cap) {
        n = cap - 1;
        while (n > 0 && ((unsigned char)src[n] & 0xC0) == 0x80) n--;   // back off to the start of the character
    }
    memcpy(dst, src, n);
    dst[n] = 0;
}

// Under sdl_lock: the identity of src (motion_source) for the saved bias. Its name, plus a hash of SDL's serial when the pad
// reports one (Switch and PlayStation pads report their Bluetooth address), so two controllers of one model keep their
// own bias; the hash keeps the address out of totk.ini and the log, which players post with bug reports.
static void pad_identity(SDL_Gamepad *src, char *dst, size_t cap) {
    const char *name = SDL_GetGamepadName(src), *serial = SDL_GetGamepadSerial(src);
    char id[160];
    if (serial && *serial) {
        uint32_t h = 2166136261u;   // FNV-1a
        for (const char *c = serial; *c; c++) h = (h ^ (uint8_t)*c) * 16777619u;
        snprintf(id, sizeof id, "%s #%08x", name ? name : "", h);
    } else snprintf(id, sizeof id, "%s", name ? name : "");
    // Steam's virtual pad takes the name of the controller behind it but sends Steam's corrected motion: its bias
    // is its own (pad_bias_select would otherwise load the raw controller's)
    // A controller read past Steam Input sends what Steam set it to: on the Steam Controller that is motion the
    // controller already corrected, so the bias of the same controller read with Steam closed does not apply either
    if (steam_virtual(src)) strncat(id, " (Steam Input)", sizeof id - strlen(id) - 1);
    else if (steam_hidden_n && steam_hidden_id(SDL_GetGamepadID(src)))
        strncat(id, " (under Steam)", sizeof id - strlen(id) - 1);
    copy_name(dst, cap, id);
}

// Under sdl_lock, for each gamepad the sensor code sees (a first one, or one connected after another went away): the
// previous controller's bias and any attempt still collecting from it are dropped, then the bias saved in totk.ini is
// taken when gyro_bias_pad names this controller. It is taken with gyro_calibration off too: the switch only decides
// whether motion_feed subtracts it, so turning the switch on mid-run applies the saved bias.
static void pad_bias_select(SDL_Gamepad *src) {
    char id[128];
    pad_identity(src, id, sizeof id);
    motion_bias_reset(motion_global());
    const char *saved = cfg_get("TOTK_GYRO_BIAS_PAD");
    int load = saved && !strcmp(saved, id);
    const char *name = load ? SDL_GetGamepadName(src) : NULL;
    plat_mutex_lock(&lock);
    calib_pad_name[0] = 0;
    if (load) copy_name(calib_pad_name, sizeof calib_pad_name, name);
    plat_mutex_unlock(&lock);
    if (load) {
        motion_bias_load(motion_global());
        rt_log("input: gyro bias loaded from totk.ini for %s", name);
    }
}

// Under sdl_lock: the gamepad the sensors are read from, NULL without one. The open pad when it has a gyro and an
// accelerometer, or when Steam hid nothing. Otherwise (Steam's virtual pad, which has neither) the first controller
// Steam hid that has both, looked for once a RESCAN_MS. One without them is opened again at the next scans, up to
// REJECT_TRIES times in all, since a controller that just reconnected may not have its sensors registered yet; after
// that it waits until it reconnects (each open of a Switch controller runs its handshake under SDL's joystick lock).
enum { REJECT_TRIES = 5 };
static SDL_Gamepad *motion_source(void) {
    static SDL_JoystickID rejected[8];
    static int rejected_tries[8];
    if (motion_extra && !SDL_GamepadConnected(motion_extra)) {
        rt_log("input: \"%s\" (motion only) disconnected", SDL_GetGamepadName(motion_extra));
        SDL_CloseGamepad(motion_extra);
        motion_extra = NULL;
    }
    int pad_on = pad && SDL_GamepadConnected(pad);
    if (pad_path) return pad_on && has_motion(pad) ? pad : NULL;
    // Newer Steam clients give the virtual pad motion too, but already corrected by Steam (and gated by the layout's
    // gyro settings), so the bias calibrated on the raw controller would count twice and the camera drift. Under
    // Steam Input the real controller's raw sensors come first; the virtual pad's are the fallback.
    if (pad_on && has_motion(pad) && !(steam_hidden_n && steam_virtual(pad))) {
        if (motion_extra) { SDL_CloseGamepad(motion_extra); motion_extra = NULL; }
        return pad;
    }
    if (!motion_extra && steam_hidden_n && plat_now_ns() / 1000000u >= next_motion_scan) {
        next_motion_scan = plat_now_ns() / 1000000u + RESCAN_MS;
        int n = 0;
        SDL_JoystickID *ids = SDL_GetGamepads(&n), skip = pad_on ? SDL_GetGamepadID(pad) : 0;
        for (int i = 0; ids && i < n && !motion_extra; i++) {
            int seen = -1;
            for (int r = 0; r < 8 && seen < 0; r++)
                if (rejected[r] == ids[i]) seen = r;
            if (ids[i] == skip || (seen >= 0 && rejected_tries[seen] >= REJECT_TRIES) || !steam_hidden_id(ids[i]))
                continue;
            SDL_Gamepad *g = SDL_OpenGamepad(ids[i]);
            if (!g) continue;   // an open failure says nothing about sensors; retry at the next bounded scan
            if (has_motion(g)) {
                motion_extra = g;
                rt_log("input: motion from \"%s\" (%04x:%04x), the controller behind Steam Input's virtual gamepad",
                       SDL_GetGamepadName(g), SDL_GetGamepadVendor(g), SDL_GetGamepadProduct(g));
            } else {
                SDL_CloseGamepad(g);
                if (seen >= 0) rejected_tries[seen]++;
                else {
                    memmove(rejected + 1, rejected, sizeof rejected - sizeof rejected[0]);
                    memmove(rejected_tries + 1, rejected_tries, sizeof rejected_tries - sizeof rejected_tries[0]);
                    rejected[0] = ids[i];
                    rejected_tries[0] = 1;
                }
            }
        }
        SDL_free(ids);
    }
    return motion_extra ? motion_extra : pad_on ? pad : NULL;
}

// Under sdl_lock: (re)enable the sensors when the motion source changed; 1 if it has both and they are on. A source
// whose sensors are missing or would not turn on is tried again once a RESCAN_MS for as long as it stays the source: a
// controller that reconnects can be opened before SDL's driver has registered or can enable its sensors (the HIDAPI
// drivers add them once the controller's handshake or its full reports arrive), and a failure kept for the handle's
// whole life left the gyro dead until the game restarted.
static int sensors_ready(SDL_Gamepad *src) {
    static uint64_t retry_ms;
    SDL_JoystickID id = SDL_GetGamepadID(src);
    uint64_t now_ms = plat_now_ns() / 1000000u;
    if (id == sensor_pad && (sensor_ok || now_ms < retry_ms)) return sensor_ok;
    int first = id != sensor_pad;
    sensor_pad = id;
    retry_ms = now_ms + RESCAN_MS;
    if (first) {
        pad_bias_select(src);
        // Nothing drains the SDL event queue: no event per sample (the data still updates, SDL_SendJoystickSensor)
        SDL_SetEventEnabled(SDL_EVENT_GAMEPAD_SENSOR_UPDATE, false);
    }
    int has = has_motion(src);
    sensor_ok = has && SDL_SetGamepadSensorEnabled(src, SDL_SENSOR_GYRO, true) &&
                SDL_SetGamepadSensorEnabled(src, SDL_SENSOR_ACCEL, true);
    if (first) sensor_kicks = 0;
    if (sensor_ok) {
        sensor_on_ms = now_ms;
        rt_log("input: motion sensors on (gyro %.0f Hz, accelerometer %.0f Hz)%s",
               (double)SDL_GetGamepadSensorDataRate(src, SDL_SENSOR_GYRO),
               (double)SDL_GetGamepadSensorDataRate(src, SDL_SENSOR_ACCEL), first ? "" : " after a retry");
        motion_restart(motion_global());   // another controller: its own orientation, from its first reading
    } else if (first) {   // the retries stay quiet; a later success logs above
        if (has)   // after PR #1024: the SDL error, not "no sensors", when enabling them failed
            rt_log("input: \"%s\" has a gyro and an accelerometer but SDL could not turn them on (%s): the six-axis "
                   "sensor reads a controller at rest until they do", SDL_GetGamepadName(src), SDL_GetError());
        else rt_log("input: \"%s\" has no gyro and accelerometer (yet): the six-axis sensor reads a controller at rest",
                    SDL_GetGamepadName(src));
    }
    return sensor_ok;
}

// Under sdl_lock, after a read from src with its sensors on that gave all three accelerometer axes at exactly zero: no
// sample has arrived since they were turned on, since a moving or resting controller always reads gravity. A Switch Pro
// Controller or Joy-Con on a fresh Bluetooth connection does this: SDL's HIDAPI Switch driver sends the IMU enable
// subcommand once while the controller is still busy with its connection, does not check the reply, and sends it again
// only when IMU data that was flowing stops, never when none came (SetIMUEnabled and HandleFullControllerState in
// SDL_hidapi_switch.c, SDL 3.4). Until the controller reconnected the gyro was dead. Turning both sensors off and on
// sends the subcommand again; this is done once a SENSOR_STALL_MS while nothing arrives, at most SENSOR_STALL_TRIES
// times per controller.
#define SENSOR_STALL_MS 1500u
#define SENSOR_STALL_TRIES 6
static void sensors_stalled(SDL_Gamepad *src) {
    uint64_t now_ms = plat_now_ns() / 1000000u;
    if (sensor_kicks >= SENSOR_STALL_TRIES || now_ms - sensor_on_ms < SENSOR_STALL_MS) return;
    sensor_kicks++;
    SDL_SetGamepadSensorEnabled(src, SDL_SENSOR_GYRO, false);
    SDL_SetGamepadSensorEnabled(src, SDL_SENSOR_ACCEL, false);
    sensor_ok = SDL_SetGamepadSensorEnabled(src, SDL_SENSOR_GYRO, true) &&
                SDL_SetGamepadSensorEnabled(src, SDL_SENSOR_ACCEL, true);
    sensor_on_ms = now_ms;   // a failure here is retried by sensors_ready once a RESCAN_MS
    rt_log("input: \"%s\" sends no motion data %.1f s after its sensors were turned on: turned them off and on again "
           "(%d of %d)%s", SDL_GetGamepadName(src), SENSOR_STALL_MS / 1000.0, sensor_kicks, SENSOR_STALL_TRIES,
           sensor_ok ? "" : ", SDL could not turn them on again");
}

int input_motion_enabled(void) {
    static int on = -1;
    static unsigned seen;
    unsigned v = cfg_version();
    if (on < 0 || v != seen) {
        seen = v;
        on = cfg_bool("TOTK_MOTION");
    }
    return on;
}

// The gamepad thread: starts SDL, then every PAD_POLL_NS reads the gamepad (scanning for one, opening and closing
// controllers, SDL's device detection) and publishes it in pad_now, and every second pass (250 Hz) feeds the newest gyro
// and accelerometer sample into the fusion. Without a gamepad with sensors, or with motion off (TOTK_MOTION=0, live),
// nothing is fed and the six-axis sensor reads at rest. The game reads pad_now when it polls, so its input is at most
// one pass old.
#define PAD_POLL_NS 2000000ull
static void pad_main(void *arg) {
    (void)arg;
    plat_mutex_lock(&sdl_lock);
    int ok = sdl_start();
    plat_mutex_lock(&lock);
    state = ok ? 1 : 2;
    plat_mutex_unlock(&lock);
    plat_mutex_unlock(&sdl_lock);
    if (!ok) return;
    int motion = 0;
    for (unsigned n = 0;; n++) {
        PadState s = {0};
        float a[3], g[3];
        int have = 0;
        plat_mutex_lock(&sdl_lock);
        int on = pad_sample(&s);
        if (on && pad_dualsense) dualsense_update();
        if (motion && !(n & 1)) {
            SDL_Gamepad *src = motion_source();
            have = src && sensors_ready(src) && SDL_GetGamepadSensorData(src, SDL_SENSOR_ACCEL, a, 3) &&
                   SDL_GetGamepadSensorData(src, SDL_SENSOR_GYRO, g, 3);
            if (have && a[0] == 0 && a[1] == 0 && a[2] == 0) {   // nothing has arrived: no reading, not one at rest
                have = 0;
                sensors_stalled(src);
            } else if (have && sensor_kicks && sensor_kicks <= SENSOR_STALL_TRIES) {
                rt_log("input: motion data arrives after %d sensor restart(s)", sensor_kicks);
                sensor_kicks = SENSOR_STALL_TRIES + 1;   // logged; no more restarts for this controller
            }
        }
        plat_mutex_unlock(&sdl_lock);
        plat_mutex_lock(&lock);
        pad_now = s;
        pad_now_on = on;
        motion = motion_want;
        plat_mutex_unlock(&lock);
        if (have && input_motion_enabled()) {
            double acc[3], gyro[3];
            input_motion_axes(a, g, acc, gyro);
            motion_feed(motion_global(), acc, gyro, kern_now_ns());
        }
        if (n % 25 == 0) rumble_hd_watch();   // every 50 ms
        plat_wait_ns(PAD_POLL_NS);
    }
}

// Under lock: the sensors are read from now on (the gamepad thread starts with the first poll).
static void motion_request(void) {
    if (!state) start();
    if (motion_want) return;
    motion_want = 1;
    if (!input_motion_enabled()) rt_log("input: motion off (TOTK_MOTION=0); it can be turned on while the game runs");
}

void input_motion_start(void) {
    plat_mutex_lock(&lock);
    motion_request();
    plat_mutex_unlock(&lock);
}

// From the menu: takes sdl_lock (the menu may wait for an SDL call in progress, the game does not).
void input_motion_calibrate(void) {
    plat_mutex_lock(&lock);
    // The menu can run before the game starts the six-axis sensor (the title screen): the sensors start here then.
    if (input_gyro_calibration_enabled() && input_motion_enabled()) motion_request();
    int want = motion_want;
    plat_mutex_unlock(&lock);
    plat_mutex_lock(&sdl_lock);
    const char *why = NULL;
    SDL_Gamepad *src = want && state == 1 ? motion_source() : NULL;
    if (!input_gyro_calibration_enabled()) why = "gyro_calibration is off";
    else if (!input_motion_enabled()) why = "motion is off (TOTK_MOTION=0)";
    else if (state == 3) why = "the gamepad support is still starting";
    else if (state != 1) why = "no SDL gamepad support";
    else if (!src) why = "no gamepad";
    // sensors_ready here, not at the gamepad thread's next look at a new pad: that look selects the pad's bias and
    // would cancel the attempt that starts below.
    else if (!sensors_ready(src)) why = "the gamepad has no gyro and accelerometer";
    if (why) rt_log("input: calibrate gyro ignored: %s", why);
    else {
        char id[128], name[128];
        pad_identity(src, id, sizeof id);
        copy_name(name, sizeof name, SDL_GetGamepadName(src));
        plat_mutex_lock(&lock);
        memcpy(calib_pad_name, name, sizeof calib_pad_name);
        plat_mutex_unlock(&lock);
        motion_calibrate_start(motion_global(), id, kern_now_ns());
        rt_log("input: gyro calibration started on %s", name);
    }
    plat_mutex_unlock(&sdl_lock);
}

int input_gyro_calibration_enabled(void) { return motion_calibration_enabled(); }

int input_motion_calib_state(char *pad, size_t cap) {
    plat_mutex_lock(&lock);
    int st = motion_want && state == 1 ? motion_calib_poll(motion_global(), kern_now_ns()) : MOTION_CALIB_NONE;
    if (pad && cap) snprintf(pad, cap, "%s", calib_pad_name);
    plat_mutex_unlock(&lock);
    return st;
}
