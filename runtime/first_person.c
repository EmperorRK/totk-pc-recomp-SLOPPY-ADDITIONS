// First-person mode mounted on Link's Head/Neck bone (G12).
//
// How orbit drift is eliminated:
//   TotK's FreeOrbit reads last frame's final sead::LookAtCamera (eye/at) relative to the orbit pivot to compute its
//   lazy-follow direction. If an override places the final eye at Link's head, the next frame's FreeOrbit interprets
//   that offset as "the camera moved above Link" and marches the orbit straight to the pole.
//   To prevent this without adding binary patch sites:
//     1. In CameraComponent::update (first_person_camera_hook, via freecam.c HOST_FREECAM), we save the game's true
//        3rd-person eye (+0xe8), target (+0x110), and sead::LookAtCamera pointer ([[cam+0x18]+8]), then write our
//        head-bone eye/target into the one-shot overrides (+0x180/+0x198) so the renderer draws from Link's eyes.
//     2. At the start of the next camera step (first_person_before_camera_step, via mouse_direct.c camera_input),
//        we restore sead::LookAtCamera back to the saved 3rd-person eye/at before FreeOrbit reads it. Stick and
//        direct mouse look then tilt and turn natively with zero drift.
#include "first_person.h"

#include <math.h>
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>

#include "cfg.h"
#include "garments.h"
#include "host.h"
#include "input.h"
#include "platform/platform.h"
#include "ui_text.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// CameraComponent offsets (verified identical on 1.2.1 & 1.4.3 in docs/notes/first-person-anchors.md and freecam.c).
enum {
    FP_OFF_LINK = 0x18,
    FP_OFF_EYE = 0xe8,
    FP_OFF_TARGET = 0x110,
    FP_OFF_ZNEAR = 0x134,
    FP_OFF_FOV = 0x13c,
    FP_OFF_EYE_OVERRIDE = 0x180,
    FP_OFF_TARGET_OVERRIDE = 0x198,
    FP_OFF_UP = 0x128,
    FP_OFF_UP_OFFSET = 0x200,
    FP_CAM_SPAN = FP_OFF_UP_OFFSET + 12 - FP_OFF_EYE,
    // sead::LookAtCamera offsets written by CameraComponent::update (1.2.1 0xcb4390..0xcb43fc, 1.4.3 identical)
    FP_LOOKAT_EYE_F = 0x38,
    FP_LOOKAT_AT_F = 0x44,
    FP_LOOKAT_EYE_D = 0x60,
    FP_LOOKAT_AT_D = 0x78,
    FP_LOOKAT_SPAN = FP_LOOKAT_AT_D + 24 - FP_LOOKAT_EYE_F,
    // PlayerCamera native first-person/telescope hide fields (1.2.1 & 1.4.3)
    FP_PCAM_ALPHA_OVR = 0x5a0,   // float: -1.0f = off, 0.0f = fully hidden
    FP_PCAM_HIDE_CNT = 0x5cf,    // u8: AimingTelescope counter (>= 4 triggers hide branch)
};

#define FP_TARGET_M 10.0
// Extra forward eye offset at a straight-down look (scaled by how far the view points down), in metres.
#define FP_DOWN_CLEAR_M 0.15
// Near clip while looking straight down: the body is then right below the eye, and a larger near clip cuts the chest
// open and shows the inside of the mesh.
#define FP_DOWN_ZNEAR 0.05f

static int read_guest(uint64_t a, void *out, size_t n) { return a && plat_mem_read(a, out, n); }
static uint64_t read_ptr(uint64_t a) {
    uint64_t p = 0;
    return read_guest(a, &p, 8) ? p : 0;
}

typedef struct {
    int enabled;
    int hide_player;
    int view;            // first_person_view: FP_VIEW_CAMERA, FP_VIEW_FACING or FP_VIEW_HEAD
    double fov_deg;      // 0 = keep game FOV, else 50..110 deg
    double height_m;     // cm -> m vertical offset from Head bone
    double forward_m;    // cm -> m forward offset along view direction
    double follow_s;     // FP_VIEW_FACING: the follow's time constant in seconds
} FpCfg;

