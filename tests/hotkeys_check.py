"""Check the port's hotkeys (runtime/hotkeys.c) and the free camera's controls (runtime/freecam_input.c) without a game.

python tests/hotkeys_check.py --cc clang
    runs the checks, then plants faults in copies of the sources and expects the checks to notice each one.
python tests/hotkeys_check.py --cc clang --against <runtime folder from before hotkeys.c>
    instead polls the same random presses, settings and menus through the old code in its input.c, and compares
    what the game gets and what is done at every poll.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'runtime'

VULKAN = 'typedef void *VkInstance, *VkPhysicalDevice, *VkDevice, *VkQueue, *VkCommandBuffer, *VkImage, *VkImageView; typedef int VkFormat; typedef struct { int width, height; } VkExtent2D;\n'

HOST = r'''
#include <ctype.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "anim_player.h"
#include "armor_sets.h"
#include "cfg.h"
#include "coop_chat.h"
#include "first_person.h"
#include "freecam_press.h"
#include "host.h"
#include "input.h"
#include "input_map.h"
#include "input_wsys.h"
#include "platform/platform.h"
#include "ragdoll.h"
#include "screenshot.h"
#include "spawner.h"
#include "true_pause.h"
#include "ui/menu.h"
#include "ui_text.h"
#include "zgw_play.h"
static uint64_t now = 1000000000ull;
static char did[1 << 14], told[1 << 16];     // what was done, each with ';' behind it, and the log
static void add(char *to, size_t cap, const char *f, va_list a) { size_t n = strlen(to); if (n + 300 < cap) vsnprintf(to + n, 299, f, a); }
static void act(const char *f, ...) { va_list a; va_start(a, f); add(did, sizeof did, f, a); va_end(a); }
void rt_log(const char *f, ...) { char line[300] = ""; va_list a; va_start(a, f); add(line, sizeof line + 300, f, a); va_end(a); if (!strstr(told, line) && strlen(told) < 60000) strcat(strcat(told, line), "\n"); }
// The settings: "NAME", value
static struct { char name[48], value[64]; } settings[80];
static unsigned version;
static const char *find(const char *k) { for (int i = 0; i < 80 && *settings[i].name; i++) if (!strcmp(settings[i].name, k + 5)) return settings[i].value; return ""; }
static void set(const char *name, const char *value) { int i = 0; while (*settings[i].name && strcmp(settings[i].name, name)) i++; snprintf(settings[i].name, 48, "%s", name); snprintf(settings[i].value, 64, "%s", value); version++; }
const char *cfg_value(const char *k) { return find(k); }
const char *cfg_get(const char *k) { const char *v = find(k); return *v ? v : NULL; }
int cfg_bool(const char *k) { return !strcmp(find(k), "1"); }
double cfg_double(const char *k) { return atof(find(k)); }
unsigned cfg_version(void) { return version; }
void cfg_set(const char *k, const char *v) { act("set %s=%s;", k, v); set(k + 5, v); }
int cfg_save(void) { act("save;"); return 1; }
uint64_t plat_now_ns(void) { return now; }
// The devices
static uint8_t keys[KEY_COUNT], pad_seen[PAD_COUNT + 1];
static int16_t trigger_seen[2];
static int front = 1, only, captured = 1, allowed = 1, layout, menu, talk, outfits = 1, paused, mouse[2];
int ikb_foreground(void) { return front; }
static int all_keys;   // the system tells of keys that are not meant for the game as well
int ikb_down(int k) { return ((front && !only) || all_keys) && keys[k]; }
int ikb_captured(void) { return captured; }
int input_cursor_allowed(void) { return allowed; }
void ikb_mouse_take(int32_t *x, int32_t *y) { *x = mouse[0]; *y = mouse[1]; mouse[0] = mouse[1] = 0; }
// The camera and the rest of the port
static int state, playing, path, views, flights, refuse;
int freecam_available(void) { return 1; }
int freecam_state(void) { return state; }
void freecam_switch(void) { state = state == FREECAM_MOVE ? FREECAM_LOCK : FREECAM_MOVE; act("switch %d;", state); }
int freecam_leave(void) { int was = state; state = 0; act("leave;"); return was != 0; }
void freecam_pad(const FreecamPad *p) { act("fly %.4f %.4f %.4f %.4f %.4f %.4f %g %g %d;", p->lx, p->ly, p->rx, p->ry, p->lt, p->rt, p->roll + 0.0, p->fov + 0.0, p->slow != 0); }
void freecam_speed_click(int f) { act("speed %d;", f); }
void freecam_mouse(double x, double y) { act("mouse %.3f %.3f;", x, y); }
int freecam_warp_request(void) { act("warp;"); if (refuse) return 0; state = 0; return 1; }
int freecam_warp_undo(void) { act("undo;"); return !refuse; }
int freecam_back(void) { act("back;"); return 1; }
int freecam_path_playing(void) { return playing; }
int freecam_path_add_key(void) { act("add key;"); return refuse ? 0 : ++path; }
int freecam_path_count(void) { return path; }
void freecam_path_play(int on) { act("play %d;", on); playing = on; }
int freecam_view_next(void) { act("view;"); return refuse ? -1 : views; }
int freecam_view_save_free(void) { act("keep view;"); return refuse ? -1 : views++ % 5; }
int freecam_subject_toggle(void) { act("lock on;"); return 1; }
void freecam_flight_info(FreecamFlightInfo *f) { memset(f, 0, sizeof *f); f->recording = flights & 1; f->playing = flights >> 1 & 1; }
int freecam_flight_record(int on) { act("record %d;", on); flights ^= 1; return 1; }
int freecam_flight_play(int on) { act("fly it %d;", on); flights ^= 2; return !refuse; }
void freecam_hud_toggle(void) { act("hud;"); }
void menu_toast(int t, int ms) { act("say %d %d;", t, ms); }
void menu_toast_value(int t, double v, int ms) { act("say %d %g %d;", t, v, ms); }
void screenshot_request(void) { act("picture;"); }
void vk_color_look_next(void) { act("look;"); }
void vk_color_bypass_toggle(void) { act("color;"); }
void fx_bypass_toggle(void) { act("effects;"); }
void vk_dof_measure_hotkey(void) { act("focus;"); }
void vk_itempick_hotkey(void) { act("shine;"); }
void vk_wlight_hotkey(void) { act("light;"); }
void vk_emitters_hotkey(void) { act("emitter;"); }
void first_person_toggle(void) { act("first person;"); }
void ragdoll_request(void) { act("limp;"); }
void armor_hood_request(void) { act("hood;"); }
int armor_sets_live(void) { return outfits; }
void armor_sets_hotkey(int back) { act("outfit %d;", back); }
int true_pause_active(void) { return paused; }
void true_pause_toggle(void) { act("pause;"); paused = !paused; }
void anim_hotkey(void) { act("anim;"); }
void anim_live(void) {}
void zgw_pose_next(void) { act("pose;"); }
void zgw_play_step(int b) { act("play step %d;", b); }
int spawner_again(void) { act("spawn;"); return !refuse; }
int coop_chat_ready(void) { return talk; }
void coop_chat_quick_keys(int k) { act("quick %d;", k); }
void coop_chat_keys(const uint8_t d[CHAT_KEYS], int ok) { act("chat %d%d%d%d%d %d;", d[0] != 0, d[1] != 0, d[2] != 0, d[3] != 0, d[4] != 0, ok); }
static void inv_armor_input(uint64_t *b, int32_t l[2]) { act("inventory %llx %d;", (unsigned long long)*b, l[0]); }
static void zgw_wheel_input(uint64_t *b, int ok) { act("wheel %llx %d;", (unsigned long long)*b, ok); }
#include "input_map.c"
SOURCE
'''

CHECKS = HOST + r'''
static int failed;
#define CHECK(x) do { if (!(x)) { failed++; printf("line %d: %s   (%s)\n", __LINE__, #x, did); } } while (0)
#define SAW(x) CHECK(strstr(did, x))
#define NOT(x) CHECK(!strstr(did, x))
#define BIT(x) (1ull << (x))
static uint64_t script, b;
static uint8_t chat[CHAT_KEYS], left_over[KEY_COUNT];
static int32_t l[2], r[2], stick;
// One poll as input.c does it
static void poll(void) {
    did[0] = 0; now += 16000000;
    b = input_map_pad_buttons(pad_seen, layout) | script;
    l[0] = l[1] = r[0] = r[1] = stick;
    memcpy(left_over, keys, sizeof keys);
    hotkeys_take(front ? left_over : NULL);
    HotInput in = {pad_seen, 0, layout, front && !only};
    uint32_t press = hotkeys_run(HOT_VIEW, &in, menu, &b, l);
    in.scripted = script;
    uint64_t flight = freecam_input_step(&in, trigger_seen, 0.5f, menu, &b, l, r);
    press |= hotkeys_run(HOT_OUTFIT, &in, menu, &b, l); act("outfits %llx;", (unsigned long long)b);
    press |= hotkeys_run(HOT_PLAY, &in, menu, &b, l);
    hotkeys_chat(chat);
    freecam_input_act(flight); hotkeys_act(press);
}
static void pads(uint32_t places) { for (int p = 0; p <= PAD_GUIDE; p++) pad_seen[p] = places >> p & 1; poll(); }
static void key(int k, int down) { keys[k] = (uint8_t)down; poll(); }
#define P(x) (1u << PAD_##x)

int main(void) {
    input_map_reset(); all_keys = 1;
    // Names of combinations
    CHECK(input_pad_combo("T", "zl+ZR + south") == (P(ZL) | P(ZR) | P(SOUTH)) && input_pad_combo("T", "home") == 1u << PAD_COUNT && input_pad_combo("T", " Guide+l+") == (1u << PAD_COUNT | P(L)) && !input_pad_combo("T", ""));
    CHECK(!input_pad_combo("TOTK_T", "l+nope") && strstr(told, "input: TOTK_T=l+nope: nope is not a gamepad button (south"));
    // A place can be reached by the script through its button, Home cannot
    uint8_t held[PAD_COUNT + 1] = {0}; held[PAD_L] = held[PAD_R] = 1;
    HotInput in = {held, BIT(B_A), PAD_LAYOUT_XBOX, 1};
    CHECK(combo_held(&in, P(L) | P(SOUTH) | P(EAST) | 1u << PAD_GUIDE) == (P(L) | P(SOUTH)));
    in.layout = PAD_LAYOUT_NINTENDO; CHECK(combo_held(&in, P(SOUTH) | P(EAST)) == P(EAST));
    CHECK(combo_buttons(P(L) | P(EAST) | 1u << PAD_GUIDE, PAD_LAYOUT_NINTENDO) == (BIT(B_L) | BIT(B_A)));
    // Settings
    HotSetting s = {"TOTK_X_KEY", 0, 0}, c = {"TOTK_X_PAD", 0, 0}, nothing = {NULL, 0, 0};
    CHECK(key_setting(&s) == KEY_NONE && !key_setting(&nothing) && !combo_setting(&nothing));
    set("X_KEY", "F4"); set("X_PAD", "l+r"); CHECK(key_setting(&s) == KEY_F4 && combo_setting(&c) == (P(L) | P(R)));
    set("X_KEY", "None"); set("X_PAD", "NONE"); told[0] = 0; CHECK(!key_setting(&s) && !combo_setting(&c) && !*told);
    set("X_KEY", "banana"); CHECK(!key_setting(&s) && strstr(told, "input: TOTK_X_KEY=banana is not a key name (docs/controls.md)"));

    // Every hotkey by its key and by its combination
    static const struct { const char *name, *does; int plain; } all[] = {
        {"SCREENSHOT", "picture;", 1}, {"COLOR_BYPASS", "color;", 1}, {"EFFECTS_BYPASS", "effects;", 1}, {"HUD_TOGGLE", "hud;", 1}, {"FIRST_PERSON", "first person;", 0},
        {"RAGDOLL", "limp;", 0}, {"ANIM", "anim;", 0}, {"ZGW_POSE", "pose;", 0}, {"HOOD", "hood;", 0}, {"DOF_MEASURE", "focus;", 1}, {"GLOSS_PICK", "shine;", 1}, {"WORLD_LIGHT", "light;", 1},
        {"EMITTER", "emitter;", 1}, {"ARMOR_NEXT", "outfit 0;", 0}, {"ARMOR_BACK", "outfit 1;", 0}, {"SPAWN_AGAIN", "spawn;", 1}};
    char name[60];
    for (unsigned i = 0; i < sizeof all / sizeof *all; i++) {
        const char *does = all[i].does; const int early = i == 0 || i == 1 || i == 3;
        snprintf(name, 60, "%s_KEY", all[i].name); set(name, "f3"); snprintf(name, 60, "%s_PAD", all[i].name); set(name, "l+capture+south");
        key(KEY_F3, 1); SAW(does); CHECK(!left_over[KEY_F3]); poll(); NOT(does); key(KEY_F3, 0); NOT(does);
        menu = 1; key(KEY_F3, 1); NOT(does); CHECK(!left_over[KEY_F3]); key(KEY_F3, 0); menu = 0;
        front = 0; key(KEY_F3, 1); NOT(does); front = 1; key(KEY_F3, 0);
        pads(P(L) | P(CAPTURE)); NOT(does); CHECK(b == BIT(B_L));
        pads(P(L) | P(CAPTURE) | P(SOUTH)); SAW(does); CHECK(b == (all[i].plain ? BIT(B_L) | BIT(B_B) : 0));
        pads(P(L) | P(CAPTURE) | P(SOUTH)); NOT(does); pads(P(L) | P(Z_)); NOT(does); CHECK(b == (all[i].plain ? BIT(B_L) | BIT(B_ZR) : BIT(B_ZR)));
        pads(0); pads(P(L)); CHECK(b == BIT(B_L)); pads(0);
        menu = 1; pads(P(L) | P(CAPTURE) | P(SOUTH)); NOT(does); CHECK(b); menu = 0; pads(0);
        set(name, "l+r"); script = BIT(B_L) | BIT(B_R); poll(); if (early) NOT(does); else SAW(does);
        script = 0; poll(); set(name, "none"); snprintf(name, 60, "%s_KEY", all[i].name); set(name, "none");
        key(KEY_F3, 1); NOT(does); CHECK(left_over[KEY_F3]); key(KEY_F3, 0);
    }
    // The inventory reads what the armor sets left it, and what the others will take
    set("ARMOR_NEXT_PAD", "l+r"); pads(P(L) | P(R)); SAW("outfits 0;"); pads(0); set("ARMOR_NEXT_PAD", ""); set("HOOD_PAD", "l+r"); pads(P(L) | P(R)); SAW("outfits c0;"); CHECK(!b); pads(0); set("HOOD_PAD", "");
    set("ARMOR_BACK_KEY", "f2"); outfits = 0; key(KEY_F2, 1); NOT("outfit 1"); key(KEY_F2, 0); outfits = 1;
    set("SPAWN_AGAIN_KEY", "f7"); refuse = 1; told[0] = 0; key(KEY_F7, 1); CHECK(strstr(told, "nothing was spawned yet")); key(KEY_F7, 0); refuse = 0;
    // One key for two
    set("FIRST_PERSON_KEY", "f7"); key(KEY_F7, 1); SAW("first person;"); NOT("spawn;"); key(KEY_F7, 0); set("FIRST_PERSON_KEY", ""); set("SPAWN_AGAIN_KEY", "");
    // Pictures and the camera on the same button
    set("SCREENSHOT_PAD", "guide"); set("FREECAM_PAD", "guide"); pads(1u << PAD_GUIDE); NOT("picture;"); SAW("switch 1;"); pads(0); state = 0; poll();
    set("FREECAM_PAD", "capture"); pads(1u << PAD_GUIDE); SAW("picture;"); pads(0);
    set("FREECAM_EXIT_PAD", "guide"); pads(1u << PAD_GUIDE); SAW("picture;"); NOT("leave;"); pads(0);
    state = FREECAM_LOCK; pads(1u << PAD_GUIDE); NOT("picture;"); SAW("leave;"); CHECK(!state); pads(0); set("FREECAM_EXIT_PAD", ""); set("SCREENSHOT_PAD", "");
    // The chat
    set("COOP_CHAT_KEY", "enter"); set("COOP_LOCAL_KEY", "f2"); set("ARMOR_BACK_KEY", "f2"); set("COOP_TEAM_PAD", "l+r"); set("COOP_QUICK_PAD", "l+zl");
    key(KEY_ENTER, 1); CHECK(!chat[0] && left_over[KEY_ENTER]); key(KEY_ENTER, 0); key(KEY_F2, 1); SAW("outfit 1"); key(KEY_F2, 0); pads(P(L) | P(R)); CHECK(!chat[CHAT_KEY_TEAM] && b); pads(0);
    talk = 1; key(KEY_ENTER, 1); CHECK(chat[CHAT_KEY_OPEN] && !left_over[KEY_ENTER]); poll(); CHECK(chat[CHAT_KEY_OPEN]); menu = 1; poll(); CHECK(chat[CHAT_KEY_OPEN]); menu = 0; front = 0; poll(); CHECK(!chat[0]); front = 1; poll(); CHECK(chat[0]); key(KEY_ENTER, 0); CHECK(!chat[0]);
    key(KEY_F2, 1); CHECK(chat[CHAT_KEY_LOCAL]); NOT("outfit 1"); key(KEY_F2, 0); pads(P(L) | P(R)); CHECK(chat[CHAT_KEY_TEAM] && !chat[CHAT_KEY_QUICK] && !b); pads(P(L)); CHECK(!chat[CHAT_KEY_TEAM] && !b);
    pads(0); pads(P(L) | P(ZL)); CHECK(chat[CHAT_KEY_QUICK]); menu = 1; poll(); CHECK(!chat[CHAT_KEY_QUICK]); menu = 0; pads(0); talk = 0;
    set("ARMOR_BACK_KEY", "");
    // The pause
    set("PAUSE_PAD", "back+start"); stick = 500; pads(P(BACK) | P(START)); SAW("pause;"); CHECK(!b && l[0] == 500); pads(P(BACK) | P(EAST)); CHECK(!b && !l[0] && !l[1] && r[0] == 500);
    pads(0); pads(P(EAST)); CHECK(!b); pads(P(BACK) | P(START)); SAW("pause;"); CHECK(!paused); pads(P(EAST)); CHECK(!b && l[0] == 500); pads(0); pads(P(EAST)); CHECK(b == BIT(B_A)); pads(0); stick = 0;

    // The free camera's own button: tap, hold, and what the game sees of it
    set("FREECAM_PAD", "l+south"); pads(P(L)); CHECK(b == BIT(B_L)); pads(P(L) | P(SOUTH)); SAW("switch 1;"); CHECK(!b); pads(P(L)); NOT("switch"); CHECK(!b); pads(P(L) | P(SOUTH)); NOT("switch"); pads(0);
    pads(P(L) | P(SOUTH)); NOT("switch"); pads(P(L)); SAW("switch 2;"); CHECK(!b); pads(P(L) | P(ZR)); CHECK(b == BIT(B_ZR)); pads(0); pads(P(L)); CHECK(b == BIT(B_L)); pads(0);
    menu = 1; pads(P(L) | P(SOUTH)); NOT("switch"); CHECK(b == (BIT(B_L) | BIT(B_B))); menu = 0; pads(0); NOT("switch");
    pads(P(L) | P(SOUTH)); now += 500000000; poll(); SAW("leave;"); CHECK(!state); pads(0); NOT("switch");
    set("FREECAM_KEY", "g"); key(KEY_G, 1); SAW("switch 1;"); key(KEY_G, 0); NOT("switch"); key(KEY_G, 1); key(KEY_G, 0); SAW("switch 2;"); key(KEY_G, 1); front = 0; poll(); NOT("switch"); key(KEY_G, 0); front = 1; poll(); NOT("switch"); state = 0;
    menu = 1; key(KEY_G, 1); NOT("switch"); menu = 0; poll(); NOT("switch"); key(KEY_G, 0); only = 1; key(KEY_G, 1); NOT("switch"); key(KEY_G, 0); only = 0;
    // Flying
    set("FREECAM_PAD", ""); set("FREECAM_KEY", ""); set("FREECAM_SLOW_PAD", "lstick"); set("FREECAM_SLOW_KEY", "lshift");
    state = FREECAM_MOVE; stick = 32767; trigger_seen[0] = 1600; trigger_seen[1] = 17203; script = BIT(B_L) | BIT(B_LEFT) | BIT(B_DOWN) | BIT(B_A); poll();
    SAW("fly 1.0000 1.0000 1.0000 1.0000 0.0000 0.5000 -1 1 0;"); NOT("speed"); CHECK(!b && !l[0] && !l[1] && !r[0] && !r[1]);
    script = 0; poll(); script = BIT(B_L) | BIT(B_RIGHT) | BIT(B_UP) | BIT(B_ZL); poll(); SAW("speed 0;"); SAW(" 1.0000 0.5000 1 -1 0;"); poll(); NOT("speed");
    script = BIT(B_RIGHT) | BIT(B_UP) | BIT(B_ZL) | BIT(B_ZR); poll(); SAW(" 1.0000 1.0000 0 0 0;"); script = BIT(B_R); poll(); SAW("speed 1;"); script = 0;
    pads(P(LSTICK)); SAW(" 0 0 1;"); pads(0); SAW(" 0 0 0;"); key(KEY_LSHIFT, 1); SAW(" 0 0 1;"); key(KEY_LSHIFT, 0);
    mouse[0] = 3; mouse[1] = -4; poll(); SAW("mouse 1.500 -2.000;"); poll(); NOT("mouse"); mouse[0] = 1; captured = 0; poll(); NOT("mouse"); captured = 1; allowed = 0; poll(); NOT("mouse"); allowed = 1; poll(); SAW("mouse");
    stick = 9; script = BIT(B_A); menu = 1; poll(); SAW("fly 0.0000 0.0000 0.0000 0.0000 0.0000 0.0000 0 0 0;"); CHECK(b == BIT(B_A) && l[0] == 9); menu = 0; script = 0; stick = 0; poll();
    // The photo buttons
    set("FREECAM_PHOTO_BUTTONS", "1"); set("FREECAM_GUIDES", "off"); pads(P(EAST)); SAW("picture;"); poll(); NOT("picture"); pads(P(WEST)); SAW("look;"); pads(P(NORTH)); SAW("set TOTK_FREECAM_GUIDES=thirds;save;");
    pads(0); pads(P(NORTH)); SAW("=golden;"); pads(0); pads(P(NORTH)); SAW("=cross;"); pads(0); pads(P(NORTH)); SAW("=off;"); pads(0);
    pads(P(ZL)); pads(P(ZL) | P(EAST)); NOT("picture"); pads(P(EAST)); NOT("picture"); pads(P(ZR) | P(WEST)); NOT("look"); pads(0); set("FREECAM_PHOTO_BUTTONS", "0"); pads(P(EAST)); NOT("picture"); pads(0); set("FREECAM_PHOTO_BUTTONS", "1");
    state = 0; pads(P(EAST)); state = FREECAM_MOVE; poll(); NOT("picture"); pads(0);
    // The teleport and the silence after it
    set("FREECAM_WARP_PAD", "zl+zr+south"); set("FREECAM_WARP_KEY", "t"); pads(P(ZL) | P(ZR)); NOT("warp"); pads(P(ZL) | P(ZR) | P(SOUTH)); SAW("warp;"); NOT("fly"); CHECK(!b && !state);
    pads(P(ZR) | P(EAST)); CHECK(!b); pads(P(EAST)); CHECK(b == BIT(B_A)); pads(0);
    pads(P(ZL) | P(ZR) | P(SOUTH)); NOT("warp"); state = FREECAM_MOVE; poll(); NOT("warp"); pads(P(ZL) | P(ZR)); pads(P(ZL) | P(ZR) | P(SOUTH)); NOT("warp"); pads(0);
    pads(P(ZL)); key(KEY_T, 1); SAW("warp;"); CHECK(!b); poll(); CHECK(!b); key(KEY_T, 0); CHECK(b == BIT(B_ZL)); pads(0);
    state = FREECAM_MOVE; refuse = 1; key(KEY_T, 1); SAW("warp;"); SAW("fly"); key(KEY_T, 0); refuse = 0;
    menu = 1; key(KEY_T, 1); NOT("warp"); menu = 0; keys[KEY_T] = 0; poll();
    // Its other hotkeys
    static const struct { const char *name, *does, *or_else; } more[] = {{"BACK", "back;", "back;"}, {"UNDO", "undo;", "undo;say %d 2000;"}, {"PATH_ADD", "add key;say %d 1 1500;", "add key;say %d 2500;"}, {"PATH_PLAY", "play 1;", "play 0;"},
        {"VIEW_NEXT", "view;say %d 3 1500;", "view;say %d 2500;"}, {"VIEW_SAVE", "keep view;say %d 3 1500;", "keep view;say %d 2500;"}, {"LOCK", "lock on;", "lock on;"}, {"FLIGHT_REC", "record 1;", "record 0;"}, {"FLIGHT_PLAY", "fly it 1;", "fly it 0;say %d 2500;"}};
    static const int said[][2] = {{0, 0}, {0, UI_FREECAM_UNDO_NONE}, {UI_FREECAM_KEY_ADDED, UI_FREECAM_PATH_FULL}, {0, 0}, {UI_FREECAM_VIEW_NOW, UI_FREECAM_VIEW_NONE}, {UI_FREECAM_VIEW_KEPT, UI_FREECAM_VIEW_FULL}, {0, 0}, {0, 0}, {0, UI_FREECAM_FLIGHT_NONE}};
    views = 2;
    for (unsigned i = 0; i < sizeof more / sizeof *more; i++) {
        char want[80], pad_name[60]; snprintf(name, 60, "FREECAM_%s_KEY", more[i].name); snprintf(pad_name, 60, "FREECAM_%s_PAD", more[i].name); set(name, "p"); set(pad_name, "zl+back");
        views = 2; path = i == 3 ? 2 : 0; playing = 0; flights = 0; refuse = 0;
        snprintf(want, 80, more[i].does, said[i][0]); key(KEY_P, 1); SAW(want); poll(); NOT(more[i].name[0] == 'B' ? "back" : want); key(KEY_P, 0);
        refuse = 1; path = 9; if (i == 7) flights = 1; if (i == 8) flights = 2;
        snprintf(want, 80, more[i].or_else, said[i][1]); pads(P(ZL) | P(BACK)); SAW(want); poll(); NOT(want); pads(0);
        state = FREECAM_LOCK; key(KEY_P, 1); if (i == 1) { SAW("undo;"); NOT("say"); } else NOT(want); key(KEY_P, 0); pads(P(ZL) | P(BACK)); NOT(want); NOT("undo;"); pads(0); state = FREECAM_MOVE;
        menu = 1; key(KEY_P, 1); NOT(want); menu = 0; poll(); NOT(want); key(KEY_P, 0); refuse = 0; set(name, ""); set(pad_name, "");
    }
    set("FREECAM_PATH_PLAY_KEY", "p"); path = 1; playing = 0; key(KEY_P, 1); NOT("play 1"); snprintf(name, 60, "say %d 2500", UI_FREECAM_PATH_SHORT); SAW(name); key(KEY_P, 0);
    set("FREECAM_PATH_ADD_KEY", "o"); playing = 1; key(KEY_O, 1); NOT("add key"); key(KEY_O, 0); playing = 0; path = 0; refuse = 1; key(KEY_O, 1); SAW("add key;"); NOT("say"); key(KEY_O, 0); refuse = 0;
    // The exit
    set("FREECAM_EXIT_PAD", "l+south"); set("FREECAM_PAD", "l+south"); state = FREECAM_MOVE; pads(P(L) | P(SOUTH)); NOT("leave"); pads(0); SAW("switch 2;"); set("FREECAM_PAD", "south");
    pads(P(SOUTH)); pads(P(L) | P(SOUTH)); SAW("leave;"); CHECK(!b); pads(P(L) | P(ZR)); NOT("switch"); CHECK(!b); pads(P(ZR)); CHECK(b == BIT(B_ZR)); pads(0);
    set("FREECAM_EXIT_KEY", "k"); key(KEY_K, 1); NOT("leave"); key(KEY_K, 0); state = FREECAM_MOVE; key(KEY_K, 1); SAW("leave;"); pads(P(ZR)); CHECK(!b); key(KEY_K, 0); CHECK(b == BIT(B_ZR)); pads(0);
    set("FREECAM_KEY", "k"); state = FREECAM_MOVE; key(KEY_K, 1); NOT("leave"); key(KEY_K, 0); SAW("switch 2;");
    return failed != 0;
}
'''.replace('P(Z_)', 'P(ZR)')

TRACE = HOST + r'''
static uint64_t seed;
static unsigned any(unsigned n) { seed = seed * 6364136223846793005ull + 1442695040888963407ull; return (unsigned)((seed >> 33) % n); }
static int g_menu, g_block; static uint64_t script_seen;
static float mouse_sens_get(void) { return 1.5f; }
static int gamepad_only(void) { return only; }
static int pad_layout_get(void) { return layout; }
static void poll(int toggle) {
    uint64_t b = input_map_pad_buttons(pad_seen, layout); int32_t sl[2], sr[2];
    for (int i = 0; i < 2; i++) sl[i] = (int)any(65535) - 32767, sr[i] = (int)any(65535) - 32767;
    static uint8_t down[KEY_COUNT]; for (int k = 0; k < KEY_COUNT; k++) down[k] = (uint8_t)ikb_down(k);
    DECLARE
    if (ikb_foreground()) { KEYS_FRONT } else { KEYS_BACK }
    b |= input_map_buttons(down) | script_seen;
    GATES
    printf("%llx %d %d %d %d", (unsigned long long)b, sl[0], sl[1], sr[0], sr[1]);
}
static int order(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }
int main(int argc, char **argv) {
    (void)argc;
    seed = strtoull(argv[1], NULL, 10) * 7919;
    input_map_reset();
    static const char *const names[] = {"SCREENSHOT", "COLOR_BYPASS", "EFFECTS_BYPASS", "HUD_TOGGLE", "FIRST_PERSON", "RAGDOLL", "ANIM", "ZGW_POSE", "COOP_CHAT", "COOP_LOCAL", "COOP_PRIVATE", "COOP_TEAM", "COOP_QUICK", "HOOD",
        "DOF_MEASURE", "GLOSS_PICK", "WORLD_LIGHT", "EMITTER", "ARMOR_NEXT", "ARMOR_BACK", "SPAWN_AGAIN", "PAUSE", "FREECAM", "FREECAM_WARP", "FREECAM_SLOW", "FREECAM_BACK", "FREECAM_UNDO", "FREECAM_PATH_ADD", "FREECAM_PATH_PLAY",
        "FREECAM_VIEW_NEXT", "FREECAM_VIEW_SAVE", "FREECAM_LOCK", "FREECAM_FLIGHT_REC", "FREECAM_FLIGHT_PLAY", "FREECAM_EXIT"};
    enum { NAMES = sizeof names / sizeof *names };
    static const char *const some[] = {"", "none", "None", "bogus", "f2", "f3", "f4", "f5", "f6", "f7", "g", "h", "k", "mouse_x1", "insert", "t", "lshift", "p", "o", "num1", "num2", "num3", "num4", "delete", "home"};
    for (int n = 0; n < 2 * NAMES; n++) { char full[60]; snprintf(full, 60, "%s_%s", names[n / 2], n & 1 ? "PAD" : "KEY"); set(full, ""); }
    set("FREECAM_PHOTO_BUTTONS", "1"); set("FREECAM_GUIDES", "off");
    uint32_t aim = 0; int aim_key = 0;
    for (unsigned n = 0; n < 60000; n++) {
        now += 16000000 + any(1000000);
        if (!any(150)) { char full[60], value[60]; int i = (int)any(NAMES), pad = (int)any(2); snprintf(full, 60, "%s_%s", names[i], pad ? "PAD" : "KEY");
            if (!pad) snprintf(value, 60, "%s", some[any(sizeof some / sizeof *some)]);
            else { value[0] = 0; for (int k = (int)any(4); k > 0; k--) { int p = 1 + (int)any(PAD_COUNT); strcat(value, p == PAD_COUNT ? "guide" : input_pad_name(p)); if (k > 1) strcat(value, "+"); } if (!any(20)) strcpy(value, "l+junk"); }
            set(full, value); }
        if (!any(500)) set("FREECAM_PHOTO_BUTTONS", any(4) ? "1" : "0");
        // Fingers: they go for one of the combinations, keys, or something else, one button after the other
        if (!any(12)) { char full[60]; snprintf(full, 60, "TOTK_%s_%s", names[any(NAMES)], "PAD"); const char *v = find(full); aim = any(3) && *v && !strstr(v, "junk") ? input_pad_combo("", v) : any(3) ? 0 : 1u << (1 + any(PAD_COUNT)); }
        for (int p = 1; p <= PAD_COUNT; p++) if (!any(3)) pad_seen[p] = aim >> p & 1; if (!any(60)) pad_seen[1 + any(PAD_COUNT)] ^= 1;
        if (!any(10)) aim_key = any(2) ? 0 : input_key_id(some[any(sizeof some / sizeof *some)]);
        for (int k = 1; k < KEY_COUNT; k++) if (!any(3)) keys[k] = k == aim_key; if (!any(100)) keys[1 + any(KEY_COUNT - 1)] ^= 1;
        script_seen = any(30) ? script_seen : any(2) ? 0 : 1ull << any(16) | 1ull << any(16);
        if (!any(200)) front = !front; if (!front && !any(20)) front = 1; if (!any(400)) only = !only; if (!any(300)) captured = !captured; if (!any(300)) allowed = !allowed;
        if (!any(200)) layout = (int)any(PAD_LAYOUT_COUNT); if (!any(100)) g_menu = any(3) == 0; if (!any(150)) g_block = any(4) == 0; if (!any(100)) talk = !talk; if (!any(200)) outfits = !outfits; if (!any(80)) paused = 0; if (!any(40)) refuse = !refuse;
        if (!any(400)) state = (int)any(3);
        if (!any(3)) trigger_seen[any(2)] = (int16_t)(any(33000) - 200); mouse[0] += (int)any(9) - 4; mouse[1] += any(5) ? 0 : 3;
        poll(!any(200));
        char *parts[200]; int count = 0; for (char *t = strtok(did, ";"); t && count < 200; t = strtok(NULL, ";")) parts[count++] = t;
        qsort(parts, (size_t)count, sizeof *parts, order);
        for (int i = 0; i < count; i++) if (!i || strcmp(parts[i], parts[i - 1])) printf(" %s;", parts[i]);
        printf(" state %d\n", state); did[0] = 0;
    }
    printf("== log\n%s", told);
}
'''


def cut(text, start, end, after=None):
    at = text.index(start, text.index(after) if after else 0)
    return text[at:text.index(end, at)]


def old_parts(runtime):
    text = (runtime / 'input.c').read_text(encoding='utf-8')
    poll = text[text.index('static void poll_merged('):]
    source = 'enum { STICK_MAX = 32767 };\n#define PAD_GUIDE_ PAD_COUNT\nstatic uint64_t script_seen; static int gamepad_only(void); static int pad_layout_get(void); static float mouse_sens_get(void);\n' \
        + cut(text, 'uint32_t input_pad_combo(', 'int input_pad_stick_percent(')
    declare = cut(poll, '    int color_bypass = 0', '    plat_mutex_lock(&lock);') + 'int shot_key_down = 0, bypass_key_down = 0, hud_key_down = 0;'
    keys = cut(poll, '            // The screenshot key reaches no binding', '            // Gamepad only (TOTK_GAMEPAD_ONLY)')
    gates = cut(poll, '        input_screenshot_gate(', '        // A press or a full-way stick') + cut(poll, '    freecam_gate(&b', '    plat_mutex_unlock(&lock);') \
        + cut(poll, '    if (photo) freecam_photo_act', '    if (changed)') + cut(poll, '    if (color_bypass) vk_', '    if (coop_down_token())')
    return source, declare, keys, '', gates


def new_parts():
    # The order input.c has them in (poll); tests/input_check.py checks that
    gates = """
    HotInput view = {pad_seen, 0, layout, 0};
    pressed = hotkeys_run(HOT_VIEW, &view, g_menu || g_block, &b, sl);
    int off_limits = toggle || g_menu || g_block;
    HotInput hot = {pad_seen, script_seen, layout, !only && ikb_foreground()};
    uint64_t flight = freecam_input_step(&hot, trigger_seen, 0.08f * mouse_sens_get(), off_limits, &b, sl, sr);
    pressed |= hotkeys_run(HOT_OUTFIT, &hot, off_limits, &b, sl);
    inv_armor_input(&b, sl);
    pressed |= hotkeys_run(HOT_PLAY, &hot, off_limits, &b, sl);
    uint8_t chat[CHAT_KEYS];
    hotkeys_chat(chat);
    int quick = (b >> B_UP & 1 || sl[1] > 20000 ? QUICK_UP : 0) | (b >> B_DOWN & 1 || sl[1] < -20000 ? QUICK_DOWN : 0) |
                (b >> B_A & 1 ? QUICK_SEND : 0) | (b >> B_B & 1 ? QUICK_LEAVE : 0);
    zgw_wheel_input(&b, !off_limits);
    freecam_input_act(flight);
    hotkeys_act(pressed);
    coop_chat_quick_keys(quick);
    coop_chat_keys(chat, !off_limits);
    zgw_play_step(b != 0);
    anim_live();
