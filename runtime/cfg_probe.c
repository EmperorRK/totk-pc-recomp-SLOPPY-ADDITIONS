// --probe-cfg: the settings and what hangs on them in this very build, without game files: totk.ini on this disk, defaults,
// the keyboard's and gamepad's bindings, rumble, button prompts, folders for screens of other shapes, and look presets.
// tests/settings_test.c goes deeper into totk.ini and runs without the game.
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "fs.h"
#include "host.h"
#include "input.h"
#include "input_map.h"
#include "look_presets.h"
#include "platform/platform.h"
#include "rumble.h"

#define COUNT(a) (sizeof(a) / sizeof *(a))

static int fails;
__attribute__((format(printf, 2, 3))) static void check(int ok, const char *what, ...) {
    if (ok) return;
    va_list a;
    va_start(a, what);
    fputs("FAIL cfg: ", stderr), vfprintf(stderr, what, a), fputc('\n', stderr);
    va_end(a);
    fails++;
}
#define CHECK(ok, ...) check(!!(ok), __VA_ARGS__)
static int is(const char *got, const char *want) { return got && want ? !strcmp(got, want) : got == want; }
static void expect(const char *what, const char *got, const char *want) {
    CHECK(is(got, want), "%s gives '%s' and not '%s'", what, got ? got : "(none)", want ? want : "(none)");
}

static char folder[1024], ini[1100];   // the program's, and a totk.ini of the probe's own in it

static void load(const char *text) {
    CHECK(plat_file_write(ini, text, strlen(text)), "cannot write %s", ini);
    CHECK(cfg_load(ini) == 1, "cannot load %s", ini);
}
static void no_settings(void) { plat_file_delete(ini), cfg_load(ini); }

// ---- totk.ini: a file, what the player does, and the file after it

// do: "name=value" sets, "-name" resets, " " between them. A value in the environment is no part of these.
static const struct { const char *what, *before, *todo, *after; } files[] = {
    {"a change under comments and sections",
     "\xEF\xBB\xBF# my settings\r\n[frame rate]\r\n  FPS60 = 1\r\n; keep this\r\n\r\n[input]\r\n# Gamepad motion controls (0 = off).\r\n"
     "# motion = 1\r\n# rumble = 1\r\nrumble_curve = 0.6\r\n\r\n[files]\r\nromfs_mods = C:\\mods",
     "FPS60=0 MOTION=0 RUMBLE_STRENGTH=80 VOLUME=40",
     "\xEF\xBB\xBF# my settings\r\n[frame rate]\r\n  FPS60 = 0\r\n; keep this\r\n\r\n[input]\r\n# Gamepad motion controls (0 = off).\r\n"
     "# motion = 1\r\nmotion = 0\r\n# rumble = 1\r\nrumble_curve = 0.6\r\nrumble_strength = 80\r\n\r\n[files]\r\nromfs_mods = C:\\mods\r\n"
     "\r\n[audio]\r\nvolume = 40\r\n"},
    {"lines that end in CR alone", "volume = 10\r# keep\r[input]\rmotion = 1\r# rumble_strength = 50\r", "VOLUME=25 RUMBLE_STRENGTH=60",
     "volume = 25\r# keep\r[input]\rmotion = 1\r# rumble_strength = 50\rrumble_strength = 60\r"},
    {"a reset among mixed line ends", "\xEF\xBB\xBFvolume = 10\r\n[input]\nmotion = 1\rvolume = 20\n# keep\r\ntrace = b", "-VOLUME MOTION=0",
     "\xEF\xBB\xBF[input]\nmotion = 0\r# keep\r\ntrace = b"},
    {"a reset next to the setting's example", "[audio]\n# volume = 100\nvolume = 40\n[input]\nmotion = 0\n", "-VOLUME",
     "[audio]\n# volume = 100\n[input]\nmotion = 0\n"},
    {"a reset of a line without a value", "[audio]\n# volume = 100\nvolume =\n[input]\nmotion = 0\n", "-VOLUME",
     "[audio]\n# volume = 100\n[input]\nmotion = 0\n"},
    {"a reset and a value after it", "[audio]\nvolume = 40\n", "-VOLUME VOLUME=60", "[audio]\nvolume = 60\n"},
    {"no file", NULL, "VOLUME=90", "[audio]\nvolume = 90\n"},
    {"0.1.9's xbox_prompts", "[input]\r\npad_layout = xbox_prompts\r\n", "", "[input]\r\npad_layout = nintendo\r\nprompts = xbox\r\n"},
    {"0.1.9's xbox_prompts with prompts", "pad_layout = xbox_prompts\r\nprompts = nintendo\r\n", "", "pad_layout = nintendo\r\nprompts = nintendo\r\n"},
    {"1.8.0's speeds", "[cheats]\r\ncheat_climb_speed = 1\r\ncheat_swim_speed = 1\r\ncheat_glider = 1.5\r\n", "",
     "[cheats]\r\nspeed_climb = 2.5\r\nspeed_swim = 3\r\nspeed_glider = 4.3\r\n"},
    {"1.8.0's speeds, one off and one with its successor", "[cheats]\r\ncheat_climb_speed = 0\r\ncheat_glider = 3\r\nspeed_glider = 0.5\r\n", "",
     "[cheats]\r\nspeed_glider = 0.5\r\n"},
};

static void file_is(const char *what, const char *want) {
    uint64_t n = 0;
    char *got = (char *)plat_file_read(ini, &n);
    CHECK(got && n == strlen(want) && !memcmp(got, want, n), "%s: the file is\n%s\n-- and not\n%s", what, got ? got : "gone", want);
    free(got);
}

