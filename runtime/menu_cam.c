// The settings menu's camera (TOTK_MENU_CAM, Game camera page). With the menu open in play, the camera eases to a place
// of the player's choice in front of Link, so he stands in the free half of the picture beside the menu's panel. Closing
// the menu eases it back to where the game had it.
//
// It places the camera the way first person does (first_person.c): the camera component's one-shot eye and target
// (+0x180, +0x198) take our view for the picture, and the game's own eye and target are put back in the look-at camera
// before the next camera step reads them, so the orbit the player left is the one they come back to. The view keeps the
// direction Link faced when the menu opened; if he turns, or is carried along, the camera moves with him but does not
// swing round him.
//
// A wall in front of Link would put the camera inside it. The game's raycast (map_travel.c map_travel_ray) runs at each
// pad read from Link to the wanted place: the camera stays short of what it hits, and goes to his other side when there
// is no room at all.
#include "menu_cam.h"

#include <math.h>
#include <string.h>

#include "cfg.h"
#include "first_person.h"
#include "garments.h"
#include "host.h"
#include "input.h"
#include "map_travel.h"
#include "platform/platform.h"
#include "ui/menu.h"

#define PI 3.14159265358979323846
#define CHEST_M 1.25        // what the camera looks at above Link's feet, before the height setting
#define OPEN_S 0.7
#define CLOSE_S 0.45
#define WALL_M 0.25         // kept free between the camera and a wall
#define ROOM_M 0.8          // with less room than this in front of Link the camera goes to his other side
#define NEAR_LINK_M 12.0    // a camera that looks farther past Link than this is not the player's (a cutscene's)

// Camera component and look-at camera offsets, as first_person.c's (the same on 1.2.1 and 1.4.3)
enum {
    OFF_LINK = 0x18, OFF_EYE = 0xe8, OFF_TARGET = 0x110, OFF_FOV = 0x13c, OFF_EYE_SET = 0x180, OFF_TARGET_SET = 0x198,
    CAM_SPAN = OFF_TARGET_SET + 24 - OFF_EYE,
    LOOK_EYE_F = 0x38, LOOK_AT_F = 0x44, LOOK_EYE_D = 0x60, LOOK_AT_D = 0x78, LOOK_SPAN = LOOK_AT_D + 24 - LOOK_EYE_F,
};

typedef struct { int on, hide_hud; double side, height, distance, fov_deg, blur; } Cfg;

static double limit(double v, double lo, double hi) { return !(v >= lo) ? lo : v > hi ? hi : v; }

static int portrait;   // atomic
void menu_cam_portrait(int on) { __atomic_store_n(&portrait, on, __ATOMIC_RELEASE); }

static Cfg read_cfg(void) {
    static PlatMutex lock = PLAT_MUTEX_INIT;
    static unsigned seen = ~0u;
    static Cfg now;
    unsigned v = cfg_version();
    plat_mutex_lock(&lock);
    if (seen != v) {
        now.on = cfg_bool("TOTK_MENU_CAM");
        now.hide_hud = cfg_bool("TOTK_MENU_CAM_HIDE_HUD");
        now.side = limit(cfg_double("TOTK_MENU_CAM_SIDE"), -3, 3);
        now.height = limit(cfg_double("TOTK_MENU_CAM_HEIGHT"), -2, 3);
        now.distance = limit(cfg_double("TOTK_MENU_CAM_DISTANCE"), -8, 8);
        if (fabs(now.distance) < 0.5) now.distance = now.distance < 0 ? -0.5 : 0.5;
        now.fov_deg = limit(cfg_double("TOTK_MENU_CAM_FOV"), 10, 100);
        now.blur = limit(cfg_double("TOTK_MENU_CAM_BLUR"), 0, 100) / 100;
        seen = v;
    }
    Cfg out = now;
    plat_mutex_unlock(&lock);
    // His whole figure in the upper three quarters of the picture; an outfit card's caption covers the rest
    if (__atomic_load_n(&portrait, __ATOMIC_ACQUIRE)) out = (Cfg){1, 1, 0, -0.63, 3.5, 40, 0};
    return out;
}

// The camera thread's state. shown and focus are read by others.
static struct {
    uint64_t cam, lookat, last;
    double t;                       // 0 the game's camera, 1 ours
    double yaw;                     // the way Link faced when the menu opened
    double eye[3], target[3];       // the game's own, to put back
    float fov;
    int dirty, had_first_person;
} S;
static int shown;                   // atomic: 1 while the camera is ours, the ways there and back included
static int arrived_open;            // atomic: 1 while it is ours and the menu is open
static float focus;                 // atomic: metres from the eye to Link
// What the raycast found, for a view along yaw: the free metres on the wanted side and on the other
static PlatMutex room_lock = PLAT_MUTEX_INIT;
static double room[2] = {1e9, 1e9}, room_yaw;

int menu_cam_available(void) {
    return (rt_game_version == 121 || rt_game_version == 143) && rt_patch_set("freecam") >= 0;
}