"""
    return new_source(), 'uint32_t pressed = 0;', 'hotkeys_take(down);', 'hotkeys_take(NULL);', gates


def new_source():
    return '\n'.join((RUNTIME / name).read_text(encoding='utf-8') for name in ('hotkeys.c', 'freecam_input.c'))


FAULTS = [
    ('Home is unknown', '!strcasecmp(name, "home") || ', ''),
    ('a wrong name leaves the rest', '            return 0;\n        }\n        combo |=', '            continue;\n        }\n        combo |='),
    ('settings are read once', '!= version) {', '== 0) {'),
    ('none is a name', '*text && strcasecmp(text, "none")', '*text'),
    ('the script presses nothing', 'in->scripted && in->scripted & combo_buttons', '0 && in->scripted & combo_buttons'),
    ('the layout does not count', 'combo_buttons(place, in->layout)', 'combo_buttons(place, 0 * in->layout)'),
    ('chat keys are taken with nobody there', 'down && (talk || !(h->is & CHAT))', 'down && (talk || 1)'),
    ('the key still reaches its binding', '        down[key] = 0;\n', ''),
    ('keys stay down in the background', '        h->key_down = 0;\n', '        if (down) h->key_down = 0;\n'),
    ('half a combination is enough', 'combo && held == combo && !off_limits', 'combo && held && !off_limits'),
    ('combinations work in the menu', 'held == combo && !off_limits', 'held == combo'),
    ('keys work in the menu', 'key = h->key_down && !off_limits', 'key = h->key_down'),
    ('a held key goes on', 'key && !h->key_held', 'key'),
    ('a held combination goes on', 'whole && !h->whole', 'whole'),
    ('the rest of a combination reaches the game', 'whole || (h->hiding && held)', 'whole'),
    ('buttons are hidden for ever', '(h->hiding && held)', 'h->hiding'),
    ('no button is hidden', 'if (h->is & HIDES && h->hiding)', 'if (0)'),
    ('every button is hidden', 'if (h->is & HIDES && h->hiding)', 'if (h->hiding)'),
    ('Home does two things', 'by_combo && freecam_input_claims(combo)', '0'),
    ('buttons pass in the pause', 'waiting = paused || h->whole', 'waiting = h->whole'),
    ('what is held as the pause ends reaches Link', '(waiting && *buttons)', '0'),
    ('the pause has buttons', 'if (waiting) *buttons = 0;', ''),
    ('Link walks in the pause', 'if (paused) left[0] = left[1] = 0;', ''),
    ('chat combinations with nobody there', 'off_limits || (chat && !coop_chat_ready())', 'off_limits'),
    ('the armor sets are always there', '(outfits || !(table[i].is & OUTFIT))', '1'),
    ('a menu lets go of the chat keys', 'h->key_down || h->whole;', 'h->key_held || h->whole;'),
    ('the chat combinations are forgotten', 'h->key_down || h->whole;', 'h->key_down;'),
    ('nothing to spawn, nothing said', 'if (!spawner_again()) rt_log', 'if (!spawner_again() && 0) rt_log'),
    ('the outfit before is the next', 'armor_sets_hotkey(1)', 'armor_sets_hotkey(0)'),
    ('camera keys in the background', 'in->keys ? key_setting(&c->key) : KEY_NONE', 'key_setting(&c->key)'),
    ('undo is silent in flight', '&& freecam_state() == FREECAM_MOVE) menu_toast', '&& 0) menu_toast'),
    ('undo complains in play', '&& freecam_state() == FREECAM_MOVE) menu_toast', ') menu_toast'),
    ('a path under way is bent', '    if (freecam_path_playing()) return;', '    if (0) return;'),
    ('a path of one', 'freecam_path_count() >= 2', 'freecam_path_count() >= 1'),
    ('views count from 0', 'slot + 1, 1500', 'slot, 1500'),
    ('recording never ends', 'freecam_flight_record(!flight.recording)', 'freecam_flight_record(1)'),
    ('a held hotkey goes on', 'combo_now && !presses[i].combo_was', 'combo_now'),
    ('a held camera key goes on', 'key_now && !presses[i].key_was', 'key_now'),
    ('hotkeys work with the view locked', 'int works = state == FREECAM_MOVE;', 'int works = state != FREECAM_OFF;'),
    ('the exit works in flight only', '            works = state != FREECAM_OFF;\n', ''),
    ('the exit takes the camera button', 'if (combo == combo_setting(&camera.combo)) by_combo = 0;', ''),
    ('the exit takes the camera key', 'if (key_setting(&c->key) == key_setting(&camera.key)) by_key = 0;', ''),
    ('undo by combination in play', '(i == UNDO && by_key)', '(i == UNDO && (by_key || by_combo))'),
    ('undo in flight only', ' || (i == UNDO && by_key)', ''),
    ('the camera has all of Home', '(freecam_state() != FREECAM_OFF && combo ==', '(combo =='),
    ('a trigger takes pictures', 'return trigger || !cfg_bool', 'return !cfg_bool'),
    ('photo buttons cannot be off', '!cfg_bool("TOTK_FREECAM_PHOTO_BUTTONS")', '0'),
    ('a held photo button goes on', 'now & ~photo_was;', 'now;'),
    ('the start of the flight takes a picture', '        photo_was = ~0ull;\n', ''),
    ('the guides stop', '{"golden", "cross"}', '{"golden", "golden"}'),
    ('the camera combination has no memory', '(held == combo || (holding && held))', 'held == combo'),
    ('a press again before all is up', 'parted = holding && (parted || held != combo);', 'parted = holding && held != combo;'),
    ('the key works past the window', 'off_limits || !ikb_foreground(), now', 'off_limits, now'),
    ('holding does nothing', '        if (wish == FCB_LEAVE) freecam_leave();\n', ''),
    ('a teleport held at the start', '(now && !holding)', 'now'),
    ('a teleport without letting go', 'holding = now || (holding && held);', 'holding = now;'),
    ('a teleport without a flight', 'pressed && freecam_state() == FREECAM_MOVE && ', 'pressed && '),
    ('triggers have no play', 'way < 0.05f ? 0 : (way - 0.05f) / 0.95f', 'way'),
    ('ZL is no trigger', 'return pressed ? 1 : way', 'return way'),
    ('the D-pad turns with both triggers', 'int both = ON(B_ZL) && ON(B_ZR);', 'int both = 0;'),
    ('the roll is the wrong way', 'ON(B_RIGHT) - ON(B_LEFT)', 'ON(B_LEFT) - ON(B_RIGHT)'),
    ('the zoom is the wrong way', 'ON(B_DOWN) - ON(B_UP)', 'ON(B_UP) - ON(B_DOWN)'),
    ('slow by the key only', 'whole(in, combo_setting(&slow.combo)) || ', ''),
    ('slow by the button only', ' || key_down(in, &slow)', ''),
    ('speed runs on', 'shoulder[i] && !shoulder_was[i]', 'shoulder[i]'),
    ('the shoulder held at the start counts', '        shoulder_was[0] = shoulder_was[1] = 1;   //', '        //'),
    ('a free mouse turns the camera', 'ikb_captured() && ikb_foreground()', 'ikb_foreground()'),
    ('the pointer turns the camera', ' && input_cursor_allowed()', ''),
    ('presses in the menu', '    if (off_limits) fresh = 0;\n', ''),
    ('the exit is also a tap', '        camera_combo.armed = camera_key.armed = 0;', '        //'),
    ('the teleport reaches the game', 'if (teleport(in, &by_combo)) silent.until = &warp, silent.combo = by_combo;', 'teleport(in, &by_combo);'),
    ('the exit reaches the game', '        silent.until = &presses[EXIT].is;\n', ''),
    ('silence for ever', '            silent.until = NULL;', '            ;'),
    ('the camera drifts behind the menu', 'else if (freecam_state() == FREECAM_MOVE) freecam_pad', 'else if (0) freecam_pad'),
    ('Link walks in flight', '*buttons = 0, left[0] = left[1] = right[0] = right[1] = 0;', '*buttons = 0;'),
    ('the camera button reaches the game', 'else *buttons &= ~combo_buttons(own, in->layout);', ''),
    ('the menu loses its buttons', '    if (off_limits) return to_do;\n', ''),
]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--cc', default=os.environ.get('CC', 'clang'))
    parser.add_argument('--against', type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='totk-hotkeys-') as temp:
        folder = Path(temp)
        (folder / 'vulkan').mkdir()   # menu.h names a few of its types
        (folder / 'vulkan/vulkan.h').write_text(VULKAN)

        def build(name, body, code):
            main, exe = folder / f'{name}.c', folder / f'{name}.exe'
            main.write_text(body.replace('SOURCE\n', code + '\n'), encoding='utf-8')
            done = subprocess.run([args.cc, '-std=gnu11', '-O1', '-Wall', '-Wextra', '-Wno-unused', '-Wno-ignored-attributes', '-Wno-misleading-indentation',
                                   '-D_GNU_SOURCE', '-D_CRT_SECURE_NO_WARNINGS', '-D_CRT_NONSTDC_NO_DEPRECATE', '-Dstrcasecmp=_stricmp' if os.name == 'nt' else '-DNO', '-I', str(RUNTIME), '-I', str(folder), str(main), '-o', str(exe)],
                                  capture_output=True, text=True)
            if done.returncode:
                raise SystemExit(f'{name} does not compile:\n{done.stderr[:3000]}')
            return exe

        with ThreadPoolExecutor(6) as pool:
            if args.against:
                def program(name, parts):
                    source, declare, front, back, gates = parts
                    body = TRACE
                    for mark, text in (('DECLARE', declare), ('KEYS_FRONT', front), ('KEYS_BACK', back), ('GATES', gates)):
                        body = body.replace(f'    {mark}\n', text + '\n').replace(f'{{ {mark} }}', '{\n' + text + '\n}')
                    return build(name, body, source)
                exes = list(pool.map(lambda a: program(*a), [('old', old_parts(args.against)), ('new', new_parts())]))
                seeds = range(1, 9)
                outs = list(pool.map(lambda job: subprocess.run([str(job[0]), str(job[1])], check=True, capture_output=True, text=True, timeout=120).stdout.split('== log\n'),
                                     [(exe, seed) for seed in seeds for exe in exes]))
                for seed in seeds:
                    old, new = outs[2 * seed - 2], outs[2 * seed - 1]
                    a, b = old[0].splitlines(), new[0].splitlines()
                    differ = [n for n in range(min(len(a), len(b))) if a[n] != b[n]]
                    logs = set(old[1].splitlines()) ^ set(new[1].splitlines())
                    print(f'  play {seed}: {len(a)} and {len(b)} polls, {len(differ)} differ; the log: {len(old[1].splitlines())} lines, {len(logs)} differ')
                    for n in differ[:2]:
                        print(f'    poll {n}\n    old {a[n][:400]}\n    new {b[n][:400]}')
                    for line in sorted(logs)[:4]:
                        print('    ' + ('old ' if line in old[1] else 'new ') + line)
                return
            source = new_source()
            done = subprocess.run([str(build('checks', CHECKS, source))], capture_output=True, text=True, timeout=60)
            if done.returncode:
                raise SystemExit(done.stdout + f'stopped with {done.returncode}')

            def noticed(number):
                what, right, wrong = FAULTS[number]
                if source.count(right) != 1:
                    return f'fault "{what}": its text is in the source {source.count(right)} times'
                exe = build(f'fault{number}', CHECKS, source.replace(right, wrong))
                return None if subprocess.run([str(exe)], capture_output=True, timeout=60).returncode else f'fault not noticed: {what}'
            missed = [m for m in pool.map(noticed, range(len(FAULTS))) if m]
        if missed:
            raise SystemExit('\n'.join(missed))
        print(f'hotkeys: checks passed, {len(FAULTS)} planted faults noticed')


if __name__ == '__main__':
    main()
