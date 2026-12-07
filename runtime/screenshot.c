// Screenshots: a press of the screenshot key or gamepad combo (input.c input_screenshot_gate) asks for the next
// presented frame, which gfx_present.c copies from the swapchain and writes as screenshots/<time>.png next to totk.exe
// (the folder is made when needed). The settings are TOTK_SCREENSHOT_KEY (a key name of input_map.c; none by default)
// and TOTK_SCREENSHOT_PAD (buttons by position joined with '+', as the free camera's combo; guide by default).
#include <stdint.h>
#include <stdio.h>

#include "host.h"
#include "platform/platform.h"
#include "screenshot.h"
#include "ui/menu.h"
#include "ui_text.h"

#define SHOT_DIR "screenshots"

static volatile int32_t g_requested;   // set by input.c, taken by screenshot_pending

void screenshot_request(void) { plat_xchg32(&g_requested, 1); }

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

int screenshot_pending(char *path, size_t cap) {
    if (!plat_cas32(&g_requested, 0, 1)) return 0;
    char dir[PLAT_PATH_MAX];
    shot_dir(dir, sizeof dir);
    plat_file_mkdir_p(dir);
    uint64_t ns = plat_unix_time_ns();
    struct tm tm;
    if (!plat_localtime((int64_t)(ns / 1000000000ull), &tm)) plat_local_time(&tm);
    unsigned ms = (unsigned)(ns / 1000000ull % 1000ull);
    int n = snprintf(path, cap, "%s/%04d-%02d-%02d_%02d.%02d.%02d.%03u.png", dir, tm.tm_year + 1900,
                     tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec, ms);
    return n > 0 && (size_t)n < cap;
}

void screenshot_saved(int ok, const char *path) {
    if (!ok) rt_log("screenshot: could not write %s", path);
    menu_toast(ok ? UI_SCREENSHOT_SAVED : UI_SCREENSHOT_FAILED, 2500);
}