static void probe_files(void) {
    for (size_t i = 0; i < COUNT(files); i++) {
        char todo[256], name[64];
        if (files[i].before) load(files[i].before);
        else no_settings();
        snprintf(todo, sizeof todo, "%s", files[i].todo);
        for (char *t = strtok(todo, " "); t; t = strtok(NULL, " ")) {
            char *value = strchr(t, '=');
            unsigned version = cfg_version();
            if (value) {
                *value++ = 0;
                snprintf(name, sizeof name, "TOTK_%s", t);
                cfg_set(name, value);
                expect(name, cfg_get(name), value);
                CHECK(cfg_version() != version, "%s: nobody hears of the change", files[i].what);
            } else {
                snprintf(name, sizeof name, "TOTK_%s", t + 1);
                int had = cfg_get(name) != NULL;
                CHECK(cfg_reset((const char *[]){t + 1}, 1) == had && !cfg_get(name), "%s: the reset", files[i].what);
                CHECK((cfg_version() != version) == had && !cfg_reset((const char *[]){t + 1}, 1), "%s: a reset counts once", files[i].what);
            }
        }
        CHECK(cfg_save_to(ini) && cfg_last_save_ok(), "%s: the save", files[i].what);
        file_is(files[i].what, files[i].after);
        CHECK(cfg_save_to(ini), "%s: a save of nothing", files[i].what);
        file_is(files[i].what, files[i].after);
    }

    // What a file's lines mean
    load("\xEF\xBB\xBF# comment = 1\r\n; another\r\n[frame rate]\r\n  fps60 = 0  \r\nRealtime=0\r\nGPU_name = \"My GPU 1\"\r\nTOTK_Locale = de-DE\r\n"
         "lang =\r\ntrace = a\r\ntrace = b\r\nno_such_setting = 1\r\nno equals sign\r\nlast = no newline at the end");
    static const char *const read[][2] = {
        {"TOTK_FPS60", "0"}, {"TOTK_REALTIME", "0"}, {"TOTK_GPU_NAME", "My GPU 1"}, {"TOTK_LOCALE", "de-DE"}, {"TOTK_LANG", NULL}, {"TOTK_TRACE", "b"},
        {"TOTK_CLOTH_REALTIME", NULL}, {"TOTK_COMMENT", NULL}, {"TOTK_NO_SUCH_SETTING", "1"}, {"TOTK_LAST", "no newline at the end"}};
    for (size_t i = 0; i < COUNT(read); i++) expect(read[i][0], cfg_get(read[i][0]), read[i][1]);

    // The environment is over it, and holds a reset off
    load("volume = 60\n");
    const char *held = cfg_get("TOTK_VOLUME");
    plat_setenv("TOTK_VOLUME", "70");
    CHECK(cfg_from_env("TOTK_VOLUME") && is(cfg_get("TOTK_VOLUME"), "70"), "the environment wins");
    CHECK(!cfg_reset((const char *[]){"VOLUME"}, 1), "the environment holds a reset off");
    plat_setenv("TOTK_VOLUME", NULL);
    CHECK(!cfg_from_env("TOTK_VOLUME") && is(cfg_get("TOTK_VOLUME"), "60"), "totk.ini's value is back without the environment");
    cfg_set("TOTK_VOLUME", "61");
    expect("a value from before a change", held, "60");

    // A save that fails says so, loses nothing, and the next one does it
    char nowhere[1200];
    snprintf(nowhere, sizeof nowhere, "%sno-such-folder/cfg-probe.ini", folder);
    CHECK(!cfg_save_to(nowhere) && !cfg_last_save_ok(), "a save into a missing folder fails");
    CHECK(plat_file_set_readonly(ini, 1) && !cfg_save_to(ini) && !cfg_last_save_ok(), "a save to a read-only file fails");
    plat_file_set_readonly(ini, 0);
    file_is("a read-only file", "volume = 60\n");
    CHECK(cfg_save_to(ini) && cfg_last_save_ok(), "the save after it");
    file_is("the save after it", "volume = 61\n");
    plat_file_delete(ini);
    CHECK(!cfg_load(ini) && !cfg_get("TOTK_VOLUME"), "a missing file leaves no settings");
}

// ---- the table's defaults and values as numbers

static int allowed(const char *values, const char *v) {
    const char *to = values ? strstr(values, "..") : NULL;
    if (!values) return 1;
    if (to) return strtod(v, NULL) >= strtod(values, NULL) && strtod(v, NULL) <= strtod(to + 2, NULL);
    for (const char *p = values;; p++) {
        size_t n = strcspn(p, "|");
        if (n == strlen(v) && !memcmp(p, v, n)) return 1;
        if (!*(p += n)) return 0;
    }
}