// first_person_view: where the first-person view points.
enum {
    FP_VIEW_CAMERA,   // camera: the game's orbit, turned by the mouse and stick (the default)
    FP_VIEW_FACING,   // facing: the same, eased toward the way Link faces while he moves (first_person_follow_yaw)
    FP_VIEW_HEAD,     // head: locked to the Head bone's forward and up (lock_to_head); mouse and stick only steer Link
};

static FpCfg read_fp_cfg(void) {
    static _Atomic unsigned seen = ~0u;
    static FpCfg cached;
    unsigned v = cfg_version();
    if (atomic_load_explicit(&seen, memory_order_relaxed) != v) {
        FpCfg c;
        c.enabled = cfg_bool("TOTK_FIRST_PERSON") != 0;
        const char *view = cfg_value("TOTK_FIRST_PERSON_VIEW");
        c.view = !view ? FP_VIEW_CAMERA : !strcmp(view, "facing") ? FP_VIEW_FACING : !strcmp(view, "head") ? FP_VIEW_HEAD
                                                                                                          : FP_VIEW_CAMERA;
        c.hide_player = cfg_bool("TOTK_FIRST_PERSON_HIDE_PLAYER") != 0;
        double fov = cfg_double("TOTK_FIRST_PERSON_FOV");
        c.fov_deg = (fov >= 45.0 && fov <= 115.0) ? fov : 0.0;
        double h = cfg_double("TOTK_FIRST_PERSON_HEIGHT");
        if (h < -40.0) h = -40.0;
        if (h > 40.0) h = 40.0;
        c.height_m = h * 0.01;
        double f = cfg_double("TOTK_FIRST_PERSON_FORWARD");
        if (f < -25.0) f = -25.0;
        if (f > 40.0) f = 40.0;
        c.forward_m = f * 0.01;
        double ms = cfg_double("TOTK_FIRST_PERSON_FOLLOW_MS");
        if (!(ms >= 100.0)) ms = 100.0;   // also catches NaN
        if (ms > 3000.0) ms = 3000.0;
        c.follow_s = ms * 0.001;
        cached = c;
        atomic_store_explicit(&seen, v, memory_order_release);
    }
    return cached;
}

