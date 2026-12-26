// The frame limit. The player sets a number of frames per second, or "display" for as many as the monitor shows; the window, loading
// screens, menus, slow motion and generated frames can each lower it. nvn_window.c holds the frames to it.
//
// The game has a rule of its own: it measures its work and asks for a frame every one, two or three 60ths of a second, but never less
// than two. The patch set fps60 makes that one, so it is on for every limit but 30. With the real-time step nothing else is needed for
// more than 60: the game's steps then follow the time that passes (frame_step.c). Without it the limit cannot be above 60.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "fps_scene.h"
#include "garments.h"
#include "gfx.h"
#include "host.h"
#include "input.h"   // freecam_state
#include "inv_cam.h"
#include "loadtime.h"

enum { DISPLAY = 0, NOT_KNOWN = -1, USUAL = 60 };
static int limit = NOT_KNOWN;   // from the settings: frames per second, or DISPLAY

// ---------------------------------------------------------------- the setting

static int limit_setting(void) {
    const char *is = cfg_get("TOTK_FPS_LIMIT");
    if (!is || !*is) {   // the older setting could only turn 60 off
        const char *old = cfg_get("TOTK_FPS60");
        return old && !strcmp(old, "0") ? FRAME_LIMIT_LOW : USUAL;
    }
    if (!strcmp(is, "display")) return DISPLAY;
    char *end;
    long n = strtol(is, &end, 10);
    if (*end || n < FRAME_LIMIT_LOW) {
        rt_log("frame rate: TOTK_FPS_LIMIT=%s is not %d..%d or display; %d", is, FRAME_LIMIT_LOW, FRAME_LIMIT_HIGH, USUAL);
        return USUAL;
    }
    if (n <= FRAME_LIMIT_HIGH) return (int)n;
    rt_log("frame rate: TOTK_FPS_LIMIT=%s is above %d, where the game's physics runs out of memory; %d", is, FRAME_LIMIT_HIGH, FRAME_LIMIT_HIGH);
    return FRAME_LIMIT_HIGH;
}

static void log_limit(int now) {
    double monitor = gfx_window_refresh_hz();
    if (now != DISPLAY && now <= USUAL) rt_log("frame rate: limit %d fps", now);
    else if (!frame_step_realtime()) rt_log("frame rate: limits above %d need the real-time step (TOTK_REALTIME=1); %d fps", USUAL, USUAL);
    else if (now != DISPLAY) rt_log("frame rate: limit %d fps", now);
    else if (monitor > 0) rt_log("frame rate: limit at the monitor's refresh rate (%.3f Hz now)", monitor);
    else rt_log("frame rate: limit at the monitor's refresh rate (%d until the window measures it)", USUAL);
}

void frame_limit_look(void) {
    static struct { int looked; unsigned version; } settings;
    unsigned version = cfg_version();
    if (settings.looked && settings.version == version) return;
    settings.looked = 1, settings.version = version;
    // Other settings that change something in the game between two frames
    if (rt_game_version == 143) garment_toggle(cfg_bool("TOTK_GARMENT_MOTION"));
    garment_loose_set((float)atof(cfg_value("TOTK_CLOTH_LOOSE")));
    inv_cam_live();

    int now = limit_setting();
    if (now == limit) return;
    __atomic_store_n(&limit, now, __ATOMIC_RELAXED);
    int fps60 = rt_patch_set("fps60");
    if (fps60 >= 0) rt_patch_switch(fps60, now != FRAME_LIMIT_LOW);
    log_limit(now);
}

// ---------------------------------------------------------------- the monitor

// A monitor that follows the frame rate stops doing so at its highest rate, where frames begin to queue. TOTK_REFRESH_CAP keeps the
// limit below that: at a number, or with "auto" a little lower. It cannot switch such a mode on; that is up to the driver.
static double below_refresh(double refresh) {
    enum { LITTLE = 3 };
    const char *is = cfg_get("TOTK_REFRESH_CAP");
    if (!is || !*is || !strcmp(is, "off")) return refresh;
    char *end;
    double cap = strtod(is, &end);
    if (*end || !(cap > 0)) cap = refresh;   // auto
    if (cap < FRAME_LIMIT_LOW) cap = FRAME_LIMIT_LOW;
    if (cap >= refresh) cap = fmax(refresh - LITTLE, FRAME_LIMIT_LOW);
    static int told;
    if (!__atomic_exchange_n(&told, 1, __ATOMIC_RELAXED))
        rt_log("frame rate: refresh_cap %s: a display limit is %.3f Hz instead of the monitor's %.3f Hz", is, cap, refresh);
    return cap;
}