static void probe_table(void) {
    static const struct { const char *key, *def, *values; int live; } rows[] = {
        {"FPS60", "1", "0|1", 1}, {"ASYNC_PREEMPT", NULL, "0|1|2", 0}, {"HUD_WIDTH", "full", "full|21:9|16:9", 0},
        {"totk_vk_present", "mailbox", "mailbox|fifo|immediate|adaptive", 1}, {"RUMBLE_STRENGTH", "130", "0..300", 1},
        {"PERF_OVERLAY", "off", "off|fps|full|pipeline", 1}, {"VERT_PLUS", "0", NULL, 1},
        {"TOTK_FREECAM_PAD", "capture", NULL, -1}, {"TOTK_SCREENSHOT_PAD", "guide", NULL, -1}, {"TOTK_SCREENSHOT_KEY", "none", NULL, -1},
        {"TOTK_COLOR_BYPASS_KEY", "none", NULL, -1}, {"TOTK_COLOR_BYPASS_PAD", "none", NULL, -1},
        {"TOTK_EFFECTS_BYPASS_KEY", "none", NULL, -1}, {"TOTK_EFFECTS_BYPASS_PAD", "none", NULL, -1}};
    for (size_t i = 0; i < COUNT(rows); i++) {
        const CfgMeta *m = cfg_meta(rows[i].key);
        CHECK(m && (!rows[i].def || is(m->def, rows[i].def)) && (!rows[i].values || is(m->values, rows[i].values)) &&
                  (rows[i].live < 0 || !!m->live == rows[i].live), "the row of %s", rows[i].key);
    }
    CHECK(!cfg_meta("BIND_A") && !cfg_meta("FPS_COUNTER") && !cfg_meta("NO_SUCH"), "names the menu does not show have no row");

    int n = 0;
    for (const CfgMeta *m; (m = cfg_meta_at(n)); n++) {
        char name[96];
        CHECK(cfg_meta(m->key) == m, "%s has two rows", m->key);
        if (!*m->def) continue;
        CHECK(allowed(m->values, m->def), "%s: the default %s is none of %s", m->key, m->def, m->values);
        snprintf(name, sizeof name, "TOTK_%s", m->key);
        plat_setenv(name, "");
        const char *machine = cfg_get(name);   // a handheld or a wide screen has some defaults of its own
        expect(name, cfg_value(name), machine && *machine ? machine : m->def);
        plat_setenv(name, NULL);   // Linux keeps an empty one, which would hide what the checks below set
    }
    CHECK(n > 500, "the table has %d rows", n);

    static const struct { const char *name, *text; double value; int whole; } numbers[] = {
        {"TOTK_REPLAY_CHUNKS", "2147483647", 2147483647, 1}, {"TOTK_REPLAY_CHUNKS", "-2147483648", -2147483648.0, 1},
        {"TOTK_REPLAY_CHUNKS", "2147483648", 0, 1}, {"TOTK_REPLAY_CHUNKS", "-2147483649", 0, 1}, {"TOTK_REPLAY_CHUNKS", "4294967296", 0, 1},
        {"TOTK_REPLAY_CHUNKS", "999999999999999999999999999999999999", 0, 1}, {"TOTK_REPLAY_CHUNKS", "-999999999999999999999999999999999999", 0, 1},
        {"TOTK_REPLAY_CHUNKS", "1.5", 0, 1}, {"TOTK_REPLAY_CHUNKS", "2x", 0, 1}, {"TOTK_REPLAY_CHUNKS", "+", 0, 1},
        {"TOTK_REPLAY_CHUNKS", " 17", 17, 1}, {"TOTK_REPLAY_CHUNKS", "17 ", 0, 1}, {"TOTK_REPLAY_CHUNKS", "", 0, 1}, {"TOTK_SPLIT_DRAWS", NULL, 64, 1},
        {"TOTK_MOUSE_SENS", "2.5", 2.5, 0}, {"TOTK_MOUSE_SENS", "fast", 1, 0}, {"TOTK_COLOR_GAMMA", "inf", 1, 0}, {"TOTK_COLOR_GAMMA", "-inf", 1, 0},
        {"TOTK_COLOR_GAMMA", "INFINITY", 1, 0}, {"TOTK_COLOR_GAMMA", "1e999", 1, 0}, {"TOTK_COLOR_GAMMA", "-1e999", 1, 0}, {"TOTK_COLOR_GAMMA", "NaN", 1, 0},
        {"TOTK_COLOR_GAMMA", "1.25e1", 12.5, 0}, {"TOTK_COLOR_GAMMA", "-2.5e-1", -.25, 0}, {"TOTK_COLOR_GAMMA", "1e-9999", 0, 0},
        {"TOTK_COLOR_GAMMA", "1e100", 1e100, 0}, {"TOTK_COLOR_GAMMA", "1.5x", 1, 0},
        {"TOTK_FPS60", NULL, 1, 2}, {"TOTK_FREE_CORES", NULL, 0, 2}, {"TOTK_FREE_CORES", "0", 0, 2}, {"TOTK_FREE_CORES", "1", 1, 2}};
    for (size_t i = 0; i < COUNT(numbers); i++) {
        plat_setenv(numbers[i].name, numbers[i].text);
        double got = numbers[i].whole == 2 ? cfg_bool(numbers[i].name) : numbers[i].whole ? cfg_int(numbers[i].name) : cfg_double(numbers[i].name);
        CHECK(got == numbers[i].value, "%s = %s reads as %g", numbers[i].name, numbers[i].text ? numbers[i].text : "(unset)", got);
        plat_setenv(numbers[i].name, NULL);
    }
    cfg_set("TOTK_MOUSE_SENS", "3");
    CHECK(cfg_double("TOTK_MOUSE_SENS") == 3 && cfg_int("TOTK_MOUSE_SENS") == 3, "a value that is set is over the default");

    // Online co-op: only a build for testing it lets the menu or the environment turn it on
    static const char *const coop[][3] = {{"TOTK_COOP", "host:5578", "host:5578"}, {"TOTK_COOP_MODE", "host", "host:5578"}};
    plat_setenv("TOTK_ONLINE_TAB", "1");
    CHECK(cfg_online() == (RT_ONLINE && RT_V143), "online_tab = 1 in this build");
    for (int i = 0; i < 2; i++) {
        plat_setenv(coop[i][0], coop[i][1]);
        expect(coop[i][0], cfg_get("TOTK_COOP"), RT_ONLINE && (i == 0 || cfg_online()) ? coop[i][2] : NULL);
        plat_setenv(coop[i][0], NULL);
    }
    plat_setenv("TOTK_ONLINE_TAB", NULL);

    // The effects bypass shows the game's own look and keeps what the player set
    cfg_set("TOTK_MOTION_BLUR", "40");
    for (int on = 1; on >= 0; on--) {
        unsigned version = cfg_version();
        cfg_effects_bypass_set(on);
        CHECK(cfg_version() != version && cfg_int("TOTK_MOTION_BLUR") == (on ? 0 : 40) && cfg_bool("TOTK_COLOR_BYPASS") == on &&
                  cfg_own_int("TOTK_MOTION_BLUR") == 40 && !cfg_own_bool("TOTK_COLOR_BYPASS") && is(cfg_get("TOTK_MOTION_BLUR"), "40"),
              "the effects bypass, %s", on ? "on" : "off");
    }
}

// ---- rumble

static void probe_rumble(void) {
    static const struct { float amp, curve, strength; int from, to; } motor[] = {
        {0, .6f, 1.3f, 0, 0}, {.5f, .6f, 0, 0, 0}, {1, .6f, 3, 65535, 65535}, {5, 1, 1, 65535, 65535}, {.25f, 1, 1, 16001, 16799},
        {.1f, 1, 1.3f, 8519, 8521}, {.1f, .6f, 1.3f, 21399, 21401}, {.3f, .6f, 1, 31822, 31824}, {.3f, .6f, 1.3f, 41369, 41371}};
    for (size_t i = 0; i < COUNT(motor); i++) {
        int got = rumble_motor(motor[i].amp, motor[i].curve, motor[i].strength);
        CHECK(got >= motor[i].from && got <= motor[i].to, "rumble %g at curve %g and strength %g is %d", motor[i].amp, motor[i].curve, motor[i].strength, got);
    }
    // The Switch's own form, against rumble_data_table.md in dekuNukem's Nintendo_Switch_Reverse_Engineering
    static const struct { float low, low_hz, high, high_hz; uint8_t bytes[4]; const char *what; } hd[] = {
        {0, 160, 0, 320, {0x00, 0x01, 0x40, 0x40}, "silence"}, {1, 160, 1, 320, {0x00, 0xc9, 0x40, 0x72}, "the strongest"},
        {5, 160, 5, 320, {0x00, 0xc9, 0x40, 0x72}, "more than the strongest"}, {.01672f, 41, .01672f, 1253, {0xfc, 0x09, 0x01, 0x42}, "the ends of the bands"},
        {.15f, 160, .15f, 320, {0x00, 0x2d, 0x40, 0x4b}, "a middling one"},
        {.007843f, 160, 0, 320, {0x00, 0x01, 0xc0, 0x40}, "an odd code in the low band"}};
    for (size_t i = 0; i < COUNT(hd); i++) {
        uint8_t got[4];
        rumble_hd_encode(hd[i].low, hd[i].low_hz, hd[i].high, hd[i].high_hz, got);
        CHECK(!memcmp(got, hd[i].bytes, 4), "HD rumble, %s: %02x %02x %02x %02x", hd[i].what, got[0], got[1], got[2], got[3]);
    }
}

// ---- keyboard, mouse and gamepad

static const char *const layouts[PAD_LAYOUT_COUNT] = {"nintendo", "xbox", "western"};
static int action_id(const char *name) {
    for (int a = 0; a < ACTION_COUNT; a++)
        if (is(input_action_name(a), name)) return a;
    CHECK(0, "%s is no action", name);
    return 0;
}