// Walk Player -> ModelComponent -> skeleton dictionary to find the world-space position of "Head" (or "Neck").
// Mirrors runtime/garments.c cloth_bones / garment_legs, caching only the bone indices per dictionary pointer.
static int fp_head_bone_pos(double out[3], int *used_bone, float pose[16]) {
    static _Thread_local struct {
        uint64_t dict;
        uint32_t count;
        int32_t head_idx;
        int32_t neck_idx;
        int32_t root_idx;
    } cache = {0, 0, -1, -1, -1};

    float feet[3] = {0};
    int has_feet = frame_step_player_pos(feet);

    uint64_t actor = frame_player_actor();
    uint64_t components = actor ? read_ptr(actor + 0x228) : 0;
    uint64_t component = components >= 0x100000000ull ? read_ptr(components + 8) : 0;
    uint64_t model = component >= 0x100000000ull ? read_ptr(component + 0x28) : 0;
    uint32_t mcount = 0;
    if (model >= 0x100000000ull && read_guest(model + 0x20, &mcount, 4) && mcount > 0 && mcount <= 128) {
        uint64_t list = read_ptr(model + 0x28);
        // ModelUnit::skel is at +0x110 on 1.4.3 (garments.c) and +0x170 on 1.2.1 (main+0x2a411d4).
        // [skel + 0] is ResSkeleton (+8 = bone name dictionary), [skel + 0x20] is the 64-byte bone matrix array.
        const uint32_t skel_off = (rt_game_version == 143) ? 0x110u : 0x170u;
        for (uint32_t m = 0; list >= 0x100000000ull && m < mcount; m++) {
            uint64_t entry = read_ptr(list + 8ull * m);
            uint64_t unit = entry >= 0x100000000ull ? read_ptr(entry) : 0;
            uint64_t skel = unit >= 0x100000000ull ? read_ptr(unit + skel_off) : 0;
            uint64_t res_skel = skel >= 0x100000000ull ? read_ptr(skel) : 0;
            uint64_t dict = res_skel >= 0x100000000ull ? read_ptr(res_skel + 8) : 0;
            uint32_t bcount = 0;
            if (dict < 0x100000000ull || !read_guest(dict + 4, &bcount, 4) || bcount < 8 || bcount > 1024) continue;
            if (cache.dict != dict || cache.count != bcount) {
                int32_t hi = -1, ni = -1, ri = -1;
                if (mem_guest_readable(dict + 32, (size_t)bcount * 16u)) {
                    for (uint32_t i = 0; i < bcount && (hi < 0 || ni < 0 || ri < 0); i++) {
                        uint64_t key = 0;
                        memcpy(&key, (const void *)(uintptr_t)(dict + 32 + 16ull * i), 8);
                        if (key < 0x100000000ull || !mem_guest_readable(key, 8)) continue;
                        uint16_t len = 0;
                        memcpy(&len, (const void *)(uintptr_t)key, 2);
                        if (len == 4) {
                            const char *s = (const char *)(uintptr_t)(key + 2);
                            if (hi < 0 && !memcmp(s, "Head", 4)) hi = (int32_t)i;
                            else if (ni < 0 && !memcmp(s, "Neck", 4)) ni = (int32_t)i;
                            else if (ri < 0 && !memcmp(s, "Root", 4)) ri = (int32_t)i;
                        }
                    }
                }
                if (hi < 0 && ni < 0) continue;
                cache.dict = dict;
                cache.count = bcount;
                cache.head_idx = hi;
                cache.neck_idx = ni;
                cache.root_idx = ri >= 0 ? ri : 0;
            }
            int32_t idx = cache.head_idx >= 0 ? cache.head_idx : cache.neck_idx;
            if (idx < 0 || (uint32_t)idx >= bcount || (uint32_t)cache.root_idx >= bcount) continue;
            uint64_t matrices = read_ptr(skel + 0x20);
            float *hcol = pose + 12, rcol[4];
            if (matrices < 0x100000000ull ||
                !read_guest(matrices + 64ull * (uint64_t)idx, pose, 16 * sizeof(float)) ||
                !read_guest(matrices + 64ull * (uint64_t)cache.root_idx + 48ull, rcol, 16))
                continue;
            if (!isfinite(hcol[0]) || !isfinite(hcol[1]) || !isfinite(hcol[2]) ||
                !isfinite(rcol[0]) || !isfinite(rcol[1]) || !isfinite(rcol[2]))
                continue;
            // Express Head relative to Root so any world-origin rebasing in the skeleton cancels cleanly.
            double dx = (double)hcol[0] - (double)rcol[0];
            double dy = (double)hcol[1] - (double)rcol[1];
            double dz = (double)hcol[2] - (double)rcol[2];
            if (dx * dx + dy * dy + dz * dz > 9.0) continue;
            if (has_feet) {
                out[0] = (double)feet[0] + dx;
                out[1] = (double)feet[1] + dy;
                out[2] = (double)feet[2] + dz;
            } else {
                out[0] = hcol[0];
                out[1] = hcol[1];
                out[2] = hcol[2];
            }
            if (used_bone) *used_bone = (cache.head_idx >= 0) ? 1 : 2;
            return 1;
        }
    }

    // Fallback when skeleton is briefly unloaded (e.g. first frame after teleport/load): approximate eye height above feet.
    if (has_feet) {
        out[0] = feet[0];
        out[1] = feet[1] + 1.55;
        out[2] = feet[2];
        if (used_bone) *used_bone = 0;
        return 1;
    }
    return 0;
}

static int fp_context_allows(int ctx) {
    switch (ctx) {
    case INPUT_CAM_FREE_ROAM:
    case INPUT_CAM_VEHICLE:
    case INPUT_CAM_LOCK_ON:
    case INPUT_CAM_ABILITY:
        return 1;
    default:
        // Auto-yield on SCOPE (Purah Pad), AIM (bow), DISABLED (dialogue), MENU_WHEEL, UNCLASSIFIED (cutscenes).
        return 0;
    }
}

