"""Check how keyboard, mouse, gamepad and script become the one controller the game sees (runtime/input.c with
input_keys.c, mouse_stick.c and input_wheel.c), without a window, a gamepad or a game.

python tests/input_check.py --cc clang
    runs the checks, then plants faults in copies of the sources and expects the checks to notice each one.
python tests/input_check.py --cc clang --against <runtime folder from before input_keys.c>
    instead plays the same random presses, turns of the mouse, menus and settings through the old input.c, and compares
    what the game gets and what the rest of the port is told in every poll.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'runtime'
FILES = ('input_parts.h', 'input_keys.c', 'mouse_stick.c', 'input_wheel.c', 'input.c')
VULKAN = 'typedef void *VkInstance, *VkPhysicalDevice, *VkDevice, *VkQueue, *VkCommandBuffer, *VkImage, *VkImageView; typedef int VkFormat; typedef struct { int width, height; } VkExtent2D;\n'

HOST = r'''
#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "anim_player.h"
#include "bench_flight.h"
#include "cfg.h"
#include "coop_chat.h"
#include "coop_core.h"
#include "descend.h"
#include "freecam_input.h"
#include "gameplay_tweaks.h"
#include "host.h"
#include "hotkeys.h"
#include "input.h"
#include "input_map.h"
#include "input_script.h"
#include "input_wsys.h"
#include "inv_cam.h"
#include "map_chests.h"
#include "map_hints.h"
#include "map_fog.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include "problem_report.h"
#include "ui/menu.h"
#include "ui_layout.h"
#include "zgw_play.h"
#include "zgw_wheel.h"
static uint64_t now = 5000000000ull;
static char did[1 << 14], told[1 << 16];     // what the rest of the port was told, each with ';' behind it, and the log
static void add(char *to, size_t cap, const char *f, va_list a) { size_t n = strlen(to); if (n + 400 < cap) vsnprintf(to + n, 399, f, a); }
static void act(const char *f, ...) { va_list a; va_start(a, f); add(did, sizeof did, f, a); va_end(a); }
void rt_log(const char *f, ...) { va_list a; va_start(a, f); add(told, sizeof told, f, a); va_end(a); if (strlen(told) + 500 < sizeof told) strcat(told, "\n"); }
// Settings; the long ones are bind_ lines
static struct { char name[32], *value; } settings[80];
static unsigned version;
static int built;
static const char *find(const char *k) { for (int i = 0; i < 80 && *settings[i].name; i++) if (!strcmp(settings[i].name, k + 5)) return settings[i].value; return NULL; }
static void set(const char *name, const char *value) { int i = 0; while (*settings[i].name && strcmp(settings[i].name, name)) i++; snprintf(settings[i].name, 32, "%s", name); free(settings[i].value); settings[i].value = value ? strcpy(malloc(strlen(value) + 1), value) : NULL; version++; }
static const char *usual(const char *k) { return !strcmp(k, "TOTK_MOUSE_SENS") ? "1" : !strcmp(k, "TOTK_WALK_SCALE") ? "0.51" : !strcmp(k, "TOTK_MOUSE_CAMERA") ? "on" : !strcmp(k, "TOTK_WALK_KEY") || !strcmp(k, "TOTK_CURSOR_KEY") ? "none" : ""; }
const char *cfg_get(const char *k) { return find(k); }
const char *cfg_value(const char *k) { const char *v = find(k); return v ? v : usual(k); }
static CfgMeta scale_meta;
const CfgMeta *cfg_meta(const char *k) { scale_meta.def = usual(k); return &scale_meta; }
int cfg_bool(const char *k) { return !strcmp(cfg_value(k), "1"); }
double cfg_double(const char *k) { const char *v = cfg_value(k); char *end; double d = strtod(v, &end); return end == v || *end ? atof(usual(k)) : d; }
unsigned cfg_version(void) { return version; }
uint64_t plat_now_ns(void) { return now; }
static int locked, wrong;
void plat_mutex_lock(PlatMutex *m) { (void)m; if (locked++) wrong++; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; if (--locked) wrong++; }
GfxStats gfx_counters;
// The window
static uint8_t keys[KEY_COUNT];
static int front = 1, captured, pointer_over, escape, mouse[2], wheel, flips;
static unsigned generation, travel;
int ikb_foreground(void) { return front; }
static int leaks;   // the window tells of keys that are not meant for it
int ikb_down(int k) { if (flips && k == KEY_MOUSE_L) { flips = 0; captured = !captured; generation += (unsigned)captured; } return (front || leaks) && keys[k]; }
int ikb_escape(void) { return front && escape; }
int ikb_captured(void) { return captured; }
unsigned ikb_capture_generation(void) { return generation; }
void ikb_mouse_take(int32_t *x, int32_t *y) { *x = mouse[0]; *y = mouse[1]; mouse[0] = mouse[1] = 0; }
uint32_t ikb_mouse_travel(void) { return travel; }
int32_t ikb_wheel_take(void) { int n = wheel; wheel = 0; return n; }
int ikb_pointer(float *x, float *y) { *x = *y = 0.5f; return pointer_over; }
void ikb_cursor_update(void) { act("cursor %d;", input_cursor_allowed()); }
void ikb_menu_closed(void) { act("menu closed;"); }
// The gamepad: what SDL would have, by place, sticks with y down
static uint8_t pad_keys[PAD_COUNT + 1];
static int16_t axes[6];
static int pad_there;
// The mouse as the camera and the wheels take it
static int direct = 1, direct_active, shakes;
int input_direct_mouse_enabled(void) { return direct; }
int input_direct_mouse_active(void) { return direct_active; }
int input_direct_mouse_shake(void) { return shakes; }
void input_direct_mouse_radial(int32_t dx, int32_t dy, float s, float cursor[2], int32_t out[2]) { cursor[0] += dx * s; cursor[1] -= dy * s; act("radial %g %g;", cursor[0], cursor[1]); out[0] = (int32_t)cursor[0] * 100; out[1] = (int32_t)cursor[1] * 100; }
void input_direct_mouse_row(int32_t dx, float s, uint64_t t, InputMouseRow *row, int32_t out[2]) { row->pushes += dx; act("row %d %g %llu;", row->pushes, s, (unsigned long long)t); out[0] = row->pushes * 50; out[1] = 0; }
static float cam_speed = 1;
float cam_speed_applied(void) { return cam_speed; }
// The script and the recorder
static uint64_t script_buttons;
static int script_stick, script_mouse[2], script_wheel, script_lately;
void script_play(uint64_t *b, int32_t l[2], int32_t r[2]) { (void)r; *b |= script_buttons; if (script_stick) l[0] = script_stick, l[1] = 0; }
void script_mouse_take(int32_t m[2]) { m[0] = script_mouse[0], m[1] = script_mouse[1]; script_mouse[0] = script_mouse[1] = 0; }
int script_mouse_lately(void) { return script_lately; }
int32_t script_wheel_take(void) { int n = script_wheel; script_wheel = 0; return n; }
void record_play(uint64_t b, const int32_t l[2], const int32_t r[2]) { act("record %llx %d %d %d %d;", (unsigned long long)b, l[0], l[1], r[0], r[1]); }
void record_mouse(int32_t x, int32_t y) { act("record mouse %d %d;", x, y); }
void record_wheel(int32_t n) { act("record wheel %d;", n); }
void record_end(void) { act("record end;"); }
// The game's screens
static int on_map, dialogue, shortcut, strip, camera_open, in_menu, pointer, flying;
int menu_cursor_map(void) { return on_map; }
int menu_cursor_dialogue(void) { return dialogue; }
int menu_cursor_shortcut(void) { return shortcut; }
int menu_cursor_strip(void) { return strip; }
int menu_cursor_camera(void) { return camera_open; }
int menu_cursor_menu(void) { return in_menu; }
int menu_cursor_pointer(void) { return pointer; }
void menu_cursor_poll(uint64_t *b) { act("cursor poll %llx;", (unsigned long long)*b); if (*b & 1) *b |= 1ull << B_PLUS; }
int freecam_state(void) { return flying ? FREECAM_MOVE : FREECAM_OFF; }
void freecam_wheel(int n) { act("zoom %d;", n); }
// The rest of the port
static int menu_open, needs_mouse, tweaks_map, tweaks_strip, saves, loads, flight_on, lies, lost, tweak_active;
int menu_is_open(void) { return menu_open; }
void menu_toggle(void) { act("toggle;"); }
void menu_perf_cycle(void) { act("overlay;"); }
int gameplay_tweaks_capture_needed(void) { return needs_mouse; }
int gameplay_tweaks_map_zoom(void) { return tweaks_map; }
int gameplay_tweaks_strip_wheel(uint64_t b) { act("strip wheel %llx;", (unsigned long long)b); return tweaks_strip; }
void gameplay_tweaks_reset(void) { act("reset;"); }
static unsigned sum_of(const uint8_t *d) { unsigned n = 0; for (int i = 0; i < KEY_COUNT; i++) if (d[i]) n = n * 131 + (unsigned)i; return n; }
void gameplay_tweaks_prepare_keys(uint8_t *d, uint64_t b) { act("prepare %u %llx;", sum_of(d), (unsigned long long)b); d[KEY_X] = 0; }
void gameplay_tweaks_apply(uint64_t f, int active, uint64_t *b, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry) { (void)f; tweak_active = active; act("tweaks %d %llx %d %d %d %d;", active, (unsigned long long)*b, *lx, *ly, *rx, *ry); }
void problem_report_input(uint64_t b, const int32_t l[2], const int32_t r[2]) { act("report %llx %d %d;", (unsigned long long)b, l[0], r[1]); }
int quicksave_on(void) { return saves; }
void quicksave_keys(uint8_t *d, int ok) { act("save keys %u %d;", sum_of(d), ok); d[KEY_F5] = 0; }
int quicksave_busy(void) { return loads; }
int quicksave_poll(uint64_t *b, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry) { act("quicksave %llx;", (unsigned long long)*b); if (!loads) return 0; *b = 1ull << B_PLUS; *lx = *ly = *rx = *ry = 0; return 1; }
void inv_armor_keys(uint8_t *d) { act("armor keys;"); d[KEY_ENTER] = 0; }
static int looking, armor_page, item_page, item_popup;
int inv_look_open(void) { return looking; }
void inv_look_wheel(int n) { act("look wheel %d;", n); }
int inv_armor_drawn(void) { return armor_page; }
int inv_items_drawn(void) { return item_page; }
int inv_items_popup(void) { return item_popup; }
void inv_armor_wheel(int n) { act("pouch wheel %d;", n); }
void inv_armor_input(uint64_t *b, int32_t l[2], int32_t r[2]) { (void)r; act("inventory %llx %d;", (unsigned long long)*b, l[0]); }
void hotkeys_take(uint8_t *d) { if (d) act("hotkeys %u;", sum_of(d)), d[KEY_F9] = 0; else act("no keys;"); }
static int keys_untold;
static unsigned places(const HotInput *in) { unsigned n = 0; for (int i = 0; i <= PAD_COUNT; i++) n |= (unsigned)(in->pad[i] != 0) << i; return n; }
uint32_t hotkeys_run(int stage, const HotInput *in, int off, uint64_t *b, int32_t l[2]) { act("run %d %x %llx %d %d %d %llx %d;", stage, places(in), (unsigned long long)in->scripted, in->layout, in->keys && !keys_untold, off, (unsigned long long)*b, l[0]); if (stage == HOT_PLAY) *b &= ~(1ull << B_STICK_R); return 1u << stage; }
void hotkeys_act(uint32_t p) { act("act %x %d;", p, locked); }
void hotkeys_chat(uint8_t *d) { memset(d, 0, CHAT_KEYS); d[2] = 1; }
int key_setting(HotSetting *s) { const char *v = cfg_value(s->name); return strcasecmp(v, "none") ? input_key_id(v) : KEY_NONE; }
uint32_t combo_setting(HotSetting *s) { (void)s; return 0; }
uint64_t freecam_input_step(const HotInput *in, const int16_t t[2], float turn, int off, uint64_t *b, int32_t l[2], int32_t r[2]) { act("freecam %x %d %d %.4f %d %llx %d %d;", places(in), t[0], t[1], turn, off, (unsigned long long)*b, l[0], r[0]); if (flying && !off) *b = 0; return 7; }
void freecam_input_act(uint64_t t) { act("fly %llu %d;", (unsigned long long)t, locked); }
void coop_chat_quick_keys(int k) { act("quick %d;", k); }
void coop_chat_keys(const uint8_t d[CHAT_KEYS], int ok) { act("chat %d%d%d %d;", d[0], d[1], d[2], ok); }
unsigned (coop_down_token)(void) { return (unsigned)lies; }
int (coop_lost_down)(void) { return lost; }
void zgw_wheel_input(uint64_t *b, int ok) { act("poses %llx %d;", (unsigned long long)*b, ok); }
static uint64_t sprint;
uint64_t tap_sprint_input(uint64_t b, const int32_t l[2], int ok) { act("sprint %llx %d %d;", (unsigned long long)b, l[0], ok); return sprint; }
static uint64_t let_go, between;   // what a tap and a faster menu take from the game
uint64_t tap_hold_input(uint64_t b, int ok) { act("holds %llx %d;", (unsigned long long)b, ok); return b & ~let_go; }
void menu_repeat_poll(uint64_t *b, int32_t l[2]) { act("repeat %llx %d;", (unsigned long long)*b, l[0]); *b &= ~between; }
void zgw_play_step(int b) { act("play %d;", b); }
void anim_live(void) {}
void map_chests_poll(void) { act("chests;"); }
uint64_t map_hints_buttons(uint64_t b, uint64_t now) { (void)now; act("hints;"); return b; }
void map_fog_poll(void) { act("fog;"); }
void ui_layout_frame(void) {}
void menu_ui_over_poll(void) {}
void descend_input(uint64_t *b) { act("descend %llx;", (unsigned long long)*b); }
int bench_flight_active(void) { return flight_on; }
#include "input_map.c"
'''

GAMEPAD = r'''
#include "gamepad.h"
int gamepads_start(void) { return strcmp(cfg_value("TOTK_INPUT"), "none") != 0; }
int gamepad_layout(void) { return input_pad_layout_pick(cfg_value("TOTK_PAD_LAYOUT"), 0); }
int gamepad_read(GamepadNow *g) {
    memset(g, 0, sizeof *g);
    if (!pad_there || !gamepads_start()) return 0;
    memcpy(g->held, pad_keys, sizeof pad_keys);
    for (int i = 0; i < 2; i++) g->left[i] = axes[i], g->right[i] = axes[2 + i], g->trigger[i] = axes[4 + i];
    return 1;
}
'''

CHECKS = r'''
static int failed;
#define CHECK(x) do { if (!(x)) { failed++; printf("line %d: %s   (%llx %d %d %d %d; %s)\n", __LINE__, #x, (unsigned long long)b, l[0], l[1], r[0], r[1], did); } } while (0)
#define SAW(x) CHECK(strstr(did, x))
#define NOT(x) CHECK(!strstr(did, x))
#define BIT(x) (1ull << (x))
static uint64_t b;
static int32_t l[2], r[2];
static void go(void) { did[0] = 0; now += 16000000; gfx_counters.frames++; input_poll(&b, &l[0], &l[1], &r[0], &r[1]); }
static void rest(void) {   // everything let go, and time for whatever waits
    memset(keys, 0, sizeof keys); memset(pad_keys, 0, sizeof pad_keys); memset(axes, 0, sizeof axes);
    script_buttons = 0; script_stick = script_lately = 0; mouse[0] = mouse[1] = wheel = shakes = 0;
    on_map = dialogue = shortcut = strip = camera_open = in_menu = pointer = flying = 0;
    for (int i = 0; i < 3; i++) now += 2000000000, go();
}
static void hold_mouse(int on) { captured = on; generation += on != 0; }

static void bindings(void) {
    built = input_map.of[B_A].nkeys; go(); go();
    keys[KEY_SPACE] = 1; go(); uint64_t usual_b = b; keys[KEY_SPACE] = 0;
    set("BIND_A", "key:space"); keys[KEY_SPACE] = 1; go(); CHECK(b & BIT(B_A)); (void)usual_b;
    input_map_bind("A", "key:g");                // a marker: any building anew removes it
    set("OTHER", "5"); go(); CHECK(!(b & BIT(B_A)));                      // another setting changed
    set("BIND_SHAKE", "key:y"); go(); CHECK(b & BIT(B_A));                // the last action counts as the first does
    char wide[9000]; memset(wide, ' ', sizeof wide); memcpy(wide, "key:space,", 10); strcpy(wide + 8900, "none");
    set("BIND_A", wide); go(); CHECK(b & BIT(B_A));
    input_map_bind("A", "key:g"); wide[8900] = 'N'; set("BIND_A", wide); go(); CHECK(!(b & BIT(B_A)));   // past what is read of a line
    memcpy(wide + 4000, "key:t", 5); wide[8900] = 0; set("BIND_A", wide); go(); CHECK(b & BIT(B_A));       // far along, but read
    input_map_bind("A", "key:g"); set("BIND_A", NULL); go(); CHECK(b == usual_b);                         // gone: the default
    InputMap shown; set("BIND_B", "key:space"); input_map_snapshot(&shown); CHECK(shown.of[B_B].nkeys == 1 && shown.of[B_B].keys[0] == KEY_SPACE);
    set("BIND_B", "key:t"); set("BIND_A", "key:g"); go(); set("BIND_B", "key:g"); set("BIND_A", "key:t"); keys[KEY_SPACE] = 0; keys[KEY_G] = 1; go();
    CHECK(b == BIT(B_B)); keys[KEY_G] = 0;                                 // the same lines, the other way round
    set("BIND_A", NULL); set("BIND_B", NULL); set("BIND_SHAKE", NULL); rest();
}

static void gamepad(void) {
    pad_there = 1; pad_keys[PAD_SOUTH] = 1; axes[0] = 32767; axes[3] = 32767; go();
    CHECK(b == (BIT(B_A) | BIT(B_PLUS) | BIT(B_SL_RIGHT) | BIT(B_SR_DOWN)) && l[0] == 32767 && !l[1] && !r[0] && r[1] == -32767 && !input_kbm_last());
    set("PAD_LAYOUT", "nintendo"); go(); CHECK(b & BIT(B_B) && !(b & BIT(B_A))); set("PAD_LAYOUT", NULL);
    keys[KEY_SPACE] = 1; go(); CHECK(!input_kbm_last());                    // both: the gamepad
    rest(); keys[KEY_SPACE] = 1; go(); CHECK(input_kbm_last()); keys[KEY_SPACE] = 0;
    axes[1] = 16000; go(); CHECK(input_kbm_last() && l[1] < -14000 && !(b & BIT(B_SL_DOWN))); axes[1] = 0;     // a push below half way
    axes[2] = -20000; go(); CHECK(!input_kbm_last() && b & BIT(B_SR_LEFT));
    set("STICK_DEADZONE", "50"); axes[2] = -16000; go(); CHECK(!r[0]); set("RSTICK_DEADZONE", "0"); go(); CHECK(r[0] == -16000);
    set("STICK_DEADZONE", NULL); set("RSTICK_DEADZONE", NULL); axes[2] = 0;
    axes[1] = -32768; go(); CHECK(l[1] == 32767); axes[1] = 0;
    axes[0] = 9000; keys[KEY_W] = 1; go(); CHECK(l[0] == 0 && l[1] == 32767); axes[1] = 0; keys[KEY_W] = 0; axes[0] = 0;    // the longer push
    uint64_t pb; int32_t px, py; pad_keys[PAD_EAST] = 1; axes[0] = 20000; keys[KEY_SPACE] = 1; CHECK(input_pad_read(&pb, &px, &py) && pb == BIT(B_B) && px > 19000 && !py);
    double percent[2]; axes[3] = -32767; CHECK(input_pad_stick_percent(percent) && fabs(percent[0] - 61.04) < 0.01 && percent[1] == 100);
    pad_there = 0; CHECK(!input_pad_read(&pb, &px, &py) && !pb && !px && !input_pad_stick_percent(percent) && !percent[0] && !percent[1]);
    pad_there = 1; axes[4] = 1234; axes[5] = 777; go(); SAW("run 0 4 0 1 0 0 "); SAW("freecam 4 1234 777"); SAW("run 0 4 0 "); rest();
}

static void keyboard(void) {
    CHECK(!strstr(told, "walk key"));
    set("BIND_ZL", "key:lshift"); set("WALK_KEY", "lctrl"); set("CURSOR_KEY", "g"); set("BIND_X", "key:g"); set("BIND_R", "key:f5,key:f9"); set("BIND_B", "key:enter");
    keys[KEY_W] = keys[KEY_LSHIFT] = 1; go(); CHECK(b == (BIT(B_ZL) | BIT(B_SL_UP)) && l[1] == 32767);
    keys[KEY_LCTRL] = 1; go(); CHECK(l[1] == 16711 && b & BIT(B_SL_UP)); SAW("tweaks 0");
    set("WALK_SCALE", "0.3"); go(); CHECK(l[1] == 9830 && !(b & BIT(B_SL_UP)));
    set("WALK_SCALE", "0.95"); go(); CHECK(l[1] == 16711); set("WALK_SCALE", "0.1"); go(); CHECK(l[1] == 16711); set("WALK_SCALE", "half"); go(); CHECK(l[1] == 16711);
    CHECK(strstr(told, "input: walk key lctrl, keyboard sticks at 51% of their tilt (mouse and gamepad unchanged)") && strstr(told, "at 30% of"));
    set("WALK_KEY", "none"); go(); CHECK(l[1] == 32767); CHECK(strstr(told, "input: walk key off, "));
    keys[KEY_UP] = 1; set("BIND_RSTICK_UP", "key:up"); set("WALK_KEY", "lctrl"); go(); CHECK(r[1] == 16711); set("WALK_KEY", NULL); set("BIND_RSTICK_UP", NULL);
    rest(); keys[KEY_G] = 1; go(); CHECK(!b); set("CURSOR_KEY", NULL); go(); CHECK(b == BIT(B_X)); rest();
    keys[KEY_F9] = 1; go(); CHECK(!b); keys[KEY_F9] = 0; keys[KEY_F5] = 1; go(); CHECK(b == BIT(B_R)); saves = 1; go(); CHECK(!b); SAW("save keys 65 1;"); keys[KEY_F5] = 0;
    keys[KEY_ENTER] = 1; go(); CHECK(!b); keys[KEY_ENTER] = 0;
    input_block(1); go(); NOT("armor keys"); SAW("save keys 0 0;"); input_block(0); rest(); saves = 0;
    leaks = 1; front = 0; keys[KEY_W] = 1; go(); CHECK(!b && !l[1]); leaks = 0; SAW("no keys"); SAW("run 2 0 0 1 0"); front = 1; go(); SAW("run 2 0 0 1 1"); rest();
    // Items by A and D with the mouse camera off, and by the wheel with the mouse held
    NOT("prepare"); set("MOUSE_SENS", "0"); go(); SAW("prepare"); SAW("tweaks 1"); needs_mouse = 1; go(); NOT("prepare"); SAW("reset"); needs_mouse = 0;
    menu_open = 1; input_menu(1); go(); NOT("prepare"); SAW("tweaks 0"); menu_open = 0; input_menu(0); set("MOUSE_SENS", NULL); rest();
    hold_mouse(1); keys[KEY_X] = 1; set("BIND_Y", "key:x"); go(); SAW("prepare"); SAW("tweaks 1"); CHECK(!b); hold_mouse(0); go(); CHECK(b == BIT(B_Y)); set("BIND_Y", NULL); rest();
    set("BIND_ZL", NULL); set("BIND_X", NULL); set("BIND_R", NULL); set("BIND_B", NULL);
}

static void mouse_buttons(void) {
    set("BIND_ZR", "key:mouse_l"); set("BIND_ZL", "key:mouse_r"); set("BIND_L", "key:mouse_x1"); set("BIND_R", "key:mouse_x2");
    keys[KEY_MOUSE_L] = 1; go(); CHECK(!b);                                 // the pointer is free
    hold_mouse(1); go(); CHECK(!b); go(); CHECK(!b); keys[KEY_MOUSE_R] = 1; go(); CHECK(b == BIT(B_ZL));   // the click that took hold
    keys[KEY_MOUSE_L] = 0; go(); keys[KEY_MOUSE_L] = 1; go(); CHECK(b == (BIT(B_ZL) | BIT(B_ZR)));
    generation++; go(); CHECK(!b); rest();                                  // let go and taken again between two polls
    keys[KEY_MOUSE_L] = 1; go(); CHECK(b == BIT(B_ZR)); flips = 1; go(); CHECK(!b);   // let go in the middle of reading
    keys[KEY_MOUSE_R] = 1; flips = 1; go(); CHECK(!b); go(); CHECK(!b); keys[KEY_MOUSE_R] = 0; keys[KEY_MOUSE_L] = 0; go(); keys[KEY_MOUSE_L] = 1; go(); CHECK(b == BIT(B_ZR)); rest();
    keys[KEY_MOUSE_L] = keys[KEY_MOUSE_X1] = 1; hold_mouse(0); go(); CHECK(!b); pointer = 1; go(); CHECK(!b); pointer_over = 1; go(); CHECK(b == BIT(B_L)); pointer_over = 0;
    rest(); hold_mouse(1); go();
    // Clicks on the map and in a dialogue mean one thing until they are let go
    on_map = 1; keys[KEY_MOUSE_L] = 1; go(); CHECK(b == BIT(B_ZR)); set("MAP_CLICK", "1"); go(); CHECK(b == BIT(B_ZR)); keys[KEY_MOUSE_L] = 0; go();
    keys[KEY_MOUSE_L] = 1; go(); CHECK(b == (BIT(B_A) | BIT(B_PLUS))); on_map = 0; go(); CHECK(b & BIT(B_A) && !(b & BIT(B_ZR))); keys[KEY_MOUSE_L] = 0; go();
    keys[KEY_MOUSE_L] = 1; go(); dialogue = 1; go(); CHECK(b == BIT(B_ZR)); keys[KEY_MOUSE_L] = 0; go(); keys[KEY_MOUSE_L] = 1; go(); CHECK(b == BIT(B_B));
    keys[KEY_MOUSE_R] = 1; go(); CHECK(b == (BIT(B_A) | BIT(B_B) | BIT(B_PLUS))); dialogue = 0; go(); CHECK(b == (BIT(B_A) | BIT(B_B) | BIT(B_PLUS)));
    rest(); keys[KEY_MOUSE_R] = 1; on_map = 1; go(); CHECK(b == BIT(B_ZL)); rest();
    keys[KEY_MOUSE_X1] = 1; on_map = dialogue = 1; go(); CHECK(b == BIT(B_L)); rest();
    set("BIND_ZR", NULL); set("BIND_ZL", NULL); set("BIND_L", NULL); set("BIND_R", NULL); set("MAP_CLICK", NULL); hold_mouse(0); rest();
}

static void devices(void) {
    pad_there = 1; pad_keys[PAD_SOUTH] = 1; go(); CHECK(!input_kbm_last()); rest(); CHECK(!input_kbm_last());
    travel += 5; go(); CHECK(!input_kbm_last()); travel += 5; go(); CHECK(!input_kbm_last()); travel += 6; go(); CHECK(input_kbm_last());
    // Gamepad only: the keyboard and the mouse do nothing, but not when there is no gamepad
    hold_mouse(1); set("GAMEPAD_ONLY", "1"); go(); CHECK(!input_kbm_last() && !input_cursor_allowed() && !input_gameplay_active()); SAW("reset"); SAW("cursor 0;"); go(); NOT("cursor 0;");
    keys[KEY_W] = 1; travel += 60; go(); CHECK(!l[1] && !input_kbm_last()); SAW("hotkeys "); NOT("hotkeys 0;"); NOT("armor keys"); NOT("cursor poll"); SAW("run 2 0 0 1 0"); pad_keys[PAD_SOUTH] = 1; go(); CHECK(b == BIT(B_A)); pad_keys[PAD_SOUTH] = 0;
    direct = 0; go(); mouse[0] = 500; go(); CHECK(!r[0] && !mouse[0]); script_lately = 1; script_mouse[0] = 40; go(); CHECK(r[0] > 5000); script_lately = 0; direct = 1; go();
    pad_there = 0; go(); CHECK(l[1] == 32767 && input_kbm_last()); SAW("cursor 1;"); set("GAMEPAD_ONLY", NULL); go(); hold_mouse(0); rest();
    // Whether the mouse may be held
    CHECK(input_cursor_allowed()); set("MOUSE_SENS", "0"); CHECK(!input_cursor_allowed()); needs_mouse = 1; CHECK(input_cursor_allowed()); needs_mouse = 0;
    set("MOUSE_SENS", "-3"); CHECK(!input_cursor_allowed()); set("MOUSE_SENS", NULL); pointer = 1; CHECK(!input_cursor_allowed()); pointer = 0;
    set("INPUT", "none"); CHECK(!input_cursor_allowed()); set("INPUT", "auto"); CHECK(input_cursor_allowed()); set("INPUT", NULL); set("MOUSE_CAMERA", "OFF"); CHECK(!input_cursor_allowed());
    // auto: the gamepad frees the mouse, a press takes it back, a movement does not
    set("MOUSE_CAMERA", "Auto"); CHECK(input_cursor_allowed()); pad_there = 1; axes[0] = 30000; go(); CHECK(!input_cursor_allowed()); SAW("cursor 0;"); CHECK(strstr(told, "the gamepad is in use, the cursor is free"));
    axes[0] = 0; travel += 100; go(); CHECK(!input_cursor_allowed() && input_kbm_last()); keys[KEY_W] = 1; axes[0] = 30000; go(); CHECK(!input_cursor_allowed()); axes[0] = 0; go(); CHECK(!input_cursor_allowed());
    keys[KEY_W] = 0; go(); keys[KEY_W] = 1; go(); CHECK(input_cursor_allowed()); SAW("cursor 1;"); CHECK(strstr(told, "a key or mouse button, the mouse camera has the cursor again"));
    axes[0] = 30000; go(); set("MOUSE_CAMERA", "on"); go(); SAW("cursor 1;"); set("MOUSE_CAMERA", "auto"); axes[0] = 0; go(); CHECK(input_cursor_allowed()); set("MOUSE_CAMERA", "nonsense"); CHECK(input_cursor_allowed()); set("MOUSE_CAMERA", NULL);
    hold_mouse(1); CHECK(input_gameplay_active()); front = 0; CHECK(!input_gameplay_active()); front = 1; captured = 0; CHECK(!input_gameplay_active()); captured = 1; input_block(1); CHECK(!input_gameplay_active() && !input_cursor_allowed());
    input_block(0); CHECK(input_cursor_allowed() && !input_gameplay_active()); input_menu(1); CHECK(!input_cursor_allowed()); input_menu(0); hold_mouse(0); rest(); pad_there = 0;
}

static void holders(void) {
    keys[KEY_SPACE] = 1; go(); uint64_t play = b; CHECK(play);
    input_menu(1); go(); CHECK(!b); uint64_t ub; int32_t n; input_poll_ui(&ub, &n, &n, &n, &n); CHECK(ub == play);     // the text entry's own look
    keys[KEY_SPACE] = 0; go(); keys[KEY_SPACE] = 1; did[0] = 0; input_menu(0); SAW("menu closed;cursor 1;"); go(); CHECK(!b); SAW("run 2 0 0 1 1 1 "); keys[KEY_SPACE] = 0; go(); keys[KEY_SPACE] = 1; go(); CHECK(b == play);
    did[0] = 0; input_block(1); SAW("reset;cursor 0;"); go(); CHECK(!b); input_block(0); set("WALK_KEY", "lctrl"); set("WALK_SCALE", "0.2"); keys[KEY_SPACE] = 0; keys[KEY_W] = keys[KEY_LCTRL] = 1;
    told[0] = 0; for (int i = 0; i < 62; i++) { go(); CHECK(!l[1]); } go();
    keys[KEY_LCTRL] = keys[KEY_W] = 0; pad_there = 1; go(); axes[0] = 9000; input_block(1); go(); input_block(0); go(); CHECK(!l[0]); axes[0] = 0; go(); axes[0] = 9000; go(); CHECK(l[0]); axes[0] = 0; pad_there = 0; go(); keys[KEY_LCTRL] = keys[KEY_W] = 1; go(); CHECK(l[1] == 6553);      // a second, and not for ever
    CHECK(strstr(told, "input: the text entry closed 1 s ago and input is still held (buttons 0x10, sticks 0 6553 0 0); the game gets it from now on")); set("WALK_KEY", NULL); set("WALK_SCALE", NULL); rest();
    input_block(1); input_menu(1); input_menu(0); go(); keys[KEY_SPACE] = 1; go(); CHECK(!b); input_block(0); keys[KEY_SPACE] = 0; go(); keys[KEY_SPACE] = 1; go(); CHECK(b == play); rest();
    pad_there = 1; pad_keys[PAD_START] = pad_keys[PAD_BACK] = 1; go(); SAW("toggle;"); CHECK(!b); SAW("run 2 600 0 1 1 1 "); go(); NOT("toggle;"); rest();
    pad_keys[PAD_LSTICK] = pad_keys[PAD_RSTICK] = 1; go(); SAW("overlay;"); go(); NOT("overlay;"); input_menu(1); menu_open = 1; go(); input_menu(0); menu_open = 0; go(); NOT("overlay;"); rest();
    input_menu(1); menu_open = 1; pad_keys[PAD_LSTICK] = pad_keys[PAD_RSTICK] = 1; go(); NOT("overlay;"); menu_open = 0; input_menu(0); rest(); pad_there = 0;
    // A quick load, a benchmark flight, a fallen Link
    loads = 1; keys[KEY_SPACE] = 1; input_menu(1); go(); CHECK(b == BIT(B_PLUS)); NOT("cursor poll"); NOT("descend"); input_menu(0); loads = 0; rest(); loads = 1; go(); NOT("cursor poll"); SAW("descend"); loads = 0; rest(); go(); SAW("cursor poll"); SAW("descend"); SAW("quicksave");
    input_block(1); go(); NOT("quicksave"); NOT("cursor poll"); input_block(0); rest();
    keys[KEY_SPACE] = keys[KEY_W] = 1; flight_on = 1; go(); CHECK(!b && !l[1]); flight_on = 0; lies = 1; go(); CHECK(!b && !l[1]); SAW("play 1;"); lies = 0; go(); CHECK(b && l[1] && input_buttons_last() == b); rest();
}

static void sticks(void) {
    set("BIND_SHAKE", "key:t"); keys[KEY_T] = 1; go(); CHECK(r[0] == -32767); keys[KEY_T] = 0; int turns = 0, side = r[0], polls = 1;
    do { go(); polls++; turns += r[0] == -side; if (r[0]) side = r[0]; } while (r[0] && polls < 200); CHECK(turns == 11 && polls == 51);
    keys[KEY_T] = 1; for (int i = 0; i < 100; i++) { go(); CHECK(abs(r[0]) == 32767); } keys[KEY_T] = 0; go(); CHECK(!r[0]);
    keys[KEY_T] = 1; go(); for (int i = 0; i < 4; i++) go(); keys[KEY_T] = 0; go(); int before = r[0]; keys[KEY_T] = 1; go(); CHECK(r[0] == before); rest();   // again while it goes on
    keys[KEY_RIGHT] = 1; set("BIND_RSTICK_DOWN", "key:down"); keys[KEY_DOWN] = 1; shakes = 1; go(); CHECK(r[0] == 32767 && !r[1]); shakes = -1; go(); CHECK(r[0] == -32767); rest(); set("BIND_SHAKE", NULL); set("BIND_RSTICK_DOWN", NULL);
    // The mouse as a stick: a speed, for as long as the frame lasts. 3000 counts a second are a full tilt
    direct = 0; hold_mouse(1); go(); go(); mouse[0] = 24; go(); CHECK(r[0] == 16384 && !r[1]); gfx_counters.frames--; mouse[0] = 9; go(); CHECK(r[0] == 16384 && mouse[0] == 9); mouse[0] = 0; go(); CHECK(!r[0]);
    mouse[1] = 12; go(); CHECK(r[1] == -8192); cam_speed = 2; mouse[1] = 12; go(); CHECK(r[1] == -4096); cam_speed = 0.25f; mouse[0] = 24; mouse[1] = 24; go(); CHECK(r[0] == 23170 && r[1] == -23170); cam_speed = 1;
    mouse[0] = 24; go(); gfx_counters.frames--; now += 90000000; go(); CHECK(!r[0]);       // the picture stands still
    mouse[0] = 150; now += 900000000; go(); CHECK(r[0] == 16384);                          // no more than a tenth of a second is asked for
    set("MOUSE_SENS", "2"); mouse[0] = 12; go(); CHECK(r[0] == 16384); set("MOUSE_SENS", "50"); mouse[0] = 1; go(); CHECK(r[0] == 6826); SAW(" 0.8000 "); set("MOUSE_SENS", NULL);
    on_map = 1; mouse[0] = 24; go(); CHECK(l[0] == 16384 && !r[0]); on_map = 0;
    direct = 1; direct_active = 1; mouse[0] = 24; go(); CHECK(!r[0] && mouse[0] == 24); direct_active = 0; go(); CHECK(r[0] == 32767); mouse[0] = 0; hold_mouse(0); mouse[0] = 5; go(); CHECK(!r[0] && !mouse[0]);
    // A script's mouse, where there is none, and where it is not held
    script_lately = 1; script_mouse[0] = 24; go(); CHECK(r[0] > 16000); set("INPUT", "none"); go(); script_mouse[0] = 24; go(); CHECK(r[0] == 16384); shortcut = 0; direct_active = 1; script_mouse[0] = 24; go(); CHECK(!r[0] && script_mouse[0] == 24); direct_active = 0; script_mouse[0] = 0;
    keys[KEY_W] = 1; script_buttons = BIT(B_X); go(); CHECK(b == BIT(B_X)); SAW("run 1 0 4 1 0 0"); NOT("run 0"); keys[KEY_W] = 0; script_buttons = 0; script_lately = 0; set("INPUT", NULL);
    script_stick = 20000; script_buttons = BIT(B_X); go(); CHECK(b == (BIT(B_X) | BIT(B_SL_RIGHT))); SAW("record 4 20000 0 0 0"); SAW("run 1 0 4"); rest();
}

static void picks(void) {
    set("BIND_L", "key:q"); set("BIND_LEFT", "key:left"); set("BIND_RIGHT", "key:right"); set("BIND_UP", "key:up");
    hold_mouse(1); go(); keys[KEY_Q] = 1; mouse[0] = 10; go(); NOT("radial"); CHECK(!input_direct_mouse_selector_active()); mouse[0] = 0;
    shortcut = 1; go(); CHECK(input_direct_mouse_selector_active()); mouse[0] = 10; mouse[1] = 4; go(); SAW("radial 10 -4;"); CHECK(r[0] == 1000 && r[1] == -400); go(); SAW("radial 10 -4;");
    keys[KEY_Q] = 0; keys[KEY_LEFT] = 1; mouse[0] = 3; go(); SAW("row 3 1 "); mouse[0] = 3; go(); SAW("row 6 1 "); keys[KEY_LEFT] = 0; keys[KEY_RIGHT] = 1; go(); SAW("row 0 1 ");
    keys[KEY_UP] = 1; mouse[0] = 2; go(); SAW("row 2 1 "); keys[KEY_Q] = 1; go(); SAW("radial 0 0;"); mouse[0] = 7; keys[KEY_Q] = keys[KEY_UP] = keys[KEY_RIGHT] = 0; go(); CHECK(!r[0] && !mouse[0]); CHECK(!input_direct_mouse_selector_active());
    mouse[0] = 48; go(); CHECK(r[0] == 32767); shortcut = -1; keys[KEY_Q] = 1; mouse[0] = 0; go(); SAW("radial"); direct = 0; go(); NOT("radial"); direct = 1; go(); CHECK(input_direct_mouse_selector_active());
    pad_there = 1; set("GAMEPAD_ONLY", "1"); front = 0; go(); CHECK(!input_direct_mouse_selector_active()); front = 1; captured = 0; go(); set("GAMEPAD_ONLY", NULL); pad_there = 0; go(); NOT("radial"); hold_mouse(1); go(); SAW("radial"); captured = 0; go(); NOT("radial");
    CHECK(!input_direct_mouse_selector_active()); set("BIND_L", NULL); set("BIND_LEFT", NULL); set("BIND_RIGHT", NULL); set("BIND_UP", NULL); rest();
}

// Turns the wheel and says when the push came and went, in ms after it: first push, its end, the next
static void pushes(int notches, int ms[6], int *way, int32_t *axis, int slot) {
    uint64_t start = now; int was = 0, n = 0; wheel = notches; memset(ms, 0, 6 * sizeof *ms); *way = 0;
    for (int i = 0; i < 1000 && n < 6; i++) {
        did[0] = 0; now += 1000000; input_poll(&b, &l[0], &l[1], &r[0], &r[1]);
        int is = axis ? axis[slot] : b >> B_UP & 1 ? 1 : b >> B_DOWN & 1 ? -1 : 0;
        if ((is != 0) != was) ms[n++] = (int)((now - start) / 1000000), was = is != 0;
        if (is && !*way) *way = is > 0 ? 1 : -1;
    }
}
static void scroll(void) {
    int ms[6], way; wheel = 1; go(); CHECK(!b && !l[1]); SAW("record wheel 1;"); rest();
    on_map = 1; go(); pushes(2, ms, &way, r, 1); CHECK(way == 1 && ms[0] == 1 && ms[1] == 101 && ms[2] == 151 && ms[3] == 251 && !ms[4]); tweaks_map = 1; pushes(1, ms, &way, r, 1); CHECK(!ms[0]); tweaks_map = 0; rest();
    in_menu = 1; pushes(-9, ms, &way, l, 1); CHECK(way == -1 && ms[0] == 1 && ms[1] == 71 && ms[2] == 121 && ms[5] == 311); rest();
    in_menu = armor_page = 1; wheel = -2; go(); SAW("pouch wheel -2;"); NOT("record wheel"); CHECK(!l[1]);
    looking = 1; wheel = 1; go(); SAW("look wheel 1;"); NOT("pouch wheel"); CHECK(!l[1]);
    looking = armor_page = 0; item_page = 1; wheel = 2; go(); SAW("pouch wheel 2;"); CHECK(!l[1]);
    item_popup = 1; wheel = 1; go(); NOT("pouch wheel"); CHECK(l[1] == 32767);
    item_popup = item_page = 0; rest();
    in_menu = 1; wheel = 9; int count = 0, was = 0; for (int i = 0; i < 900; i++) { now += 1000000; input_poll(&b, &l[0], &l[1], &r[0], &r[1]); count += l[1] && !was; was = l[1] != 0; } CHECK(count == 4);
    wheel = 3; go(); wheel = -1; now += 71000000; for (int i = 0; i < 5; i++) go(); CHECK(l[1] == -32767); now += 200000000; go(); now += 200000000; go(); CHECK(!l[1]); rest();                 // turned back
    in_menu = 1; wheel = -9; count = was = 0; for (int i = 0; i < 900; i++) { now += 1000000; input_poll(&b, &l[0], &l[1], &r[0], &r[1]); count += l[1] && !was; was = l[1] != 0; } CHECK(count == 4); rest();
    camera_open = in_menu = 1; pushes(1, ms, &way, NULL, 0); CHECK(way == 1 && ms[1] == 101); pushes(-1, ms, &way, NULL, 0); CHECK(way == -1); rest();
    script_buttons = BIT(B_LEFT); strip = 1; camera_open = 1; pushes(2, ms, &way, r, 0); CHECK(way == -1 && ms[0] == 1 && ms[1] == 33 && ms[2] == 65); tweaks_strip = 1; pushes(1, ms, &way, r, 0); CHECK(!ms[0]); tweaks_strip = 0;
    strip = 0; shortcut = 1; script_buttons |= BIT(B_L); go(); wheel = 1; go(); CHECK(!r[0] && b & BIT(B_UP)); shortcut = 0; strip = 1; script_buttons = BIT(B_RIGHT); rest(); script_buttons = BIT(B_UP); shortcut = -1; wheel = -1; go(); CHECK(r[0] == 32767); shortcut = 1; now += 40000000; go(); now += 40000000; wheel = -1; go(); CHECK(r[0] == 32767);
    rest(); script_buttons = BIT(B_DOWN); shortcut = 1; wheel = 1; go(); CHECK(!r[0]); rest();
    // Between two pages the notches wait, but not for long
    in_menu = 1; wheel = 2; go(); in_menu = 0; go(); CHECK(!l[1]); now += 200000000; go(); in_menu = 1; go(); CHECK(l[1] == 32767); in_menu = 0; now += 50000000; go(); wheel = 0; rest();
    in_menu = 1; wheel = 2; go(); in_menu = 0; go(); now += 310000000; go(); in_menu = 1; go(); CHECK(!l[1]); rest();
    in_menu = 1; wheel = 3; go(); in_menu = 0; on_map = 1; now += 200000000; go(); CHECK(!r[1] && !l[1]); rest();
    // Not in the port's menu, and in flight it is the camera's
    in_menu = 1; menu_open = 1; wheel = 1; go(); CHECK(!l[1] && !wheel); NOT("record wheel"); menu_open = 0; flying = 1; wheel = 2; go(); SAW("zoom 2;"); NOT("record wheel"); flying = 0; go(); CHECK(!l[1]); rest();
    pad_there = 1; axes[0] = 30000; go(); axes[0] = 0; go(); CHECK(!input_kbm_last()); in_menu = 1; script_wheel = 1; go(); CHECK(l[1] == 32767 && !input_kbm_last()); NOT("record wheel"); rest(); wheel = 1; go(); CHECK(input_kbm_last());
    in_menu = 1; wheel = 4; go(); set("GAMEPAD_ONLY", "1"); now += 500000000; go(); CHECK(!l[1]); wheel = 1; go(); CHECK(!l[1] && !wheel); script_wheel = 1; go(); CHECK(l[1]); set("GAMEPAD_ONLY", NULL); pad_there = 0; rest();
    set("INPUT", "none"); in_menu = 1; wheel = 1; go(); CHECK(!l[1] && wheel); wheel = 0; set("INPUT", NULL); rest();
}

static void raw_mouse(void) {
    int32_t x, y; hold_mouse(1); mouse[0] = 5; mouse[1] = -6; script_mouse[0] = 10; did[0] = 0; input_direct_mouse_sample(1, &x, &y); CHECK(x == 15 && y == -6); SAW("record mouse 15 -6;");
    did[0] = 0; input_direct_mouse_sample(1, &x, &y); CHECK(!x && !y); NOT("record"); mouse[0] = 5; script_mouse[1] = 3; input_direct_mouse_sample(0, &x, &y); CHECK(!x && !y && mouse[0] == 5 && !script_mouse[1]);
    script_mouse[0] = 2147483000; mouse[0] = 9000; input_direct_mouse_sample(1, &x, &y); CHECK(x == INT32_MAX); script_mouse[1] = -2147483000; mouse[1] = -9000; input_direct_mouse_sample(1, &x, &y); CHECK(y == INT32_MIN);
    mouse[0] = 5; front = 0; script_mouse[0] = 1; input_direct_mouse_sample(1, &x, &y); CHECK(x == 1 && mouse[0] == 5); front = 1; pointer = 1; input_direct_mouse_sample(1, &x, &y); CHECK(!x); pointer = 0; captured = 0; input_direct_mouse_sample(1, &x, &y); CHECK(!x); captured = 1;
    flying = 1; script_mouse[0] = 1; input_direct_mouse_sample(1, &x, &y); CHECK(!x && mouse[0] == 5); flying = 0; input_menu(1); script_mouse[0] = 1; input_direct_mouse_sample(1, &x, &y); CHECK(!x && mouse[0] == 5); input_menu(0);
    hold_mouse(0); rest(); did[0] = 0; input_record_save(); SAW("record end;");
}

static void capture(void) {
    int id = 0; keys[KEY_SPACE] = 1; CHECK(input_capture(1, &id) == INPUT_CAPTURE_NONE && !id); CHECK(input_capture(0, &id) == INPUT_CAPTURE_NONE); keys[KEY_SPACE] = 0; input_capture(0, &id); keys[KEY_SPACE] = 1;
    CHECK(input_capture(0, &id) == INPUT_CAPTURE_KEY && id == KEY_SPACE); CHECK(input_capture(0, &id) == INPUT_CAPTURE_NONE); keys[KEY_T] = escape = 1; CHECK(input_capture(0, &id) == INPUT_CAPTURE_CANCEL); escape = 0;
    CHECK(input_capture(0, &id) == INPUT_CAPTURE_NONE); pad_there = 1; pad_keys[PAD_CAPTURE] = pad_keys[PAD_GUIDE] = 1; CHECK(input_capture(0, &id) == INPUT_CAPTURE_PAD && id == PAD_CAPTURE); keys[KEY_GRAVE] = pad_keys[PAD_SOUTH] = 1;
    CHECK(input_capture(0, &id) == INPUT_CAPTURE_KEY && id == KEY_GRAVE); keys[KEY_GRAVE] = 0; leaks = 1; front = 0; input_capture(0, &id); keys[KEY_GRAVE] = 1; CHECK(input_capture(0, &id) == INPUT_CAPTURE_NONE); front = 1; leaks = 0; pad_there = 0; rest();
}

static void shares(void) {   // who is asked, in which order, with what
    script_buttons = BIT(B_UP) | BIT(B_B) | BIT(B_STICK_R); go(); SAW("quick 9;"); CHECK(b == (BIT(B_UP) | BIT(B_B))); script_buttons = BIT(B_DOWN) | BIT(B_A); go(); SAW("quick 6;");
    script_buttons = 0; script_stick = 0; pad_there = 1; axes[1] = -26000; go(); SAW("quick 1;"); axes[1] = 26000; go(); SAW("quick 2;"); axes[1] = 19000; go(); SAW("quick 0;"); axes[1] = -19000; go(); SAW("quick 0;"); rest(); pad_there = 0; go();
    SAW("chat 001 1;"); SAW("act 7 0;"); SAW("fly 7 0;"); SAW("poses 0 1;"); SAW("play 0;"); SAW("freecam 0 0 0 0.0800 0"); input_menu(1); go(); SAW("chat 001 0;"); SAW("poses 0 0;"); SAW(" 0.0800 1 "); input_menu(0); rest();
    const char *order[] = {"record ", "report ", "freecam ", "run 1", "inventory ", "run 2", "poses ", "holds ", "sprint ", "fly ", "act ", "quick ", "chat ", "play ", "chests;", "cursor poll", "hints;", "descend", "repeat ", "quicksave"}, *at = did;
    for (int i = 0; i < 20; i++) { const char *next = strstr(at, order[i]); CHECK(next); if (next) at = next; }
    // The button held for the player reaches the game, not those who ask what the player holds, and nobody while down
    sprint = BIT(B_B); go(); CHECK(b == BIT(B_B) && !input_buttons_last()); SAW("sprint 0 0 1;"); lies = 1; go(); CHECK(!b); lies = 0; lost = 1; go(); CHECK(!b); lost = 0;
    input_menu(1); go(); SAW("sprint 0 0 0;"); SAW("holds 0 0;"); NOT("repeat "); input_menu(0); sprint = 0; rest();
    script_buttons = BIT(B_ZL) | BIT(B_DOWN); let_go = BIT(B_ZL), between = BIT(B_DOWN); go(); SAW("holds 8100 1;"); CHECK(!b); let_go = 0; go(); CHECK(b == BIT(B_ZL)); loads = 1; go(); NOT("repeat "); loads = 0; between = 0; rest();
}

int main(void) {
    go(); bindings(); gamepad(); keyboard(); mouse_buttons(); devices(); holders(); sticks(); picks(); scroll(); raw_mouse(); capture(); shares();
    if (wrong || locked) failed++, printf("the lock: %d %d\n", wrong, locked);
    return failed != 0;
}
'''
FAULTS = [
    ('the tapped sprint is lost', 'm.buttons |= sprint;', ''),
    ('the tapped sprint while down', 'm = (Mix){0}, sprint = 0;', 'm = (Mix){0};'),
    ('a sprint behind a menu', 'tap_sprint_input(m.buttons, m.left, !off_limits)', 'tap_sprint_input(m.buttons, m.left, 1)'),
    ('the tapped buttons are lost', 'm.buttons = tap_hold_input(', 'tap_hold_input('),
    ('a tap behind a menu', 'tap_hold_input(m.buttons, !off_limits)', 'tap_hold_input(m.buttons, 1)'),
    ('menus race in a quick load', 'if (!input_off_limits() && !loading) menu_repeat_poll', 'if (!input_off_limits()) menu_repeat_poll'),
    ('menus race behind a menu', 'if (!input_off_limits() && !loading) menu_repeat_poll', 'if (!loading) menu_repeat_poll'),
    ('buttons on any mouse', 'main_button ? k->held : others', '1'),
    ('a menu has no page buttons', 'main_button ? k->held : others', 'k->held'),
    ('left clicks play behind a pointer', 'main_button ? k->held : others', 'others'),
    ('the pointer may be anywhere', 'menu_cursor_pointer() && ikb_pointer(&x, &y)', 'menu_cursor_pointer()'),
    ('the click that takes hold counts', '(waiting[i] || (k->held && hold != known))', '0'),
    ('the click waits for one poll', '(waiting[i] || (k->held && hold != known))', '(k->held && hold != known)'),
    ('the click waits for ever', 'waiting[i] = seen[i] && (', 'waiting[i] = ('),
    ('a hold that is let go of between', 'k->held && hold != known', 'k->held && !known'),
    ('buttons from between two states', 'if (!settled || waiting', 'if (waiting'),
    ('a held key is pressed again', 'down && !seen[i]', 'down'),
    ('no key is ever in use', 'k->any |= down;', ''),
    ('map clicks without the setting', ' && cfg_bool("TOTK_MAP_CLICK")', ''),
    ('map clicks everywhere', 'menu_cursor_map() && cfg_bool', 'cfg_bool'),
    ('map clicks with the right button', 'i == 0 && menu_cursor_map()', 'menu_cursor_map()'),
    ('a click changes what it means', 'else if (means[i] == UP)', 'else'),
    ('the buttons of a dialogue swapped', 'answer[2] = {IS_B, IS_A}', 'answer[2] = {IS_A, IS_B}'),
    ('a click also does what it is bound to', '        *is_down = 0;\n', ''),
    ('the walk is a run', 'if (key == KEY_NONE || !down[key]) continue;', 'continue;'),
    ('the walk without its key', '|| !down[key]) continue;', ') continue;'),
    ('any walk scale', 'if (!(scale >= 0.2f && scale <= 0.9f)) scale = usual;', ''),
    ('walks on one axis', 'axis < 2; axis++) sticks', 'axis < 1; axis++) sticks'),
    ('the walk is told when nothing changed', 'if (key != shown_key || scale != (known ? shown_scale : usual))', 'if (1)'),
    ('the walk is not told', 'if (key != shown_key || scale != (known ? shown_scale : usual))', 'if (0)'),
    ('the shorter push wins', '(int64_t)x * x + (int64_t)y * y > ', '(int64_t)x * x + (int64_t)y * y >= 0 * '),
    ('no pick is ever told', '__atomic_store_n(&picking, pick, __ATOMIC_RELAXED);', ''),
    ('picking while the mouse is free', 'if (!held || !input_direct_mouse_enabled())', 'if (!input_direct_mouse_enabled())'),
    ('picking with mouse_mode = stick', 'if (!held || !input_direct_mouse_enabled())', 'if (!held)'),
    ('the cursor of the wheel before', 'if (changed) cursor[0] = cursor[1] = 0, memset(&row, 0, sizeof row);', ''),
    ('the closing wheel turns the camera', 'if (pick != PICK_NONE || changed) {', 'if (pick != PICK_NONE) {'),
    ('the wheel is a strip', 'if (pick == PICK_WHEEL)', 'if (0)'),
    ('the camera has the mouse twice', 'if (input_direct_mouse_active()) {   //', 'if (0) {   //'),
    ('a gamepad and a mouse', 'held && !only_gamepad, sens', 'held, sens'),
    ('the stick is new within a frame', 'tilt.running && frame == tilt.frame', '0'),
    ('the stick stays when the picture stands', 'if (passed > 0.1) tilt.at[0] = tilt.at[1] = 0;', ''),
    ('a long frame is a slow mouse', 'fmin(fmax(passed, 0.004), 0.1)', 'fmax(passed, 0.004)'),
    ('the first frame has no length', 'fmin(fmax(passed, 0.004), 0.1)', 'fmin(passed, 0.1)'),
    ('a script has no mouse', 'script_mouse_take(script);\n    for', 'script[0] = script[1] = 0;\n    for'),
    ('a script needs the mouse held', 'if (held || script_mouse_lately()) tilt_step', 'if (held) tilt_step'),
    ('movement before the hold comes later', '        ikb_mouse_take(&dx, &dy);    // moved before', '        // moved before'),
    ('stick_sens slows the mouse', 'x = tilt.at[0] / (double)cam_speed_applied()', 'x = tilt.at[0]'),
    ('stick_sens slows it up and down', 'y = tilt.at[1] / (double)cam_speed_applied()', 'y = tilt.at[1]'),
    ('a stick beyond its circle', 'fmax(hypot(x, y) / STICK_FULL, 1)', '1'),
    ('the map with its own zoom', 'gameplay_tweaks_map_zoom() ? NOWHERE : MAP', 'MAP'),
    ('strips with their own wheel', 'gameplay_tweaks_strip_wheel(held) ? NOWHERE : STRIP', 'STRIP'),
    ('L is a strip', '!(held >> B_L & 1) && held', 'held'),
    ('down is a strip', '1ull << B_UP | 1ull << B_LEFT | 1ull << B_RIGHT);', '1ull << B_UP | 1ull << B_LEFT | 1ull << B_RIGHT | 1ull << B_DOWN);'),
    ('a strip is read by its focus only', 'menu_cursor_strip() || (button && menu_cursor_shortcut())', 'button && menu_cursor_shortcut()'),
    ('a strip is read by its screen only', 'menu_cursor_strip() || (button && menu_cursor_shortcut())', 'menu_cursor_strip()'),
    ('the camera is a menu', 'menu_cursor_camera() ? CAMERA : menu_cursor_menu()', 'menu_cursor_menu()'),
    ('the wheel waits for ever', 'if (now - at.left_at > 300 * MS) at.place = NOWHERE;', ''),
    ('the wheel does not wait', 'if (now - at.left_at > 300 * MS)', 'if (1)'),
    ('the wait is not over', '    at.left_at = 0;\n    if (place', '    if (place'),
    ('notches go to another screen', 'at.place = place, at.waiting = at.pushing = 0, at.next = 0;', 'at.place = place;'),
    ('turning back takes a while', 'if ((int64_t)notches * at.waiting < 0) at.waiting = 0;', ''),
    ('a long queue', 'all > 4 ? 4 :', 'all > 40 ? 40 :'),
    ('a long queue the other way', 'all < -4 ? -4 :', 'all < -40 ? -40 :'),
    ('no rest between', 'at.next = now + timing[place].rest_ms * MS;', ''),
    ('the push of a map', '[MAP] = {100, 50}', '[MAP] = {70, 50}'),
    ('the push of a strip', '[STRIP] = {32, 32}', '[STRIP] = {32, 16}'),
    ('the push of the camera', '[CAMERA] = {100, 50}', '[CAMERA] = {50, 50}'),
    ('the push of a menu', '[MENU] = {70, 50}', '[MENU] = {32, 50}'),
    ('notches from before gamepad_only', 'if (only_gamepad != only_before) at.place', 'if (0) at.place'),
    ('the wheel with a gamepad only', 'if (only_gamepad) turned = 0;', ''),
    ('a wheel without devices', 'may_play ? ikb_wheel_take() : 0', 'ikb_wheel_take()'),
    ('the wheel scrolls behind the menu', 'if (menu_is_open()) notches = 0;', ''),
    ('flying and scrolling', '        freecam_wheel(notches);\n        return 0;', '        freecam_wheel(notches);'),
    ('a script is the player', 'by_player = turned && notches', 'by_player = notches != 0'),
    ('a choice window scrolls the item grid', 'inv_items_drawn() && !inv_items_popup()', 'inv_items_drawn()'),
    ('look mode scrolls the grid', 'if (inv_look_open())', 'if (0)'),
    ('the wheel skips armor', 'if (inv_armor_drawn() ||', 'if (0 ||'),
    ('the wheel is not recorded', 'if (by_player) record_wheel(turned);', ''),
    ('the map zooms the wrong way', 'stick_farther(right, 0, way * STICK_FULL)', 'stick_farther(right, 0, -way * STICK_FULL)'),
    ('strips go the wrong way', 'stick_farther(right, -way * STICK_FULL, 0)', 'stick_farther(right, way * STICK_FULL, 0)'),
    ('the camera zooms the wrong way', 'way > 0 ? B_UP : B_DOWN', 'way > 0 ? B_DOWN : B_UP'),
    ('menus go the wrong way', 'stick_farther(left, 0, way * STICK_FULL)', 'stick_farther(left, 0, -way * STICK_FULL)'),
    ('mouse_sens has no end', 'fmin(fmax(cfg_double("TOTK_MOUSE_SENS"), 0), 10)', 'fmax(cfg_double("TOTK_MOUSE_SENS"), 0)'),
    ('mouse_sens below 0', 'fmin(fmax(cfg_double("TOTK_MOUSE_SENS"), 0), 10)', 'fabs(cfg_double("TOTK_MOUSE_SENS"))'),
    ('mouse_camera is never off', '!strcasecmp(text, "off") ? CAMERA_OFF', '0 ? CAMERA_OFF'),
    ('mouse_camera has no auto', '!strcasecmp(text, "auto") ? CAMERA_AUTO', '0 ? CAMERA_AUTO'),
    ('bindings are built every time', 'if (hash == built_from) return;', ''),
    ('bindings are built once', 'if (hash == built_from) return;', 'if (built_from) return;'),
    ('bindings ignore the last action', 'action < ACTION_COUNT; action++) {\n        char name', 'action < ACTION_COUNT - 1; action++) {\n        char name'),
    ('more of a line counts than is read', ' && i < INPUT_BINDING_TEXT_MAX - 1;', ';'),
    ('less of a line counts than is read', ' && i < INPUT_BINDING_TEXT_MAX - 1;', ' && i < 256;'),
    ('nothing waits for the release', 'open ? OPEN : LETTING_GO', 'open ? OPEN : NOBODY'),
    ('opening keeps the held object', 'if (open) gameplay_tweaks_reset();\n    else', 'if (!open)'),
    ('the mouse stays free after the menu', 'if (!open) ikb_menu_closed();', ''),
    ('the release never comes', '< 1000000000ull) return 1;', '< 100000000000ull) return 1;'),
    ('sticks do not count as held', 'm->buttons || m->left[0] || m->left[1] || m->right[0] || m->right[1]', 'm->buttons'),
    ('the late release is not told', '    if (down)\n        rt_log', '    if (0)\n        rt_log'),
    ('playing with the mouse free', ' && ikb_foreground() && ikb_captured();', ' && ikb_foreground();'),
    ('playing in the background', '&& ikb_foreground() && ikb_captured();\n}\n\nint input_cursor', '&& ikb_captured();\n}\n\nint input_cursor'),
    ('playing with a gamepad only', 'return !is_set(&only_gamepad) && !input_off_limits() && ikb', 'return !input_off_limits() && ikb'),
    ('holding the mouse with a gamepad only', ' || is_set(&only_gamepad)) return 0;', ') return 0;'),
    ('holding the mouse in auto', '(camera == CAMERA_AUTO && is_set(&pointer_free))', '0'),
    ('holding the mouse in the text entry', 'text_entry.state == OPEN || port_menu.state == OPEN ||', 'port_menu.state == OPEN ||'),
    ('holding the mouse in the menu', 'text_entry.state == OPEN || port_menu.state == OPEN ||', 'text_entry.state == OPEN ||'),
    ('holding the mouse in a game menu', ' || menu_cursor_pointer()) return 0;', ') return 0;'),
    ('holding the mouse without input', 'if (input && !strcmp(input, "none")) return 0;', ''),
    ('Ultrahand cannot have the wheel', 'mouse_sens() > 0 || gameplay_tweaks_capture_needed()', 'mouse_sens() > 0'),
    ('the keyboard goes first', 'put(&last_was_keys, !pad)', 'put(&last_was_keys, keys)'),
    ('auto is left with the mouse free', 'if (mouse_camera() != CAMERA_AUTO) is = 0;\n    else if', 'if'),
    ('auto takes the mouse back at once', 'else if (pressed) is = 0;', 'else if (keys) is = 0;'),
    ('the window is not told', '    ikb_cursor_update();\n}\n\n// ---- the mix', '}\n\n// ---- the mix'),
    ('a stick upside down', '-pad->left[1], dead[0]', 'pad->left[1], dead[0]'),
    ('the other stick upside down', '-pad->right[1], dead[1]', 'pad->right[1], dead[1]'),
    ('one dead zone', 'dead[1], m->right', 'dead[0], m->right'),
    ('dead zones are read once', 'if (known != version) dead[0]', 'if (!known) dead[0]'),
    ('the layout does not count', 'pad->held, gamepad_layout()', 'pad->held, PAD_LAYOUT_XBOX'),
    ('a short shake', 'ends = now + 800000000;', 'ends = now + 400000000;'),
    ('a second shake starts over', 'if (now >= ends) began = now;', 'began = now;'),
    ('shaking ends while held', 'if (!held && now >= ends) return 0;', 'if (now >= ends) return 0;'),
    ('a slow shake', '/ 66666667 % 2', '/ 133333333 % 2'),
    ('the shake starts to the right', '% 2 ? 1 : -1;', '% 2 ? -1 : 1;'),
    ('L is always the wheel', 'return menu_cursor_shortcut() ? pick : PICK_NONE;', 'return pick;'),
    ('strips before the wheel', 'opens[] = {[PICK_WHEEL] = B_L, [PICK_UP] = B_UP,', 'opens[] = {[PICK_WHEEL] = B_UP, [PICK_UP] = B_L,'),
    ('typing goes to the armor search in the menu', 'if (may_act && !only) inv_armor_keys', 'if (!only) inv_armor_keys'),
    ('typing goes there with a gamepad only', 'if (may_act && !only) inv_armor_keys', 'if (may_act) inv_armor_keys'),
    ('the cursor key plays', 'if (cursor_key != KEY_NONE) k->down[cursor_key] = 0;', ''),
    ('keys play with a gamepad only', 'if (only) *k = (KeysNow){.held = k->held};', ''),
    ('quick save in the menu', 'quicksave_keys(k->down, may_act)', 'quicksave_keys(k->down, 1)'),
    ('quick save keys always', 'if (quicksave_on()) quicksave_keys', 'quicksave_keys'),
    ('A and D pick with the camera on', 'may_act && mouse_sens() == 0 &&', 'may_act &&'),
    ('A and D pick with the wheel on', ' && !gameplay_tweaks_capture_needed();', ';'),
    ('A and D pick in the menu', 'typing_items = !k->held && may_act && ', 'typing_items = !k->held && '),
    ('the tweaks never let go', '    else gameplay_tweaks_reset();\n\n', '\n'),
    ('the mouse zooms the map', 'menu_cursor_map() ? m->left : m->right, mouse', 'm->right, mouse'),
    ('a shake is no swing', 'if (!side) side = input_direct_mouse_shake();', ''),
    ('the shake is slanted', 'm->right[0] = side * STICK_FULL, m->right[1] = 0;', 'm->right[0] = side * STICK_FULL;'),
    ('a bump of the desk is the player', 'travel - travelled >= 6', 'travel - travelled >= 5'),
    ('a slow hand is one in the end', '    travelled = travel;\n', '    if (k->any) travelled = travel;\n'),
    ('gamepad only without a gamepad', 'int only = have && cfg_live_bool(&wanted);', 'int only = cfg_live_bool(&wanted);'),
    ('the device is not told', '    put(&last_was_keys, !only);\n', ''),
    ('gamepad only keeps picking', '    mouse_stick_release();\n', ''),
    ('gamepad only keeps turning', '    mouse_stick_release();\n    gameplay_tweaks_reset();\n', '    mouse_stick_release();\n'),
    ('directions from the start', 'stick[0] < -HALF_WAY, stick[1] > HALF_WAY', 'stick[0] < 0, stick[1] > 0'),
    ('up is down', 'first + i)', 'first + (i ^ 2 * (i & 1)))'),
    ('keys in the background', 'devices && ikb_foreground();', 'devices;'),
    ('keys without devices', 'devices && ikb_foreground();', 'ikb_foreground();'),
    ('hotkeys stay down in the background', '        else hotkeys_take(NULL);\n', ''),
    ('a script presses pictures', 'HotInput view = {pad.held, 0,', 'HotInput view = {pad.held, ~0ull,'),
    ('keys press pictures by layout', 'gamepad_layout(), 0};', 'gamepad_layout(), 1};'),
    ('a script has no mouse in the background', 'if (!keys && script_mouse_lately()', 'if (0 && script_mouse_lately()'),
    ('a script does not press', '    m.buttons |= scripted;\n', ''),
    ('the wheel is no device', 'm.left, m.right)) put(&last_was_keys, 1);', 'm.left, m.right)) ;'),
    ('tweaks need the mouse held', 'typing_items || input_gameplay_active(),', 'input_gameplay_active(),'),
    ('the menu keeps its buttons', 'toggle || input_off_limits();', 'input_off_limits();'),
    ('hotkeys work in the menu', 'toggle || input_off_limits();', 'toggle;'),
    ('hotkeys without the script', 'HotInput hot = {pad.held, scripted,', 'HotInput hot = {pad.held, 0,'),
    ('camera keys with a gamepad only', 'gamepad_layout(), keys && !only};', 'gamepad_layout(), keys};'),
    ('the camera turns slower', '0.08f * mouse_sens()', '0.04f * mouse_sens()'),
    ('the overlay in the menu', 'if (overlay && !off_limits)', 'if (overlay)'),
    ('the list is too eager', 'm.left[1] > 20000', 'm.left[1] > 10000'),
    ('the list goes one way', ' || m.left[1] < -20000', ''),
    ('send is leave', 'm.buttons >> B_A & 1 ? QUICK_SEND', 'm.buttons >> B_B & 1 ? QUICK_SEND'),
    ('the pose wheel in the menu', 'zgw_wheel_input(&m.buttons, !off_limits)', 'zgw_wheel_input(&m.buttons, 1)'),
    ('things are done under the lock', '    plat_mutex_unlock(&lock);\n\n    freecam_input_act(flight);', '    freecam_input_act(flight);\n    plat_mutex_unlock(&lock);\n'),
    ('the window does not hear of gamepad only', 'if (only_changed) ikb_cursor_update();', ''),
    ('the menu does not open', 'if (toggle) menu_toggle();', ''),
    ('chat in the menu', 'coop_chat_keys(chat, !off_limits)', 'coop_chat_keys(chat, 1)'),
    ('a fallen Link walks', 'if (coop_down_token() || coop_lost_down()) m = (Mix){0}, sprint = 0;', ''),
    ('a Link who lost a duel walks', 'coop_down_token() || coop_lost_down()', 'coop_down_token()'),
    ('nobody can ask for the buttons', '    __atomic_store_n(&last_buttons, m.buttons, __ATOMIC_RELAXED);   // what the player holds\n', ''),
    ('the pointer helps a quick load', '&& !input_off_limits() && !loading)', '&& !input_off_limits())'),
    ('the pointer clicks behind the menu', '&& !input_off_limits() && !loading)', '&& !loading)'),
    ('the pointer clicks with a gamepad only', 'if (!is_set(&only_gamepad) && !input_off_limits() && !loading)', 'if (!input_off_limits() && !loading)'),
    ('Descend in the menu', 'if (!input_off_limits()) descend_input', 'descend_input'),
    ('a quick load stops at the menu', '(loading || !input_off_limits()) && quicksave_poll', '!input_off_limits() && quicksave_poll'),
    ('a quick load starts in the menu', '(loading || !input_off_limits()) && quicksave_poll', 'quicksave_poll'),
    ('the menu lets all through', 'if (by_text || by_menu || bench', 'if (by_text || bench'),
    ('the text entry lets all through', 'if (by_text || by_menu || bench', 'if (by_menu || bench'),
    ('playing during a benchmark', ' || bench_flight_active()) give', ') give'),
    ('percent of one stick', 'input_stick_percent(pad.right[0], pad.right[1])', 'input_stick_percent(pad.left[0], pad.left[1])'),
    ('a script turns what may not turn', 'if (!enabled || input_off_limits() || freecam_state() == FREECAM_MOVE) script', 'if (0) script'),
    ('the camera turns behind the menu', '!enabled || input_off_limits() ||', '!enabled ||'),
    ('both cameras have the mouse', ' || freecam_state() == FREECAM_MOVE) script', ') script'),
    ('the pointer turns the camera', 'ikb_foreground() && input_cursor_allowed()) ikb', 'ikb_foreground()) ikb'),
    ('the mouse of another window', 'ikb_captured() && ikb_foreground() && input_cursor', 'ikb_captured() && input_cursor'),
    ('a free mouse turns the camera', 'else if (ikb_captured() && ikb_foreground()', 'else if (ikb_foreground()'),
    ('counts go round', '(int32_t)fmin(fmax((double)script[0] + real[0], INT32_MIN), INT32_MAX)', '(int32_t)((uint32_t)script[0] + (uint32_t)real[0])'),
    ('counts go round downwards', '(int32_t)fmin(fmax((double)script[1] + real[1], INT32_MIN), INT32_MAX)', '(int32_t)((uint32_t)script[1] + (uint32_t)real[1])'),
    ('the mouse is not recorded', 'if (*dx || *dy) record_mouse(*dx, *dy);', ''),
    ('nothing recorded for nothing', 'if (*dx || *dy) record_mouse', 'record_mouse'),
    ('the recording is left open', '    record_end();\n', ''),
    ('the binding rows show old lines', 'if (gamepads_start()) bindings_refresh();\n    *m = input_map;', '*m = input_map;'),
    ('a held key is captured at once', '    if (!reset)\n        for (found', '    if (1)\n        for (found'),
    ('a held key is captured again', 'now[found] && !before[found]', 'now[found]'),
    ('keys for another window', '    if (ikb_foreground()) {\n        now', '    if (1) {\n        now'),
    ('Escape is no way out', 'if (found == ESCAPE) return INPUT_CAPTURE_CANCEL;', 'if (found == ESCAPE) return INPUT_CAPTURE_NONE;'),
    ('Home can be bound', 'memcpy(now + PADS, pad.held, PAD_COUNT);', 'memcpy(now + PADS, pad.held + 1, PAD_COUNT);'),
]


TRACE = r"""
static uint64_t seed;
static unsigned any(unsigned n) { seed = seed * 6364136223846793005ull + 1442695040888963407ull; return (unsigned)((seed >> 33) % n); }
static int order(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }
static int one(unsigned n) { return !any(n); }
int main(int argc, char **argv) {
    (void)argc;
    seed = strtoull(argv[1], NULL, 10) * 7919;
    input_map_reset();
    if (seed % 5 == 0) set("INPUT", "none"), keys_untold = 1;   // the old code let the free camera have the keys even so
    static const char *const values[][8] = {
        {"MOUSE_SENS", NULL, "0", "2.5", "10", "44", "-1", "x"}, {"WALK_SCALE", NULL, "0.2", "0.9", "0.33", "0.1", "1", "much"}, {"MOUSE_CAMERA", NULL, "on", "off", "auto", "AUTO", "auto", "maybe"},
        {"WALK_KEY", NULL, "none", "lctrl", "LSHIFT", "mouse_x1", "lctrl", "lalt"}, {"CURSOR_KEY", NULL, "none", "f9", "g", "mouse_m", "f9", "f9"}, {"GAMEPAD_ONLY", NULL, "0", "1", "1", "0", "0", "1"},
        {"MAP_CLICK", NULL, "1", "1", "0", "1", "0", "1"}, {"PAD_LAYOUT", NULL, "nintendo", "xbox", "western", "auto", "xbox", "?"}, {"STICK_DEADZONE", NULL, "0", "15", "30", "50", "90", "8"}, {"RSTICK_DEADZONE", NULL, "", "0", "20", "", "5", "60"},
        {"BIND_A", NULL, "key:space,pad:south", "none", "key:mouse_l", "key:g,pad:zl", "key:default", "pad:lpaddle1"}, {"BIND_SHAKE", NULL, "key:t", "key:y", "none", "key:t", "key:mouse_m", "key:lalt"}, {"BIND_ZR", NULL, "key:mouse_r", "key:mouse_x2", "pad:r", "none", "key:mouse_l", "bogus"},
        {"BIND_LSTICK_UP", NULL, "key:up", "key:w,key:up", "none", "key:mouse_x1", "key:e", "key:w"}, {"OTHER", NULL, "1", "2", "3", "4", "5", "6"}};
    int *const flags[] = {&on_map, &dialogue, &strip, &camera_open, &in_menu, &pointer, &flying, &needs_mouse, &tweaks_map, &tweaks_strip, &saves, &loads, &flight_on, &lies, &pointer_over, &escape};
    int push[4] = {0};
    for (unsigned n = 0; n < 60000; n++) {
        now += one(300) ? 1200000000 : one(40) ? 120000000 : 2000000 + any(16000000);
        if (any(4)) gfx_counters.frames++;
        if (one(60)) { unsigned i = any(sizeof values / sizeof *values); set(values[i][0], values[i][1 + any(7)]); }
        if (one(20)) { unsigned i = any(16); *flags[i] = !*flags[i] && one(i > 8 && i < 14 ? 5 : 2); }
        if (one(100)) shortcut = (int)any(3) - 1; if (one(80)) shakes = one(2) ? 0 : (int)any(3) - 1; if (one(200)) cam_speed = 0.1f + any(29) * 0.1f;
        if (one(150)) direct = !direct; if (one(100)) direct_active = !direct_active; if (one(300)) pad_there = !pad_there; if (one(200) || (!front && one(10))) front = !front;
        if (one(80)) { captured = !captured; generation += (unsigned)captured; } if (one(300)) flips = 1;
        for (int k = 0; k < 2; k++) if (one(6)) { int key = one(3) ? KEY_MOUSE_L + (int)any(5) : 1 + (int)any(KEY_COUNT - 1); keys[key] = !keys[key] && one(2); }
        if (one(12)) { static const uint8_t some[] = {KEY_W, KEY_A, KEY_S, KEY_D, KEY_SPACE, KEY_T, KEY_G, KEY_LCTRL, KEY_LSHIFT, KEY_UP, KEY_LEFT, KEY_RIGHT, KEY_DOWN, KEY_Y}; int key = some[any(sizeof some)]; keys[key] = !keys[key]; }
        if (one(50)) memset(keys, 0, sizeof keys);
        if (one(8)) { int p = 1 + (int)any(PAD_COUNT); pad_keys[p] = !pad_keys[p] && one(2); } if (one(60)) memset(pad_keys, 0, sizeof pad_keys); if (one(400)) pad_keys[PAD_START] = pad_keys[PAD_BACK] = 1; if (one(400)) pad_keys[PAD_LSTICK] = pad_keys[PAD_RSTICK] = 1;
        for (int i = 0; i < 6; i++) if (one(25)) axes[i] = one(2) ? 0 : (int16_t)(i < 4 ? (int)any(65536) - 32768 : (int)any(32768));
        for (int i = 0; i < 2; i++) { if (one(30)) push[i] = one(2) ? 0 : (int)any(60) - 30; mouse[i] += push[i]; travel += (unsigned)abs(push[i]); }
        if (one(25)) wheel += (int)any(5) - 2; if (one(60)) script_wheel += (int)any(3) - 1;
        if (one(60)) { script_mouse[0] = (int)any(80) - 40, script_mouse[1] = (int)any(80) - 40; script_lately = 1; } else if (one(6)) script_lately = 0;
        if (one(40)) script_buttons = one(2) ? 0 : 1ull << any(16); if (one(80)) script_stick = one(2) ? 0 : (int)any(65535) - 32767;
        if (one(250)) { menu_open = !menu_open; input_menu(menu_open); } if (one(300)) input_block(one(2)); if (one(500)) input_block(0), input_menu(menu_open = 0);
        BEFORE
        uint64_t b, pb; int32_t l[2], r[2], x = 0, y = 0, id = 0; double percent[2];
        if (one(10)) { input_poll_ui(&b, &l[0], &l[1], &r[0], &r[1]); printf("ui "); } else input_poll(&b, &l[0], &l[1], &r[0], &r[1]);
        printf("%llx %d %d %d %d last %llx %d%d%d%d", (unsigned long long)b, l[0], l[1], r[0], r[1], (unsigned long long)input_buttons_last(), input_kbm_last(), input_gameplay_active(), input_cursor_allowed(), input_direct_mouse_selector_active());
        if (one(3)) input_direct_mouse_sample(one(2), &x, &y), printf(" mouse %d %d", x, y);
        if (one(10)) { x = y = 0; int have = input_pad_read(&pb, &x, &y), more = input_pad_stick_percent(percent); printf(" pad %d %llx %d %d %d %.3f %.3f", have, (unsigned long long)pb, x, y, more, percent[0], percent[1]); }
        if (one(5)) { int got = input_capture(one(9), &id); printf(" caught %d %d", got, id); }
        if (one(20)) { InputMap m; input_map_snapshot(&m); unsigned sum = 0; for (unsigned i = 0; i < sizeof m; i++) sum = sum * 31 + ((uint8_t *)&m)[i]; printf(" map %x", sum); }
        char *parts[300]; int count = 0; for (char *t = strtok(did, ";"); t && count < 300; t = strtok(NULL, ";")) parts[count++] = t;
        qsort(parts, (size_t)count, sizeof *parts, order);
        for (int i = 0; i < count; i++) if (!i || strcmp(parts[i], parts[i - 1])) printf(" %s;", parts[i]);
        printf("\n"); did[0] = 0; if (strlen(told) > 50000) told[50000] = 0;
    }
    printf("== log\n%s", told);
}
"""

OLD_GAMEPAD = """
static void start(void) { state = strcmp(cfg_value("TOTK_INPUT"), "none") ? 1 : -1; }
"""


def old_source(runtime):
    text = (runtime / 'input.c').read_text(encoding='utf-8')
    for start, end, instead in (('// Before SDL_Init: keep the controllers Steam hid', '// Under lock: the layout of the open gamepad, picked', ''),
                                ('// TOTK_TEST_PAD=<lx>', 'static void stick_bits(', OLD_GAMEPAD),
                                ('// Under sdl_lock, on the gamepad thread: the open', '// Under lock, state 1: the open gamepad', '')):
        at = text.index(start)
        text = text[:at] + instead + text[text.index(end, at):]
    return text[:text.index('int input_rumble_triggers_enabled(')]


def compare(runtime, whole, build, run, pool):
    import gamepad_check
    before = 'pad_now_on = pad_there; memcpy(pad_now.pd, pad_keys, sizeof pad_keys); memcpy(pad_now.axis, axes, sizeof axes);'
    old = HOST + old_source(runtime).replace('#include <SDL3/SDL.h>', gamepad_check.SDL.replace('#pragma once', '')).replace('#include "vk.h"', '') + TRACE.replace('        BEFORE\n', before)
    new = HOST + GAMEPAD + whole + TRACE.replace('        BEFORE\n', '')
    exes = list(pool.map(lambda job: build(*job), [('old', old, runtime), ('new', new)]))
    plays = range(1, 11)
    outs = list(pool.map(lambda job: run(*job).stdout.split('== log\n'), [(exe, str(n)) for n in plays for exe in exes]))
    for n in plays:
        (a, log_a), (b, log_b) = outs[2 * n - 2], outs[2 * n - 1]
        a, b = a.splitlines(), b.splitlines()
        differ = [i for i in range(min(len(a), len(b))) if a[i] != b[i]]
        kept = [{l for l in log.splitlines()[:-1] if 'gamepad layout' not in l} for log in (log_a, log_b)]   # gamepad.c tells of the layout now
        logs = sorted(kept[0] ^ kept[1])
        print(f'  play {n}: {len(a)} and {len(b)} polls, {len(differ)} differ; the log: {len(log_a.splitlines())} lines, {len(logs)} differ {logs[:6]}')
        for i in differ[:2]:
            x, y = a[i].split(' '), b[i].split(' ')
            print(f'    poll {i}\n    old {a[i][:900]}\n    new {b[i][:900]}')


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--cc', default=os.environ.get('CC', 'clang'))
    parser.add_argument('--against', type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='totk-input-') as temp:
        folder = Path(temp)
        (folder / 'vulkan').mkdir()   # menu.h names a few of its types
        (folder / 'vulkan/vulkan.h').write_text(VULKAN)

        flags = ['-std=gnu11', '-O0', '-Wall', '-Wextra', '-Wno-unused', '-Wno-ignored-attributes', '-Wno-misleading-indentation',
                 '-D_GNU_SOURCE', '-D_CRT_SECURE_NO_WARNINGS', '-D_CRT_NONSTDC_NO_DEPRECATE', '-Dstrcasecmp=_stricmp' if os.name == 'nt' else '-DNO']

        def build(name, body, runtime=RUNTIME, host=()):
            main, exe = folder / f'{name}.c', folder / f'{name}.exe'
            main.write_text(body, encoding='utf-8')
            done = subprocess.run([args.cc, *flags, *host, '-I', str(runtime), '-I', str(folder), str(main), '-o', str(exe), *([] if os.name == 'nt' else ['-lm'])],
                                  capture_output=True, text=True)
            if done.returncode:
                raise SystemExit(f'{name} does not compile:\n{done.stderr[:4000]}')
            return exe

        whole = '\n'.join((RUNTIME / name).read_text(encoding='utf-8').replace('#include "input_parts.h"\n', '').replace('#pragma once\n', '') for name in FILES)
        # What stays the same from fault to fault is compiled once
        (folder / 'surroundings.h').write_text(HOST + GAMEPAD, encoding='utf-8')
        subprocess.run([args.cc, *flags, '-I', str(RUNTIME), '-I', str(folder), '-x', 'c-header', str(folder / 'surroundings.h'), '-o', str(folder / 'host.pch')], check=True)
        host = ('-include-pch', str(folder / 'host.pch'))
        run = lambda exe, *more: subprocess.run([str(exe), *more], capture_output=True, text=True, timeout=60)
        with ThreadPoolExecutor(6) as pool:
            if args.against:
                return compare(args.against, whole, build, run, pool)
            done = run(build('checks', whole + CHECKS, host=host))
            if done.returncode:
                raise SystemExit(done.stdout[:6000] or f'the checks end with {done.returncode}')

            def fault(item):
                n, (what, old, new) = item
                if whole.count(old) != 1:
                    return f'{what}: its text is there {whole.count(old)} times'
                try:
                    return None if run(build(f'fault{n}', whole.replace(old, new) + CHECKS, host=host)).returncode else f'{what}: not noticed'
                except subprocess.TimeoutExpired:
                    return None
            missed = [m for m in pool.map(fault, enumerate(FAULTS)) if m]
    if missed:
        raise SystemExit('\n'.join(missed))
    print(f'input: checks passed, {len(FAULTS)} planted faults noticed')


if __name__ == '__main__':
    main()
