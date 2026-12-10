// UltraCam-style Free Camera for TotK 1.2.1 and 1.4.3 (Milestone 2).
// Features (without unsafe 0x world freeze — Havok stays >= 1/240 s in frame_rate.c):
//   - 6-DoF flight + Roll / Dutch angle (Q/E, D-pad L/R, or Camera tab slider) via Rodrigues rotation of +Y
//   - Live vertical FOV zoom (cam+0x13c, Mouse Wheel, D-pad U/D, or Camera tab slider, saved & restored on exit)
//   - Exponential smoothing / inertia, configurable move/turn speed multipliers, invert Y
//   - Orbit mode around live Player actor (frame_step_player_pos) or anchor with distance/pan controls
//   - Keyframe Catmull-Rom spline recorder & player (up to 64 keys, ease-in/out, loop, freecam-paths/*.path)
//   - Hide HUD (Off / In Free Camera / Always; F1 settings menu stays visible)
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#endif

#include "cfg.h"
#include "host.h"
#include "input.h"
#include "platform/platform.h"

#if __has_include("patches.h")
#include "patches.h"
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define SPEED_START 8.0      // metres a second at full deflection
#define SPEED_MIN 0.25       // 8 m/s halved five times
#define SPEED_MAX 512.0      // 8 m/s doubled six times
#define TURN_DEG_S 110.0     // right stick turn rate at full deflection
#define ROLL_DEG_S 65.0      // Q/E and D-pad L/R roll rate
#define FOV_DEG_S 38.0       // D-pad U/D FOV zoom rate
#define FOV_MIN_DEG 15.0
#define FOV_MAX_DEG 120.0
#define PITCH_MAX_DEG 85.0
#define TARGET_M 10.0
#define MATCH_M 2.0
#define LOST_NS 500000000ull
#define STEP_MAX_S 0.1
#define MAX_DRIVEN 8
#define MAX_PATH_KEYS 64

static PlatMutex pad_lock = PLAT_MUTEX_INIT;
static FreecamPad pad_now;
static int speed_clicks;
static int wheel_notches;
static double mouse_deg[2];
static unsigned generation;   // modulo 3: FREECAM_OFF, FREECAM_MOVE, FREECAM_LOCK
// Manual HUD hide, flipped by TOTK_HUD_TOGGLE_KEY / TOTK_HUD_TOGGLE_PAD (input.c); separate from the freecam's own
// hide (freecam_hide_hud) and the auto-follow below, so a screenshot hotkey works with the free camera off too.
static volatile int hud_hidden;

// Live config snapshot
typedef struct {
    double smooth;        // 0..0.95
    double move_mul;      // 0.1..5.0
    double turn_mul;      // 0.1..3.0
    int invert_y;
    int orbit;
    double cfg_roll_deg;  // -180..180
    double cfg_fov_deg;   // 0 = game default, else 15..120
    int hide_hud;         // 0=off, 1=freecam, 2=always
    int hide_hud_auto;    // 1 (default): the HUD follows the free camera, hidden while it is on
    double path_dur;      // 2..120 s
    int path_loop;
    int path_ease;
    int fp;               // TOTK_FIRST_PERSON
    double fp_height;     // metres above the game camera's target (Link's pivot)
    double fp_forward;    // metres ahead of it, along the view's heading
} FcCfg;

static struct {
    unsigned seen;
    int cur;
    FcCfg snap[2];
    PlatMutex lock;
} C = {.seen = ~0u, .lock = PLAT_MUTEX_INIT};

static double clampd(double v, double lo, double hi) { return v < lo ? lo : v > hi ? hi : v; }

static FcCfg read_fc_cfg(void) {
    unsigned v = cfg_version();
    if (__atomic_load_n(&C.seen, __ATOMIC_ACQUIRE) != v) {
        plat_mutex_lock(&C.lock);
        if (C.seen != v) {
            FcCfg *s = &C.snap[!C.cur];
            s->smooth = clampd(cfg_double("TOTK_FREECAM_SMOOTH"), 0.0, 95.0) / 100.0;
            s->move_mul = clampd(cfg_double("TOTK_FREECAM_MOVE_SPEED"), 10.0, 500.0) / 100.0;
            s->turn_mul = clampd(cfg_double("TOTK_FREECAM_TURN_SPEED"), 10.0, 300.0) / 100.0;
            s->invert_y = cfg_bool("TOTK_FREECAM_INVERT_Y");
            s->orbit = cfg_bool("TOTK_FREECAM_ORBIT");
            s->cfg_roll_deg = clampd(cfg_double("TOTK_FREECAM_ROLL"), -180.0, 180.0);
            double fv = cfg_double("TOTK_FREECAM_FOV");
            s->cfg_fov_deg = fv <= 0.5 ? 0.0 : clampd(fv, FOV_MIN_DEG, FOV_MAX_DEG);
            const char *hh = cfg_value("TOTK_FREECAM_HIDE_HUD");
            s->hide_hud = !strcmp(hh, "always") ? 2 : !strcmp(hh, "freecam") ? 1 : 0;
            s->hide_hud_auto = cfg_bool("TOTK_HUD_TOGGLE_AUTO");
            s->path_dur = clampd(cfg_double("TOTK_FREECAM_PATH_DURATION"), 2.0, 120.0);
            s->path_loop = cfg_bool("TOTK_FREECAM_PATH_LOOP");
            s->path_ease = cfg_bool("TOTK_FREECAM_PATH_EASE");
            s->fp = cfg_bool("TOTK_FIRST_PERSON");
            s->fp_height = clampd(cfg_double("TOTK_FIRST_PERSON_HEIGHT"), -100.0, 100.0) / 100.0;
            s->fp_forward = clampd(cfg_double("TOTK_FIRST_PERSON_FORWARD"), -100.0, 100.0) / 100.0;
            __atomic_store_n(&C.cur, !C.cur, __ATOMIC_RELEASE);
            __atomic_store_n(&C.seen, v, __ATOMIC_RELEASE);
        }
        plat_mutex_unlock(&C.lock);
    }
    return C.snap[__atomic_load_n(&C.cur, __ATOMIC_ACQUIRE)];
}