// Runtime state (accessed on the game camera thread).
static struct {
    int active;
    int logged_bone;
    int logged_lock;
    uint64_t cam;
    uint64_t lookat;
    double saved_eye[3];
    double saved_target[3];
    int lookat_dirty;
    float saved_fov;
    int has_fov;
    float saved_znear;
    int has_znear;
    uint64_t hidden_pcam;
    double heading[2];   // last horizontal view direction (x, z), for a straight-up or straight-down look
    int has_heading;
    float saved_up_offset[3];
    int has_up_offset;
} fp;

static _Atomic int fp_active_flag;

int first_person_available(void) {
    return (rt_game_version == 121 || rt_game_version == 143) && rt_patch_set("freecam") >= 0;
}
int first_person_active(void) { return atomic_load_explicit(&fp_active_flag, memory_order_relaxed); }

void first_person_toggle(void) {
    if (!first_person_available()) return;
    int next = !cfg_bool("TOTK_FIRST_PERSON");
    cfg_set("TOTK_FIRST_PERSON", next ? "1" : "0");
    cfg_save();   // the same setting as the Camera tab's row, so the choice outlives the session
    rt_log("first_person: %s by the hotkey", next ? "on" : "off");
    menu_toast(next ? UI_FIRST_PERSON_ON : UI_FIRST_PERSON_OFF, 1500);
}

static void ensure_camera_hook(int enabled) {
    if (!enabled) return;
    static int freecam_set = -2;
    if (freecam_set == -2) freecam_set = rt_patch_set("freecam");
    if (freecam_set >= 0 && !rt_patch_enabled(freecam_set)) rt_patch_switch(freecam_set, 1);
}

static void restore_lookat(void) {
    if (!fp.lookat_dirty || !fp.lookat) return;
    if (mem_guest_readable(fp.lookat + FP_LOOKAT_EYE_F, FP_LOOKAT_SPAN)) {
        float ef[3] = {(float)fp.saved_eye[0], (float)fp.saved_eye[1], (float)fp.saved_eye[2]};
        float af[3] = {(float)fp.saved_target[0], (float)fp.saved_target[1], (float)fp.saved_target[2]};
        memcpy((void *)(uintptr_t)(fp.lookat + FP_LOOKAT_EYE_F), ef, sizeof ef);
        memcpy((void *)(uintptr_t)(fp.lookat + FP_LOOKAT_AT_F), af, sizeof af);
        memcpy((void *)(uintptr_t)(fp.lookat + FP_LOOKAT_EYE_D), fp.saved_eye, sizeof fp.saved_eye);
        memcpy((void *)(uintptr_t)(fp.lookat + FP_LOOKAT_AT_D), fp.saved_target, sizeof fp.saved_target);
    }
    fp.lookat_dirty = 0;
}

static void restore_player_alpha(void) {
    if (!fp.hidden_pcam) return;
    if (mem_guest_readable(fp.hidden_pcam + FP_PCAM_ALPHA_OVR, 0x34)) {
        float off = -1.0f;
        uint8_t zero = 0;
        memcpy((void *)(uintptr_t)(fp.hidden_pcam + FP_PCAM_ALPHA_OVR), &off, sizeof off);
        memcpy((void *)(uintptr_t)(fp.hidden_pcam + FP_PCAM_HIDE_CNT), &zero, sizeof zero);
    }
    fp.hidden_pcam = 0;
}

static void restore_up_offset(uint64_t cam) {
    if (!fp.has_up_offset) return;
    memcpy((void *)(uintptr_t)(cam + FP_OFF_UP_OFFSET), fp.saved_up_offset, sizeof fp.saved_up_offset);
    fp.has_up_offset = 0;
}