static int link_at(double at[3]) {
    float p[3];
    if (!frame_step_player_pos(p) || !isfinite(p[0]) || !isfinite(p[1]) || !isfinite(p[2])) return 0;
    at[0] = p[0], at[1] = p[1], at[2] = p[2];
    return 1;
}

// Link's facing: his rotation's third column (actor +0x2C0, 3x3 rows)
static int link_yaw(double *yaw) {
    float r[9];
    uint64_t actor = frame_player_actor();
    if (!actor || !plat_mem_read(actor + 0x2c0, r, sizeof r) || !isfinite(r[2]) || !isfinite(r[8]) ||
        fabsf(r[2]) + fabsf(r[8]) < 0.01f) return 0;
    *yaw = atan2(r[2], r[8]);
    return 1;
}

static void put_back(void) {
    if (S.dirty && S.lookat && mem_guest_readable(S.lookat + LOOK_EYE_F, LOOK_SPAN)) {
        float e[3] = {(float)S.eye[0], (float)S.eye[1], (float)S.eye[2]}, a[3] = {(float)S.target[0], (float)S.target[1], (float)S.target[2]};
        memcpy((void *)(uintptr_t)(S.lookat + LOOK_EYE_F), e, sizeof e);
        memcpy((void *)(uintptr_t)(S.lookat + LOOK_AT_F), a, sizeof a);
        memcpy((void *)(uintptr_t)(S.lookat + LOOK_EYE_D), S.eye, sizeof S.eye);
        memcpy((void *)(uintptr_t)(S.lookat + LOOK_AT_D), S.target, sizeof S.target);
    }
    S.dirty = 0;
}

static void end(void) {
    if (S.cam && mem_guest_readable(S.cam + OFF_EYE, CAM_SPAN)) {
        double zero[3] = {0};
        memcpy((void *)(uintptr_t)(S.cam + OFF_EYE_SET), zero, sizeof zero);
        memcpy((void *)(uintptr_t)(S.cam + OFF_TARGET_SET), zero, sizeof zero);
        memcpy((void *)(uintptr_t)(S.cam + OFF_FOV), &S.fov, sizeof S.fov);
    }
    put_back();
    S.cam = 0, S.t = 0;
    __atomic_store_n(&shown, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&arrived_open, 0, __ATOMIC_RELEASE);
}

void menu_cam_before_camera_step(void) {
    if (S.dirty) put_back();
    // The camera's hook is the free camera's patch set: on from the first time this is wanted, as first person does it
    static int set = -2, done;
    if (done || !read_cfg().on) return;
    if (set == -2) set = rt_patch_set("freecam");
    if (set >= 0 && !rt_patch_enabled(set)) rt_patch_switch(set, 1);
    done = 1;
}

static int context_ok(void) {
    switch (input_camera_context()) {
    case INPUT_CAM_FREE_ROAM: case INPUT_CAM_VEHICLE: case INPUT_CAM_LOCK_ON: case INPUT_CAM_ABILITY: return 1;
    default: return 0;   // a cutscene, a scope, a wheel, a dialogue: the game's camera stays
    }
}