int freecam_state(void) { return (int)(__atomic_load_n(&generation, __ATOMIC_ACQUIRE) % 3); }

// 1 when the game HUD should be suppressed: the always mode, the manual toggle's own state (the HUD toggle key and
// combo), or the freecam mode with the free camera on. The auto-follow default (hud_toggle_auto = 1) acts as
// freecam mode for the freecam's own hide only while it is left at off, so an explicit freecam_hide_hud setting
// keeps meaning exactly what it said.
int freecam_hide_hud_active(void) {
    FcCfg s = read_fc_cfg();
    if (s.hide_hud == 2) return 1;
    if (__atomic_load_n(&hud_hidden, __ATOMIC_ACQUIRE)) return 1;
    if (s.hide_hud == 0 && !s.hide_hud_auto) return 0;
    return freecam_state() != FREECAM_OFF;
}

// The manual HUD hide flip (TOTK_HUD_TOGGLE_KEY / TOTK_HUD_TOGGLE_PAD). Independent of the free camera: it hides the
// HUD for a clean screenshot with the free camera off and shows it again on the next press.
void freecam_hud_toggle(void) {
    int now = !__atomic_load_n(&hud_hidden, __ATOMIC_ACQUIRE);
    __atomic_store_n(&hud_hidden, now, __ATOMIC_RELEASE);
    rt_log("hud: %s", now ? "hidden" : "shown");
}

int freecam_hud_hidden(void) { return __atomic_load_n(&hud_hidden, __ATOMIC_ACQUIRE); }

void freecam_pad(const FreecamPad *p) {
    plat_mutex_lock(&pad_lock);
    pad_now = *p;
    plat_mutex_unlock(&pad_lock);
}

void freecam_mouse(double right_deg, double down_deg) {
    plat_mutex_lock(&pad_lock);
    mouse_deg[0] += right_deg;
    mouse_deg[1] += down_deg;
    plat_mutex_unlock(&pad_lock);
}

void freecam_wheel(int notches) { __atomic_add_fetch(&wheel_notches, notches, __ATOMIC_RELAXED); }
void freecam_speed_click(int faster) { __atomic_add_fetch(&speed_clicks, faster ? 1 : -1, __ATOMIC_RELAXED); }

// ---- Keyframe Spline Path State (shared between Camera tab UI and game thread)

typedef struct {
    double pos[3];
    double yaw, pitch, roll; // radians
    double fov_deg;          // 0 = game default, else 15..120
} FcKey;

static struct {
    PlatMutex lock;
    FcKey keys[MAX_PATH_KEYS];
    int count;
    int playing;
    double elapsed;
    int reset_pose_req;
    int reset_roll_req;
    FreecamTelemetry telem;
} P = {.lock = PLAT_MUTEX_INIT};

static double wrap_delta(double target, double current) {
    return remainder(target - current, 2.0 * M_PI);
}

static double catmull(double p0, double p1, double p2, double p3, double t) {
    double t2 = t * t, t3 = t2 * t;
    return 0.5 * ((2.0 * p1) + (-p0 + p2) * t +
                  (2.0 * p0 - 5.0 * p1 + 4.0 * p2 - p3) * t2 +
                  (-p0 + 3.0 * p1 - 3.0 * p2 + p3) * t3);
}