// The player skeleton's local +Y points through the face and +X points up. Remove bone scale
// and reject degenerate poses before changing either the view direction or the camera's up vector.
static int lock_to_head(uint64_t cam, const float pose[16], double dir[3]) {
    double f[3] = {pose[4], pose[5], pose[6]};
    double u[3] = {pose[0], pose[1], pose[2]};
    double len = sqrt(f[0]*f[0] + f[1]*f[1] + f[2]*f[2]);
    if (!isfinite(len) || len < 1e-5) return 0;
    for (int i = 0; i < 3; i++) f[i] /= len;
    double dot = f[0]*u[0] + f[1]*u[1] + f[2]*u[2];
    for (int i = 0; i < 3; i++) u[i] -= dot * f[i];
    len = sqrt(u[0]*u[0] + u[1]*u[1] + u[2]*u[2]);
    if (!isfinite(len) || len < 1e-5) return 0;

    // CameraComponent adds this offset to its own up vector, as in runtime/freecam.c drive.
    float up[3], offset[3];
    memcpy(up, (const void *)(uintptr_t)(cam + FP_OFF_UP), sizeof up);
    for (int i = 0; i < 3; i++) {
        if (!isfinite(up[i])) return 0;
        offset[i] = (float)(u[i] / len) - up[i];
    }
    if (!fp.has_up_offset) {
        memcpy(fp.saved_up_offset, (const void *)(uintptr_t)(cam + FP_OFF_UP_OFFSET), sizeof fp.saved_up_offset);
        fp.has_up_offset = 1;
    }
    if (offset[0] == 0 && offset[1] == 0 && offset[2] == 0) offset[1] = 1e-6f;
    memcpy((void *)(uintptr_t)(cam + FP_OFF_UP_OFFSET), offset, sizeof offset);
    memcpy(dir, f, sizeof f);
    return 1;
}

static void restore_cam(uint64_t cam) {
    if (cam && fp.cam == cam && mem_guest_readable(cam + FP_OFF_EYE, FP_CAM_SPAN)) {
        restore_up_offset(cam);
        double zeros[3] = {0.0, 0.0, 0.0};
        memcpy((void *)(uintptr_t)(cam + FP_OFF_EYE_OVERRIDE), zeros, sizeof zeros);
        memcpy((void *)(uintptr_t)(cam + FP_OFF_TARGET_OVERRIDE), zeros, sizeof zeros);
        if (fp.has_fov) memcpy((void *)(uintptr_t)(cam + FP_OFF_FOV), &fp.saved_fov, sizeof fp.saved_fov);
        if (fp.has_znear) memcpy((void *)(uintptr_t)(cam + FP_OFF_ZNEAR), &fp.saved_znear, sizeof fp.saved_znear);
    }
    restore_lookat();
    restore_player_alpha();
    fp.active = 0;
    fp.cam = 0;
    fp.has_fov = 0;
    fp.has_znear = 0;
    fp.has_heading = 0;
    fp.has_up_offset = 0;
    atomic_store_explicit(&fp_active_flag, 0, memory_order_relaxed);
}

void first_person_before_camera_step(void) {
    FpCfg cfg = read_fp_cfg();
    ensure_camera_hook(cfg.enabled);
    restore_lookat();
}

void first_person_on_orbit(uint64_t player_cam) {
    restore_lookat();
    FpCfg cfg = read_fp_cfg();
    if (cfg.enabled && cfg.hide_player && fp.active && player_cam &&
        mem_guest_readable(player_cam + FP_PCAM_ALPHA_OVR, 0x34)) {
        float zero_alpha = 0.0f;
        uint8_t hide_cnt = 4;
        memcpy((void *)(uintptr_t)(player_cam + FP_PCAM_ALPHA_OVR), &zero_alpha, sizeof zero_alpha);
        memcpy((void *)(uintptr_t)(player_cam + FP_PCAM_HIDE_CNT), &hide_cnt, sizeof hide_cnt);
        fp.hidden_pcam = player_cam;
    } else if (fp.hidden_pcam) {
        restore_player_alpha();
    }
}

void first_person_yield(uint64_t cam) {
    if (fp.active || fp.cam || fp.lookat_dirty || fp.hidden_pcam) {
        restore_cam(fp.cam ? fp.cam : cam);
    }
}