int menu_cam_hook(uint64_t cam) {
    if (!S.cam && !menu_is_open()) return 0;
    Cfg cfg = read_cfg();
    int want = cfg.on && menu_is_open() && freecam_state() == FREECAM_OFF && context_ok();
    if (!S.cam && !want) return 0;
    if (S.cam && S.cam != cam) {
        if (plat_now_ns() - S.last > 500000000ull) end();   // that camera is gone
        return 0;
    }
    if (!mem_guest_readable(cam + OFF_EYE, CAM_SPAN)) return 0;
    double eye[3], target[3], link[3];
    memcpy(eye, (const void *)(uintptr_t)(cam + OFF_EYE), sizeof eye);
    memcpy(target, (const void *)(uintptr_t)(cam + OFF_TARGET), sizeof target);
    if (!link_at(link)) {
        if (S.cam) end();
        return 0;
    }
    double far = hypot(hypot(target[0] - link[0], target[1] - link[1] - CHEST_M), target[2] - link[2]);
    if (!isfinite(far) || far > NEAR_LINK_M) {
        if (S.cam) end();
        return 0;
    }
    uint64_t now = plat_now_ns();
    if (!S.cam) {
        if (!link_yaw(&S.yaw)) return 0;
        S.had_first_person = first_person_active();
        first_person_yield(cam);   // its hide, field of view and near clip go back before we read them
        memcpy(&S.fov, (const void *)(uintptr_t)(cam + OFF_FOV), sizeof S.fov);
        if (!(S.fov > 0.1f && S.fov < 2.8f)) return 0;
        S.cam = cam, S.last = now, S.t = S.had_first_person ? 1 : 0;   // from inside Link's head it cuts instead
        rt_log("menu camera: on, Link faces %.0f deg", S.yaw * 180 / PI);
    }
    double dt = limit((double)(now - S.last) * 1e-9, 0, 0.1);
    S.last = now;
    S.t = limit(S.t + (want ? dt / OPEN_S : -dt / CLOSE_S), 0, 1);
    if (!want && (S.t <= 0 || S.had_first_person)) {
        rt_log("menu camera: off");
        end();
        return 0;
    }
    double k = S.t * S.t * (3 - 2 * S.t);

    // Our view: on the line through Link along his facing, moved sideways with its target, so he stands beside the middle
    double d = cfg.distance, front = d < 0 ? -1 : 1;
    plat_mutex_lock(&room_lock);
    if (fabs(remainder(room_yaw - S.yaw, 2 * PI)) < 0.01) {
        double free0 = room[0] - WALL_M, free1 = room[1] - WALL_M;
        if (free0 < ROOM_M && free0 < fabs(d) && free1 > free0) d = -d, front = -front, free0 = free1;
        if (fabs(d) > free0) d = front * fmax(free0, 0.4);
    }
    plat_mutex_unlock(&room_lock);
    double fx = sin(S.yaw), fz = cos(S.yaw);
    double aim[3] = {link[0], link[1] + CHEST_M + cfg.height, link[2]};
    double look_x = -front * fx, look_z = -front * fz;     // the way the camera looks
    double right_x = -look_z, right_z = look_x;            // to the picture's right
    double off = -cfg.side;                                // Link goes right when the camera goes left
    // The way there turns round Link instead of through him: angle, distance and height each run on their own
    double ax = eye[0] - aim[0], az = eye[2] - aim[2], r0 = hypot(ax, az), a0 = atan2(ax, az);
    double a1 = front > 0 ? S.yaw : remainder(S.yaw + PI, 2 * PI), r1 = fabs(d);
    double a = a0 + remainder(a1 - a0, 2 * PI) * k, r = r0 + (r1 - r0) * k;
    double our_eye[3] = {aim[0] + sin(a) * r + right_x * off * k, eye[1] + (aim[1] - eye[1]) * k,
                         aim[2] + cos(a) * r + right_z * off * k};
    double our_target[3];
    double to[3] = {aim[0] + right_x * off, aim[1], aim[2] + right_z * off};
    for (int i = 0; i < 3; i++) our_target[i] = target[i] + (to[i] - target[i]) * k;
    float fov = (float)(S.fov + (cfg.fov_deg * PI / 180 - S.fov) * k);

    uint64_t link_ptr = 0, lookat = 0;
    if (plat_mem_read(cam + OFF_LINK, &link_ptr, 8) && link_ptr) plat_mem_read(link_ptr + 8, &lookat, 8);
    memcpy(S.eye, eye, sizeof eye);
    memcpy(S.target, target, sizeof target);
    S.lookat = lookat, S.dirty = lookat != 0;
    memcpy((void *)(uintptr_t)(cam + OFF_EYE_SET), our_eye, sizeof our_eye);
    memcpy((void *)(uintptr_t)(cam + OFF_TARGET_SET), our_target, sizeof our_target);
    memcpy((void *)(uintptr_t)(cam + OFF_FOV), &fov, sizeof fov);

    float sharp = (float)hypot(our_eye[0] - aim[0], our_eye[2] - aim[2]);
    __atomic_store(&focus, &sharp, __ATOMIC_RELAXED);
    __atomic_store_n(&arrived_open, want, __ATOMIC_RELEASE);
    __atomic_store_n(&shown, 1, __ATOMIC_RELEASE);
    return 1;
}

void menu_cam_guest(struct Cpu *c) {
    if (!__atomic_load_n(&shown, __ATOMIC_ACQUIRE)) return;
    static uint64_t next;
    uint64_t now = plat_now_ns();
    if (now < next) return;
    next = now + 50000000ull;
    Cfg cfg = read_cfg();
    double link[3], yaw = S.yaw, free_m[2];
    if (!link_at(link)) return;
    for (int side = 0; side < 2; side++) {
        double sign = (cfg.distance < 0) != side ? -1 : 1, reach = fabs(cfg.distance) + WALL_M;
        float from[3] = {(float)link[0], (float)(link[1] + CHEST_M), (float)link[2]};
        float to[3] = {(float)(link[0] + sign * sin(yaw) * reach), (float)(link[1] + CHEST_M + cfg.height), (float)(link[2] + sign * cos(yaw) * reach)};
        float hit[3];
        free_m[side] = map_travel_ray(c, from, to, hit) ? hypot(hit[0] - from[0], hit[2] - from[2]) : 1e9;
    }
    plat_mutex_lock(&room_lock);
    room[0] = free_m[0], room[1] = free_m[1], room_yaw = yaw;
    plat_mutex_unlock(&room_lock);
}

int menu_cam_hides_hud(void) { return __atomic_load_n(&arrived_open, __ATOMIC_ACQUIRE) && read_cfg().hide_hud; }

int menu_cam_blur_set(void) {
    Cfg cfg = read_cfg();
    return cfg.on && cfg.blur > 0;
}

float menu_cam_blur(float *focus_m) {
    if (!__atomic_load_n(&arrived_open, __ATOMIC_ACQUIRE)) return 0;
    __atomic_load(&focus, focus_m, __ATOMIC_RELAXED);
    return (float)read_cfg().blur;
}
