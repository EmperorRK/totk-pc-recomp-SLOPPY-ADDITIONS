// runtime/gameplay_tweaks.c against a pretended game (gameplay_tweaks_check.py builds and runs it):
//   <no argument>  plays the scenes below and checks what reaches the pad
//   <seed>         a random player for 200000 frames, every answer printed, to compare two versions of the file
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "gameplay_tweaks.h"
#include "input.h"
#include "input_map.h"
#include "platform/platform.h"

// ---- the pretended game
static unsigned version = 1;
static int off[8], camera, captured = 1, map, pointer, shortcut, on_strip, photo, menu, right_down;
static double speed[5] = {1, 1, 1, 1, 1};
static uint64_t now = 1000000000;

static const char *const switches[] = {"_ENABLED", "HAND_ROTATE", "_C_AXIS", "HAND_DISTANCE", "_ITEM_WHEEL", "_ITEM_AD",
                                       "_MAP_ZOOM", "_WEAPON_WHEEL"};
static const char *const speeds[] = {"_ROTATION_", "_DISTANCE_", "_ITEM_", "_MAP_ZOOM_", "_WEAPON_"};
unsigned cfg_version(void) { return version; }
int cfg_bool(const char *key) {
    for (int i = 0; i < 8; i++)
        if (strstr(key, switches[i])) return !off[i];
    abort();
}
double cfg_double(const char *key) {
    for (int i = 0; i < 5; i++)
        if (strstr(key, speeds[i])) return speed[i];
    abort();
}
int input_camera_context(void) { return camera; }
int ikb_captured(void) { return captured; }
int ikb_down(int key) { return key == KEY_MOUSE_R && right_down; }
int menu_cursor_map(void) { return map; }
int menu_cursor_pointer(void) { return pointer; }
int menu_cursor_shortcut(void) { return shortcut; }
int menu_cursor_strip(void) { return on_strip; }
int menu_cursor_camera(void) { return photo; }
int menu_cursor_menu(void) { return menu; }
uint64_t input_map_buttons(const uint8_t *down) { return down[KEY_1] ? 1ull << B_UP : 0; }
uint64_t plat_now_ns(void) { return now; }
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }

// ---- a poll
static uint64_t frame = 10, pressed;
static int32_t lx, ly, rx, ry;
static uint8_t down[KEY_COUNT];
static void poll(uint64_t pad) {
    pressed = pad, lx = ly = rx = ry = 0;
    gameplay_tweaks_apply(frame, 1, &pressed, &lx, &ly, &rx, &ry);
}
static void next(uint64_t pad) { frame++, now += 16666667, poll(pad); }

// The next n frames as text, a letter each: R turning, a D-pad letter (U D L r), < and > for the stick, . for none
static char seen[300];
static const char *frames(int n, uint64_t pad) {
    char *p = seen;
    for (int i = 0; i < n; i++) {
        next(pad);
        uint64_t b = pressed & ~pad;
        if (b & 1ull << B_R) *p++ = 'R';
        *p++ = b & 1ull << B_UP ? 'U' : b & 1ull << B_DOWN ? 'D' : b & 1ull << B_LEFT ? 'L' : b & 1ull << B_RIGHT ? 'r' : '.';
        if (rx) *p++ = rx > 0 ? '>' : '<';
    }
    *p = 0;
    return seen;
}

static int bad;
static void is(int line, const char *got, const char *want) {
    if (strcmp(got, want)) bad++, printf("line %d: %s, not %s\n", line, got, want);
}
#define IS(got, want) is(__LINE__, got, want)
#define MUST(c) do { if (!(c)) bad++, printf("line %d: %s\n", __LINE__, #c); } while (0)

static void begin(int cam) {
    gameplay_tweaks_reset();
    memset(off, 0, sizeof off);
    memset(down, 0, sizeof down);
    for (int i = 0; i < 5; i++) speed[i] = 1;
    version++, captured = 1, map = pointer = shortcut = on_strip = photo = menu = right_down = 0, camera = cam;
    next(0);
}