void first_person_camera_hook(uint64_t cam) {
    FpCfg cfg = read_fp_cfg();
    int ctx = input_camera_context();
    if (!cfg.enabled || !fp_context_allows(ctx)) {
        first_person_yield(cam);
        return;
    }
    if (!mem_guest_readable(cam + FP_OFF_EYE, FP_CAM_SPAN)) return;

    double game_eye[3], game_target[3];
    memcpy(game_eye, (const void *)(uintptr_t)(cam + FP_OFF_EYE), sizeof game_eye);
    memcpy(game_target, (const void *)(uintptr_t)(cam + FP_OFF_TARGET), sizeof game_target);
    // Skip uninitialized default camera (0,0,10 -> 0,0,0) and non-player cameras far from Link.
    if (game_eye[0] == 0.0 && game_eye[1] == 0.0 && game_eye[2] == 10.0 &&
        game_target[0] == 0.0 && game_target[1] == 0.0 && game_target[2] == 0.0)
        return;

    double head[3];
    float pose[16];
    int used_bone = 0;
    if (!fp_head_bone_pos(head, &used_bone, pose)) {
        if (fp.active) restore_cam(cam);
        return;
    }

    // Only drive the main player camera (whose target is within 12 m of Link's head).
    double tdx = game_target[0] - head[0], tdy = game_target[1] - head[1], tdz = game_target[2] - head[2];
    if (tdx * tdx + tdy * tdy + tdz * tdz > 144.0) return;

    double dx = game_target[0] - game_eye[0];
    double dy = game_target[1] - game_eye[1];
    double dz = game_target[2] - game_eye[2];
    double len = sqrt(dx * dx + dy * dy + dz * dz);
    if (len < 1e-4 || !isfinite(len)) return;
    double dir[3] = {dx / len, dy / len, dz / len};

    // Save camera baseline on first activation or camera-component switch.
    if (!fp.active || fp.cam != cam) {
        if (fp.active && fp.cam != cam) restore_cam(fp.cam);
        fp.cam = cam;
        float fov_rad = 0.0f, znear = 0.0f;
        memcpy(&fov_rad, (const void *)(uintptr_t)(cam + FP_OFF_FOV), sizeof fov_rad);
        memcpy(&znear, (const void *)(uintptr_t)(cam + FP_OFF_ZNEAR), sizeof znear);
        fp.saved_fov = fov_rad;
        fp.has_fov = (fov_rad > 0.1f && fov_rad < 2.8f);
        fp.saved_znear = znear;
        fp.has_znear = (znear > 0.001f && znear < 10.0f);
        fp.active = 1;
        atomic_store_explicit(&fp_active_flag, 1, memory_order_relaxed);
    }

    int locked = cfg.view == FP_VIEW_HEAD && used_bone && lock_to_head(cam, pose, dir);
    if (locked) {
        if (!fp.logged_lock) {
            fp.logged_lock = 1;
            rt_log("first_person: view locked to the head (forward %.2f %.2f %.2f)", dir[0], dir[1], dir[2]);
        }
    } else {
        restore_up_offset(cam);
    }

    if (!fp.logged_bone && used_bone) {
        fp.logged_bone = 1;
        double pitch_deg = asin(fmax(-1.0, fmin(1.0, dir[1]))) * 180.0 / M_PI;
        rt_log("first_person: mounted on Link's %s bone (%.2f %.2f %.2f) pitch=%.1f deg ctx=%d",
               used_bone == 1 ? "Head" : "Neck", head[0], head[1], head[2], pitch_deg, ctx);
    }

    // Save true 3rd-person eye/target + LookAtCamera pointer so first_person_before_camera_step() restores them
    // before next frame's FreeOrbit reads the camera.
    uint64_t link = read_ptr(cam + FP_OFF_LINK);
    uint64_t lookat = link ? read_ptr(link + 8) : 0;
    memcpy(fp.saved_eye, game_eye, sizeof fp.saved_eye);
    memcpy(fp.saved_target, game_target, sizeof fp.saved_target);
    fp.lookat = lookat;
    fp.lookat_dirty = (lookat != 0);

    // Place the eye from the heading (yaw) only, never along the full view direction: moving it along a pitched-down
    // view direction turns the forward offset into a downward one, and at a steep downward look the eye sinks below
    // the Head bone into Link's neck and chest (the camera then shows the inside of the body).
    // The eye also moves further forward the further the camera looks down (FP_DOWN_CLEAR_M at straight down) so the
    // view clears the chin, collar and chest instead of starting inside them.
    double down = dir[1] < 0.0 ? -dir[1] : 0.0;
    double hx = dir[0], hz = dir[2];
    double hlen = sqrt(hx * hx + hz * hz);
    if (hlen > 1e-3) {
        hx /= hlen;
        hz /= hlen;
    } else if (fp.has_heading) {
        // Looking straight up or down the heading is undefined: keep last frame's.
        hx = fp.heading[0];
        hz = fp.heading[1];
    } else {
        hx = 0.0;
        hz = 0.0;
    }
    fp.heading[0] = hx;
    fp.heading[1] = hz;
    fp.has_heading = (hx != 0.0 || hz != 0.0);
    double fwd = cfg.forward_m + FP_DOWN_CLEAR_M * down;
    double up = cfg.height_m;
    // A negative height offset puts the eye in the neck: while looking down, raise it back towards the Head bone so a
    // low eye still looks over the chest instead of from inside it.
    if (up < 0.0) up *= 1.0 - down;
    double fp_eye[3] = {
        head[0] + hx * fwd,
        head[1] + up,
        head[2] + hz * fwd,
    };
    double fp_target[3] = {
        fp_eye[0] + dir[0] * FP_TARGET_M,
        fp_eye[1] + dir[1] * FP_TARGET_M,
        fp_eye[2] + dir[2] * FP_TARGET_M,
    };

    memcpy((void *)(uintptr_t)(cam + FP_OFF_EYE_OVERRIDE), fp_eye, sizeof fp_eye);
    memcpy((void *)(uintptr_t)(cam + FP_OFF_TARGET_OVERRIDE), fp_target, sizeof fp_target);

    if (cfg.fov_deg > 1.0) {
        float rad = (float)(cfg.fov_deg * M_PI / 180.0);
        memcpy((void *)(uintptr_t)(cam + FP_OFF_FOV), &rad, sizeof rad);
    } else if (fp.has_fov) {
        memcpy((void *)(uintptr_t)(cam + FP_OFF_FOV), &fp.saved_fov, sizeof fp.saved_fov);
    }

    if (fp.has_znear) {
        // The hide leaves Link's hair locks, which hang in front of the face and swing on turns; a view locked to the
        // face looks straight along them, so the lock clips the near 16 cm.
        float zn = cfg.hide_player ? (locked ? 0.16f : 0.08f) : 0.25f;
        // Without the hide the larger near clip keeps Link's own face out of view; looking down the face is behind
        // the eye, so blend towards a small near clip that does not cut into the chest.
        zn += (FP_DOWN_ZNEAR - zn) * (float)down;
        memcpy((void *)(uintptr_t)(cam + FP_OFF_ZNEAR), &zn, sizeof zn);
    }
}

