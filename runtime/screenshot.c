// Screenshots: a press of the screenshot key or gamepad combo (input.c input_screenshot_gate), or A while the free
// camera flies (freecam_gate), asks for a picture, which gfx_present.c copies at a present and writes as
// screenshots/<time>.png next to totk.exe (the folder is made when needed). The settings are TOTK_SCREENSHOT_KEY (a key
// name of input_map.c; none by default) and TOTK_SCREENSHOT_PAD (buttons by position joined with '+', as the free
// camera's combo; guide by default), and what the picture is: TOTK_SCREENSHOT_TIMER, _HIDE_HUD, _CLEAN, _SIZE, _CROP.
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "outfit_card.h"
#include "platform/platform.h"
#include "screenshot.h"
#include "ui/menu.h"
#include "ui_text.h"

#define SHOT_DIR "screenshots"

// Presents between leaving the HUD out and saving. The HUD is left out as a frame's draws are recorded, and frames
// recorded before that are still on their way to the screen.
#define HUD_PRESENTS 6

enum { SHOT_IDLE, SHOT_ASKED, SHOT_COUNTING, SHOT_HUD_OUT };
static volatile int32_t g_state;       // SHOT_*: IDLE -> ASKED by a press, the rest by the presenting thread
static volatile int32_t g_taking;
static uint64_t g_due;                 // presenting thread: when the self-timer ends (plat_now_ns)
static int g_told, g_hud_presents;     // presenting thread: the last second announced; presents left without the HUD

void screenshot_request(void) { plat_cas32(&g_state, SHOT_ASKED, SHOT_IDLE); }   // a press while one is under way is not another

static volatile int32_t g_card;   // set with ASKED by screenshot_card_request, cleared once the picture is written
int screenshot_card_request(void) {
    if (plat_cas32(&g_card, 1, 0) != 0) return 0;
    if (plat_cas32(&g_state, SHOT_ASKED, SHOT_IDLE) == SHOT_IDLE) return 1;
    plat_xchg32(&g_card, 0);
    return 0;
}
int screenshot_card(void) { return __atomic_load_n(&g_card, __ATOMIC_ACQUIRE); }

int screenshot_taking(void) { return __atomic_load_n(&g_taking, __ATOMIC_ACQUIRE) != 0; }
int screenshot_hides_hud(void) { return __atomic_load_n(&g_state, __ATOMIC_ACQUIRE) == SHOT_HUD_OUT; }
int screenshot_clean(void) { return screenshot_card() || cfg_bool("TOTK_SCREENSHOT_CLEAN"); }
int screenshot_full_size(void) { return !screenshot_card() && !strcmp(cfg_value("TOTK_SCREENSHOT_SIZE"), "game"); }

int screenshot_crop(int w, int h, int out[4]) {
    static const struct { const char *name; int rw, rh; } shapes[] = {
        {"square", 1, 1}, {"4x5", 4, 5}, {"9x16", 9, 16}, {"4x3", 4, 3}, {"21x9", 21, 9},
    };
    out[0] = out[1] = 0, out[2] = w, out[3] = h;
    const char *s = cfg_value("TOTK_SCREENSHOT_CROP");
    for (size_t i = 0; w > 0 && h > 0 && i < sizeof shapes / sizeof *shapes; i++) {
        if (strcmp(s, shapes[i].name)) continue;
        int64_t rw = shapes[i].rw, rh = shapes[i].rh;
        if (w * rh > h * rw) out[2] = (int)(h * rw / rh);   // the picture is wider than the shape: cut the sides
        else out[3] = (int)(w * rh / rw);
        if (out[2] < 1) out[2] = 1;
        if (out[3] < 1) out[3] = 1;
        out[0] = (w - out[2]) / 2, out[1] = (h - out[3]) / 2;
        return out[2] != w || out[3] != h;
    }
    return 0;
}

static void shot_dir(char *out, size_t cap) {
    char exe[PLAT_PATH_MAX];
    if (plat_exe_path(exe, sizeof exe)) {
        char *cut = plat_last_sep(exe);
        if (cut) {
            *cut = 0;
            int n = snprintf(out, cap, "%s/%s", exe, SHOT_DIR);
            if (n > 0 && (size_t)n < cap) return;
        }
    }
    snprintf(out, cap, "%s", SHOT_DIR);
}

int screenshot_open_folder(void) {
    char dir[PLAT_PATH_MAX];
    shot_dir(dir, sizeof dir);
    plat_file_mkdir_p(dir);
    return plat_open_folder(dir);
}

// The steps from a press to the present that is saved: the self-timer with its countdown, then, with
// TOTK_SCREENSHOT_HIDE_HUD, some presents without the HUD.
static int shot_due(void) {
    int32_t state = __atomic_load_n(&g_state, __ATOMIC_ACQUIRE);
    if (state == SHOT_IDLE) return 0;
    uint64_t now = plat_now_ns();
    if (state == SHOT_ASKED) {
        double wait = screenshot_card() ? 0 : cfg_double("TOTK_SCREENSHOT_TIMER");
        g_due = now + (uint64_t)((wait > 0 ? wait < 10 ? wait : 10 : 0) * 1e9);
        g_told = 0;
        plat_xchg32(&g_state, state = SHOT_COUNTING);
    }
    if (state == SHOT_COUNTING) {
        if (now < g_due) {
            int left = (int)((g_due - now + 999999999ull) / 1000000000ull);
            if (left != g_told) menu_toast_value(UI_SCREENSHOT_COUNTDOWN, g_told = left, 1000);
            return 0;
        }
        if (screenshot_card() || cfg_bool("TOTK_SCREENSHOT_HIDE_HUD")) {
            g_hud_presents = HUD_PRESENTS;
            plat_xchg32(&g_state, state = SHOT_HUD_OUT);
        }
    }
    if (state == SHOT_HUD_OUT && g_hud_presents-- > 0) return 0;
    plat_xchg32(&g_state, SHOT_IDLE);
    return 1;
}

int screenshot_path(char *path, size_t cap, const char *mark) {
    char dir[PLAT_PATH_MAX];
    shot_dir(dir, sizeof dir);
    plat_file_mkdir_p(dir);
    uint64_t ns = plat_unix_time_ns();
    struct tm tm;
    if (!plat_localtime((int64_t)(ns / 1000000000ull), &tm)) plat_local_time(&tm);
    unsigned ms = (unsigned)(ns / 1000000ull % 1000ull);
    int n = snprintf(path, cap, "%s/%04d-%02d-%02d_%02d.%02d.%02d.%03u%s.png", dir, tm.tm_year + 1900,
                     tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec, ms, mark);
    return n > 0 && (size_t)n < cap;
}

int screenshot_pending(char *path, size_t cap) {
    if (!shot_due()) return 0;
    if (!(screenshot_card() ? outfit_card_path(path, cap) : screenshot_path(path, cap, ""))) {
        plat_xchg32(&g_card, 0);
        return 0;
    }
    __atomic_store_n(&g_taking, 1, __ATOMIC_RELEASE);
    return 1;
}

void screenshot_saved(int ok, const char *path) {
    __atomic_store_n(&g_taking, 0, __ATOMIC_RELEASE);
    if (screenshot_card()) {
        outfit_card_saved(ok, path);
        plat_xchg32(&g_card, 0);
        return;
    }
    screenshot_told(ok, path);
}

void screenshot_told(int ok, const char *path) {
    if (!ok) rt_log("screenshot: could not write %s", path);
    menu_toast(ok ? UI_SCREENSHOT_SAVED : UI_SCREENSHOT_FAILED, 2500);
}
