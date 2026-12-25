// UltraCam-style Free Camera for TotK 1.2.1 and 1.4.3 (Milestone 2).
// Features (without unsafe 0x world freeze — Havok stays >= 1/240 s in frame_rate.c):
//   - 6-DoF flight + Roll / Dutch angle (D-pad left / right, keys 1 / 3 by default, or the Free camera tab slider)
//     via Rodrigues rotation of +Y
//   - Live vertical FOV zoom (cam+0x13c, Mouse Wheel, D-pad U/D, or Camera tab slider, saved & restored on exit)
//   - Exponential smoothing / inertia, configurable move/turn speed multipliers, invert Y
//   - L / R halve / double the flight speed, which the next flight keeps; TOTK_FREECAM_SLOW_PAD / _KEY held slows
//     every movement down for exact framing
//   - Orbit mode around live Player actor (frame_step_player_pos) or anchor with distance/pan controls
//   - Keyframe Catmull-Rom spline recorder & player (up to 64 keys, even speed, ease-in/out, loop, freecam-paths/*.path)
//   - Hide HUD (Off / In Free Camera / Always; F1 settings menu stays visible)
//   - Follow Link (the camera travels with him), keep aiming at him, turn around him on its own (orbit), dolly zoom,
//     level flight, hand-held sway, and five saved views (freecam-views.txt)
//   - Teleport Link to the camera (TOTK_FREECAM_WARP_PAD / _KEY while flying; freecam_warp_request) and take it back
//     (freecam_warp_undo); bring the camera back to him (freecam_back)
//   - Lock on to another character for follow, aim, orbit and focus, stop at walls, record and replay a flight
//     (freecam_more.inc)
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

#include "actor_path.h"
#include "actors.h"
#include "bench_flight.h"
#include "cfg.h"
#include "first_person.h"
#include "freecam_flight.h"
#include "freecam_math.h"
#include "freecam_path.h"
#include "garments.h"
#include "host.h"
#include "input.h"
#include "layout.h"
#include "map_travel.h"
#include "menu_cam.h"
#include "photo_look.h"
#include "platform/platform.h"
#include "screenshot.h"
#include "spawner.h"
#include "true_pause.h"
#include "ui_text.h"

#if __has_include("patches.h")
#include "patches.h"
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define SPEED_START 8.0      // metres a second at full deflection, until L or R changes it
#define SLOW_MUL 0.2         // what flying, turning, rolling and zooming keep of their speed with the slow button held
#define SPEED_MIN 0.25       // 8 m/s halved five times
#define SPEED_MAX 512.0      // 8 m/s doubled six times
#define TURN_DEG_S 110.0     // right stick turn rate at full deflection
#define ROLL_DEG_S 65.0      // D-pad left / right roll rate
#define FOV_DEG_S 38.0       // D-pad U/D FOV zoom rate
#define FOV_MIN_DEG 15.0
#define FOV_MAX_DEG 120.0
#define PITCH_MAX_DEG 85.0
#define TARGET_M 10.0
#define MATCH_M 2.0
#define LOST_NS 500000000ull
#define STEP_MAX_S 0.1
#define MAX_DRIVEN 8
#define MAX_PATH_KEYS FCP_MAX_KEYS
#define LINK_CENTRE_M 1.35    // height of Link's chest and head above his feet, what orbit and aim centre on
#define LINK_NEAR_M 1.0       // the camera that keeps aiming at him stops this far in front of him
#define LINK_JUMP_M 20.0      // Link further than this from where he was a step ago was moved (travel, a load), not walking

static PlatMutex pad_lock = PLAT_MUTEX_INIT;
static FreecamPad pad_now;
static int speed_clicks;
static int wheel_notches;
static double mouse_deg[2];
// Atomic: the FREECAM_* state in the low two bits, above them the flight's number, which grows each time the camera goes
// from off to on. Flying and locked in turns stay one flight, which keeps its pose.
static unsigned mode_word;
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
    double orbit_speed;   // degrees a second the camera turns around Link on its own, -90..90
    int follow, look_at, dolly, level, walls;
    double sway;          // 0..1
    double cfg_roll_deg;  // -180..180
    double cfg_fov_deg;   // 0 = game default, else 15..120
    int hide_hud;         // 0=off, 1=freecam, 2=always
    int hide_hud_auto;    // 1 (default): the HUD follows the free camera, hidden while it is on
    double path_dur;      // 2..120 s
    int path_loop;
    int path_ease;
    int path_even;
    int path_end;         // 0 = fly on from the last frame, 1 = hold it, 2 = back to the game's camera
    int path_lock;        // while the path plays the camera looks at: 0 = as recorded, 1 = the root point, 2 = Link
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
            s->orbit_speed = clampd(cfg_double("TOTK_FREECAM_ORBIT_SPEED"), -90.0, 90.0);
            s->follow = cfg_bool("TOTK_FREECAM_FOLLOW");
            s->look_at = cfg_bool("TOTK_FREECAM_LOOK_AT");
            s->dolly = cfg_bool("TOTK_FREECAM_DOLLY_ZOOM");
            s->level = cfg_bool("TOTK_FREECAM_LEVEL_FLIGHT");
            s->walls = cfg_bool("TOTK_FREECAM_WALLS");
            s->sway = clampd(cfg_double("TOTK_FREECAM_SWAY"), 0.0, 100.0) / 100.0;
            s->cfg_roll_deg = clampd(cfg_double("TOTK_FREECAM_ROLL"), -180.0, 180.0);
            double fv = cfg_double("TOTK_FREECAM_FOV");
            s->cfg_fov_deg = fv <= 0.5 ? 0.0 : clampd(fv, FOV_MIN_DEG, FOV_MAX_DEG);
            const char *hh = cfg_value("TOTK_FREECAM_HIDE_HUD");
            s->hide_hud = !strcmp(hh, "always") ? 2 : !strcmp(hh, "freecam") ? 1 : 0;
            s->hide_hud_auto = cfg_bool("TOTK_HUD_TOGGLE_AUTO");
            s->path_dur = clampd(cfg_double("TOTK_FREECAM_PATH_DURATION"), 2.0, 120.0);
            s->path_loop = cfg_bool("TOTK_FREECAM_PATH_LOOP");
            s->path_ease = cfg_bool("TOTK_FREECAM_PATH_EASE");
            s->path_even = cfg_bool("TOTK_FREECAM_PATH_EVEN");
            const char *pe = cfg_value("TOTK_FREECAM_PATH_END"), *pl = cfg_value("TOTK_FREECAM_PATH_LOCK");
            s->path_end = !strcmp(pe, "hold") ? 1 : !strcmp(pe, "game") ? 2 : 0;
            s->path_lock = !strcmp(pl, "root") ? 1 : !strcmp(pl, "link") ? 2 : 0;
            __atomic_store_n(&C.cur, !C.cur, __ATOMIC_RELEASE);
            __atomic_store_n(&C.seen, v, __ATOMIC_RELEASE);
        }
        plat_mutex_unlock(&C.lock);
    }
    return C.snap[__atomic_load_n(&C.cur, __ATOMIC_ACQUIRE)];
}