// Follow Link's facing (first_person_view = facing).
//
// The view is not taken over: the follow adds a small yaw to the game's own orbit each step (mouse_orbit.c
// mouse_orbit_angles), the same place the direct mouse turns it, so mouse and stick look, camera collision and the
// drift-free first-person mount all keep working. The pull is an exponential ease toward Link's facing:
//   - it scales with Link's horizontal speed (none while he stands, full from FOLLOW_FULL_MPS), so a player standing
//     still can look around freely;
//   - it waits FOLLOW_HOLD_S after the player turns the camera, so looking around while running is not fought;
//   - it leaves a facing more than FOLLOW_MAX_DEG away alone: running back toward the camera would otherwise turn the
//     view, which turns "back" with it, and the view would spin;
//   - running sideways turns the view steadily toward that side, which is what steering by facing means here.
// Link's facing is the actor's world rotation (Matrix33f, actor + 0x2c0, docs: notes first-person-anchors.md
// section E), local +Z in world space; only its horizontal part is used.
#define FOLLOW_MIN_MPS 0.4
#define FOLLOW_FULL_MPS 2.0
#define FOLLOW_HOLD_S 1.0
#define FOLLOW_MAX_DEG 120.0
#define FP_ACTOR_POS 0x2b4
#define FP_ACTOR_ROT 0x2c0

static struct {
    uint64_t last_ns;
    uint64_t hold_until_ns;
    float last_pos[3];
    int has_pos;
    double speed;          // smoothed horizontal speed, m/s
    int checked;           // the facing has been compared against the motion once (log)
} follow;