static void eval_spline(double u, double pos[3], double *yaw, double *pitch, double *roll, double *fov_deg) {
    int n = P.count;
    if (n <= 0) return;
    if (n == 1) {
        memcpy(pos, P.keys[0].pos, 3 * sizeof(double));
        *yaw = P.keys[0].yaw, *pitch = P.keys[0].pitch, *roll = P.keys[0].roll, *fov_deg = P.keys[0].fov_deg;
        return;
    }
    u = clampd(u, 0.0, 1.0);
    double segf = u * (double)(n - 1);
    int i1 = (int)floor(segf);
    if (i1 >= n - 1) i1 = n - 2;
    double t = segf - (double)i1;
    int i0 = i1 > 0 ? i1 - 1 : 0;
    int i2 = i1 + 1;
    int i3 = i2 + 1 < n ? i2 + 1 : n - 1;

    const FcKey *k0 = &P.keys[i0], *k1 = &P.keys[i1], *k2 = &P.keys[i2], *k3 = &P.keys[i3];
    for (int k = 0; k < 3; k++) pos[k] = catmull(k0->pos[k], k1->pos[k], k2->pos[k], k3->pos[k], t);

    // Unwrap consecutive yaws & rolls so spline never spins 360 degrees across +/-pi
    double y1 = k1->yaw;
    double y0 = y1 + wrap_delta(k0->yaw, y1);
    double y2 = y1 + wrap_delta(k2->yaw, y1);
    double y3 = y2 + wrap_delta(k3->yaw, y2);
    *yaw = remainder(catmull(y0, y1, y2, y3, t), 2.0 * M_PI);

    double r1 = k1->roll;
    double r0 = r1 + wrap_delta(k0->roll, r1);
    double r2 = r1 + wrap_delta(k2->roll, r1);
    double r3 = r2 + wrap_delta(k3->roll, r2);
    *roll = remainder(catmull(r0, r1, r2, r3, t), 2.0 * M_PI);

    *pitch = clampd(catmull(k0->pitch, k1->pitch, k2->pitch, k3->pitch, t),
                    -PITCH_MAX_DEG * M_PI / 180.0, PITCH_MAX_DEG * M_PI / 180.0);

    // FOV: if all keys are 0 (game default), keep 0; otherwise substitute 50 deg for any 0 key
    if (k1->fov_deg <= 0.5 && k2->fov_deg <= 0.5) {
        *fov_deg = 0.0;
    } else {
        double f0 = k0->fov_deg > 0.5 ? k0->fov_deg : 50.0;
        double f1 = k1->fov_deg > 0.5 ? k1->fov_deg : 50.0;
        double f2 = k2->fov_deg > 0.5 ? k2->fov_deg : 50.0;
        double f3 = k3->fov_deg > 0.5 ? k3->fov_deg : 50.0;
        *fov_deg = clampd(catmull(f0, f1, f2, f3, t), FOV_MIN_DEG, FOV_MAX_DEG);
    }
}

static void ensure_paths_dir(void) {
#ifdef _WIN32
    CreateDirectoryA("freecam-paths", NULL);
#else
    mkdir("freecam-paths", 0755);
#endif
}

int freecam_path_add_key(void) {
    plat_mutex_lock(&P.lock);
    int ok = 0;
    if (P.count < MAX_PATH_KEYS && P.telem.started) {
        FcKey *k = &P.keys[P.count++];
        memcpy(k->pos, P.telem.pos, sizeof k->pos);
        k->yaw = P.telem.yaw_deg * M_PI / 180.0;
        k->pitch = P.telem.pitch_deg * M_PI / 180.0;
        k->roll = P.telem.roll_deg * M_PI / 180.0;
        k->fov_deg = P.telem.fov_deg;
        ok = P.count;
        rt_log("freecam: added spline keyframe #%d at (%.1f %.1f %.1f) yaw=%.1f pitch=%.1f roll=%.1f fov=%.1f",
               P.count, k->pos[0], k->pos[1], k->pos[2], P.telem.yaw_deg, P.telem.pitch_deg, P.telem.roll_deg, k->fov_deg);
    }
    plat_mutex_unlock(&P.lock);
    return ok;
}

int freecam_path_del_last(void) {
    plat_mutex_lock(&P.lock);
    if (P.count > 0) P.count--;
    if (P.count < 2) P.playing = 0;
    int n = P.count;
    plat_mutex_unlock(&P.lock);
    return n;
}

void freecam_path_clear(void) {
    plat_mutex_lock(&P.lock);
    P.count = 0;
    P.playing = 0;
    P.elapsed = 0.0;
    plat_mutex_unlock(&P.lock);
}

int freecam_path_count(void) {
    plat_mutex_lock(&P.lock);
    int n = P.count;
    plat_mutex_unlock(&P.lock);
    return n;
}

void freecam_path_play(int on) {
    plat_mutex_lock(&P.lock);
    if (on && P.count >= 2) {
        P.playing = 1;
        P.elapsed = 0.0;
        if (freecam_state() == FREECAM_OFF) freecam_set_state(FREECAM_MOVE);
        rt_log("freecam: spline playback started (%d keyframes)", P.count);
    } else {
        P.playing = 0;
    }
    plat_mutex_unlock(&P.lock);
}

int freecam_path_playing(void) {
    plat_mutex_lock(&P.lock);
    int p = P.playing;
    plat_mutex_unlock(&P.lock);
    return p;
}

int freecam_path_save(const char *name) {
    if (!name || !*name) return 0;
    ensure_paths_dir();
    char path[256];
    snprintf(path, sizeof path, "freecam-paths/%s", name);
    plat_mutex_lock(&P.lock);
    if (P.count <= 0) { plat_mutex_unlock(&P.lock); return 0; }
    FILE *f = fopen(path, "w");
    if (!f) { plat_mutex_unlock(&P.lock); return 0; }
    fprintf(f, "# TotK Recomp FreeCam Spline Path (pos_x pos_y pos_z yaw_deg pitch_deg roll_deg fov_deg)\n");
    for (int i = 0; i < P.count; i++) {
        const FcKey *k = &P.keys[i];
        fprintf(f, "%.6f %.6f %.6f %.4f %.4f %.4f %.3f\n",
                k->pos[0], k->pos[1], k->pos[2],
                k->yaw * 180.0 / M_PI, k->pitch * 180.0 / M_PI, k->roll * 180.0 / M_PI, k->fov_deg);
    }
    int saved = P.count;
    fclose(f);
    plat_mutex_unlock(&P.lock);
    rt_log("freecam: saved %d keyframes to %s", saved, path);
    return saved;
}

