"""Check the binding map (runtime/input_map.c): bind lines, the menu's edits, layouts, sticks and button pairs.

python tests/input_map_check.py --cc clang
    runs the checks, then plants faults in a copy of the source and expects the checks to notice each one.
python tests/input_map_check.py --cc clang --against <folder with another input_map.c and .h>
    also feeds both versions the same random lines, edits and stick values and compares every answer.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import os
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]

HOST = r'''
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "input.h"
#include "input_map.h"
static char lines[ACTION_COUNT][INPUT_BINDING_TEXT_MAX * 2];
static char zone[3][16];   // both sticks, left, right
static int logged;
void rt_log(const char *fmt, ...) { (void)fmt; logged++; }
static char *setting(const char *name) {
    if (!strcmp(name, "TOTK_STICK_DEADZONE")) return zone[0];
    if (!strcmp(name, "TOTK_LSTICK_DEADZONE")) return zone[1];
    if (!strcmp(name, "TOTK_RSTICK_DEADZONE")) return zone[2];
    for (int a = 0; a < ACTION_COUNT; a++)
        if (!strncmp(name, "TOTK_BIND_", 10) && !strcmp(name + 10, input_action_name(a))) return lines[a];
    abort();
}
const char *cfg_get(const char *name) { char *v = setting(name); return *v ? v : NULL; }
double cfg_double(const char *name) { return atof(setting(name)); }
'''

CHECKS = HOST + r'''
static int failed;
#define CHECK(ok) do { if (!(ok)) { printf("line %d: %s\n", __LINE__, #ok); failed = 1; } } while (0)

// The buttons one key or one gamepad button presses.
static uint64_t key(int k) { uint8_t down[KEY_COUNT] = {0}; down[k] = 1; return input_map_buttons(down); }
static uint64_t pad(int p, int layout) { uint8_t down[PAD_COUNT] = {0}; down[p] = 1; return input_map_pad_buttons(down, layout); }
#define BIT(a) (1ull << (a))
static int line_is(int action, const char *want) {
    char got[INPUT_BINDING_TEXT_MAX];
    input_map_line(&input_map, action, got, sizeof got);
    if (strcmp(got, want)) printf("line of %s: '%s'\n", input_action_name(action), got);
    return !strcmp(got, want);
}
static int keys_are(int action, int a, int b, int c) {   // KEY_NONE: no more
    uint8_t got[INPUT_BINDING_MAX];
    int n = input_map_keys_of(&input_map, action, got, INPUT_BINDING_MAX), want[] = {a, b, c}, same = 1, i = 0;
    for (; i < 3 && want[i]; i++) same &= i < n && got[i] == want[i];
    return same && n == i;
}
static void settings(void) { memset(lines, 0, sizeof lines); memset(zone, 0, sizeof zone); }

// What the player saved and what a restart makes of it are the same map.
static void survives_restart(void) {
    InputMap before = input_map;
    for (int a = 0; a < ACTION_COUNT; a++) input_map_line(&before, a, lines[a], sizeof lines[a]);
    input_map_configure();
    for (int a = 0; a < ACTION_COUNT; a++) {
        uint8_t one[INPUT_BINDING_MAX], two[INPUT_BINDING_MAX];
        int n = input_map_keys_of(&before, a, one, INPUT_BINDING_MAX), m = input_map_keys_of(&input_map, a, two, INPUT_BINDING_MAX);
        CHECK(n == m && !memcmp(one, two, (size_t)n));
        for (int l = 0; l < PAD_LAYOUT_COUNT; l++) {
            n = input_map_pads_of(&before, a, l, one, INPUT_BINDING_MAX), m = input_map_pads_of(&input_map, a, l, two, INPUT_BINDING_MAX);
            CHECK(n == m && !memcmp(one, two, (size_t)n));
        }
    }
    settings();
}

int main(void) {
    // Names: every id has one, it leads back to the id, and what has no name says so.
    for (int k = KEY_NONE + 1; k < KEY_COUNT; k++) CHECK(input_key_name(k) && input_key_id(input_key_name(k)) == k);
    for (int p = PAD_NONE + 1; p < PAD_COUNT; p++) CHECK(input_pad_name(p) && input_pad_id(input_pad_name(p)) == p);
    CHECK(!input_key_name(KEY_NONE) && !input_key_name(KEY_COUNT) && !input_key_name(-1) && !input_pad_name(PAD_GUIDE));
    CHECK(input_key_id("LShift") == KEY_LSHIFT && !input_key_id("f8") && !input_pad_id("guide") && !input_pad_id("face_a"));

    // Defaults, before anything was configured.
    CHECK(key(KEY_T) == BIT(B_Y) && key(KEY_MOUSE_L) == BIT(B_Y) && !key(KEY_W) && !key(KEY_G));
    CHECK(pad(PAD_EAST, 0) == BIT(B_A) && pad(PAD_EAST, 1) == BIT(B_B) && pad(PAD_EAST, 2) == BIT(B_B));
    CHECK(pad(PAD_WEST, 0) == BIT(B_Y) && pad(PAD_WEST, 1) == BIT(B_X) && pad(PAD_WEST, 2) == BIT(B_Y));
    CHECK(pad(PAD_ZR, 1) == BIT(B_ZR) && !pad(PAD_LPADDLE1, 0));
    for (int a = 0; a < ACTION_COUNT; a++) CHECK(line_is(a, ""));

    // A line's key leaves the defaults of actions without a line, and only those.
    strcpy(lines[B_X], "key:t");
    input_map_configure();
    CHECK(key(KEY_T) == BIT(B_X) && keys_are(B_Y, KEY_MOUSE_L, 0, 0) && !key(KEY_SPACE) && !pad(PAD_NORTH, 0));
    strcpy(lines[B_Y], " Key: T ,, pad:default, key:default");
    input_map_configure();
    CHECK(key(KEY_T) == (BIT(B_X) | BIT(B_Y)) && keys_are(B_Y, KEY_MOUSE_L, KEY_T, 0) && pad(PAD_WEST, 0) == BIT(B_Y));
    // Lines that say nothing useful leave the defaults; none does not.
    settings();
    strcpy(lines[B_A], "key:nokey, pad:nopad, e");
    strcpy(lines[B_B], "none");
    strcpy(lines[B_SL_UP], "pad:south, key:i");
    strcpy(lines[B_L], "key:aaaaaaaaaabbbbbbbbbbccccccccccdddddddddd");
    logged = 0;
    input_map_configure();
    CHECK(keys_are(B_A, KEY_E, 0, 0) && !key(KEY_LSHIFT) && !pad(PAD_SOUTH, 0) && line_is(B_B, "none"));
    CHECK(keys_are(B_SL_UP, KEY_I, 0, 0) && line_is(B_SL_UP, "key:i") && keys_are(B_L, KEY_Q, 0, 0));
    CHECK(logged == 3 + 1 + 1 + 1 + 1 + 2);   // refused, kept defaults, applied B, refused pad, applied, refused, kept
    CHECK(!input_map_bind("AB", "key:a"));
    // A key named twice is there once; text past the limit is not read.
    settings();
    CHECK(input_map_bind("a", "key:u,key:u,key:e") && keys_are(B_A, KEY_U, KEY_E, 0));
    static char wide[INPUT_BINDING_TEXT_MAX + 20];
    memset(wide, ' ', sizeof wide - 1);
    memcpy(wide, "key:u,", 6);
    memcpy(wide + INPUT_BINDING_TEXT_MAX - 1, ",key:i", 6);
    CHECK(input_map_bind("A", wide) && keys_are(B_A, KEY_U, 0, 0));
    memcpy(wide + INPUT_BINDING_TEXT_MAX - 7, ",key:i", 6);
    CHECK(input_map_bind("A", wide) && keys_are(B_A, KEY_U, KEY_I, 0));
    // Every key on one action, through the menu's line and back.
    char all[INPUT_BINDING_TEXT_MAX] = "pad:default";
    for (int k = KEY_NONE + 1; k < KEY_COUNT; k++) sprintf(all + strlen(all), ",key:%s", input_key_name(k));
    strcpy(lines[B_A], all);
    input_map_configure();
    uint8_t got[INPUT_BINDING_MAX];
    CHECK(input_map_keys_of(&input_map, B_A, got, INPUT_BINDING_MAX) == KEY_COUNT - 1 && got[0] == KEY_A && got[94] == KEY_GRAVE);
    CHECK(input_map_keys_of(&input_map, B_A, got, 3) == 3 && keys_are(B_SL_UP, 0, 0, 0));
    survives_restart();

    // Moving a key in the menu.
    input_map_reset();
    input_map_bind("A", "key:u,key:e,pad:default");
    input_map_bind("B", "key:u,key:lshift,pad:default");
    input_map_bind("LSTICK_UP", "key:u,key:w");
    CHECK(input_map_set_key(&input_map, B_Y, 0, KEY_U) == B_SL_UP);
    CHECK(key(KEY_U) == BIT(B_Y) && keys_are(B_Y, KEY_U, KEY_T, 0) && keys_are(B_A, KEY_E, 0, 0) && keys_are(B_SL_UP, KEY_W, 0, 0));
    CHECK(input_map_set_key(&input_map, B_Y, 0, KEY_U) == -1 && keys_are(B_Y, KEY_U, KEY_T, 0));   // the same again
    CHECK(input_map_set_key(&input_map, B_Y, 1, KEY_U) == -1 && keys_are(B_Y, KEY_U, 0, 0));       // to its other place
    CHECK(input_map_set_key(&input_map, B_Y, 1, KEY_F) == B_ZR && keys_are(B_Y, KEY_U, KEY_F, 0) && keys_are(B_ZR, KEY_X, 0, 0));
    CHECK(input_map_set_key(&input_map, B_Y, 0, KEY_NONE) == -1 && keys_are(B_Y, KEY_F, 0, 0));
    CHECK(input_map_set_key(&input_map, B_Y, 1, KEY_NONE) == -1 && keys_are(B_Y, KEY_F, 0, 0));    // an empty place
    CHECK(line_is(B_Y, "key:f, pad:default"));
    survives_restart();

    // Moving a gamepad button: a swap, and the other layouts follow.
    input_map_reset();
    CHECK(input_map_set_pad(&input_map, B_X, PAD_LAYOUT_XBOX, PAD_SOUTH) == B_A);
    CHECK(pad(PAD_SOUTH, 1) == BIT(B_X) && pad(PAD_WEST, 1) == BIT(B_A) && pad(PAD_EAST, 0) == BIT(B_X) && pad(PAD_NORTH, 0) == BIT(B_A));
    CHECK(line_is(B_X, "key:default, pad:face_a") && line_is(B_A, "key:default, pad:face_x") && line_is(B_B, ""));
    survives_restart();
    CHECK(input_map_set_pad(&input_map, B_X, PAD_LAYOUT_XBOX, PAD_WEST) == B_A && line_is(B_X, "") && line_is(B_A, ""));
    // Shared buttons: everyone gives the button up for the old one; nobody gets one twice.
    input_map_bind("L", "key:default,pad:south,pad:l");
    input_map_bind("R", "key:default,pad:r,pad:south,pad:west");
    CHECK(input_map_set_pad(&input_map, B_Y, PAD_LAYOUT_NINTENDO, PAD_SOUTH) == B_R);
    CHECK(pad(PAD_SOUTH, 0) == BIT(B_Y) && pad(PAD_WEST, 0) == (BIT(B_B) | BIT(B_L) | BIT(B_R)) && line_is(B_R, "key:default, pad:r, pad:west"));
    CHECK(line_is(B_L, "key:default, pad:l, pad:face_y"));
    survives_restart();
    // An action without a button has nothing to give back.
    input_map_reset();
    CHECK(input_map_set_pad(&input_map, B_Y, 0, PAD_NONE) == -1 && !pad(PAD_WEST, 0) && line_is(B_Y, "key:default"));
    CHECK(input_map_set_pad(&input_map, B_Y, 0, PAD_SOUTH) == B_B && !pad(PAD_WEST, 0) && pad(PAD_SOUTH, 0) == BIT(B_Y));
    // A plain button stays where it is in every layout, and choosing it again changes nothing.
    input_map_reset();
    CHECK(input_map_set_pad(&input_map, B_Y, 1, PAD_RPADDLE1) == -1 && pad(PAD_RPADDLE1, 0) == BIT(B_Y) && !pad(PAD_NORTH, 1));
    CHECK(input_map_set_pad(&input_map, B_Y, 1, PAD_RPADDLE1) == -1 && line_is(B_Y, "key:default, pad:rpaddle1"));
    input_map_bind("Y", "pad:west");
    CHECK(line_is(B_Y, "pad:west") && pad(PAD_WEST, 1) == (BIT(B_X) | BIT(B_Y)));

    // Everything at its default in the layout shown: the entries that differ only in another layout go too.
    input_map_reset();
    input_map_bind("A", "key:default, pad:east");
    CHECK(!pad(PAD_SOUTH, 1) && input_map_set_pad(&input_map, B_B, 0, PAD_SOUTH) == -1);
    CHECK(pad(PAD_SOUTH, 1) == BIT(B_A) && line_is(B_A, ""));
    input_map_bind("Y", "pad:west");

    // Lines never leave their buffer.
    struct { char before, text[9], after; } tight;
    for (size_t n = 0; n <= sizeof tight.text; n++) {
        memset(&tight, '#', sizeof tight);
        input_map_line(&input_map, B_Y, tight.text, n);
        CHECK(tight.before == '#' && tight.after == '#' && (n == sizeof tight.text || tight.text[n] == '#'));
        CHECK(!n || (strlen(tight.text) == n - 1 && !memcmp(tight.text, "pad:west", n - 1)));
    }

    // Sticks from keys.
    input_map_reset();
    uint8_t down[KEY_COUNT] = {0};
    int32_t v[2];
    down[KEY_W] = 1, input_map_stick(down, 0, v); CHECK(v[0] == 0 && v[1] == 32767);
    down[KEY_A] = 1, input_map_stick(down, 0, v); CHECK(v[0] == -23170 && v[1] == 23170);
    down[KEY_S] = 1, input_map_stick(down, 0, v); CHECK(v[0] == -32767 && v[1] == 0);
    down[KEY_DOWN] = down[KEY_RIGHT] = 1, input_map_stick(down, 1, v); CHECK(v[0] == 23170 && v[1] == -23170);
    // From the mouse: 3000 counts a second are full, the circle is the limit, up is up.
    input_mouse_stick(25, 0, 1 / 60.0, 1, v); CHECK(v[0] == 16384 && v[1] == 0);
    input_mouse_stick(0, -10, 1 / 30.0, 2, v); CHECK(v[0] == 0 && v[1] == 6553);
    input_mouse_stick(900, 900, 1 / 60.0, 1, v); CHECK(v[0] == 23170 && v[1] == -23170);
    input_mouse_stick(5, 5, 0, 1, v); CHECK(!v[0] && !v[1]);
    input_mouse_stick(5, 5, 1, 0, v); CHECK(!v[0] && !v[1]);
    // From a gamepad: nothing inside the zone, 0 at its edge, full at the end, never past it.
    input_pad_stick(3000, -3000, 0.15f, v); CHECK(!v[0] && !v[1]);
    input_pad_stick(4920, 0, 0.15f, v); CHECK(v[0] > 0 && v[0] < 20);
    input_pad_stick(-32768, 0, 0.15f, v); CHECK(v[0] == -32767 && !v[1]);
    input_pad_stick(32767, 32767, 0.15f, v); CHECK(v[0] == 23170 && v[1] == 23170);
    input_pad_stick(0, -16384, 0, v); CHECK(v[1] == -16384);
    CHECK(input_stick_percent(0, -32767) == 100 && input_stick_percent(32767, 32767) > 141);
    strcpy(zone[0], "12"), strcpy(zone[2], "80");
    CHECK(input_pad_deadzone(0) == 0.12f && input_pad_deadzone(1) == 0.5f);
    strcpy(zone[1], "-3"); CHECK(input_pad_deadzone(0) == 0);

    // Picks.
    CHECK(input_pad_layout_pick("auto", 1) == PAD_LAYOUT_NINTENDO && input_pad_layout_pick(NULL, 0) == PAD_LAYOUT_XBOX);
    CHECK(input_pad_layout_pick("WESTERN", 1) == PAD_LAYOUT_WESTERN && input_pad_layout_pick("xbox_prompts", 0) == PAD_LAYOUT_NINTENDO);
    CHECK(input_pad_layout_pick("xbox", 1) == PAD_LAYOUT_XBOX && input_pad_background_pick("1", 1) && !input_pad_background_pick("0", 0));
    CHECK(input_pad_background_pick("auto", 0) && !input_pad_background_pick(NULL, 1));
    CHECK(input_prompts_pick("", "xbox_prompts") == PROMPTS_XBOX && input_prompts_pick("pc", "xbox") == PROMPTS_PC);
    CHECK(!input_prompts_folder(PROMPTS_NINTENDO, "xbox") && !strcmp(input_prompts_folder(PROMPTS_XBOX, "auto"), "romfs-patches-xbox-label"));
    CHECK(!strcmp(input_prompts_folder(PROMPTS_PLAYSTATION, "western"), "romfs-patches-playstation-western"));

    // Minus and Plus: once per press, and neither reaches the game until both are up.
    int held = 0;
    int32_t sticks[4] = {1, 2, 3, 4};
    uint64_t b = BIT(B_MINUS) | BIT(B_A);
    CHECK(!input_menu_gate(&held, 0, &b, sticks) && b == (BIT(B_MINUS) | BIT(B_A)));
    b |= BIT(B_PLUS); CHECK(input_menu_gate(&held, 0, &b, sticks) && b == BIT(B_A) && sticks[3] == 4);
    b |= BIT(B_PLUS) | BIT(B_MINUS); CHECK(!input_menu_gate(&held, 0, &b, sticks) && b == BIT(B_A));
    b |= BIT(B_PLUS); CHECK(!input_menu_gate(&held, 1, &b, sticks) && !b && !sticks[0] && !sticks[3]);
    b = BIT(B_PLUS) | BIT(B_MINUS); CHECK(!input_menu_gate(&held, 0, &b, sticks) && !b);
    b = 0; CHECK(!input_menu_gate(&held, 0, &b, sticks) && !held);
    b = BIT(B_STICK_L) | BIT(B_STICK_R); CHECK(input_overlay_gate(&held, &b) && !b);
    return failed;
}
'''

# Random use, every answer printed. Lines name nothing twice: the old map kept such doubles, the new one does not.
TRACE = HOST + r'''
#include <math.h>
static unsigned seed = SEED;
static unsigned rnd(unsigned n) { seed = seed * 1664525u + 1013904223u; return (seed >> 8) % n; }
static void random_line(char *out, int action) {
    static const char *const odd[] = {"none", "key:default", "pad:default", "pad:face_a", "pad:face_b", "pad:face_x",
                                      "pad:face_y", "key:nothing", "pad:guide", "x", " "};
    uint8_t used[3][128] = {{0}};
    out[0] = 0;
    for (int n = (int)rnd(6); n >= 0; n--) {
        int kind = (int)rnd(3), id = kind == 0 ? (int)rnd(11) : 1 + (int)rnd(kind == 1 ? KEY_COUNT - 1 : PAD_COUNT - 1);
        if (used[kind][id]++) continue;
        if (*out) strcat(out, rnd(2) ? "," : " , ");
        sprintf(out + strlen(out), "%s%s", kind == 1 ? "key:" : kind == 2 ? "pad:" : "",
                kind == 0 ? odd[id] : kind == 1 ? input_key_name(id) : input_pad_name(id));
    }
    // default and one of the defaults by name are such a double
    if (strstr(out, "key:default")) for (char *k = out; (k = strstr(k, "key:")); k += 4) if (strncmp(k, "key:default", 11)) k[0] = 'q';
    if (strstr(out, "pad:default")) for (char *k = out; (k = strstr(k, "pad:")); k += 4) if (strncmp(k, "pad:default", 11)) k[0] = 'q';
    (void)action;
}
static void show(const InputMap *m) {
    for (int a = 0; a < ACTION_COUNT; a++) {
        uint8_t l[INPUT_BINDING_MAX];
        char text[INPUT_BINDING_TEXT_MAX];
        input_map_line(m, a, text, sizeof text);
        printf("%s [%s]", input_action_name(a), text);
        for (int i = 0, n = input_map_keys_of(m, a, l, INPUT_BINDING_MAX); i < n; i++) printf(" %d", l[i]);
        for (int y = 0; y < PAD_LAYOUT_COUNT; y++) {
            printf(" |");
            for (int i = 0, n = input_map_pads_of(m, a, y, l, INPUT_PAD_BINDING_MAX); i < n; i++) printf(" %d", l[i]);
        }
        puts("");
    }
}
static void press(void) {
    uint8_t keys[KEY_COUNT] = {0}, pads[PAD_COUNT] = {0};
    for (int i = 0; i < 5; i++) keys[1 + rnd(KEY_COUNT - 1)] = pads[1 + rnd(PAD_COUNT - 1)] = 1;
    int32_t s[4];
    input_map_stick(keys, 0, s), input_map_stick(keys, 1, s + 2);
    printf("%llx %d %d %d %d", (unsigned long long)input_map_buttons(keys), s[0], s[1], s[2], s[3]);
    for (int y = 0; y < PAD_LAYOUT_COUNT; y++) printf(" %llx", (unsigned long long)input_map_pad_buttons(pads, y));
    for (int a = 0; a < ACTION_COUNT; a++) printf("%d", input_map_held(keys, a));
    puts("");
}
int main(void) {
    show(&input_map);
    for (int round = 0; round < 1500; round++) {
        for (int a = 0; a < ACTION_COUNT; a++) if (rnd(4) || (lines[a][0] = 0)) random_line(lines[a], a);
        if (round % 3 == 0) for (int a = 0; a < ACTION_COUNT; a++) if (rnd(5)) lines[a][0] = 0;
        input_map_configure();
        show(&input_map), press(), press();
        for (int e = 0; e < 12; e++) {
            int a = (int)rnd(ACTION_COUNT), y = (int)rnd(3), who;
            if (rnd(2)) {
                int k = rnd(5) ? 1 + (int)rnd(KEY_COUNT - 1) : KEY_NONE, sharers = 0;
                uint8_t l[INPUT_BINDING_MAX];
                for (int o = 0; o < ACTION_COUNT; o++)
                    for (int i = 0, n = input_map_keys_of(&input_map, o, l, INPUT_BINDING_MAX); i < n; i++) sharers += o != a && l[i] == k;
                who = input_map_set_key(&input_map, a, (int)rnd(3), k);
                if (sharers > 1) who = 99;   // which of several the old map named went by when each was last changed
            } else who = input_map_set_pad(&input_map, (int)rnd(B_SL_LEFT), y, rnd(6) ? 1 + (int)rnd(PAD_COUNT - 1) : PAD_NONE);
            printf("lost %d\n", who);
            show(&input_map), press();
        }
    }
    for (int i = 0; i < 400000; i++) {
        int32_t o[2], x = (int)rnd(65536) - 32768, y = (int)rnd(65536) - 32768;
        input_pad_stick(x, y, (float)rnd(51) / 100.f, o); printf("%d %d ", o[0], o[1]);
        input_mouse_stick((int)rnd(400) - 200, (int)rnd(400) - 200, 1.0 / (30 + rnd(211)), (float)rnd(100) / 20.f, o);
        printf("%d %d %.9g\n", o[0], o[1], input_stick_percent(x, y));
    }
    int held[2] = {0};
    for (int i = 0; i < 20000; i++) {
        uint64_t b = rnd(65536) | (rnd(2) ? 0xC00 : 0) | (rnd(2) ? 0x30 : 0);
        int32_t s[4] = {1, 2, 3, 4};
        int one = input_menu_gate(&held[0], rnd(7) == 0, &b, s), two = input_overlay_gate(&held[1], &b);
        printf("%d %d %llx %d\n", one, two, (unsigned long long)b, s[2]);
    }
    return 0;
}
'''

# The menu's writer (ui/binds_page.cpp write_lines): only lines that changed are touched, and defaults need none.
MENU = HOST.replace('const char *cfg_get(const char *name) {', 'static int sets, resets, saves;\nconst char *cfg_get(const char *name) {') + r'''
static void cfg_set(const char *name, const char *value) { strcpy(setting(name), value); sets++; }
static int cfg_reset(const char *const *names, int n) {
    char full[64];
    for (int i = 0; i < n; i++) snprintf(full, sizeof full, "TOTK_%s", names[i]), setting(full)[0] = 0, resets++;
    return n;
}
static void opt_save_soon(void) { saves++; }
WRITER
#define CHECK(ok) do { if (!(ok)) { printf("menu, line %d: %s\n", __LINE__, #ok); return 1; } } while (0)
int main(void) {
    char most[INPUT_BINDING_TEXT_MAX] = "";
    for (int k = KEY_A; k <= KEY_Z; k++) sprintf(most + strlen(most), "%skey:%s", *most ? "," : "", input_key_name(k));
    strcpy(lines[B_A], most);
    input_map_configure();
    InputMap m = input_map;
    input_map_set_key(&m, B_B, 0, KEY_F2);
    write_lines(&m);   // A's line is rewritten in the menu's own spelling, and loses nothing by it
    CHECK(saves == 1 && !strcmp(lines[B_B], "key:f2, pad:default") && strstr(lines[B_A], "key:a, key:b, ") && strstr(lines[B_A], "key:z"));
    CHECK(!strcmp(lines[B_SL_UP], "none") && lines[B_ZL][0]);   // W and Z went to A
    input_map_configure();
    for (int a = 0; a < ACTION_COUNT; a++)
        CHECK(m.of[a].nkeys == input_map.of[a].nkeys && !memcmp(m.of[a].keys, input_map.of[a].keys, m.of[a].nkeys));
    sets = resets = 0;
    write_lines(&m);
    CHECK(!sets && !resets && saves == 2);
    input_map_set_key(&m, B_B, 0, KEY_LSHIFT);
    write_lines(&m);
    CHECK(!sets && resets == 1 && !lines[B_B][0]);
    return 0;
}
'''

FAULTS = [   # what is broken, the text, its replacement
    ('defaults come after the named keys', 'if (line.default_keys)\n', 'if (0)\n'),
    ('a line does not claim its keys', 'claimed[input_map.of[a].keys[i]] = 1', 'claimed[0] = 1'),
    ('a claimed key also leaves lines', '&& !from_line[a]; key++', '; key++'),
    ('an unusable line empties the action', 'if (!line.usable) {', 'if (0) {'),
    ('a stick direction takes gamepad buttons', 'action < BUTTONS && span_after', 'span_after'),
    ('doubles are kept', 'if (!list_has(list, *n, id)) list', 'list'),
    ('text is read past the limit', 'INPUT_BINDING_TEXT_MAX - 1); at', 'INPUT_BINDING_TEXT_MAX + 9); at'),
    ('the key stays with its old action', 'list_drop(m->of[a].keys, &m->of[a].nkeys, key);', ''),
    ('the slot is ignored', 'i == slot ? key : old.keys[i]', 'old.keys[i]'),
    ('the swap gives nothing back', 'if (had && !has_given', 'if (0 && !has_given'),
    ('an edited face button is stored as itself', 'return (uint8_t)(PAD_LETTER | letter);', 'return (uint8_t)pad;'),
    ('the defaults do not return', 'a < BUTTONS && all_default', 'a < 0 && all_default'),
    ('Western swaps X and Y', '[B_X] = PAD_NORTH, [B_Y] = PAD_WEST},\n};', '[B_X] = PAD_WEST, [B_Y] = PAD_NORTH},\n};'),
    ('a diagonal is too long', 'x && y ? FULL_DIAGONAL : FULL', 'FULL'),
    ('the mouse leaves the circle', 'if (travel > full) full = travel;', ''),
    ('up on the mouse is down', 'FULL * -(double)dy', 'FULL * (double)dy'),
    ('the dead zone cuts instead of scaling', '(push - dead) / (1 - dead) / raw', '1.0'),
    ('the right stick has no zone of its own', 'stick ? "TOTK_RSTICK_DEADZONE"', '0 ? "TOTK_RSTICK_DEADZONE"'),
    ('one button of the pair is let through', '(*held && down)', '(*held && down == both)'),
    ('the open menu leaves the sticks', 'memset(sticks, 0, 4 * sizeof sticks[0]);', ''),
]


def build(cc, folder, name, driver, source, include):
    main, exe = folder / f'{name}.c', folder / f'{name}.exe'
    main.write_text(driver, encoding='utf-8')
    done = subprocess.run([cc, '-O2', '-Wall', '-Wextra', '-D_GNU_SOURCE', '-D_CRT_SECURE_NO_WARNINGS', '-I', str(include),
                    '-I', str(ROOT / 'runtime'), str(main), str(source), '-o', str(exe),
                    *([] if os.name == 'nt' else ['-lm'])], capture_output=True, text=True)
    if done.returncode:
        raise SystemExit(f'{name} does not compile:\n{done.stderr[:3000]}')
    return exe


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--cc', default=os.environ.get('CC', 'clang'))
    parser.add_argument('--against', type=Path)
    args = parser.parse_args()
    runtime = ROOT / 'runtime'
    source = runtime / 'input_map.c'
    with tempfile.TemporaryDirectory(prefix='totk-input-map-') as temp:
        folder = Path(temp)
        subprocess.run([str(build(args.cc, folder, 'checks', CHECKS, source, runtime))], check=True, timeout=60)
        page = (runtime / 'ui/binds_page.cpp').read_text(encoding='utf-8')
        writer = page[page.index('static void write_lines('):]
        writer = writer[:writer.index('\n}\n') + 3]
        subprocess.run([str(build(args.cc, folder, 'menu', MENU.replace('WRITER', writer), source, runtime))], check=True, timeout=60)
        text = source.read_text(encoding='utf-8')

        def noticed(number):
            what, good, bad = FAULTS[number]
            if text.count(good) != 1:
                return f'fault "{what}": its text is in the source {text.count(good)} times'
            broken = folder / f'broken{number}.c'
            broken.write_text(text.replace(good, bad), encoding='utf-8')
            exe = build(args.cc, folder, f'fault{number}', CHECKS, broken, runtime)
            return None if subprocess.run([str(exe)], capture_output=True, timeout=60).returncode else f'fault not noticed: {what}'

        with ThreadPoolExecutor(6) as pool:
            missed = [m for m in pool.map(noticed, range(len(FAULTS))) if m]
        if missed:
            raise SystemExit('\n'.join(missed))
        print(f'input map: checks passed, {len(FAULTS)} planted faults noticed')
        for seed in range(1, 4 if args.against else 1):
            outs = [subprocess.run([str(build(args.cc, folder, f'trace{i}', TRACE.replace('SEED', str(seed)), d / 'input_map.c', d))],
                                   check=True, capture_output=True, timeout=300).stdout.splitlines()
                    for i, d in enumerate((args.against, runtime))]
            differ = [(a, b) for a, b in zip(*outs) if a != b]
            print(f'seed {seed}: {len(outs[0])} and {len(outs[1])} lines, {len(differ)} differ')
            for a, b in differ[:12]:
                print('  ', a.decode(), '\n  ', b.decode())


if __name__ == '__main__':
    main()