int freecam_state(void) { return (int)(__atomic_load_n(&mode_word, __ATOMIC_ACQUIRE) & 3); }
unsigned freecam_flight(void) { return __atomic_load_n(&mode_word, __ATOMIC_ACQUIRE) >> 2; }

// 1 when the game HUD should be suppressed: the always mode, the manual toggle's own state (the HUD toggle key and
// combo), or the freecam mode with the free camera on. The auto-follow default (hud_toggle_auto = 1) acts as
// freecam mode for the freecam's own hide only while it is left at off, so an explicit freecam_hide_hud setting
// keeps meaning exactly what it said.
//
// A menu over the world (menu_ui_over) always shows: the game may draw only a bare world behind it, without Link, and
// cover that with a picture the hide would leave out as well. A dialogue box shows too, so the player can talk to
// people with the view locked, unless the player hid the HUD by hand or with the always mode.
int freecam_hide_hud_active(void) {
    int over = menu_ui_over();
    if (over & MENU_UI_OVER_MENU) return 0;
    if (screenshot_hides_hud()) return 1;   // a screenshot about to be taken (TOTK_SCREENSHOT_HIDE_HUD)
    if (menu_cam_hides_hud()) return 1;      // the settings menu's camera shows Link (TOTK_MENU_CAM_HIDE_HUD)
    if (bench_flight_active()) return 1;
    FcCfg s = read_fc_cfg();
    if (s.hide_hud == 2) return 1;
    if (__atomic_load_n(&hud_hidden, __ATOMIC_ACQUIRE)) return 1;
    if (over & MENU_UI_OVER_DIALOGUE) return 0;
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

static struct {
    PlatMutex lock;
    FcKey keys[MAX_PATH_KEYS];
    int count;
    unsigned edits;                        // grows with every change of the keys, so path_plan plans anew
    int playing, paused;                   // paused: playing, but standing still at elapsed
    double elapsed;                        // seconds from the first key
    int play_from, play_to;                // the keys playback runs between; to -1 = the last
    int selected;                          // the key the menu works on
    double root[3], moved[4];              // the whole path's root point, and its move and turn (freecam_path_move)
    int root_set;                          // 0: the root is the middle of the keys
    int reset_pose_req;
    int back_req;                          // freecam_back
    int place_req;                         // freecam_place: the pose below waits for the game thread's next step
    double place_eye[3], place_target[3];
    int reset_roll_req;
    int view_req;                          // freecam_view_go: the view below waits for the game thread's next step
    FcKey view;
    FreecamTelemetry telem;
} P = {.lock = PLAT_MUTEX_INIT};
// Non-zero ns deadline during which freecam_hook zeroes cam+OFF_UP_OFFSET even while freecam is off (Reset roll / pose).
static uint64_t force_level_until;

static double wrap_delta(double target, double current) {
    return remainder(target - current, 2.0 * M_PI);
}

static int more_command(const char *what, double a);   // freecam_more.inc
#include "freecam_seq.inc"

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
        k->seconds = 0.0, k->curve = FCP_SMOOTH;
        path_pose_now(k);
        path_keys_change();
        P.selected = P.count - 1;
        ok = P.count;
        rt_log("freecam: added spline keyframe #%d at (%.1f %.1f %.1f) yaw=%.1f pitch=%.1f roll=%.1f fov=%.1f",
               P.count, k->pos[0], k->pos[1], k->pos[2], P.telem.yaw_deg, P.telem.pitch_deg, P.telem.roll_deg, k->fov_deg);
    }
    plat_mutex_unlock(&P.lock);
    return ok;
}

int freecam_path_del_last(void) {
    plat_mutex_lock(&P.lock);
    if (P.count > 0) P.count--, path_keys_change();
    if (P.count < 2) P.playing = 0;
    int n = P.count;
    plat_mutex_unlock(&P.lock);
    return n;
}