// Monitors are seldom exact: one of "60" may show 59.94, one of "90" 89.887. A limit of 60 or 45 would then make one frame too many
// now and then, which is dropped or makes the others wait. So a limit that means a whole part of the monitor's rate becomes that
// part. The next whole number is a different limit, though: 239 on a monitor with 240 stays 239. Seen in dkb-pc-recomp 1f213ae.
static double part_of_refresh(int hz) {
    double refresh = gfx_window_refresh_hz();
    if (refresh <= 0) return hz;
    double pictures = round(refresh / hz), part = refresh / fmax(pictures, 1);
    if (pictures < 1 || lround(part) != hz || fabs(part - hz) >= hz * 0.005) return hz;
    static uint32_t told_mhz;
    uint32_t mhz = (uint32_t)lround(part * 1000);
    if (__atomic_exchange_n(&told_mhz, mhz, __ATOMIC_RELAXED) != mhz && part != hz)
        rt_log("frame rate: limit %d fps paced at %.3f Hz, the %.3f Hz monitor's rate / %.0f", hz, part, refresh, pictures);
    return part;
}

// ---------------------------------------------------------------- what lowers it

static double loading_limit(double hz) {   // TOTK_LOADING_FPS: less to draw while a loading screen is there
    const char *is = loadtime_active() ? cfg_get("TOTK_LOADING_FPS") : NULL;
    if (!is) return hz;
    char *end;
    long cap = strtol(is, &end, 10);
    return !*end && cap >= FRAME_LIMIT_LOW && cap < hz ? (double)cap : hz;
}

double frame_speed(void) {
    static struct { int looked; unsigned version; double speed; int always; } is;
    unsigned version = cfg_version();
    if (!is.looked || is.version != version) {
        double percent = round(cfg_double("TOTK_FREECAM_TIME_SCALE"));
        is.speed = fmin(fmax(percent, 15), 200) / 100;
        is.always = !strcmp(cfg_value("TOTK_FREECAM_TIME_SCOPE"), "always");
        is.looked = 1, is.version = version;
    }
    return is.always || freecam_state() != FREECAM_OFF ? is.speed : 1;
}

// What the player sees at most, before slow motion. exact: the monitor's true rate for a number that stands for it
static double pictures_per_second(int exact) {
    int is = __atomic_load_n(&limit, __ATOMIC_RELAXED);
    double hz = is != DISPLAY ? (exact ? part_of_refresh(is) : is) : gfx_window_refresh_hz();
    if (hz < FRAME_LIMIT_LOW * 0.995) hz = USUAL;   // no window yet, so no rate
    else if (is == DISPLAY) hz = below_refresh(hz);
    return fps_scene_limit(loading_limit(fmin(hz, FRAME_LIMIT_HIGH)));
}

uint64_t frame_step_cap_ns(void) {
    frame_limit_look();
    double hz = pictures_per_second(1);
    // In slow motion a frame's step is only a part of its time, and may not get shorter than the game can take
    double speed = frame_speed();
    if (speed < 1) hz = fmin(hz, fmax(FRAME_LIMIT_HIGH * speed, FRAME_LIMIT_LOW));
    // With frame generation every second picture is not the game's (vk_presenter.c). In menus and fades it makes none, and the
    // game draws all of them.
    if (gfx_frame_gen_live()) hz = hz / 2 < FRAME_LIMIT_LOW * 0.995 ? FRAME_LIMIT_LOW : hz / 2;
    return (uint64_t)llround(1e9 / hz);
}

double frame_step_limit_hz(void) {
    if (__atomic_load_n(&limit, __ATOMIC_RELAXED) == NOT_KNOWN) return 0;
    double hz = pictures_per_second(0);
    return frame_step_realtime() ? hz : fmin(hz, USUAL);
}

// To save power, and to leave the processor and the graphics card to other programs. Below 15 per second the game gets slower as
// well, as its steps are at most 1/15 s (frame_step.c).
uint64_t frame_bg_period_ns(void) {
    enum { LEAST = 5, MOST = 60, LOOKED = 1 << 8 };
    static uint64_t known;   // the version of the settings, LOOKED and the frames per second, all at once
    uint64_t is = __atomic_load_n(&known, __ATOMIC_RELAXED);
    unsigned version = cfg_version();
    if (!(is & LOOKED) || is >> 32 != version) {
        int hz = cfg_int("TOTK_BG_FPS");
        if (hz > 0) hz = hz < LEAST ? LEAST : hz > MOST ? MOST : hz;
        is = (uint64_t)version << 32 | LOOKED | (uint32_t)(hz > 0 ? hz : 0);
        __atomic_store_n(&known, is, __ATOMIC_RELAXED);
    }
    uint32_t hz = is & (LOOKED - 1);
    return hz && !gfx_window_focused() ? 1000000000 / hz : 0;
}