int freecam_path_load(const char *name) {
    if (!name || !*name) return 0;
    char path[256];
    snprintf(path, sizeof path, "freecam-paths/%s", name);
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    FcKey tmp[MAX_PATH_KEYS];
    int n = 0;
    char line[256];
    while (fgets(line, sizeof line, f) && n < MAX_PATH_KEYS) {
        if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') continue;
        double x, y, z, yd, pd, rd, fv = 0.0;
        int got = sscanf(line, "%lf %lf %lf %lf %lf %lf %lf", &x, &y, &z, &yd, &pd, &rd, &fv);
        if (got >= 6) {
            tmp[n].pos[0] = x, tmp[n].pos[1] = y, tmp[n].pos[2] = z;
            tmp[n].yaw = yd * M_PI / 180.0;
            tmp[n].pitch = clampd(pd, -PITCH_MAX_DEG, PITCH_MAX_DEG) * M_PI / 180.0;
            tmp[n].roll = rd * M_PI / 180.0;
            tmp[n].fov_deg = fv <= 0.5 ? 0.0 : clampd(fv, FOV_MIN_DEG, FOV_MAX_DEG);
            n++;
        }
    }
    fclose(f);
    if (n > 0) {
        plat_mutex_lock(&P.lock);
        memcpy(P.keys, tmp, (size_t)n * sizeof(FcKey));
        P.count = n;
        P.playing = 0;
        P.elapsed = 0.0;
        plat_mutex_unlock(&P.lock);
        rt_log("freecam: loaded %d keyframes from %s", n, path);
    }
    return n;
}

int freecam_path_list(char (*names)[64], int cap) {
    if (!names || cap <= 0) return 0;
    int n = 0;
#ifdef _WIN32
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA("freecam-paths\\*.path", &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && n < cap)
                snprintf(names[n++], 64, "%s", fd.cFileName);
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
#else
    DIR *d = opendir("freecam-paths");
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) && n < cap) {
            size_t len = strlen(de->d_name);
            if (len > 5 && !strcmp(de->d_name + len - 5, ".path"))
                snprintf(names[n++], 64, "%s", de->d_name);
        }
        closedir(d);
    }
#endif
    return n;
}

void freecam_reset_pose(void) {
    plat_mutex_lock(&P.lock);
    P.reset_pose_req = 1;
    P.playing = 0;
    plat_mutex_unlock(&P.lock);
}

void freecam_reset_roll(void) {
    plat_mutex_lock(&P.lock);
    P.reset_roll_req = 1;
    plat_mutex_unlock(&P.lock);
}

void freecam_get_telemetry(FreecamTelemetry *out) {
    if (!out) return;
    plat_mutex_lock(&P.lock);
    *out = P.telem;
    out->state = freecam_state();
    out->path_keys = P.count;
    out->path_playing = P.playing;
    plat_mutex_unlock(&P.lock);
}

#ifdef RT_PATCH_PAGE
#define HOST_FREECAM (RT_PATCH_PAGE + 0xf50)

enum {
    OFF_LINK = 0x18, OFF_EYE = 0xe8, OFF_TARGET = 0x110, OFF_UP = 0x128,
    OFF_FOV = 0x13c,   // vertical view angle (radians, float) — identical on 1.2.1 & 1.4.3
    OFF_EYE_OVERRIDE = 0x180, OFF_TARGET_OVERRIDE = 0x198, OFF_UP_OFFSET = 0x200,
    SPAN = OFF_UP_OFFSET + 12 - OFF_EYE,
};

int freecam_available(void) {
    return (rt_game_version == 121 || rt_game_version == 143) && rt_patch_enabled(rt_patch_set("freecam"));
}

void freecam_cycle(void) {
    unsigned gen = __atomic_add_fetch(&generation, 1, __ATOMIC_ACQ_REL);
    static const char *const names[] = {"off", "move", "lock"};
    if (gen % 3 == FREECAM_OFF) freecam_path_play(0);
    rt_log("freecam: %s", names[gen % 3]);
}