// A play with the bindings, a step on each line. After " = " stands what must come of it, "-" for nothing.
//   reset                       the defaults
//   set ACTION LIST             the setting bind_ACTION, as the game reads it at start; without LIST: gone
//   bind ACTION LIST            a bind_ line that must be good
//   keys KEY... = WHAT          these keys are down: buttons, SHAKE, and the sticks as L(x,y) and R(x,y)
//   pads LAYOUT PAD... = WHAT   the same for a gamepad
//   key ACTION SLOT KEY = WHO   the menu gives an action a key; WHO lost it
//   pad ACTION LAYOUT PAD = WHO
//   keysof ACTION = KEY...      padsof ACTION LAYOUT = PAD...      line ACTION = the bind_ line the menu writes
static const char bindings[] =
    "reset\n"
    "keys = -\n"
    "keys mouse_l = Y\nkeys mouse_r z = ZL\nkeys t = Y\n"
    "keys x tab m lctrl 3 = LCLICK ZR PLUS MINUS RIGHT\n"
    "keys g = SHAKE\n"
    "keys w = L(0,32767)\nkeys w a = L(-23170,23170)\nkeys w a s d = -\nkeys left = R(-32767,0)\n"
    "set X key:t\n"
    "keys t = X\nkeys mouse_l = Y\n"   // T leaves the defaults of Y, which keeps the mouse
    "set X\n"
    // the face buttons in each layout; the others are the same in all
    "pads nintendo south north = B X\npads xbox south north = A Y\npads western south north = A X\npads western east = B\npads western west = Y\n"
    "pads xbox start zr = ZR PLUS\n"
    "bind A pad:west\n"
    "pads xbox west = A X\npads xbox south = -\n"
    "reset\n"
    // buttons that no Switch button has by default
    "pads xbox rpaddle1 touchpad capture = -\npads nintendo rpaddle1 touchpad capture = -\n"
    "bind ZL pad:default, pad:rpaddle1\npads nintendo rpaddle1 = ZL\npads nintendo zl = ZL\n"
    "bind MINUS pad:default, pad:touchpad\npads xbox touchpad = MINUS\npads xbox back = MINUS\n"
    "bind MINUS pad:default, pad:capture\npads nintendo capture = MINUS\npads nintendo back = MINUS\npads xbox capture = MINUS\n"
    "reset\n"
    "bind LSTICK_UP key:i, pad:south\n"   // a stick's direction takes keys and passes over the button
    "keys i = L(0,32767)\nkeys w = -\npads nintendo south = B\npadsof LSTICK_UP nintendo = -\n"
    "bind A key:default, pad:north\n"
    "keys e = A\npads xbox north = A Y\n"
    "bind B key:j, pad:default\n"
    "pads xbox east = B\npads nintendo south = B\n"
    // the menu's changes to keys
    "reset\n"
    "line ZR = \n"
    "key A 0 f = ZR\nline A = key:f, pad:default\nline ZR = key:x, pad:default\n"
    "key ZL 1 - = -\nkeysof ZL = mouse_r\n"
    "key LSTICK_UP 0 - = -\nline LSTICK_UP = none\n"
    "reset\n"
    "key ZL 0 - = -\nkeysof ZL = z\n"
    "key ZR 1 f = -\nkeysof ZR = f\n"   // the first key again as the second: once is enough
    "key Y 0 mouse_l = -\nkeysof Y = mouse_l t\n"   // the key it has already: the second one stays
    "bind A key:u, key:e, pad:default\nbind B key:u, key:lshift, pad:default\nbind X key:u, key:space, pad:default\n"
    "key Y 0 u = X\nkeys u = Y\nkeysof A = e\nkeysof B = lshift\nkeysof X = space\n"
    // and to the gamepad: a face button swaps, and the swap follows into the other layouts
    "reset\n"
    "pad X xbox south = A\n"
    "padsof A xbox = west\npadsof X nintendo = east\npadsof A nintendo = north\npadsof B nintendo = south\npadsof Y nintendo = west\n"
    "line X = key:default, pad:face_a\nline A = key:default, pad:face_x\nline B = \n"
    "pad X xbox west = A\nline A = \npadsof A nintendo = east\n"   // back again
    "reset\n"
    "bind X key:default, pad:face_a\nbind A key:default, pad:face_x\n"   // those lines, read
    "padsof A xbox = west\npadsof X xbox = south\npadsof X nintendo = east\npadsof A nintendo = north\npadsof X western = south\npadsof A western = north\n"
    "padsof B nintendo = south\npadsof B xbox = east\npadsof Y western = west\n"
    "reset\n"
    "pad Y nintendo rpaddle1 = -\n"
    "padsof Y xbox = rpaddle1\npadsof A xbox = south\npadsof A nintendo = east\nline Y = key:default, pad:rpaddle1\n"
    "reset\n"
    "pad X western south = A\n"
    "padsof X nintendo = east\npadsof X xbox = south\npadsof A western = north\npadsof A xbox = west\nline X = key:default, pad:face_a\n"
    "reset\n"
    "bind Y pad:west\nline Y = pad:west\npadsof Y xbox = west\n"
    "pad X nintendo north = -\npadsof Y xbox = north\n"   // all as Nintendo has it again, so all layouts are at their defaults
    "reset\n";

static void add_word(char *out, const char *word) { strcat(strcat(out, *out ? " " : ""), word); }

static void add_buttons(char *out, uint64_t bits) {
    for (int a = 0; a < B_SL_LEFT; a++)
        if (bits >> a & 1) add_word(out, input_action_name(a));
}

