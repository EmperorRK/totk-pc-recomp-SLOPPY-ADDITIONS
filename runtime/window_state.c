// What the window is and does apart from its picture: its focus, its settings, its monitor's refresh rate, and its end.
// The window system's back end (gfx_window_win.c, gfx_window_sdl.c) reports from its own thread; any thread asks.
#include "cfg.h"
#include "fs.h"
#include "gfx.h"
#include "gfx_wsys.h"
#include "host.h"
#include "input.h"
#include "platform/platform.h"
#include "ui/menu.h"
#include "update.h"
#include "vk.h"
#include "vk_prof.h"
#include <stdio.h>
#include <string.h>

// ---- focus
static int in_front = 1;
static unsigned focus_changes;

int gfx_window_focused(void) { return __atomic_load_n(&in_front, __ATOMIC_ACQUIRE); }
unsigned gfx_window_focus_messages(void) { return __atomic_load_n(&focus_changes, __ATOMIC_ACQUIRE); }

// The game hears of it as the console tells it: a state it can ask for and a message in its queue. The log line has the
// local time, for a computer that hangs as a whole: its log just ends, and only the time of the last lines, held against
// the graphics driver's entries in the system's event log, shows whether an Alt+Tab came before the hang.
void gfx_window_focus_changed(int in) {
    struct tm t;
    __atomic_store_n(&in_front, in, __ATOMIC_RELEASE);
    oe_set_focus(in);                          // stays "in front" with TOTK_ASSUME_FOCUS
    oe_push_message(OE_MSG_FOCUS_STATE_CHANGED);
    __atomic_add_fetch(&focus_changes, 1, __ATOMIC_ACQ_REL);
    plat_local_time(&t);
    rt_log("gfx: window %s the focus at %04d-%02d-%02d %02d:%02d:%02d local time", in ? "gained" : "lost", t.tm_year + 1900,
           t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec);
}

// ---- settings
// TOTK_FULLSCREEN: 0 a window, 1 borderless over the monitor, exclusive: the game has the monitor to itself.
int gfx_cfg_fullscreen(void) {
    if (!strcmp(cfg_value("TOTK_FULLSCREEN"), "exclusive")) return GFX_FS_EXCLUSIVE;
    return cfg_bool("TOTK_FULLSCREEN") ? GFX_FS_BORDERLESS : GFX_FS_WINDOWED;
}

static int read_size(const char *text, int *w, int *h) {
    return sscanf(text, "%dx%d", w, h) == 2 && *w >= 640 && *w <= 7680 && *h >= 360 && *h <= 4320;
}

// TOTK_WINDOW_SIZE=<w>x<h>, without the window's frame. The game's picture is scaled to it.
void gfx_cfg_window_size(int *w, int *h) {
    if (!read_size(cfg_value("TOTK_WINDOW_SIZE"), w, h)) read_size(cfg_meta("WINDOW_SIZE")->def, w, h);
}

// ---- the monitor
static uint32_t refresh_mhz;                   // thousandths of a hertz, 0 unknown

void gfx_window_set_refresh(double hz) {
    const uint32_t mhz = (uint32_t)(hz * 1000 + 0.5);
    if (__atomic_exchange_n(&refresh_mhz, mhz, __ATOMIC_ACQ_REL) != mhz) rt_log("gfx: monitor refresh rate %.3f Hz", hz);
}
double gfx_window_refresh_hz(void) { return __atomic_load_n(&refresh_mhz, __ATOMIC_ACQUIRE) / 1000.0; }

// ---- the end
static int again;                              // closing starts the game once more

void gfx_window_request_restart(void) {
    __atomic_store_n(&again, 1, __ATOMIC_RELEASE);
    gfx_window_request_close();
}

// Closing the window ends the process, after everything that is still on its way to the disk. plat_exit runs no atexit
// handlers, so each has its line here.
void gfx_window_closed(void) {
    const int restart = __atomic_load_n(&again, __ATOMIC_ACQUIRE);
    rt_log("gfx: window closed; %s", restart ? "restarting" : "exiting");
    fs_failed_summary();
    fs_save_flush();
    cfg_save();                                // the menu writes a change only after a moment without another
    vk_pipeline_save();
    playtime_save();
    input_record_save();
    prof_write();
    // An update waiting for the game's end installs itself now and starts the new version, so this one must not start.
    // The new process waits for this one before it touches the log, the game files or the saves (main.c).
    if (!update_on_exit() && restart) {
        plat_setenv("TOTK_REEXEC", NULL);      // counts one process's attempts at its address space (memory.c)
        if (!plat_restart()) rt_log("gfx: the restart could not start the game again");
    }
    plat_exit(0);
}