void freecam_set_state(int target) {
    if (!freecam_available()) return;
    target = target < 0 ? 0 : target > 2 ? 2 : target;
    unsigned cur = __atomic_load_n(&generation, __ATOMIC_ACQUIRE);
    while ((int)(cur % 3) != target) {
        unsigned next = cur + 1;
        if (__atomic_compare_exchange_n(&generation, &cur, next, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) cur = next;
    }
    if (target == FREECAM_OFF) freecam_path_play(0);
    static const char *const names[] = {"off", "move", "lock"};
    rt_log("freecam: %s", names[target]);
}

// Game thread state
static struct {
    unsigned flight;
    int started;
    // Smoothed pose actually driven to camera
    double pos[3], yaw, pitch, roll, fov_deg;
    // Target pose updated by input (converged smoothly toward pos/yaw/pitch/roll/fov_deg)
    double t_pos[3], t_yaw, t_pitch, t_roll, t_fov_deg;
    double speed;
    // Orbit state
    int orbit_active;
    double orbit_dist;
    double orbit_pan[3];
    // Last-seen config values so UI slider edits take effect live without fighting Q/E or wheel
    double seen_cfg_roll, seen_cfg_fov;
    int seen_cfg_init;
    // Game camera baseline
    double game_fov_deg;
    uint64_t last_step, anchor_seen;
    int anchored;
    double anchor[3];
    int n;
    struct { uint64_t cam, seen; float up_offset[3]; float saved_fov; int has_fov; } driven[MAX_DRIVEN];
} fc;

static void read3(uint64_t at, double v[3]) { memcpy(v, (const void *)(uintptr_t)at, 3 * sizeof(double)); }
static void write3(uint64_t at, const double v[3]) { memcpy((void *)(uintptr_t)at, v, 3 * sizeof(double)); }

static int at_default(const double eye[3], const double target[3]) {
    return eye[0] == 0 && eye[1] == 0 && eye[2] == 10 && target[0] == 0 && target[1] == 0 && target[2] == 0;
}

static void dir_from(double yaw, double pitch, double d[3]) {
    d[0] = sin(yaw) * cos(pitch);
    d[1] = sin(pitch);
    d[2] = cos(yaw) * cos(pitch);
}

static int driven_index(uint64_t cam) {
    for (int i = 0; i < fc.n; i++)
        if (fc.driven[i].cam == cam) return i;
    return -1;
}

static void drop(int i) { fc.driven[i] = fc.driven[--fc.n]; }

static void start(const double eye[3], const double target[3], float fov_rad, uint64_t now) {
    double d[3] = {target[0] - eye[0], target[1] - eye[1], target[2] - eye[2]};
    double len = sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    FcCfg cfg = read_fc_cfg();
    memcpy(fc.pos, eye, sizeof fc.pos);
    memcpy(fc.t_pos, eye, sizeof fc.t_pos);
    fc.yaw = fc.t_yaw = len > 1e-6 ? atan2(d[0], d[2]) : 0.0;
    fc.pitch = fc.t_pitch = len > 1e-6 ? asin(fmax(-1.0, fmin(1.0, d[1] / len))) : 0.0;
    fc.roll = fc.t_roll = cfg.cfg_roll_deg * M_PI / 180.0;
    fc.game_fov_deg = (fov_rad > 0.1f && fov_rad < 2.8f) ? (double)fov_rad * 180.0 / M_PI : 50.0;
    fc.fov_deg = fc.t_fov_deg = cfg.cfg_fov_deg;
    fc.seen_cfg_roll = cfg.cfg_roll_deg;
    fc.seen_cfg_fov = cfg.cfg_fov_deg;
    fc.seen_cfg_init = 1;
    fc.orbit_active = 0;
    fc.orbit_dist = clampd(len > 1.0 ? len : 8.0, 1.5, 80.0);
    fc.orbit_pan[0] = fc.orbit_pan[1] = fc.orbit_pan[2] = 0.0;
    fc.started = 1;
    fc.last_step = now;
    rt_log("freecam: starting at (%.1f %.1f %.1f) fov=%.1f deg", eye[0], eye[1], eye[2], fc.game_fov_deg);
}

static int pick(uint64_t cam, const double eye[3], const double target[3]) {
    if (at_default(eye, target)) return -1;
    if (fc.anchored) {
        double dx = eye[0] - fc.anchor[0], dy = eye[1] - fc.anchor[1], dz = eye[2] - fc.anchor[2];
        if (dx * dx + dy * dy + dz * dz > MATCH_M * MATCH_M) return -1;
    } else {
        memcpy(fc.anchor, eye, sizeof fc.anchor);
        fc.anchored = 1;
    }
    if (fc.n == MAX_DRIVEN) {
        int oldest = 0;
        for (int k = 1; k < fc.n; k++)
            if (fc.driven[k].seen < fc.driven[oldest].seen) oldest = k;
        drop(oldest);
    }
    int i = fc.n++;
    fc.driven[i].cam = cam;
    memcpy(fc.driven[i].up_offset, (const void *)(uintptr_t)(cam + OFF_UP_OFFSET), sizeof fc.driven[i].up_offset);
    float fov_rad = 0.0f;
    memcpy(&fov_rad, (const void *)(uintptr_t)(cam + OFF_FOV), sizeof fov_rad);
    fc.driven[i].saved_fov = fov_rad;
    fc.driven[i].has_fov = (fov_rad > 0.1f && fov_rad < 2.8f);
    rt_log("freecam: driving camera component %#llx", (unsigned long long)cam);
    return i;
}

static double axis(float v) { return v > 1 ? 1 : v < -1 ? -1 : v; }

static void sync_cfg_sliders(const FcCfg *cfg) {
    if (!fc.seen_cfg_init) {
        fc.seen_cfg_roll = cfg->cfg_roll_deg;
        fc.seen_cfg_fov = cfg->cfg_fov_deg;
        fc.seen_cfg_init = 1;
        return;
    }
    if (fabs(cfg->cfg_roll_deg - fc.seen_cfg_roll) > 1e-4) {
        fc.seen_cfg_roll = cfg->cfg_roll_deg;
        fc.t_roll = cfg->cfg_roll_deg * M_PI / 180.0;
    }
    if (fabs(cfg->cfg_fov_deg - fc.seen_cfg_fov) > 1e-4) {
        fc.seen_cfg_fov = cfg->cfg_fov_deg;
        fc.t_fov_deg = cfg->cfg_fov_deg;
    }
}

static void step(uint64_t now, int state, const double game_eye[3], const double game_target[3], float fov_rad) {
    double dt = (now - fc.last_step) / 1e9;
    fc.last_step = now;
    if (dt <= 0) return;
    if (dt > STEP_MAX_S) dt = STEP_MAX_S;

    FcCfg cfg = read_fc_cfg();
    sync_cfg_sliders(&cfg);

    // Handle UI pose/roll reset requests
    int do_reset_pose = 0, do_reset_roll = 0, playing = 0;
    double path_u = 0.0;
    plat_mutex_lock(&P.lock);
    if (P.reset_pose_req) do_reset_pose = 1, P.reset_pose_req = 0;
    if (P.reset_roll_req) do_reset_roll = 1, P.reset_roll_req = 0;
    if (P.playing && P.count >= 2) {
        P.elapsed += dt;
        if (P.elapsed >= cfg.path_dur) {
            if (cfg.path_loop) P.elapsed = fmod(P.elapsed, cfg.path_dur);
            else P.elapsed = cfg.path_dur, P.playing = 0;
        }
        path_u = clampd(P.elapsed / cfg.path_dur, 0.0, 1.0);
        if (cfg.path_ease) path_u = path_u * path_u * (3.0 - 2.0 * path_u);
        eval_spline(path_u, fc.t_pos, &fc.t_yaw, &fc.t_pitch, &fc.t_roll, &fc.t_fov_deg);
        memcpy(fc.pos, fc.t_pos, sizeof fc.pos);
        fc.yaw = fc.t_yaw;
        fc.pitch = fc.t_pitch;
        fc.roll = fc.t_roll;
        fc.fov_deg = fc.t_fov_deg;
        playing = 1;
    }
    P.telem.path_t = (float)path_u;
    plat_mutex_unlock(&P.lock);

    if (do_reset_pose) {
        start(game_eye, game_target, fov_rad, now);
        fc.roll = fc.t_roll = 0.0;
        fc.fov_deg = fc.t_fov_deg = 0.0;
        return;
    }
    if (do_reset_roll) fc.roll = fc.t_roll = 0.0;
    if (playing) return;

    // Input only modifies target pose during FREECAM_MOVE
    if (state == FREECAM_MOVE) {
        FreecamPad p;
        double mouse[2];
        plat_mutex_lock(&pad_lock);
        p = pad_now;
        mouse[0] = mouse_deg[0], mouse[1] = mouse_deg[1];
        mouse_deg[0] = mouse_deg[1] = 0;
        plat_mutex_unlock(&pad_lock);

        int clicks = __atomic_exchange_n(&speed_clicks, 0, __ATOMIC_RELAXED);
        if (clicks) {
            fc.speed *= exp2(clicks);
            fc.speed = clampd(fc.speed, SPEED_MIN, SPEED_MAX);
        }
        int wheel = __atomic_exchange_n(&wheel_notches, 0, __ATOMIC_RELAXED);
        if (wheel || fabs(p.fov) > 0.01f) {
            if (fc.t_fov_deg <= 0.5) fc.t_fov_deg = fc.game_fov_deg;
            fc.t_fov_deg += (double)p.fov * FOV_DEG_S * dt - (double)wheel * 2.5;
            fc.t_fov_deg = clampd(fc.t_fov_deg, FOV_MIN_DEG, FOV_MAX_DEG);
        }

        double turn = TURN_DEG_S * cfg.turn_mul * M_PI / 180.0 * dt;
        double limit = PITCH_MAX_DEG * M_PI / 180.0;
        double py_sign = cfg.invert_y ? -1.0 : 1.0;

        fc.t_yaw = remainder(fc.t_yaw - axis(p.rx) * turn - mouse[0] * cfg.turn_mul * M_PI / 180.0, 2.0 * M_PI);
        fc.t_pitch = clampd(fc.t_pitch + py_sign * (axis(p.ry) * turn - mouse[1] * cfg.turn_mul * M_PI / 180.0), -limit, limit);
        fc.t_roll = remainder(fc.t_roll + axis(p.roll) * ROLL_DEG_S * M_PI / 180.0 * dt, 2.0 * M_PI);

        double d[3], right[3];
        dir_from(fc.t_yaw, fc.t_pitch, d);
        double rl = sqrt(d[0] * d[0] + d[2] * d[2]);
        if (rl < 1e-6) rl = 1e-6;
        right[0] = -d[2] / rl, right[1] = 0.0, right[2] = d[0] / rl;

        double fwd = axis(p.ly), side = axis(p.lx), lift = axis(p.rt) - axis(p.lt);
        double dist = fc.speed * cfg.move_mul * dt;

        if (cfg.orbit) {
            float pp[3];
            double center[3];
            if (frame_step_player_pos(pp)) {
                center[0] = pp[0];
                center[1] = pp[1] + 1.35; // Link's torso/head center
                center[2] = pp[2];
            } else {
                memcpy(center, fc.anchor, sizeof center);
            }
            if (!fc.orbit_active) {
                fc.orbit_active = 1;
                double dx = fc.t_pos[0] - center[0], dy = fc.t_pos[1] - center[1], dz = fc.t_pos[2] - center[2];
                fc.orbit_dist = clampd(sqrt(dx * dx + dy * dy + dz * dz), 1.5, 120.0);
                fc.orbit_pan[0] = fc.orbit_pan[1] = fc.orbit_pan[2] = 0.0;
            }
            fc.orbit_dist = clampd(fc.orbit_dist - fwd * dist, 1.0, 150.0);
            for (int k = 0; k < 3; k++) fc.orbit_pan[k] += right[k] * side * dist;
            fc.orbit_pan[1] += lift * dist;
            for (int k = 0; k < 3; k++) fc.t_pos[k] = center[k] + fc.orbit_pan[k] - d[k] * fc.orbit_dist;
        } else {
            fc.orbit_active = 0;
            for (int k = 0; k < 3; k++) fc.t_pos[k] += (d[k] * fwd + right[k] * side) * dist;
            fc.t_pos[1] += lift * dist;
        }
    } else if (cfg.orbit && fc.orbit_active) {
        // In LOCK + Orbit mode, keep following the player smoothly
        float pp[3];
        if (frame_step_player_pos(pp)) {
            double d[3];
            dir_from(fc.t_yaw, fc.t_pitch, d);
            double center[3] = {pp[0], pp[1] + 1.35, pp[2]};
            for (int k = 0; k < 3; k++) fc.t_pos[k] = center[k] + fc.orbit_pan[k] - d[k] * fc.orbit_dist;
        }
    }

    // Exponential smoothing / inertia (0% = instant, up to 95% = silky cinematic damping)
    if (cfg.smooth <= 0.005) {
        memcpy(fc.pos, fc.t_pos, sizeof fc.pos);
        fc.yaw = fc.t_yaw;
        fc.pitch = fc.t_pitch;
        fc.roll = fc.t_roll;
        fc.fov_deg = fc.t_fov_deg;
    } else {
        double tau = 0.02 + cfg.smooth * cfg.smooth * 0.55;
        double a = 1.0 - exp(-dt / tau);
        for (int k = 0; k < 3; k++) fc.pos[k] += (fc.t_pos[k] - fc.pos[k]) * a;
        fc.yaw = remainder(fc.yaw + wrap_delta(fc.t_yaw, fc.yaw) * a, 2.0 * M_PI);
        fc.pitch += (fc.t_pitch - fc.pitch) * a;
        fc.roll = remainder(fc.roll + wrap_delta(fc.t_roll, fc.roll) * a, 2.0 * M_PI);
        if (fc.t_fov_deg <= 0.5) {
            fc.fov_deg = 0.0;
        } else {
            if (fc.fov_deg <= 0.5) fc.fov_deg = fc.game_fov_deg;
            fc.fov_deg += (fc.t_fov_deg - fc.fov_deg) * a;
        }
    }
}

static void drive(uint64_t cam, int idx) {
    double d[3], target[3];
    dir_from(fc.yaw, fc.pitch, d);
    for (int k = 0; k < 3; k++) target[k] = fc.pos[k] + d[k] * TARGET_M;
    write3(cam + OFF_EYE_OVERRIDE, fc.pos);
    write3(cam + OFF_TARGET_OVERRIDE, target);

    // Rolled up vector: rotate level camera-up around forward axis d by fc.roll
    double rl = sqrt(d[0] * d[0] + d[2] * d[2]);
    if (rl < 1e-6) rl = 1e-6;
    double right[3] = {-d[2] / rl, 0.0, d[0] / rl};
    // up_base = right x d (unit vector perpendicular to d in the vertical plane, matching world +Y at pitch=0)
    double up_base[3] = {
        right[1] * d[2] - right[2] * d[1],
        right[2] * d[0] - right[0] * d[2],
        right[0] * d[1] - right[1] * d[0]
    };
    double cr = cos(fc.roll), sr = sin(fc.roll);
    float desired_up[3] = {
        (float)(up_base[0] * cr + right[0] * sr),
        (float)(up_base[1] * cr + right[1] * sr),
        (float)(up_base[2] * cr + right[2] * sr)
    };
    if (fabs(fc.roll) < 1e-6) desired_up[0] = 0.0f, desired_up[1] = 1.0f, desired_up[2] = 0.0f;

    float up[3], offset[3];
    memcpy(up, (const void *)(uintptr_t)(cam + OFF_UP), sizeof up);
    offset[0] = desired_up[0] - up[0];
    offset[1] = desired_up[1] - up[1];
    offset[2] = desired_up[2] - up[2];
    if (offset[0] == 0 && offset[1] == 0 && offset[2] == 0) offset[1] = 1e-6f;
    memcpy((void *)(uintptr_t)(cam + OFF_UP_OFFSET), offset, sizeof offset);

    // Live vertical FOV override (cam + 0x13c, radians); restored when fc.fov_deg == 0 or freecam exits
    if (fc.fov_deg > 0.5) {
        float rad = (float)(fc.fov_deg * M_PI / 180.0);
        memcpy((void *)(uintptr_t)(cam + OFF_FOV), &rad, sizeof rad);
    } else if (idx >= 0 && fc.driven[idx].has_fov) {
        memcpy((void *)(uintptr_t)(cam + OFF_FOV), &fc.driven[idx].saved_fov, sizeof(float));
    }

    // Publish live telemetry for the Camera tab UI
    plat_mutex_lock(&P.lock);
    P.telem.started = 1;
    P.telem.orbit = fc.orbit_active;
    memcpy(P.telem.pos, fc.pos, sizeof fc.pos);
    P.telem.yaw_deg = fc.yaw * 180.0 / M_PI;
    P.telem.pitch_deg = fc.pitch * 180.0 / M_PI;
    P.telem.roll_deg = fc.roll * 180.0 / M_PI;
    P.telem.fov_deg = fc.fov_deg > 0.5 ? fc.fov_deg : fc.game_fov_deg;
    P.telem.speed = fc.speed;
    plat_mutex_unlock(&P.lock);
}

// First person (TOTK_FIRST_PERSON): while the free camera is off, the game's own camera (its orbit around Link, turned by
// the stick and the mouse as usual) is moved to Link's head. The eye goes to the camera's target (the pivot the game
// keeps on Link for standing, crouching, climbing, swimming, gliding and riding) plus TOTK_FIRST_PERSON_HEIGHT up and
// TOTK_FIRST_PERSON_FORWARD ahead, and looks along the game's own view direction. Only the camera component's one-shot
// overrides are written (eye +0x180, target +0x198), each frame, so the game's camera state, the camera-relative
// movement and the game's fade of a character the camera is inside (CameraAlpha) all work on the moved eye. The game's
// camera comes back on its own wherever first person would fight it: aiming, the Purah Pad scope, abilities, menus and
// wheels, dialogue, cutscenes and anything unclassified (mouse_direct.c input_camera_context).
static int fp_context(void) {
    int ctx = input_camera_context();
    return ctx == INPUT_CAM_FREE_ROAM || ctx == INPUT_CAM_LOCK_ON || ctx == INPUT_CAM_VEHICLE;
}

static void fp_drive(uint64_t cam, const FcCfg *cfg) {
    if (!mem_guest_readable(cam + OFF_EYE, SPAN)) return;
    double eye[3], target[3];
    read3(cam + OFF_EYE, eye);
    read3(cam + OFF_TARGET, target);
    if (at_default(eye, target)) return;
    double d[3] = {target[0] - eye[0], target[1] - eye[1], target[2] - eye[2]};
    double len = sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (len < 0.3 || len > 40.0) return;   // not an orbit around Link (a component of another view)
    for (int k = 0; k < 3; k++) d[k] /= len;
    double hl = sqrt(d[0] * d[0] + d[2] * d[2]);
    double h[2] = {hl > 1e-6 ? d[0] / hl : 0.0, hl > 1e-6 ? d[2] / hl : 0.0};
    double fp_eye[3] = {target[0] + h[0] * cfg->fp_forward, target[1] + cfg->fp_height, target[2] + h[1] * cfg->fp_forward};
    double fp_target[3];
    for (int k = 0; k < 3; k++) fp_target[k] = fp_eye[k] + d[k] * TARGET_M;
    write3(cam + OFF_EYE_OVERRIDE, fp_eye);
    write3(cam + OFF_TARGET_OVERRIDE, fp_target);
}

static void freecam_hook(Cpu *c) {
    uint64_t cam = c->x[19];
    memcpy(&c->x[8], (const void *)(uintptr_t)(cam + OFF_LINK), sizeof c->x[8]);
    unsigned gen = __atomic_load_n(&generation, __ATOMIC_ACQUIRE);
    int state = (int)(gen % 3), active = state != FREECAM_OFF;
    if (!active && !fc.n) {
        FcCfg cfg = read_fc_cfg();
        if (cfg.fp && fp_context()) fp_drive(cam, &cfg);
        return;
    }
    if ((gen + 2) / 3 != fc.flight) {
        fc.flight = (gen + 2) / 3;
        fc.started = 0, fc.anchored = 0, fc.speed = SPEED_START;
        plat_mutex_lock(&pad_lock);
        mouse_deg[0] = mouse_deg[1] = 0;
        plat_mutex_unlock(&pad_lock);
        __atomic_exchange_n(&wheel_notches, 0, __ATOMIC_RELAXED);
    }
    uint64_t now = plat_now_ns();
    int i = driven_index(cam);
    if (!active) {
        if (i >= 0) {
            memcpy((void *)(uintptr_t)(cam + OFF_UP_OFFSET), fc.driven[i].up_offset, sizeof fc.driven[i].up_offset);
            if (fc.driven[i].has_fov)
                memcpy((void *)(uintptr_t)(cam + OFF_FOV), &fc.driven[i].saved_fov, sizeof(float));
            drop(i);
        }
        for (int k = fc.n - 1; k >= 0; k--)
            if (now - fc.driven[k].seen > LOST_NS) drop(k);
        return;
    }
    if (!mem_guest_readable(cam + OFF_EYE, SPAN)) return;
    if (fc.anchored && now - fc.anchor_seen > LOST_NS) fc.anchored = 0;
    double eye[3], target[3];
    read3(cam + OFF_EYE, eye);
    read3(cam + OFF_TARGET, target);
    float fov_rad = 0.0f;
    memcpy(&fov_rad, (const void *)(uintptr_t)(cam + OFF_FOV), sizeof fov_rad);
    if (i < 0 && (i = pick(cam, eye, target)) < 0) return;
    if (!fc.started) start(eye, target, fov_rad, now);
    fc.driven[i].seen = fc.anchor_seen = now;
    step(now, state, eye, target, fov_rad);
    drive(cam, i);
}

__attribute__((constructor)) static void freecam_register(void) {
    if (rt_game_version == 121 || rt_game_version == 143) rt_register_host(HOST_FREECAM, freecam_hook);
}
#else
int freecam_available(void) { return 0; }
void freecam_cycle(void) {}
void freecam_set_state(int state) { (void)state; }
#endif