// Does one step and writes what came of it, "" for a step without an outcome.
static void step(char *text, char *out) {
    char *w[12] = {0}, name[64], *rest = NULL;
    uint8_t keys[KEY_COUNT] = {0}, pads[PAD_COUNT] = {0}, ids[INPUT_BINDING_MAX];
    int n = 0;
    if (!strncmp(text, "set ", 4) || !strncmp(text, "bind ", 5)) {   // the list is one word
        rest = strchr(strchr(text, ' ') + 1, ' ');
        if (rest) *rest++ = 0;
    }
    for (char *t = strtok(text, " "); t && n < 12; t = strtok(NULL, " ")) w[n++] = t;
    int layout = 0, lost = -2, at = is(w[0], "pads") ? 1 : 2;
    if (is(w[0], "pads") || is(w[0], "pad") || is(w[0], "padsof"))
        while (layout < PAD_LAYOUT_COUNT - 1 && !is(layouts[layout], w[at])) layout++;
    if (is(w[0], "reset")) input_map_reset();
    else if (is(w[0], "set")) snprintf(name, sizeof name, "TOTK_BIND_%s", w[1]), plat_setenv(name, rest), input_map_configure();
    else if (is(w[0], "bind")) CHECK(input_map_bind(w[1], rest) == 1, "bind %s %s is refused", w[1], rest);
    else if (is(w[0], "keys")) {
        int32_t s[2];
        for (int i = 1; i < n; i++) keys[input_key_id(w[i])] = 1;
        add_buttons(out, input_map_buttons(keys));
        if (input_map_held(keys, B_SHAKE)) add_word(out, "SHAKE");
        for (int i = 0; i < 2; i++) {
            input_map_stick(keys, i, s);
            snprintf(name, sizeof name, "%c(%d,%d)", "LR"[i], (int)s[0], (int)s[1]);
            if (s[0] || s[1]) add_word(out, name);
        }
    } else if (is(w[0], "pads")) {
        for (int i = 2; i < n; i++) pads[input_pad_id(w[i])] = 1;
        add_buttons(out, input_map_pad_buttons(pads, layout));
    } else if (is(w[0], "key")) lost = input_map_set_key(&input_map, action_id(w[1]), atoi(w[2]), input_key_id(w[3]));
    else if (is(w[0], "pad")) lost = input_map_set_pad(&input_map, action_id(w[1]), layout, input_pad_id(w[3]));
    else if (is(w[0], "keysof"))
        for (int i = 0, k = input_map_keys_of(&input_map, action_id(w[1]), ids, INPUT_BINDING_MAX); i < k; i++) add_word(out, input_key_name(ids[i]));
    else if (is(w[0], "padsof"))
        for (int i = 0, k = input_map_pads_of(&input_map, action_id(w[1]), layout, ids, INPUT_BINDING_MAX); i < k; i++) add_word(out, input_pad_name(ids[i]));
    else if (is(w[0], "line")) input_map_line(&input_map, action_id(w[1]), out, 512);
    else CHECK(0, "no step is called %s", w[0]);
    if (lost >= 0) add_word(out, input_action_name(lost));
}

static void probe_bindings(void) {
    for (const char *p = bindings; *p;) {
        char text[256], shown[256], out[512] = "";
        size_t n = strcspn(p, "\n");
        snprintf(text, sizeof text, "%.*s", (int)n, p);
        snprintf(shown, sizeof shown, "%s", text);
        p += n + 1;
        char *want = strstr(text, " = ");
        if (want) *want = 0, want += 3;
        step(text, out);
        CHECK(!want || is(out, is(want, "-") ? "" : want), "bindings, \"%s\": '%s'", shown, out);
    }

    // A line as long as the player likes: every key of it survives the menu's writing and the next start
    char list[INPUT_BINDING_TEXT_MAX], line[INPUT_BINDING_TEXT_MAX];
    for (int spaced = 0; spaced < 2; spaced++) {
        size_t n = 0;
        for (int k = KEY_A; k < KEY_COUNT; k++) n += (size_t)snprintf(list + n, sizeof list - n, "key:%s%s", input_key_name(k), spaced ? ", " : ",");
        snprintf(list + n, sizeof list - n, "pad:default");
        cfg_set("TOTK_BIND_A", list);
        input_map_configure();
        input_map_set_pad(&input_map, B_B, PAD_LAYOUT_NINTENDO, PAD_RPADDLE1);   // a change to another action
        input_map_line(&input_map, B_A, line, sizeof line);
        cfg_set("TOTK_BIND_A", line);
        input_map_configure();
        uint8_t keys[INPUT_BINDING_MAX], pads[8];
        int got = input_map_keys_of(&input_map, B_A, keys, INPUT_BINDING_MAX), right = got == KEY_COUNT - KEY_A;
        for (int i = 0; i < got; i++) right &= keys[i] == KEY_A + i;
        CHECK(right, "a line with every key keeps %d of %d", got, KEY_COUNT - KEY_A);
        for (int l = 0; l < PAD_LAYOUT_COUNT; l++)
            CHECK(input_map_pads_of(&input_map, B_A, l, pads, 8) == 1 && pads[0] == (l ? PAD_SOUTH : PAD_EAST), "and A's button in %s", layouts[l]);
    }
    CHECK(!strcmp(line, list), "the menu writes a line with a blank after each comma");
    struct { char before, text[8], after; } room = {'<', "Q", '>'};
    input_map_line(&input_map, B_A, NULL, 0);
    input_map_line(&input_map, B_A, room.text, 0);
    CHECK(room.text[0] == 'Q', "a line without room writes nothing");
    input_map_line(&input_map, B_A, room.text, sizeof room.text);
    CHECK(room.before == '<' && room.after == '>' && !room.text[7] && !strncmp(room.text, line, 7), "a line stops at the end of its room");
    cfg_load(ini);
    input_map_reset();
    CHECK(input_pad_id("face_a") == PAD_NONE, "face_a is no button of its own");
    CHECK(input_pad_combo("TEST", "capture") == 1u << PAD_CAPTURE && input_pad_combo("TEST", "guide") == 1u << PAD_GUIDE &&
              input_pad_combo("TEST", "home") == 1u << PAD_GUIDE && input_pad_combo("TEST", "capture+l") == (1u << PAD_CAPTURE | 1u << PAD_L),
          "gamepad combinations by name");
}

static int in_circle(const int32_t s[2]) { return (int64_t)s[0] * s[0] + (int64_t)s[1] * s[1] <= 32768ll * 32768; }

