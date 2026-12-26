// totk.exe: the start, in an order that matters. cmdline.c knows the modes, boot.c starts the game itself.
#include <stdio.h>
#include <string.h>
#include "cfg.h"
#include "cmdline.h"
#include "crash.h"
#include "host.h"
#include "loadwin.h"
#include "logfile.h"
#include "platform/platform.h"

static RtConfig config;
const RtConfig *rt_config(void) { return &config; }

static void processor_settings(void) {
    // The game's short waits (kern_wait.c begin_wait) are whole milliseconds; the system's usual tick is 15.6 of them
    if (cfg_bool("TOTK_TIMER_1MS")) plat_timer_1ms();
    int full = plat_power_full();               // -1: this system has no such thing
    if (full >= 0) rt_log("power: %s", full ? "OS power throttling off (EcoQoS, timer resolution in the background)" : "OS power throttling: the opt-out was refused");
    if (!rt_knob("PCORE", "1")) {
        rt_log("power: TOTK_PCORE=0: no P-core preference");
        return;
    }
    char what[160];                             // processors with fast and slow cores: what every frame waits for goes to the fast ones (perf_core_thread)
    int fast = plat_perf_core_setup(what, sizeof what);
    if (fast) rt_log("power: %s; the game's main and render threads and the vk replay, recorder and present threads prefer the %d P-core ones (TOTK_PCORE=0 turns it off)", what, fast);
    else rt_log("power: %s: no P-core preference", what);
}

static const Mode *configure(int argc, char **argv) {
    static char exe[PLAT_PATH_MAX * 2];
    config = (RtConfig){.exefs = rt_default_exefs, .romfs = rt_default_romfs, .profile = rt_default_profile, .gpu = cfg_get("TOTK_GPU")};
    if (config.gpu && strcmp(config.gpu, "null") && strcmp(config.gpu, "vulkan")) {
        rt_logf("TOTK_GPU must be null or vulkan, not '%s'\n", config.gpu);
        return NULL;
    }
    int n = plat_exe_path(exe, sizeof exe);
    if (n > 0 && n < (int)sizeof exe) cmdline_folders(exe, &config);
    return cmdline_read(argc, argv, &config);
}

// Play time, the account and saves that were not finished are written to the profile: a second game must not take the first
// one's half-written save for a leftover. 0: it could not be locked, for another reason than that.
static int lock_profile(void) {
    int busy;
    if (plat_profile_lock(config.profile, &busy)) return 1;
    if (busy) rt_fatal("profile is already in use by another TotK process: %s", config.profile);
    return 0;
}

int main(int argc, char **argv) {
    mem_init();                                 // before anything else can land in the game's memory; reads totk.ini
    // First of all which build it is: players send logs without saying
    rt_log("version: SLOPPY ADDITIONS fork %s, game %d.%d.%d", rt_port_version, rt_game_version / 100, rt_game_version / 10 % 10, rt_game_version % 10);
    // After a restart from the menu the old process may still have the log, the game's files and the saves
    if (plat_restart_wait(30000) < 0) rt_log("restart: the previous process still runs after 30 s; starting anyway");
    setvbuf(stdout, NULL, _IONBF, 0), setvbuf(stderr, NULL, _IONBF, 0);
    crash_reports_on();
    log_trace_choose(cfg_get("TOTK_TRACE"));
    prof_start();
    processor_settings();
    const Mode *mode = configure(argc, argv);
    if (!mode) return 2;
    int play = mode->kind == MODE_PLAY, locked = 1;
#ifdef _WIN32
    if (mode->kind != MODE_PROBE) plugins_reserve_rtld();       // may start the program again, so before the window, the log and the play time
#endif
    if (play) {
        const char *early;
        size_t n = log_early(&early);
        lw_start(early, n);
    }
    if (mode->kind != MODE_PROBE) locked = lock_profile();
    if (play) log_file_open();
    else log_file_none();
    if (!locked) rt_log("warning: cannot lock profile %s; continuing without concurrent startup protection", config.profile);
    if (mode->run) return mode->run();
    if (config.plugin_init) {
        rt_boot_plugin_init();
        return 0;
    }
    config.boot = !play || config.seconds > 0;  // --seconds is a test, too, and says how far it got
    if (play) discord_init(), playtime_init();
    rt_boot();
    return 0;
}
