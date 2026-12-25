#include <string.h>

#include "cfg.h"
#include "gfx_wsys.h"
#include "window_ask.h"

static struct {
    char size[32];       // the text of the size setting
    int full;
    int favourite;       // the fullscreen mode in use last: F11 goes back to it
} seen = {.favourite = GFX_FS_BORDERLESS};

WindowAsk window_ask_changes(void) {
    WindowAsk a = {.full = gfx_cfg_fullscreen()};
    const char *size = cfg_value("TOTK_WINDOW_SIZE");
    gfx_cfg_window_size(&a.w, &a.h);
    a.size = strncmp(size, seen.size, sizeof seen.size - 1) != 0;
    a.mode = a.full != seen.full;
    strncpy(seen.size, size, sizeof seen.size - 1);
    seen.full = a.full;
    if (a.full) seen.favourite = a.full;
    return a;
}

void window_ask_given(void) { window_ask_changes(); }

int window_ask_key(int full_now) {
    static const char *const text[] = {[GFX_FS_WINDOWED] = "0", [GFX_FS_BORDERLESS] = "1", [GFX_FS_EXCLUSIVE] = "exclusive"};
    const int to = full_now ? GFX_FS_WINDOWED : seen.favourite;
    cfg_set("TOTK_FULLSCREEN", text[to]);
    cfg_save();
    window_ask_given();   // an environment variable may outrank what was just set
    return to;
}