// Link's horizontal facing (unit x, z). 0 when the actor or its rotation is not readable.
static int link_facing(uint64_t actor, double out[2]) {
    float m[9];
    if (!actor || !read_guest(actor + FP_ACTOR_ROT, m, sizeof m)) return 0;
    // sead::Matrix33f is row-major: the local +Z axis in world space is column 2 (checked in game on 1.2.1: it agrees
    // with Link's running direction at 1.00, row 2 at -0.93).
    double fx = m[2], fz = m[8];
    double len = sqrt(fx * fx + fz * fz);
    if (!isfinite(len) || len < 0.2) return 0;   // facing straight up or down (or not a rotation)
    out[0] = fx / len;
    out[1] = fz / len;
    return 1;
}

float first_person_follow_yaw(int player_turned, int game_drives) {
    FpCfg cfg = read_fp_cfg();
    uint64_t now = plat_now_ns();
    double dt = follow.last_ns ? (double)(now - follow.last_ns) * 1e-9 : 0.0;
    follow.last_ns = now;
    if (!cfg.enabled || cfg.view != FP_VIEW_FACING || !fp.active || !fp.has_heading || !fp_context_allows(input_camera_context())) {
        follow.has_pos = 0;
        follow.speed = 0.0;
        return 0.0f;
    }
    if (player_turned) follow.hold_until_ns = now + (uint64_t)(FOLLOW_HOLD_S * 1e9);

    uint64_t actor = frame_player_actor();
    float pos[3];
    if (!actor || !read_guest(actor + FP_ACTOR_POS, pos, sizeof pos) || !isfinite(pos[0]) || !isfinite(pos[2])) {
        follow.has_pos = 0;
        return 0.0f;
    }
    // A step longer than 0.25 s (a pause, a load) or a jump over 5 m (a teleport) restarts the speed estimate.
    if (follow.has_pos && dt > 1e-4 && dt < 0.25) {
        double vx = pos[0] - follow.last_pos[0], vz = pos[2] - follow.last_pos[2];
        double d = sqrt(vx * vx + vz * vz);
        if (d < 5.0) {
            double v = d / dt;
            double a = 1.0 - exp(-dt / 0.15);   // speed smoothing, 150 ms
            follow.speed += (v - follow.speed) * a;
            double face[2];
            if (!follow.checked && v > 2.5 && link_facing(actor, face)) {
                // Once per session: how well the facing read agrees with the way Link runs (about 1 expected).
                follow.checked = 1;
                rt_log("first_person: follow reads Link's facing from his rotation; agreement with his motion %.2f",
                       (face[0] * vx + face[1] * vz) / d);
            }
        } else {
            follow.speed = 0.0;
        }
    } else {
        follow.speed = 0.0;
    }
    memcpy(follow.last_pos, pos, sizeof pos);
    follow.has_pos = 1;

    if (game_drives || now < follow.hold_until_ns || dt <= 0.0 || dt > 0.25) return 0.0f;
    double w = (follow.speed - FOLLOW_MIN_MPS) / (FOLLOW_FULL_MPS - FOLLOW_MIN_MPS);
    if (w <= 0.0) return 0.0f;
    if (w > 1.0) w = 1.0;
    double face[2];
    if (!link_facing(actor, face)) return 0.0f;
    // Signed angle from the view's heading to Link's facing, positive when the facing is to the view's left. The left
    // of a horizontal heading (x, z) with Y up is (z, -x); a positive orbit yaw turns the view left (the direct mouse
    // turns right with a negative yaw: mouse_direct.c camera_input, angle[0] = -dx * ...).
    double cx = fp.heading[0], cz = fp.heading[1];
    double ahead = face[0] * cx + face[1] * cz;
    double left = face[0] * cz - face[1] * cx;
    double deg = atan2(left, ahead) * 180.0 / M_PI;
    if (fabs(deg) > FOLLOW_MAX_DEG) return 0.0f;
    double step = deg * w * (1.0 - exp(-dt / cfg.follow_s));
    return isfinite(step) ? (float)step : 0.0f;
}