static void scenes(void) {
    const uint64_t up = 1ull << B_UP;
    begin(INPUT_CAM_ULTRAHAND_OBJECT);
    gameplay_tweaks_wheel(2, 0, 0);
    IS(frames(11, 0), "R.RrRrRrR.RrRrRrR...");          // R first, then two taps of three frames
    gameplay_tweaks_wheel(-1, 1, 0);
    IS(frames(6, 0), "R.RURURUR..");                    // C: the other axis
    right_down = 1;
    gameplay_tweaks_wheel(1, 0, 1);
    IS(frames(5, 0), "DDD..");
    down[KEY_C] = down[KEY_MOUSE_R] = 1;
    gameplay_tweaks_prepare_keys(down, 0);
    MUST(down[KEY_C] && !down[KEY_MOUSE_R]);            // the right button is used, C is not
    camera = INPUT_CAM_FREE_ROAM, down[KEY_MOUSE_R] = 1;
    gameplay_tweaks_prepare_keys(down, 0);
    MUST(!down[KEY_MOUSE_R]);                           // until it is let go
    down[KEY_MOUSE_R] = 0, gameplay_tweaks_prepare_keys(down, 0);
    down[KEY_MOUSE_R] = 1, gameplay_tweaks_prepare_keys(down, 0);
    MUST(down[KEY_MOUSE_R]);

    begin(INPUT_CAM_MENU_WHEEL);
    next(up);
    speed[2] = 0.5, version++;
    gameplay_tweaks_wheel(1, 0, 0);
    IS(frames(2, up), "..");                            // half a step
    gameplay_tweaks_wheel(1, 0, 0);
    IS(frames(5, up), ".>.>.>..");
    gameplay_tweaks_wheel(3, 0, 0);
    gameplay_tweaks_wheel(1, 0, 0);
    IS(frames(9, up), ".>.>.>..>.>.>..");               // one and a half, and a half
    MUST(gameplay_tweaks_strip_wheel(up));
    down[KEY_A] = 1;
    gameplay_tweaks_prepare_keys(down, up);
    MUST(!down[KEY_A]);
    IS(frames(2, up), ".<.<");
    down[KEY_A] = 1;
    gameplay_tweaks_prepare_keys(down, 1ull << B_L | up);
    MUST(down[KEY_A]);

    begin(INPUT_CAM_FREE_ROAM);
    MUST(!gameplay_tweaks_strip_wheel(0));
    map = 1;
    gameplay_tweaks_wheel(-1, 0, 0);
    next(0);
    MUST(ry == 16000);
    next(0);
    MUST(ry == 12480);
    gameplay_tweaks_wheel(16, 0, 0);
    next(0);
    MUST(ry == -32767);
    next(1ull << B_ZL);
    MUST(!ry);
    next(0);
    MUST(!ry);

    begin(INPUT_CAM_FREE_ROAM);
    gameplay_tweaks_wheel(-1, 0, 0);
    shortcut = 1, camera = INPUT_CAM_MENU_WHEEL;
    IS(frames(12, 0), "rrrrr<r<r<rrrrr");               // the strip opens, one step back, and it stays open
    MUST(gameplay_tweaks_strip_wheel(0));
    down[KEY_E] = 1;
    gameplay_tweaks_prepare_keys(down, 0);
    MUST(!down[KEY_E]);
    IS(frames(2, 0), "..");
    down[KEY_E] = 1;
    gameplay_tweaks_prepare_keys(down, 0);
    MUST(!down[KEY_E]);
    begin(INPUT_CAM_UNCLASSIFIED);                      // it may be a menu
    gameplay_tweaks_wheel(1, 0, 0);
    IS(frames(3, 0), "...");
    begin(INPUT_CAM_FREE_ROAM);
    gameplay_tweaks_wheel(1, 0, 0);
    IS(frames(2, 0), "rr");
    IS(frames(2, 1ull << B_B), "..");
    IS(frames(2, 0), "..");

    begin(INPUT_CAM_ULTRAHAND_OBJECT);
    off[0] = 1, version++;
    MUST(!gameplay_tweaks_available() && !gameplay_tweaks_capture_needed() && !gameplay_tweaks_map_zoom());
    gameplay_tweaks_wheel(3, 0, 0);
    IS(frames(4, 0), "....");
    off[0] = 0, off[1] = off[3] = off[4] = off[6] = off[7] = 1, version++;
    MUST(gameplay_tweaks_available() && !gameplay_tweaks_capture_needed() && !gameplay_tweaks_map_zoom());
}

// ---- the random player
static uint32_t dice;
static int roll(int n) { return (int)((dice = dice * 1664525u + 1013904223u) >> 12) % n; }

static void play(uint32_t seed) {
    static const double deltas[] = {1, -1, 1, -1, 0.3, -0.3, 2, -3, 40, -40};
    dice = seed;
    uint64_t pad = 0;
    for (int i = 0; i < 200000; i++) {
        if (!roll(90)) camera = roll(10);
        if (!roll(40)) pad = roll(2) ? 0 : 1ull << roll(16);
        if (!roll(200)) map = roll(2);
        if (!roll(200)) captured = roll(4) > 0;
        if (!roll(300)) pointer = !roll(5);
        if (!roll(60)) shortcut = roll(3) - 1;
        if (!roll(300)) on_strip = !roll(4);
        if (!roll(300)) photo = !roll(5);
        if (!roll(300)) menu = !roll(5);
        if (!roll(60)) right_down = !roll(3);
        if (!roll(3000)) {
            for (int k = 0; k < 8; k++) off[k] = !roll(k ? 4 : 9);
            for (int k = 0; k < 5; k++) speed[k] = roll(3) ? 1 : roll(20) * 0.25;
            version++;
        }
        if (!roll(6)) gameplay_tweaks_wheel(deltas[roll(10)], roll(2), right_down);
        if (!roll(4000)) gameplay_tweaks_reset();
        static const uint8_t keys[] = {KEY_A, KEY_D, KEY_C, KEY_E, KEY_MOUSE_R, KEY_1};
        static uint8_t real[KEY_COUNT];
        if (!roll(8)) real[keys[roll(6)]] ^= 1;
        memcpy(down, real, sizeof down);
        if (roll(20)) gameplay_tweaks_prepare_keys(down, pad);
        for (int k = 0; k < 6; k++) putchar('0' + down[keys[k]]);
        frame += roll(5) > 0;
        now += (uint64_t)roll(30000000);
        pressed = pad, rx = ry = roll(4) ? 0 : roll(65535) - 32767;
        gameplay_tweaks_apply(frame, roll(200) > 0, &pressed, &lx, &ly, &rx, &ry);
        printf(" %llx %d %d %d%d%d%d\n", (unsigned long long)pressed, rx, ry, gameplay_tweaks_available(),
               gameplay_tweaks_capture_needed(), gameplay_tweaks_map_zoom(), gameplay_tweaks_strip_wheel(pad));
    }
}

int main(int argc, char **argv) {
    gameplay_tweaks_init();
    if (argc > 1) play((uint32_t)atoi(argv[1]));
    else scenes(), puts(bad ? "FAILED" : "all scenes ok");
    return bad != 0;
}