static void probe_sticks(void) {
    // Mouse counts in a time, at a sensitivity
    static const struct { int dx, dy; double seconds; float sens; int x, y; } mouse[] = {
        {30, 0, 1. / 60, 1, 19660, 0}, {0, -10, 1. / 60, 1, 0, 6553}, {30, 0, 1. / 30, 1, 9830, 0}, {15, 0, 1. / 60, 2, 19660, 0}, {30, 0, 1. / 60, 0, 0, 0}};
    int32_t s[2];
    for (size_t i = 0; i < COUNT(mouse); i++) {
        input_mouse_stick(mouse[i].dx, mouse[i].dy, mouse[i].seconds, mouse[i].sens, s);
        CHECK(abs(s[0] - mouse[i].x) <= 1 && abs(s[1] - mouse[i].y) <= 1, "the mouse by %d,%d gives %d,%d", mouse[i].dx, mouse[i].dy, (int)s[0], (int)s[1]);
    }
    input_mouse_stick(1000, 1000, 1. / 60, 1, s);
    CHECK(in_circle(s) && s[0] > 23000 && s[1] < -23000, "a fast mouse stays in the stick's circle");

    static const struct { int x, y; float dead; int to_x, to_y, off; } stick[] = {
        {3000, -2000, .15f, 0, 0, 0}, {4000, -3000, 0, 4000, -3000, 0}, {32767, 0, .15f, 32767, 0, 0}, {0, 16384, .2f, 0, 12288, 3}, {-32768, -32768, .15f, -23170, -23170, 2}};
    for (size_t i = 0; i < COUNT(stick); i++) {
        input_pad_stick(stick[i].x, stick[i].y, stick[i].dead, s);
        CHECK(abs(s[0] - stick[i].to_x) <= stick[i].off && abs(s[1] - stick[i].to_y) <= stick[i].off && in_circle(s), "a stick at %d,%d with %g dead gives %d,%d",
              stick[i].x, stick[i].y, stick[i].dead, (int)s[0], (int)s[1]);
    }
    CHECK(fabs(input_stick_percent(32767, 0) - 100) < .01 && !input_stick_percent(0, 0) && fabs(input_stick_percent(3000, -4000) - 500000. / 32767) < 1e-9,
          "a stick's way in percent");

    // Both sticks take stick_deadzone, and each its own over that, up to 50 %
    static const struct { const char *both, *left, *right; float l, r; } dead[] = {{"12", NULL, NULL, .12f, .12f}, {"12", NULL, "20", .12f, .2f}, {"12", "80", "20", .5f, .2f}};
    static const char *const names[] = {"TOTK_STICK_DEADZONE", "TOTK_LSTICK_DEADZONE", "TOTK_RSTICK_DEADZONE"};
    for (size_t i = 0; i < COUNT(dead); i++) {
        plat_setenv(names[0], dead[i].both), plat_setenv(names[1], dead[i].left), plat_setenv(names[2], dead[i].right);
        CHECK(fabsf(input_pad_deadzone(0) - dead[i].l) < 1e-6f && fabsf(input_pad_deadzone(1) - dead[i].r) < 1e-6f, "dead zones %d: %g and %g", (int)i,
              input_pad_deadzone(0), input_pad_deadzone(1));
    }
    for (int i = 0; i < 3; i++) plat_setenv(names[i], NULL);
}

// ---- which layout, which prompts

static void probe_prompts(void) {
    static const struct { const char *set; int labelled_a, layout; } layout[] = {
        {"auto", 1, PAD_LAYOUT_NINTENDO}, {NULL, 0, PAD_LAYOUT_XBOX}, {"Xbox", 1, PAD_LAYOUT_XBOX}, {"nintendo", 0, PAD_LAYOUT_NINTENDO},
        {"xbox_prompts", 0, PAD_LAYOUT_NINTENDO}, {"Xbox_Prompts", 1, PAD_LAYOUT_NINTENDO}, {"western", 1, PAD_LAYOUT_WESTERN}, {"Western", 0, PAD_LAYOUT_WESTERN}};
    for (size_t i = 0; i < COUNT(layout); i++)
        CHECK(input_pad_layout_pick(layout[i].set, layout[i].labelled_a) == layout[i].layout, "pad_layout = %s", layout[i].set ? layout[i].set : "(unset)");
    // Behind other windows the gamepad plays on, except under Steam, whose overlay needs it
    static const struct { const char *set; int steam, on; } background[] = {{"auto", 0, 1}, {"auto", 1, 0}, {NULL, 0, 1}, {NULL, 1, 0}, {"1", 1, 1}, {"0", 0, 0}};
    for (size_t i = 0; i < COUNT(background); i++)
        CHECK(!input_pad_background_pick(background[i].set, background[i].steam) == !background[i].on, "pad_background, case %d", (int)i);

    static const struct { const char *set, *layout; int prompts; const char *folder; } prompts[] = {
        {NULL, "auto", PROMPTS_NINTENDO, NULL}, {"", "xbox", PROMPTS_NINTENDO, NULL}, {"nintendo", "xbox", PROMPTS_NINTENDO, NULL},
        {"nintendo", "nintendo", PROMPTS_NINTENDO, NULL}, {"nintendo", "xbox_prompts", PROMPTS_NINTENDO, NULL},
        {"Xbox", "nintendo", PROMPTS_XBOX, "romfs-patches-xbox"}, {NULL, "xbox_prompts", PROMPTS_XBOX, "romfs-patches-xbox"},
        {"xbox", "xbox", PROMPTS_XBOX, "romfs-patches-xbox-label"}, {"xbox", "auto", PROMPTS_XBOX, "romfs-patches-xbox-label"},
        {"xbox", NULL, PROMPTS_XBOX, "romfs-patches-xbox-label"}, {"xbox", "western", PROMPTS_XBOX, "romfs-patches-xbox-western"},
        {"PlayStation", "nintendo", PROMPTS_PLAYSTATION, "romfs-patches-playstation"}, {"ps", "auto", PROMPTS_PLAYSTATION, "romfs-patches-playstation-xbox"},
        {"playstation", "xbox", PROMPTS_PLAYSTATION, "romfs-patches-playstation-xbox"}, {"playstation", NULL, PROMPTS_PLAYSTATION, "romfs-patches-playstation-xbox"},
        {"playstation", "xbox_prompts", PROMPTS_PLAYSTATION, "romfs-patches-playstation"}, {"playstation", "western", PROMPTS_PLAYSTATION, "romfs-patches-playstation-western"},
        {"PC", "nintendo", PROMPTS_PC, "romfs-patches-pc"}, {"pc", "xbox_prompts", PROMPTS_PC, "romfs-patches-pc"}, {"pc", "xbox", PROMPTS_PC, "romfs-patches-pc"},
        {"pc", NULL, PROMPTS_PC, "romfs-patches-pc"}};
    for (size_t i = 0; i < COUNT(prompts); i++) {
        const char *in = prompts[i].layout;
        int p = input_prompts_pick(prompts[i].set, in);
        CHECK(p == prompts[i].prompts, "prompts = %s is taken for %d", prompts[i].set ? prompts[i].set : "(unset)", p);
        expect("a prompts folder", input_prompts_folder(prompts[i].prompts, in), prompts[i].folder);
        // The two folders without an addition show A on the right button, so they belong to the layouts that have it there
        if (p != PROMPTS_XBOX && p != PROMPTS_PLAYSTATION) continue;
        int a_right = input_map_pad_buttons((uint8_t[PAD_COUNT]){[PAD_EAST] = 1}, input_pad_layout_pick(in, 0)) == 1u << B_A;
        CHECK(a_right == (is(prompts[i].folder, "romfs-patches-xbox") || is(prompts[i].folder, "romfs-patches-playstation")), "%s and where A is", prompts[i].folder);
    }
}

// ---- screens of other shapes and their folders (rom_folders.c rom_shaped, romfs_folders_missing)

static void shaped_folder(const char *name, int there) {
    char path[1300];
    snprintf(path, sizeof path, "%scfg-probe-shapes/%s", folder, name);
    if (there) plat_file_mkdir_p(path);
    strcat(path, "/manifest.tsv");
    if (there) CHECK(plat_file_write(path, "#\n", 2), "cannot write %s", path);
    else plat_file_delete(path);
}

