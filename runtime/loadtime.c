// In-game loading screens timed: save loads, fast travel, shrine and Depths entries, respawns. A load is the game's
// loading fade (LoadingFade_00, the screen quickload.c also reads) from the frame it opens to the moment the HUD
// (PlayerStatus_00) is back with the fade closed, once the HUD has stayed BACK_MS (as quickload.c reads the end of a
// load); if an event hides the HUD, the load ends at fade close. Each load logs
// one line with its time, the frames presented, the RomFS files opened and bytes read and the host zstd work in it,
// and adds a line to <profile>/loading-screens.txt, so two builds or settings can be compared on the same scripted
// loads (tools/run_game.py with TOTK_MAP_TRAVEL_TEST, map_travel.c travel_test).
#include <stdatomic.h>
#include <stdio.h>
#include <time.h>

#include "host.h"
#include "input.h"
#include "loadtime.h"
#include "platform/platform.h"

#define POLL_MS 50          // the screens are looked at this often: a load's ends are this exact
#define BACK_MS 500         // the HUD back this long ends the load (quickload.c BACK_MS)
#define NO_HUD_MS 10000     // the fade closed and no HUD this long: the load ended at the fade's close (an event)
#define MAX_LOAD_MS 600000  // a fade open this long is not a load: no line

static atomic_int fade_open;

int loadtime_active(void) {
    return atomic_load_explicit(&fade_open, memory_order_relaxed);
}

typedef struct {
    uint64_t files, bytes, zcalls, zout, zns, frames;
} Counters;

static struct {
    int state;                         // 0 idle, 1 the fade is open, 2 the fade closed, the HUD awaited
    uint64_t begun, closed, back, next_poll;
    Counters start, at_close, at_back;
    uint64_t frames;
    unsigned n;                        // loads so far
} T;

// Confirmation can take up to ten seconds. Sample on the candidate end frame so
// gameplay during confirmation does not count toward the load.
static Counters sample(void) {
    Counters c;
    romfs_read_totals(&c.files, &c.bytes);
    ov_zstd_totals(&c.zcalls, &c.zout, &c.zns);
    c.frames = T.frames;
    return c;
}

static void finish(uint64_t end, Counters c) {
    double s = (double)(end - T.begun) / 1000.0;
    uint64_t files = c.files - T.start.files, bytes = c.bytes - T.start.bytes;
    uint64_t zcalls = c.zcalls - T.start.zcalls, zout = c.zout - T.start.zout, zns = c.zns - T.start.zns;
    T.n++;
    rt_log("load %u: %.2f s, %llu frames; RomFS %.1f MiB in %llu files; zstd %.2f s for %.1f MiB in %llu calls "
           "(%.1f s after the guest started)",
           T.n, s, (unsigned long long)c.frames, bytes / 1048576.0, (unsigned long long)files, zns / 1e9,
           zout / 1048576.0, (unsigned long long)zcalls, (double)(kern_now_ns() - rt_guest_start_ns) / 1e9);
    const char *prof = rt_config()->profile;
    char path[PLAT_PATH_MAX];
    if (!prof || snprintf(path, sizeof path, "%s/loading-screens.txt", prof) >= (int)sizeof path) return;
    char line[512], when[32];
    struct tm tm;
    plat_local_time(&tm);
    snprintf(when, sizeof when, "%04d-%02d-%02d %02d:%02d:%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour,
             tm.tm_min, tm.tm_sec);
    int n = snprintf(line, sizeof line, "%s  %s  load %u  %.2f s  %llu frames  romfs %.1f MiB %llu files  zstd %.2f s "
                     "%.1f MiB %llu calls\n", when, rt_port_version, T.n, s, (unsigned long long)c.frames,
                     bytes / 1048576.0, (unsigned long long)files, zns / 1e9, zout / 1048576.0,
                     (unsigned long long)zcalls);
    if (n <= 0 || n >= (int)sizeof line) return;
    // Keep the work on the presenting thread bounded to one line, even after thousands of loads.
    PlatFile *file = plat_fs_open(path, 1, NULL);
    if (!file) {
        file = plat_fs_create(path, NULL);
        if (!file) return;
        plat_file_pwrite(file, line, (uint32_t)n, 0);
    } else {
        PlatFileId id;
        if (plat_file_id(file, &id)) {
            if (id.size > (1u << 20)) {
                plat_file_close(file);
                plat_file_write(path, line, (size_t)n);
                return;
            }
            plat_file_pwrite(file, line, (uint32_t)n, id.size);
        }
    }
    plat_file_close(file);
}

void loadtime_frame(void) {
    if (T.state) T.frames++;
    uint64_t now = plat_now_ms();
    if (now < T.next_poll) return;
    T.next_poll = now + POLL_MS;
    int fade = menu_ui_open("LoadingFade_00");
    atomic_store_explicit(&fade_open, fade, memory_order_relaxed);
    if (!T.state) {
        if (!fade) return;
        T.state = 1, T.begun = now, T.frames = 0;
        T.start = sample();
        return;
    }
    if (fade) {   // (again) open: a load can close and reopen its fade
        T.state = 1, T.back = 0;
        if (now - T.begun > MAX_LOAD_MS) T.state = 0;
        return;
    }
    if (T.state == 1) T.state = 2, T.closed = now, T.back = 0, T.at_close = sample();
    if (menu_ui_open("PlayerStatus_00")) {
        if (!T.back) T.back = now, T.at_back = sample();
        if (now - T.back >= BACK_MS) finish(T.back, T.at_back), T.state = 0;
    } else {
        T.back = 0;
        if (now - T.closed >= NO_HUD_MS) finish(T.closed, T.at_close), T.state = 0;
    }
}