void freecam_path_clear(void) {
    plat_mutex_lock(&P.lock);
    P.count = 0;
    P.root_set = 0;
    path_keys_change();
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
        P.playing = 1, P.paused = 0;
        P.elapsed = 0.0;
        P.play_from = 0, P.play_to = -1;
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
    fprintf(f, "# TotK Recomp FreeCam Spline Path (pos_x pos_y pos_z yaw_deg pitch_deg roll_deg fov_deg seconds curve)\n");
    if (P.root_set) fprintf(f, "# root %.6f %.6f %.6f\n", P.root[0], P.root[1], P.root[2]);   // a comment to older versions
    for (int i = 0; i < P.count; i++) {
        const FcKey *k = &P.keys[i];
        fprintf(f, "%.6f %.6f %.6f %.4f %.4f %.4f %.3f %.2f %d\n",
                k->pos[0], k->pos[1], k->pos[2],
                k->yaw * 180.0 / M_PI, k->pitch * 180.0 / M_PI, k->roll * 180.0 / M_PI, k->fov_deg, k->seconds, k->curve);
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
    int n = 0, root_set = 0;
    double root[3] = {0};
    char line[256];
    while (fgets(line, sizeof line, f) && n < MAX_PATH_KEYS) {
        if (sscanf(line, "# root %lf %lf %lf", &root[0], &root[1], &root[2]) == 3)
            root_set = isfinite(root[0] + root[1] + root[2]);
        if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') continue;
        double x, y, z, yd, pd, rd, fv = 0.0, secs = 0.0;   // files from before keys had a time end after the zoom
        int curve = 0, got = sscanf(line, "%lf %lf %lf %lf %lf %lf %lf %lf %d", &x, &y, &z, &yd, &pd, &rd, &fv, &secs, &curve);
        if (got >= 6) {
            tmp[n].pos[0] = x, tmp[n].pos[1] = y, tmp[n].pos[2] = z;
            tmp[n].yaw = yd * M_PI / 180.0;
            tmp[n].pitch = clampd(pd, -PITCH_MAX_DEG, PITCH_MAX_DEG) * M_PI / 180.0;
            tmp[n].roll = rd * M_PI / 180.0;
            tmp[n].fov_deg = fv <= 0.5 ? 0.0 : clampd(fv, FOV_MIN_DEG, FOV_MAX_DEG);
            tmp[n].seconds = secs >= 0.05 ? fmin(secs, FREECAM_KEY_SECONDS) : 0.0;
            tmp[n].curve = curve > 0 && curve < FCP_CURVES ? curve : FCP_SMOOTH;
            n++;
        }
    }
    fclose(f);
    if (n > 0) {
        plat_mutex_lock(&P.lock);
        memcpy(P.keys, tmp, (size_t)n * sizeof(FcKey));
        P.count = n;
        memcpy(P.root, root, sizeof P.root);
        P.root_set = root_set, P.selected = 0;
        path_keys_change();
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
    __atomic_store_n(&force_level_until, plat_now_ns() + 500000000ull, __ATOMIC_RELEASE);
}

// The camera back to where the game's own camera watches Link from, at once and still flying. Zoom and roll stay as they
// were flown, unlike freecam_reset_pose.
int freecam_back(void) {
    if (freecam_state() != FREECAM_MOVE) return 0;
    plat_mutex_lock(&P.lock);
    P.back_req = 1;
    P.playing = 0;
    plat_mutex_unlock(&P.lock);
    rt_log("freecam: back to Link");
    return 1;
}

void freecam_reset_roll(void) {
    plat_mutex_lock(&P.lock);
    P.reset_roll_req = 1;
    plat_mutex_unlock(&P.lock);
    __atomic_store_n(&force_level_until, plat_now_ns() + 500000000ull, __ATOMIC_RELEASE);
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

// ---- Saved views: camera poses to come back to, kept in freecam-views.txt next to totk.exe, one line a slot
static FcKey views[FREECAM_VIEWS];
static int view_set[FREECAM_VIEWS], views_read;
static int view_last = -1;   // the slot last saved or gone to

static void views_load(void) {   // under P.lock
    if (views_read) return;
    views_read = 1;
    FILE *f = fopen("freecam-views.txt", "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        int slot;
        double x, y, z, yd, pd, rd, fv;
        if (sscanf(line, "%d %lf %lf %lf %lf %lf %lf %lf", &slot, &x, &y, &z, &yd, &pd, &rd, &fv) != 8) continue;
        if (slot < 1 || slot > FREECAM_VIEWS || !isfinite(x + y + z + yd + pd + rd + fv)) continue;
        views[slot - 1] = (FcKey){{x, y, z}, yd * M_PI / 180.0, clampd(pd, -PITCH_MAX_DEG, PITCH_MAX_DEG) * M_PI / 180.0,
                                  rd * M_PI / 180.0, fv <= 0.5 ? 0.0 : clampd(fv, FOV_MIN_DEG, FOV_MAX_DEG)};
        view_set[slot - 1] = 1;
    }
    fclose(f);
}

int freecam_view_saved(int slot) {
    if (slot < 0 || slot >= FREECAM_VIEWS) return 0;
    plat_mutex_lock(&P.lock);
    views_load();
    int set = view_set[slot];
    plat_mutex_unlock(&P.lock);
    return set;
}

int freecam_view_save(int slot) {
    if (slot < 0 || slot >= FREECAM_VIEWS) return 0;
    plat_mutex_lock(&P.lock);
    views_load();
    FILE *f = P.telem.started ? fopen("freecam-views.txt", "w") : NULL;
    if (!f) {
        plat_mutex_unlock(&P.lock);
        return 0;
    }
    FcKey *k = &views[slot];
    memcpy(k->pos, P.telem.pos, sizeof k->pos);
    k->yaw = P.telem.yaw_deg * M_PI / 180.0;
    k->pitch = P.telem.pitch_deg * M_PI / 180.0;
    k->roll = P.telem.roll_deg * M_PI / 180.0;
    k->fov_deg = P.telem.fov_deg;
    view_set[slot] = 1;
    view_last = slot;
    fprintf(f, "# TotK Recomp free camera views (slot pos_x pos_y pos_z yaw_deg pitch_deg roll_deg fov_deg)\n");
    for (int i = 0; i < FREECAM_VIEWS; i++)
        if (view_set[i])
            fprintf(f, "%d %.6f %.6f %.6f %.4f %.4f %.4f %.3f\n", i + 1, views[i].pos[0], views[i].pos[1], views[i].pos[2],
                    views[i].yaw * 180.0 / M_PI, views[i].pitch * 180.0 / M_PI, views[i].roll * 180.0 / M_PI,
                    views[i].fov_deg);
    int ok = !ferror(f);
    if (fclose(f)) ok = 0;
    plat_mutex_unlock(&P.lock);
    rt_log("freecam: view %d %s", slot + 1, ok ? "saved" : "could not be written to freecam-views.txt");
    return ok;
}

// The camera goes to the view at once, without smoothing, and is switched on when it is off. A place far from Link may
// show only its distant model: the game loads the world around him, not around the camera.
int freecam_view_go(int slot) {
    if (!freecam_available() || !freecam_view_saved(slot)) return 0;
    plat_mutex_lock(&P.lock);
    P.view = views[slot];
    view_last = slot;
    P.view_req = 1;
    P.playing = 0;
    plat_mutex_unlock(&P.lock);
    if (freecam_state() == FREECAM_OFF) freecam_set_state(FREECAM_MOVE);
    return 1;
}

// The views' two hotkeys (input.c freecam_hotkey_act): the saved view after the one last used, round and round, and
// saving into the first empty slot, so a press never writes over a view. Both return the slot, -1 when there is none.
int freecam_view_next(void) {
    int last = view_last;
    for (int i = 1; i <= FREECAM_VIEWS; i++) {
        int slot = (last + i) % FREECAM_VIEWS;
        if (freecam_view_go(slot)) return slot;
    }
    return -1;
}

int freecam_view_save_free(void) {
    for (int i = 0; i < FREECAM_VIEWS; i++)
        if (!freecam_view_saved(i)) return freecam_view_save(i) ? i : -1;
    return -1;
}

// Where orbit, aim and focus on Link centre; 0 when he is not in the world.
static int link_centre(double out[3]) {
    float pp[3];
    if (!frame_step_player_pos(pp) || !isfinite(pp[0]) || !isfinite(pp[1]) || !isfinite(pp[2])) return 0;
    out[0] = pp[0], out[1] = pp[1] + LINK_CENTRE_M, out[2] = pp[2];
    return 1;
}

static int subject_centre(double out[3]);   // freecam_more.inc

// How far in front of the flying or locked free camera Link, or who it is locked on to, is, along its view as the depth
// buffer measures it, in metres; 0 when the camera is off, he is not in the world, or behind the camera (vk_dof.c).
float freecam_link_depth(void) {
    double at[3], pos[3], yaw, pitch;
    if (freecam_state() == FREECAM_OFF || !subject_centre(at)) return 0.0f;
    plat_mutex_lock(&P.lock);
    int ok = P.telem.started;
    memcpy(pos, P.telem.pos, sizeof pos);
    yaw = P.telem.yaw_deg * M_PI / 180.0, pitch = P.telem.pitch_deg * M_PI / 180.0;
    plat_mutex_unlock(&P.lock);
    double d = (at[0] - pos[0]) * sin(yaw) * cos(pitch) + (at[1] - pos[1]) * sin(pitch) +
               (at[2] - pos[2]) * cos(yaw) * cos(pitch);
    return ok && d > 0.3 ? (float)d : 0.0f;
}

// ---- Teleport Link to the camera
//
// While the camera flies, TOTK_FREECAM_WARP_PAD or TOTK_FREECAM_WARP_KEY (input.c freecam_gate) asks for Link to be put
// where the camera is. The input thread only records the camera's position (the telemetry drive() publishes each step)
// and switches the free camera off, so control goes back to Link at once; the move itself runs on a game thread at the
// next pad read (freecam_warp_guest), as the map travel's landing does. There is no distance cap: a place far away may
// not have its area loaded yet when Link arrives (MacNativeGames world_survey.c found the player frozen there in Breath
// of the Wild until it loads), and the camera's height is kept, so Link falls from where the camera was.
static PlatMutex warp_lock = PLAT_MUTEX_INIT;
static int warp_armed;     // a teleport waits for the next pad read
static float warp_to[3];   // the camera's position when it was asked for
// Where Link stood before the last teleport, for one undo. It holds until he travels or a place loads: his actor is then
// another one, or he is suddenly far from where he was (warp_watch), and the old spot may lie in another place's map.
static int undo_ready, warp_is_undo;
static float undo_to[3], undo_last[3];
static uint64_t undo_actor, undo_since;
#define HOLD_FAR_M 100.f
#define HOLD_NS 8000000000ull
#define HOLD_EVERY_NS 400000000ull
static uint64_t hold_until, hold_next;   // warp_hold
static uint64_t soft_until;   // falls do no harm until then (warp_soft_landing)

static void warp_arm(const double pos[3], int undo) {
    true_pause_end();   // Link has to land
    plat_mutex_lock(&warp_lock);
    warp_is_undo = undo;
    for (int k = 0; k < 3; k++) warp_to[k] = (float)pos[k];
    __atomic_store_n(&warp_armed, 1, __ATOMIC_RELEASE);
    plat_mutex_unlock(&warp_lock);
}

int freecam_warp_request(void) {
    if (freecam_state() != FREECAM_MOVE) return 0;
    double pos[3];
    plat_mutex_lock(&P.lock);
    int ok = P.telem.started;
    memcpy(pos, P.telem.pos, sizeof pos);
    plat_mutex_unlock(&P.lock);
    if (!ok || !isfinite(pos[0]) || !isfinite(pos[1]) || !isfinite(pos[2])) {
        rt_log("freecam: teleport: the free camera has no position yet");
        return 0;
    }
    warp_arm(pos, 0);
    rt_log("freecam: teleport Link to the camera at %.1f %.1f %.1f", pos[0], pos[1], pos[2]);
    freecam_set_state(FREECAM_OFF);
    return 1;
}

// Link back to where he was before the last teleport, whether the camera flies or not. 0 when there is none to undo.
int freecam_warp_undo(void) {
    plat_mutex_lock(&warp_lock);
    int ok = undo_ready;
    double pos[3] = {undo_to[0], undo_to[1], undo_to[2]};
    plat_mutex_unlock(&warp_lock);
    if (!ok) return 0;
    warp_arm(pos, 1);
    rt_log("freecam: undo teleport: Link back to %.1f %.1f %.1f", pos[0], pos[1], pos[2]);
    return 1;
}

int freecam_warp_can_undo(void) { return __atomic_load_n(&undo_ready, __ATOMIC_ACQUIRE); }

// The two placements an input script asks for by coordinates (input.c script_load, lines CAMERA and TELEPORT). A
// scripted flight is no way to reach a test view: the camera flies on real time and the script's lines run on the
// world clock, so a game that runs slow for a moment (a second game on the machine, a long load) ends metres off.
//
// freecam_teleport puts Link at pos at the next pad read, as the camera's own teleport does, and leaves the free
// camera as it is. The same limits hold: the place may not be loaded yet, and Link falls if pos is above the ground.
int freecam_teleport(const double pos[3]) {
    if (!isfinite(pos[0]) || !isfinite(pos[1]) || !isfinite(pos[2])) return 0;
    warp_arm(pos, 0);
    rt_log("freecam: teleport Link to %.1f %.1f %.1f", pos[0], pos[1], pos[2]);
    return 1;
}

// freecam_place puts the free camera at eye, looking at target, at its next step (step), and switches it on when it
// is off. It is meant for the free-flying camera: with freecam_orbit on, the next step pulls the camera back onto its
// orbit around Link.
int freecam_place(const double eye[3], const double target[3]) {
    for (int k = 0; k < 3; k++)
        if (!isfinite(eye[k]) || !isfinite(target[k])) return 0;
    if (!freecam_available()) {
        rt_log("freecam: place: the free camera is not available (freecam_patch)");
        return 0;
    }
    plat_mutex_lock(&P.lock);
    memcpy(P.place_eye, eye, sizeof P.place_eye);
    memcpy(P.place_target, target, sizeof P.place_target);
    P.place_req = 1;
    P.playing = 0;
    plat_mutex_unlock(&P.lock);
    if (freecam_state() == FREECAM_OFF) freecam_set_state(FREECAM_MOVE);
    return 1;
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

void freecam_set_state(int target) {
    if (!freecam_available()) return;
    target = target < 0 ? 0 : target > 2 ? 2 : target;
    unsigned cur = __atomic_load_n(&mode_word, __ATOMIC_ACQUIRE), next;
    do {
        unsigned flight = (cur >> 2) + ((cur & 3) == FREECAM_OFF && target != FREECAM_OFF);
        next = flight << 2 | (unsigned)target;
    } while (!__atomic_compare_exchange_n(&mode_word, &cur, next, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE));
    if (target == FREECAM_OFF) freecam_path_play(0);
    static const char *const names[] = {"off", "move", "lock"};
    rt_log("freecam: %s", names[target]);
}

// The free camera button's tap: off to flying, then flying and locked in turns, which keeps the pose; with
// TOTK_FREECAM_CYCLE the tap after locked leaves instead, so one button goes through off, flying and locked. A note says
// how to go on and how to leave: at the start of a flight and at its first lock, so switching back and forth stays quiet.
void freecam_switch(void) {
    static unsigned told;   // atomic: the flight whose lock note was shown
    int was = freecam_state(), cycle = cfg_bool("TOTK_FREECAM_CYCLE");
    if (cycle && was == FREECAM_LOCK) {
        freecam_leave();
        return;
    }
    freecam_set_state(was == FREECAM_MOVE ? FREECAM_LOCK : FREECAM_MOVE);
    unsigned flight = __atomic_load_n(&mode_word, __ATOMIC_ACQUIRE) >> 2;
    if (was == FREECAM_OFF) menu_toast(UI_FREECAM_HINT_FLY, 3500);
    else if (was == FREECAM_MOVE && __atomic_exchange_n(&told, flight, __ATOMIC_ACQ_REL) != flight)
        menu_toast(cycle ? UI_FREECAM_HINT_LOCK_CYCLE : UI_FREECAM_HINT_LOCK, 3500);
}

// Back to the game's camera from either mode. 0 when it was there already.
int freecam_leave(void) {
    if (freecam_state() == FREECAM_OFF) return 0;
    freecam_set_state(FREECAM_OFF);
    return 1;
}

// Game thread state
static struct {
    unsigned flight;
    int started;
    int state_was;   // FREECAM_* at the last step
    // Smoothed pose actually driven to camera
    double pos[3], yaw, pitch, roll, fov_deg;
    // Target pose updated by input (converged smoothly toward pos/yaw/pitch/roll/fov_deg)
    double t_pos[3], t_yaw, t_pitch, t_roll, t_fov_deg;
    double speed;
    // Orbit state
    int orbit_active;
    double orbit_dist;
    double orbit_pan[3];
    // Link's position at the last step, for following him
    int link_seen;
    unsigned subject_seen;
    double link_was[3];
    // Last-seen config values so UI slider edits take effect live without fighting the D-pad or the wheel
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

// Put back the saved up_offset (+0x200, which the game never clears on its own) and FOV before removing a driven
// component from fc.driven[]. Without this, dropping a paused/secondary component after LOST_NS leaves a fixed
// world-space up offset on the normal camera so turning the camera tilts the horizon left and right.
static void restore_driven(int i) {
    uint64_t c = fc.driven[i].cam;
    if (c && mem_guest_readable(c + OFF_EYE, SPAN)) {
        memcpy((void *)(uintptr_t)(c + OFF_UP_OFFSET), fc.driven[i].up_offset, sizeof fc.driven[i].up_offset);
        if (fc.driven[i].has_fov)
            memcpy((void *)(uintptr_t)(c + OFF_FOV), &fc.driven[i].saved_fov, sizeof(float));
    }
    drop(i);
}

#include "freecam_more.inc"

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
    fc.link_seen = 0;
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
        restore_driven(oldest);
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

// c: the camera thread's, for the raycast that looks for walls
static void step(Cpu *c, uint64_t now, int state, const double game_eye[3], const double game_target[3], float fov_rad) {
    double dt = (now - fc.last_step) / 1e9;
    fc.last_step = now;
    if (dt <= 0) return;
    if (dt > STEP_MAX_S) dt = STEP_MAX_S;

    FcCfg cfg = read_fc_cfg();
    if (bench_flight_active()) {   // a benchmark flight: its own pose, none of the player's settings or input
        double pos[3], yaw, pitch;
        if (bench_flight_pose(pos, &yaw, &pitch)) {
            memcpy(fc.pos, pos, sizeof fc.pos);
            memcpy(fc.t_pos, pos, sizeof fc.t_pos);
            fc.yaw = fc.t_yaw = yaw, fc.pitch = fc.t_pitch = pitch;
            fc.roll = fc.t_roll = 0;
            fc.fov_deg = fc.t_fov_deg = 0;
            fc.orbit_active = 0;
        }
        return;
    }
    double fov0 = fc.t_fov_deg > 0.5 ? fc.t_fov_deg : fc.game_fov_deg;
    sync_cfg_sliders(&cfg);

    // Handle UI pose/roll reset requests
    int do_reset_pose = 0, do_reset_roll = 0, do_place = 0, do_view = 0, do_back = 0, playing = 0, path_end = 0;
    FcKey view, k = {0};
    double path_u = 0.0, root[3], place_eye[3], place_target[3];
    plat_mutex_lock(&P.lock);
    if (P.reset_pose_req) do_reset_pose = 1, P.reset_pose_req = 0;
    if (P.place_req) {
        do_place = 1, P.place_req = 0;
        memcpy(place_eye, P.place_eye, sizeof place_eye);
        memcpy(place_target, P.place_target, sizeof place_target);
    }
    if (P.reset_roll_req) do_reset_roll = 1, P.reset_roll_req = 0;
    if (P.view_req) do_view = 1, P.view_req = 0, view = P.view;
    if (P.back_req) do_back = 1, P.back_req = 0;
    path_root(root);
    if (path_step(dt, &cfg, &k, &path_u, &path_end)) {
        memcpy(fc.t_pos, k.pos, sizeof fc.t_pos);
        memcpy(fc.pos, k.pos, sizeof fc.pos);
        fc.yaw = fc.t_yaw = k.yaw;
        fc.pitch = fc.t_pitch = k.pitch;
        fc.roll = fc.t_roll = k.roll;
        fc.fov_deg = fc.t_fov_deg = k.fov_deg;
        playing = 1;
    }
    P.telem.path_t = (float)path_u;
    plat_mutex_unlock(&P.lock);
    int flight = 0;
    if (playing) {
        __atomic_store_n(&F.playing, 0, __ATOMIC_RELEASE);   // a path and a flight at once: the path has it
    } else if (flight_step(dt, &k)) {
        memcpy(fc.t_pos, k.pos, sizeof fc.t_pos);
        memcpy(fc.pos, k.pos, sizeof fc.pos);
        fc.yaw = fc.t_yaw = k.yaw;
        fc.pitch = fc.t_pitch = k.pitch;
        fc.roll = fc.t_roll = k.roll;
        fc.fov_deg = fc.t_fov_deg = k.fov_deg;
        playing = flight = 1;
    }

    if (do_reset_pose) {
        start(game_eye, game_target, fov_rad, now);
        fc.roll = fc.t_roll = 0.0;
        fc.fov_deg = fc.t_fov_deg = 0.0;
        return;
    }
    if (do_back) {   // freecam_back
        double roll = fc.t_roll, fov = fc.t_fov_deg;
        start(game_eye, game_target, fov_rad, now);
        fc.roll = fc.t_roll = roll;
        fc.fov_deg = fc.t_fov_deg = fov;
        return;
    }
    if (do_reset_roll) fc.roll = fc.t_roll = 0.0;
    if (do_place) {
        // freecam_place: the pose and its target at once, so no smoothing travels there
        double d[3] = {place_target[0] - place_eye[0], place_target[1] - place_eye[1], place_target[2] - place_eye[2]};
        double len = sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]), limit = PITCH_MAX_DEG * M_PI / 180.0;
        memcpy(fc.pos, place_eye, sizeof fc.pos);
        memcpy(fc.t_pos, place_eye, sizeof fc.t_pos);
        if (len > 1e-6) {
            fc.yaw = fc.t_yaw = atan2(d[0], d[2]);
            fc.pitch = fc.t_pitch = clampd(asin(fmax(-1.0, fmin(1.0, d[1] / len))), -limit, limit);
        }
        fc.orbit_active = 0;
        rt_log("freecam: placed at (%.1f %.1f %.1f) looking at (%.1f %.1f %.1f)", place_eye[0], place_eye[1], place_eye[2],
               place_target[0], place_target[1], place_target[2]);
        return;
    }
    if (do_view) {   // freecam_view_go: the whole pose at once
        memcpy(fc.pos, view.pos, sizeof fc.pos);
        memcpy(fc.t_pos, view.pos, sizeof fc.t_pos);
        fc.yaw = fc.t_yaw = view.yaw;
        fc.pitch = fc.t_pitch = view.pitch;
        fc.roll = fc.t_roll = view.roll;
        fc.fov_deg = fc.t_fov_deg = view.fov_deg;
        fc.orbit_active = 0;
        return;
    }
    // Follow: what Link moved since the last step moves the camera too, so he stays where he is in the picture. Orbit
    // follows him by itself.
    double at[3], was[3] = {fc.t_pos[0], fc.t_pos[1], fc.t_pos[2]};
    int have_link = subject_centre(at);   // Link, or who the player locked on to
    unsigned subject = __atomic_load_n(&subject_edits, __ATOMIC_ACQUIRE);
    if (subject != fc.subject_seen) {   // someone else: nothing he moved yet, and an orbit starts anew from here
        fc.subject_seen = subject;
        fc.link_seen = 0;
        if (cfg.orbit && have_link && !playing && fcm_look(fc.t_pos, at, &fc.t_yaw, &fc.t_pitch)) fc.orbit_active = 0;
    }
    if (freecam_subject_locked() && !cfg.follow && !cfg.orbit) cfg.look_at = 1;
    if (have_link) {
        double m[3] = {at[0] - fc.link_was[0], at[1] - fc.link_was[1], at[2] - fc.link_was[2]};
        if (cfg.follow && !cfg.orbit && !playing && fc.link_seen &&
            m[0] * m[0] + m[1] * m[1] + m[2] * m[2] < LINK_JUMP_M * LINK_JUMP_M)
            for (int k = 0; k < 3; k++) fc.t_pos[k] += m[k];
        memcpy(fc.link_was, at, sizeof fc.link_was);
    }
    fc.link_seen = have_link;
    if (playing) {
        const double *look = flight ? NULL : cfg.path_lock == 1 ? root : cfg.path_lock == 2 && have_link ? at : NULL;
        if (look && fcm_look(fc.pos, look, &fc.t_yaw, &fc.t_pitch)) {
            fc.pitch = fc.t_pitch = clampd(fc.t_pitch, -PITCH_MAX_DEG * M_PI / 180.0, PITCH_MAX_DEG * M_PI / 180.0);
            fc.yaw = fc.t_yaw;
        }
        if (path_end && cfg.path_end == 2) freecam_set_state(FREECAM_OFF);
        return;
    }

    if (cfg.orbit && (state == FREECAM_MOVE || fc.orbit_active))
        fc.t_yaw = remainder(fc.t_yaw + cfg.orbit_speed * M_PI / 180.0 * dt, 2.0 * M_PI);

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
            menu_toast_value(UI_FREECAM_SPEED, fc.speed * cfg.move_mul, 1500);
        }
        double slow = p.slow ? SLOW_MUL : 1.0;
        int wheel = __atomic_exchange_n(&wheel_notches, 0, __ATOMIC_RELAXED);
        if (wheel || fabs(p.fov) > 0.01f) {
            if (fc.t_fov_deg <= 0.5) fc.t_fov_deg = fc.game_fov_deg;
            fc.t_fov_deg += ((double)p.fov * FOV_DEG_S * dt - (double)wheel * 2.5) * slow;
            fc.t_fov_deg = clampd(fc.t_fov_deg, FOV_MIN_DEG, FOV_MAX_DEG);
        }
        // Dolly zoom: a changed field of view moves the camera along its view so that Link keeps his size, and the
        // world behind him grows or shrinks
        double fov1 = fc.t_fov_deg > 0.5 ? fc.t_fov_deg : fc.game_fov_deg;
        if (cfg.dolly && fabs(fov1 - fov0) > 1e-6) {
            if (cfg.orbit && fc.orbit_active) {
                fc.orbit_dist = fcm_dolly_dist(fc.orbit_dist, fov0, fov1);
            } else if (have_link) {
                double v[3], dist = 0.0;
                dir_from(fc.t_yaw, fc.t_pitch, v);
                for (int k = 0; k < 3; k++) dist += (at[k] - fc.t_pos[k]) * v[k];
                if (dist > 0.5) {
                    double fwd = dist - fcm_dolly_dist(dist, fov0, fov1);
                    for (int k = 0; k < 3; k++) fc.t_pos[k] += v[k] * fwd;
                }
            }
        }

        double turn = TURN_DEG_S * cfg.turn_mul * slow * M_PI / 180.0 * dt;
        double mouse_turn = cfg.turn_mul * slow * M_PI / 180.0;
        double limit = PITCH_MAX_DEG * M_PI / 180.0;
        double py_sign = cfg.invert_y ? -1.0 : 1.0;

        fc.t_yaw = remainder(fc.t_yaw - axis(p.rx) * turn - mouse[0] * mouse_turn, 2.0 * M_PI);
        fc.t_pitch = clampd(fc.t_pitch + py_sign * (axis(p.ry) * turn - mouse[1] * mouse_turn), -limit, limit);
        fc.t_roll = remainder(fc.t_roll + axis(p.roll) * ROLL_DEG_S * slow * M_PI / 180.0 * dt, 2.0 * M_PI);

        double d[3], right[3];
        dir_from(fc.t_yaw, fc.t_pitch, d);
        double rl = sqrt(d[0] * d[0] + d[2] * d[2]);
        if (rl < 1e-6) rl = 1e-6;
        right[0] = -d[2] / rl, right[1] = 0.0, right[2] = d[0] / rl;

        double fwd = axis(p.ly), side = axis(p.lx), lift = axis(p.rt) - axis(p.lt);
        double dist = fc.speed * cfg.move_mul * slow * dt;

        if (cfg.orbit) {
            double center[3];
            memcpy(center, have_link ? at : fc.anchor, sizeof center);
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
            // Level flight: forward keeps the height, whatever the camera looks at
            double ahead[3] = {d[0], d[1], d[2]};
            if (cfg.level) ahead[0] = d[0] / rl, ahead[1] = 0.0, ahead[2] = d[2] / rl;
            double go = fwd * dist;
            if (cfg.look_at && have_link) go = fcm_near_step(fc.t_pos, at, LINK_NEAR_M, go);
            for (int k = 0; k < 3; k++) fc.t_pos[k] += ahead[k] * go + right[k] * side * dist;
            fc.t_pos[1] += lift * dist;
        }
    } else if (cfg.orbit && fc.orbit_active) {
        // In LOCK + Orbit mode, keep following the player smoothly
        if (have_link) {
            double d[3];
            dir_from(fc.t_yaw, fc.t_pitch, d);
            for (int k = 0; k < 3; k++) fc.t_pos[k] = at[k] + fc.orbit_pan[k] - d[k] * fc.orbit_dist;
        }
    }

    if (cfg.walls) walls_keep(c, was, fc.t_pos, cfg.orbit && fc.orbit_active && have_link ? at : NULL);

    // Aim at Link: his chest stays in the middle of the picture wherever the camera flies (orbit does so by itself)
    if (cfg.look_at && !cfg.orbit && have_link && fcm_look(fc.t_pos, at, &fc.t_yaw, &fc.t_pitch))
        fc.t_pitch = clampd(fc.t_pitch, -PITCH_MAX_DEG * M_PI / 180.0, PITCH_MAX_DEG * M_PI / 180.0);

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
        memcpy(was, fc.pos, sizeof was);
        for (int k = 0; k < 3; k++) fc.pos[k] += (fc.t_pos[k] - fc.pos[k]) * a;
        if (cfg.walls && !cfg.orbit) {   // the short cut it takes round a corner
            double free_way[3] = {fc.pos[0], fc.pos[1], fc.pos[2]};
            walls_keep(c, was, fc.pos, NULL);
            double gap[3] = {fc.t_pos[0] - was[0], fc.t_pos[1] - was[1], fc.t_pos[2] - was[2]};
            double went[3] = {fc.pos[0] - was[0], fc.pos[1] - was[1], fc.pos[2] - was[2]}, wish = sqrt(fcm_dot(gap, gap)) * a;
            // Left behind an edge, where it would wait for ever: through it, to where the camera already is
            if (wish > a && sqrt(fcm_dot(went, went)) < 0.1 * wish) memcpy(fc.pos, free_way, sizeof fc.pos);
        }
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

static void drive(uint64_t cam, int idx, uint64_t now) {
    double d[3], target[3], sway[6] = {0}, eye[3];
    FcCfg cfg = read_fc_cfg();
    double amount = bench_flight_active() ? 0.0 : cfg.sway;
    if (amount > 0.0) fcm_sway(now * 1e-9, amount, sway);   // on top of the pose, which stays as it was flown
    double roll = fc.roll + sway[2];
    dir_from(fc.yaw + sway[0], fc.pitch + sway[1], d);
    for (int k = 0; k < 3; k++) eye[k] = fc.pos[k] + sway[3 + k], target[k] = eye[k] + d[k] * TARGET_M;
    write3(cam + OFF_EYE_OVERRIDE, eye);
    write3(cam + OFF_TARGET_OVERRIDE, target);

    // Rolled up vector: rotate level camera-up around forward axis d by roll
    double rl = sqrt(d[0] * d[0] + d[2] * d[2]);
    if (rl < 1e-6) rl = 1e-6;
    double right[3] = {-d[2] / rl, 0.0, d[0] / rl};
    // up_base = right x d (unit vector perpendicular to d in the vertical plane, matching world +Y at pitch=0)
    double up_base[3] = {
        right[1] * d[2] - right[2] * d[1],
        right[2] * d[0] - right[0] * d[2],
        right[0] * d[1] - right[1] * d[0]
    };
    double cr = cos(roll), sr = sin(roll);
    float desired_up[3] = {
        (float)(up_base[0] * cr + right[0] * sr),
        (float)(up_base[1] * cr + right[1] * sr),
        (float)(up_base[2] * cr + right[2] * sr)
    };
    if (fabs(roll) < 1e-6) desired_up[0] = 0.0f, desired_up[1] = 1.0f, desired_up[2] = 0.0f;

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
    P.telem.speed = fc.speed * cfg.move_mul;   // as the on-screen note of L / R shows it
    plat_mutex_unlock(&P.lock);
}

// The free camera is off: the settings menu's camera (menu_cam.c) or first person may have the view
static void own_camera(uint64_t cam) {
    if (!menu_cam_hook(cam)) first_person_camera_hook(cam);
}

static void freecam_hook(Cpu *c) {
    uint64_t cam = c->x[19];
    memcpy(&c->x[8], (const void *)(uintptr_t)(cam + OFF_LINK), sizeof c->x[8]);
    unsigned mode = __atomic_load_n(&mode_word, __ATOMIC_ACQUIRE);
    int state = (int)(mode & 3), active = state != FREECAM_OFF;
    uint64_t level_until = __atomic_load_n(&force_level_until, __ATOMIC_ACQUIRE);
    if (!active && !fc.n && !level_until) {
        photo_look_frame(c, 0, NULL);
        own_camera(cam);
        return;
    }
    uint64_t now = plat_now_ns();
    if (level_until) {
        if (now < level_until) {
            if (mem_guest_readable(cam + OFF_EYE, SPAN)) {
                float zeros[3] = {0.0f, 0.0f, 0.0f};
                memcpy((void *)(uintptr_t)(cam + OFF_UP_OFFSET), zeros, sizeof zeros);
            }
            for (int k = 0; k < fc.n; k++) memset(fc.driven[k].up_offset, 0, sizeof fc.driven[k].up_offset);
        } else {
            __atomic_store_n(&force_level_until, 0, __ATOMIC_RELEASE);
            if (!active && !fc.n) {
                own_camera(cam);
                return;
            }
        }
    }
    if (active) first_person_yield(cam);
    if (mode >> 2 != fc.flight) {
        fc.flight = mode >> 2;
        fc.started = 0, fc.anchored = 0, fc.state_was = FREECAM_OFF;
        if (fc.speed <= 0.0) fc.speed = SPEED_START;   // a later flight keeps the speed the last one ended with
    }
    if (state == FREECAM_MOVE && fc.state_was != FREECAM_MOVE) {   // no input from before it flew (again)
        plat_mutex_lock(&pad_lock);
        pad_now = (FreecamPad){0};
        mouse_deg[0] = mouse_deg[1] = 0;
        plat_mutex_unlock(&pad_lock);
        __atomic_exchange_n(&wheel_notches, 0, __ATOMIC_RELAXED);
        __atomic_exchange_n(&speed_clicks, 0, __ATOMIC_RELAXED);
    }
    fc.state_was = state;
    int i = driven_index(cam);
    if (!active) {
        // Restore every driven camera component immediately on exit rather than waiting for each component to tick
        // again (a secondary or paused component would otherwise time out after LOST_NS and keep a tilted up_offset).
        for (int k = fc.n - 1; k >= 0; k--)
            restore_driven(k);
        more_end();
        plat_mutex_lock(&P.lock);
        P.telem.started = 0;
        P.telem.roll_deg = 0.0;
        plat_mutex_unlock(&P.lock);
        photo_look_frame(c, 0, NULL);
        own_camera(cam);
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
    step(c, now, state, eye, target, fov_rad);
    flight_take(now);
    drive(cam, i, now);
    photo_look_frame(c, 1, fc.pos);
}

// The teleport's move, on the game thread that reads the pad (ov_input.c npad_states), with its Cpu. Link is moved with
// the actor's forceSetMatrix(actor, 3x4 rows, 0), which moves the physics body as well: writing the position at actor
// +0x2B4 alone leaves the physics' own copies behind. That is how the map travel's landing moves him (map_travel.c
// arrive_locked) and how MacNativeGames' world survey does (world_survey.c force_at). The rotation is Link's own (actor
// +0x2C0, 3x3 rows) and is checked first, as world_survey.c does. forceSetMatrix is at 1.2.1 main+0x6BA86C (map_travel.c
// land121) and 1.4.3 main+0x45CE70 (MacNativeGames game_version.h); both start with the instructions MacNativeGames
// checks (stp x29, x30 then the saves), checked against the reference ExeFS of each version.
static uint64_t force_set_matrix(void) {
    return rt_game_version == 121 ? 0x6BA86C : rt_game_version == 143 ? 0x45CE70 : 0;
}

static void warp_soft_landing(int start);

// Puts the actor at to with his own rotation. 0, with a line in the log, when that does not read back sane.
static int warp_move(Cpu *c, uint64_t fn, uint64_t actor, const float to[3]) {
    float r[9], m[12];
    memcpy(r, (const void *)(uintptr_t)(actor + 0x2C0), sizeof r);
    for (int i = 0; i < 9; i++)
        if (!isfinite(r[i]) || fabsf(r[i]) > 2.f) {
            rt_log("freecam: teleport: Link's rotation does not read back sane; Link stays where he is");
            return 0;
        }
    for (int i = 0; i < 3; i++) m[i * 4] = r[i * 3], m[i * 4 + 1] = r[i * 3 + 1], m[i * 4 + 2] = r[i * 3 + 2], m[i * 4 + 3] = to[i];
    Cpu keep = *c;
    uint64_t mm = (c->sp - 0x100) & ~15ull;   // the matrix, on a frame below the guest's stack
    memcpy((void *)(uintptr_t)mm, m, sizeof m);
    c->sp = mm;
    rt_call(c, MOD_MAIN_BASE + fn, 3, actor, mm, (uint64_t)0);
    *c = keep;
    return 1;
}

void freecam_put_link(Cpu *c, const float to[3]) {
    uint64_t fn = force_set_matrix(), actor = frame_player_actor();
    if (fn && actor) warp_move(c, fn, actor, to);
}

static void warp_locked(Cpu *c) {
    uint64_t fn = force_set_matrix(), actor = frame_player_actor();
    if (!fn || !actor) {
        rt_log("freecam: teleport: %s; Link stays where he is", fn ? "Link is not in the world now" : "not on this game version");
        return;
    }
    float was[3] = {0};
    int have = frame_step_player_pos(was);
    double d[3] = {warp_to[0] - was[0], warp_to[1] - was[1], warp_to[2] - was[2]};
    double metres = sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (!warp_move(c, fn, actor, warp_to)) return;
    uint64_t now = plat_now_ns();
    hold_until = 0;
    if (warp_is_undo) {
        warp_soft_landing(1);
        if (have && metres > HOLD_FAR_M) hold_until = now + HOLD_NS, hold_next = now + HOLD_EVERY_NS;
        __atomic_store_n(&undo_ready, 0, __ATOMIC_RELEASE);
        menu_toast(UI_FREECAM_UNDONE, 1500);
    } else if (have) {
        memcpy(undo_to, was, sizeof undo_to);
        memcpy(undo_last, warp_to, sizeof undo_last);
        undo_actor = actor, undo_since = now;
        __atomic_store_n(&undo_ready, 1, __ATOMIC_RELEASE);
    }
    if (have)
        rt_log("freecam: teleported Link from %.1f %.1f %.1f to %.1f %.1f %.1f (%.0f m)", was[0], was[1], was[2], warp_to[0],
               warp_to[1], warp_to[2], metres);
    else
        rt_log("freecam: teleported Link to %.1f %.1f %.1f", warp_to[0], warp_to[1], warp_to[2]);
}

// After an undo from far away the ground he stood on may not be loaded: he sinks into it, and stays below it once it is.
// For HOLD_NS he is put back up whenever he sank straight down; the first step he takes ends it. Under warp_lock.
static void warp_hold(Cpu *c) {
    uint64_t now = plat_now_ns(), actor = frame_player_actor();
    float at[3];
    if (now >= hold_until || actor != undo_actor) {
        hold_until = 0;
        return;
    }
    if (now < hold_next || !frame_step_player_pos(at)) return;
    hold_next = now + HOLD_EVERY_NS;
    float dx = at[0] - undo_to[0], dz = at[2] - undo_to[2], side = dx * dx + dz * dz;
    if (side > HOLD_FAR_M * HOLD_FAR_M) return;   // the actor still reports the far place
    if (side > 0.25f) {
        hold_until = 0;
        return;
    }
    if (at[1] > undo_to[1] - 0.5f) return;
    rt_log("freecam: undo teleport: the ground was not there yet, Link sank %.1f m; up again", undo_to[1] - at[1]);
    if (warp_move(c, force_set_matrix(), actor, undo_to)) warp_soft_landing(1);
}

// An undo in mid-fall puts Link on firm ground with the whole fall still counted, which kills him from high up. So for
// SOFT_LANDING_NS after an undo the no fall damage cheat's site is on; then it is what its setting says again.
#define SOFT_LANDING_NS 3000000000ull
static void warp_soft_landing(int start) {
    int set = rt_patch_set("native_fall_damage");
    if (start) {
        __atomic_store_n(&soft_until, plat_now_ns() + SOFT_LANDING_NS, __ATOMIC_RELEASE);
        if (set >= 0) rt_patch_switch(set, 1);
    } else if (plat_now_ns() >= soft_until) {
        __atomic_store_n(&soft_until, 0, __ATOMIC_RELEASE);
        if (set >= 0) rt_patch_switch(set, cfg_bool("TOTK_CHEAT_FALL_DAMAGE"));
    }
}

// Drops the undo once Link travelled or a place loaded. Under warp_lock, at every pad read while there is one. For a
// moment after the teleport the actor still reports where he came from, so jumps count only after UNDO_SETTLE_NS. Up and
// down never counts: the game lifts him out of the ground, and the place stays the same.
#define UNDO_SETTLE_NS 1000000000ull
static void warp_watch(void) {
    float at[3], dx = 0, dz = 0;
    uint64_t actor = frame_player_actor();
    int here = actor == undo_actor && frame_step_player_pos(at);
    if (here) {
        dx = at[0] - undo_last[0], dz = at[2] - undo_last[2];
        int near_by = dx * dx + dz * dz < (float)(LINK_JUMP_M * LINK_JUMP_M);
        if (near_by) memcpy(undo_last, at, sizeof undo_last);
        if (near_by || plat_now_ns() - undo_since < UNDO_SETTLE_NS) return;
    }
    __atomic_store_n(&undo_ready, 0, __ATOMIC_RELEASE);
    if (here) rt_log("freecam: Link travelled %.0f m: the last teleport can no longer be undone", sqrt((double)dx * dx + dz * dz));
    else rt_log("freecam: a place loaded: the last teleport can no longer be undone");
}

void freecam_warp_guest(Cpu *c) {
    if (!__atomic_load_n(&warp_armed, __ATOMIC_ACQUIRE) && !__atomic_load_n(&undo_ready, __ATOMIC_ACQUIRE) &&
        !__atomic_load_n(&soft_until, __ATOMIC_ACQUIRE) && !__atomic_load_n(&hold_until, __ATOMIC_ACQUIRE)) return;
    if (!plat_mutex_trylock(&warp_lock)) return;
    if (soft_until) warp_soft_landing(0);
    if (hold_until) warp_hold(c);
    if (undo_ready) warp_watch();
    if (warp_armed && (!warp_is_undo || undo_ready)) warp_locked(c);
    warp_armed = 0;
    plat_mutex_unlock(&warp_lock);
}

__attribute__((constructor)) static void freecam_register(void) {
    if (rt_game_version == 121 || rt_game_version == 143) rt_register_host(HOST_FREECAM, freecam_hook);
}
#else
int freecam_available(void) { return 0; }
void freecam_put_link(Cpu *c, const float to[3]) { (void)c, (void)to; }
void freecam_warp_guest(Cpu *c) { (void)c; }
void freecam_switch(void) {}
int freecam_leave(void) { return 0; }
void freecam_set_state(int state) { (void)state; }
#endif