static void probe_shapes(void) {
    static const unsigned shapes[][4] = {   // a screen and the size whose folder it takes, 0 for none
        {5120, 2160, 2560, 1080}, {3440, 1440, 3440, 1440}, {1920, 800, 3840, 1600}, {2560, 1600, 1280, 800}, {3000, 2000, 1920, 1280}, {5120, 1440, 3840, 1080},
        {7680, 2160, 3840, 1080}, {1024, 768, 1440, 1080}, {2048, 1536, 1440, 1080}, {3120, 1440, 2340, 1080}, {2560, 1200, 2560, 1200}, {2000, 1080, 2000, 1080},
        {1920, 1080, 0, 0}, {2560, 1440, 0, 0}, {1280, 1024, 0, 0}, {1080, 1920, 0, 0}, {7680, 1440, 0, 0}};
    for (size_t i = 0; i < COUNT(shapes); i++) {
        unsigned got[2] = {0, 0};
        CHECK(cfg_shape_size(shapes[i][0], shapes[i][1], got) == (shapes[i][2] != 0) && got[0] == shapes[i][2] && got[1] == shapes[i][3],
              "a %ux%u screen takes %ux%u", shapes[i][0], shapes[i][1], got[0], got[1]);
    }

    enum { PROMPTS = ROMFS_NEED_PROMPTS, LAYOUT = ROMFS_NEED_LAYOUT, SHAPED = ROMFS_NEED_SHAPED_PROMPTS };
    static const char *const made[] = {"romfs-patches-2560x1080", "romfs-patches-xbox-5120x2160"};   // an older setup made the second
    static const char *const capped[] = {"romfs-patches-2560x1080-hud16x9", "romfs-patches-xbox-2560x1080-hud16x9", "romfs-patches-3840x1080-hud21x9"};
    static const char xbox[] = "romfs-patches-xbox", ps[] = "romfs-patches-playstation", pc[] = "romfs-patches-pc";
    char path[1300];
    snprintf(path, sizeof path, "%scfg-probe-shapes/romfs-index.bin", folder);
    plat_setenv("TOTK_ROMFS_INDEX", path), plat_setenv("TOTK_HUD_WIDTH", NULL), plat_setenv("TOTK_ROMFS_PATCHES", NULL);
    for (size_t i = 0; i < COUNT(made); i++) shaped_folder(made[i], 1);
    for (size_t i = 0; i < COUNT(capped); i++) shaped_folder(capped[i], 0);
    shaped_folder(ps, 0);

    cfg_set("TOTK_HUD_WIDTH", "full");
    CHECK(romfs_shaped_ready(2560, 1080) && romfs_shaped_ready(5120, 2160) && !romfs_shaped_ready(3440, 1440), "one layout folder serves its shape");
    CHECK(romfs_shaped_prompts_ready(xbox, 5120, 2160) && !romfs_shaped_prompts_ready(xbox, 2560, 1080) && !romfs_shaped_prompts_ready(pc, 5120, 2160),
          "a folder of a size that does not stand for a shape serves that size");
    // What is missing: steps in order, each with the HUD's width, the folder to make before it, a size, prompts and the answer
    static const struct { const char *hud, *make; unsigned w, h; const char *prompts; int need; } steps[] = {
        {"16:9", NULL, 5120, 2160, NULL, LAYOUT},
        {"16:9", "romfs-patches-2560x1080-hud16x9", 5120, 2160, NULL, 0},
        {"16:9", "romfs-patches-xbox-2560x1080-hud16x9", 5120, 2160, xbox, PROMPTS},
        {"16:9", "romfs-patches-3840x1080-hud21x9", 5120, 2160, pc, PROMPTS | SHAPED},
        {"21:9", NULL, 5120, 2160, NULL, LAYOUT}, {"21:9", NULL, 5120, 1440, NULL, 0},
        {"21:9", NULL, 1920, 1080, NULL, 0}, {"21:9", NULL, 1920, 1080, ps, PROMPTS}, {"21:9", NULL, 2560, 1440, ps, PROMPTS},
        {"21:9", ps, 1920, 1080, ps, 0}, {"21:9", NULL, 5120, 2160, ps, LAYOUT | SHAPED}};
    for (size_t i = 0; i < COUNT(steps); i++) {
        cfg_set("TOTK_HUD_WIDTH", steps[i].hud);
        if (steps[i].make) shaped_folder(steps[i].make, 1);
        int need = romfs_folders_missing(steps[i].w, steps[i].h, steps[i].prompts);
        CHECK(need == steps[i].need, "missing folders, step %d: %d and not %d", (int)i, need, steps[i].need);
        CHECK(i || romfs_shaped_ready(5120, 2160), "a layout with a full HUD allows a wide picture until the asked one is there");
    }
    cfg_set("TOTK_HUD_WIDTH", "full");
    CHECK(!romfs_shaped_ready(5120, 1440), "a full HUD does not take a narrower one's folder");
    cfg_set("TOTK_HUD_WIDTH", "21:9");
    plat_setenv("TOTK_ROMFS_PATCHES", "0");
    CHECK(!romfs_folders_missing(5120, 2160, NULL) && !romfs_folders_missing(1920, 1080, pc), "folders that the player names are never missing");
    plat_setenv("TOTK_ROMFS_PATCHES", NULL);
    CHECK(!romfs_folders_can_prepare() && !romfs_folders_prepare(5120, 2160, pc), "without the setup's tools nothing starts");
    for (size_t i = 0; i < COUNT(made); i++) shaped_folder(made[i], 0);
    for (size_t i = 0; i < COUNT(capped); i++) shaped_folder(capped[i], 0);
    shaped_folder(ps, 0);
    plat_setenv("TOTK_ROMFS_INDEX", NULL);
}

// ---- look presets

// Runs the switching for ms, a step every few milliseconds as the presents do.
static void look_run(int ms) {
    uint64_t end = plat_now_ns() + (uint64_t)ms * 1000000;
    while (plat_now_ns() < end) look_auto_tick(), plat_sleep_ms(5);
}

// Look presets (look_presets.c): what a file keeps and refuses, and that switching covers the settings without changing
// one. Files go to look-presets/ in the working directory under names of the probe's own and are deleted again.
static int look_probe(void) {
    static const char *const names[] = {"probe look a", "probe look b", "probe look c"};
    static const char a[] = "# comment\n[section]\nfog = 200\nTOTK_COLOR_CURVE = agx\r\ncolor_split_shadow_hue = 350\n"
                            "color_lut = ../secret.cube\nsun_shafts = 9999\ngtao_quality = low|medium\nvolume = 5\nnonsense\n"
                            "world_weather = rain\ncolor_contrast = 130\n";
    static const char b[] = "\xEF\xBB\xBF" "fog = 100.5\ncolor_split_shadow_hue = 20\ngtao_quality = high";
    int before = fails;
    char path[256];
    look_preset_folder(path, sizeof path);
    snprintf(path, sizeof path, "look-presets/%s.txt", names[0]);
    CHECK(plat_file_write(path, a, sizeof a - 1), "look: write a");
    snprintf(path, sizeof path, "look-presets/%s.txt", names[1]);
    CHECK(plat_file_write(path, b, sizeof b - 1), "look: write b");
    CHECK(look_preset_name_ok("evening 2") && !look_preset_name_ok("../x") && !look_preset_name_ok("a:b") &&
          !look_preset_name_ok("") && !look_preset_name_ok("none"), "look: names that can be files");

    cfg_set("TOTK_FOG", "50");
    cfg_set("TOTK_COLOR_VIGNETTE", "30");
    cfg_set("TOTK_COLOR_SATURATION", "160");   // the former name of color_sdr_saturation
    cfg_set("TOTK_LOOK_AREA_FADE", "0.4");
    cfg_set("TOTK_LOOK_DAY", names[0]);
    cfg_set("TOTK_LOOK_NIGHT", names[1]);
    cfg_set("TOTK_LOOK_WEATHER", "0");
    look_run(20);
    CHECK(cfg_int("TOTK_FOG") == 50 && !cfg_overlaid("TOTK_FOG"), "look: nothing happens while it is off");
    cfg_set("TOTK_LOOK_AUTO", "1");
    look_run(20);
    CHECK(cfg_int("TOTK_FOG") == 50, "look: the player's settings on the title screen");
    look_preview_set(2 + LOOK_DAY);
    look_run(700);
    unsigned set_version = cfg_set_version();
    CHECK(cfg_int("TOTK_FOG") == 200 && is(cfg_value("TOTK_COLOR_CURVE"), "agx"), "look: preset a is in effect");
    CHECK(cfg_int("TOTK_COLOR_VIGNETTE") == 0, "look: a setting the file leaves out is at its default");
    CHECK(cfg_int("TOTK_COLOR_SDR_CONTRAST") == 130, "look: a former name in a file");
    CHECK(cfg_overlaid("TOTK_COLOR_SDR_SATURATION") && cfg_int("TOTK_COLOR_SDR_SATURATION") == 100,
          "look: a default covers a value under the former name");
    CHECK(cfg_int("TOTK_SUN_SHAFTS") == 100, "look: a number past the range is held to it");
    CHECK(is(cfg_value("TOTK_COLOR_LUT"), "none") && is(cfg_value("TOTK_GTAO_QUALITY"), "off"),
          "look: a path and a value outside the list are refused");
    CHECK(is(cfg_value("TOTK_WORLD_WEATHER"), "game"), "look: weather only when asked for");
    CHECK(is(cfg_get("TOTK_FOG"), "50") && is(cfg_stored("TOTK_COLOR_VIGNETTE"), "30"), "look: the settings stay");

    look_preview_set(2 + LOOK_NIGHT);
    int mid = 0, steps = 0, switches = 0, hue_ok = 1, last = 200;
    char quality[16] = "off";
    for (uint64_t end = plat_now_ns() + 700000000ull; plat_now_ns() < end; plat_sleep_ms(5)) {
        look_auto_tick();
        int fog = cfg_int("TOTK_FOG");
        double hue = cfg_double("TOTK_COLOR_SPLIT_SHADOW_HUE");
        if (fog != last) steps++;
        CHECK(fog <= last, "look: the fade goes one way");
        if (fog > 105 && fog < 195) mid = 1;
        hue_ok &= hue >= 349.9 || hue <= 20.1;
        if (strcmp(quality, cfg_value("TOTK_GTAO_QUALITY"))) switches++, snprintf(quality, sizeof quality, "%s", cfg_value("TOTK_GTAO_QUALITY"));
        last = fog;
    }
    CHECK(mid && steps >= 4, "look: numbers pass through the middle");
    CHECK(switches == 1 && !strcmp(quality, "high"), "look: a choice switches once");
    CHECK(hue_ok, "look: a hue takes the short way round");
    CHECK(cfg_double("TOTK_FOG") == 100.5, "look: preset b's own number at the end");
    CHECK(cfg_set_version() == set_version, "look: no setting was written");

    CHECK(look_preset_save(names[2]), "look: save while a preset covers the settings");
    snprintf(path, sizeof path, "look-presets/%s.txt", names[2]);
    uint64_t n = 0;
    char *text = (char *)plat_file_read(path, &n);
    CHECK(text && strstr(text, "\nfog = 50\n") && strstr(text, "\ncolor_vignette = 30\n") &&
          strstr(text, "\ncolor_sdr_saturation = 160\n") && !strstr(text, "gtao") &&
          !strstr(text, "world_"), "look: a saved preset holds the player's own settings");
    free(text);

    cfg_set("TOTK_LOOK_AUTO", "0");
    look_run(20);
    int left = 0;
    for (int i = 0; cfg_meta_at(i); i++) {
        char name[96];
        snprintf(name, sizeof name, "TOTK_%s", cfg_meta_at(i)->key);
        left += cfg_overlaid(name);
    }
    CHECK(!left && cfg_int("TOTK_FOG") == 50 && cfg_int("TOTK_COLOR_VIGNETTE") == 30, "look: off hands every setting back");
    look_preview_set(0);
    for (int i = 0; i < 3; i++) CHECK(look_preset_delete(names[i]), "look: delete");
    int added = fails - before;
    fails = before;   // the caller adds them
    return added;
}

static void forget_variable(const char *key, const char *value, int from_env, void *unused) {
    char name[96];
    (void)value, (void)unused;
    snprintf(name, sizeof name, "TOTK_%s", key);
    if (from_env) plat_setenv(name, NULL);
}

int probe_cfg(void) {
    char *cut = plat_exe_path(folder, sizeof folder) ? plat_last_sep(folder) : NULL;
    if (!cut) return 1;
    cut[1] = 0;
    snprintf(ini, sizeof ini, "%scfg-probe.ini", folder);
    // The probe starts from no settings at all, so the player's environment must not speak.
    cfg_each_active(forget_variable, NULL);
    for (int a = 0; a < ACTION_COUNT; a++) {
        char name[64];
        snprintf(name, sizeof name, "TOTK_BIND_%s", input_action_name(a));
        plat_setenv(name, NULL);
    }
    void (*const probes[])(void) = {probe_files, probe_table, probe_rumble, probe_bindings, probe_sticks, probe_prompts, probe_shapes};
    for (size_t i = 0; i < COUNT(probes); i++) no_settings(), probes[i]();
    no_settings();
    fails += look_probe();
    printf("probe-cfg: %s\n", fails ? "FAIL" : "ok");
    return fails != 0;
}
