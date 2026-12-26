// Free camera look: while the free camera is on, the player looks at it (setting freecam_player_look: off, eyes, or
// head, which turns the head and the eyes).
//
// freecam_hook (freecam.c) calls photo_look_frame from the camera component update, once per camera component and
// frame. It eases the look toward the camera: the head up to 45 deg to the side and 20 deg up or down, over about half
// a second, and the eyes cover the rest up to 13 deg to the side, 8 up and 6 down, over a quarter of a second, so the
// eyes lead and the head follows. With the camera behind the player (more than 115 deg off the facing) both ease back
// to straight ahead, and turn again once it is less than 105 deg off; also when the free camera stops.
//
// Eyes: the face rig is skinned from the skeleton's world matrices after the camera update, so turning the Eyeball_L /
// Eyeball_R world matrices here turns the eyes on screen. ZGW's eye is not a ball around its bone but a shallow shell
// whose bone sits at the front: turned about the bone, one side of it comes out through the eyelids. It is turned about
// the centre of the shell's own curve instead (eye_centre), so it slides along itself behind the lids. Models
// without those bones (vanilla Link draws his eyes as a texture) are left alone.
//
// Head: the head mesh, hair and armour pieces take their matrices from the skeleton pass before the camera update, so
// a world-matrix write here reaches only the face. The head turn is done at the entry of that pass instead
// (head_pass_hook, patch set photolook), where the animation's local poses for the frame are final.
//
// Skeleton (first model unit of the player's model component, as runtime/first_person.c walks it):
//   skel = unit + 0x170 (1.2.1) / + 0x110 (1.4.3); [skel] the ResSkeleton, +8 its bone-name dictionary, +0x10 its
//   bone records (0x58 bytes, the parent index at +0x22).
//   [skel + 0x18] local poses, 0x60 bytes per bone; [skel + 0x20] world matrices, 64 bytes per bone: the bone's three
//   axes at +0x00 / +0x10 / +0x20 and its position at +0x30. The axes are world-aligned; positions are relative to an
//   origin that moves with the model, so a world position is the bone's offset from the root bone placed at the
//   actor's position (actor + 0x2b4), as in first_person.c.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "garments.h"   // frame_player_actor (frame_rate.c)
#include "host.h"
#include "photo_look.h"
#include "platform/platform.h"

#define DEG ((float)(M_PI / 180.0))

// The eyes' limits are where ZGW's eye shell still fills the opening between the lids; further round its rim shows.
enum { EYE_YAW_MAX_DEG = 13, EYE_UP_MAX_DEG = 8, EYE_DOWN_MAX_DEG = 6 };
enum { BEHIND_ON_DEG = 115, BEHIND_OFF_DEG = 105 };
enum { HEAD_YAW_MAX_DEG = 45, HEAD_PITCH_MAX_DEG = 20 };
static const float EASE_S = 0.25f, HEAD_EASE_S = 0.45f;

enum { MODE_OFF, MODE_EYES, MODE_HEAD };

static uint64_t rd64(uint64_t a) {
    uint64_t v = 0;
    if (a && mem_guest_readable(a, 8)) memcpy(&v, (const void *)(uintptr_t)a, 8);
    return v;
}

// The setting: off, eyes, or head (head and eyes). Head switches the patch set of the skeleton pass on (recomp
// patches-v121.txt and patches-v143.txt, set photolook); a game version without the set keeps the eyes only.
static int setting_mode(void) {
    static unsigned seen = ~0u;
    static int value, set = -2;
    unsigned v = cfg_version();
    if (v != seen) {
        const char *s = cfg_value("TOTK_FREECAM_PLAYER_LOOK");
        value = !s ? MODE_OFF : !strcmp(s, "head") ? MODE_HEAD : !strcmp(s, "eyes") ? MODE_EYES : MODE_OFF;
        if (set == -2) set = rt_patch_set("photolook");
        if (value == MODE_HEAD && set < 0) value = MODE_EYES;
        if (set >= 0) rt_patch_switch(set, value == MODE_HEAD);
        seen = v;
    }
    return value;
}

static int bone_index(uint64_t dict, uint32_t n, const char *want) {
    size_t wl = strlen(want);
    for (uint32_t i = 0; i < n; i++) {
        uint64_t key = rd64(dict + 32 + 16ull * i);
        uint16_t len = 0;
        if (!key || !mem_guest_readable(key, 2 + wl)) continue;
        memcpy(&len, (const void *)(uintptr_t)key, 2);
        if (len == wl && !memcmp((const char *)(uintptr_t)(key + 2), want, wl)) return (int)i;
    }
    return -1;
}

enum { B_HEAD, B_EYE_L, B_EYE_R, B_COUNT };

// The centre of the curve of ZGW's eye shells in the eyeball bones' own axes (x up, y forward, z to the player's left),
// metres: a sphere fitted to the vertices, 4.9 cm in radius. The shell is no exact sphere, so it also moves back a
// little as it turns (metres per radian), which keeps the last millimetre of its edge behind the lids.
static const float eye_centre[B_COUNT][3] = {[B_EYE_L] = {0.0016f, -0.045f, -0.0156f},
                                             [B_EYE_R] = {0.0016f, -0.045f, 0.0156f}};
static const float EYE_BACK = 0.007f;

// The player's world matrices and the indices of Head and the eyeballs (cached per bone dictionary). 0 when the
// skeleton cannot be read (loading, model swap) or has no eyeballs.
static uint64_t found_skel;   // the skeleton and the Head's parent bone of the last find_bones
static int found_parent = -1;
static int found_shells;      // it is ZGW's: the eyes are shells and turn about eye_centre, other models' about the bone

static int find_bones(uint64_t actor, uint64_t *mats, int idx[B_COUNT]) {
    static uint64_t cdict;
    static uint32_t cn;
    static int cidx[B_COUNT];
    uint64_t comps = rd64(actor + 0x228), comp = comps ? rd64(comps + 8) : 0, model = comp ? rd64(comp + 0x28) : 0;
    uint64_t list = model ? rd64(model + 0x28) : 0, unit = list ? rd64(rd64(list)) : 0;
    uint64_t skel = unit ? rd64(unit + (rt_game_version == 143 ? 0x110 : 0x170)) : 0, rs = skel ? rd64(skel) : 0;
    uint64_t dict = rs ? rd64(rs + 8) : 0;
    uint32_t n = 0;
    if (!dict || !mem_guest_readable(dict + 4, 4)) return 0;
    memcpy(&n, (const void *)(uintptr_t)(dict + 4), 4);
    if (n < 8 || n > 4096) return 0;
    if (dict != cdict || n != cn) {
        if (!mem_guest_readable(dict + 32, n * 16u)) return 0;
        static const char *const names[B_COUNT] = {"Head", "Eyeball_L", "Eyeball_R"};
        for (int b = 0; b < B_COUNT; b++) cidx[b] = bone_index(dict, n, names[b]);
        found_shells = bone_index(dict, n, "ZGW_Throat_Root") >= 0;
        cdict = dict, cn = n;
        rt_log("photo_look: skeleton of %u bones, head %d, eyes %d %d", n, cidx[B_HEAD], cidx[B_EYE_L], cidx[B_EYE_R]);
    }
    if (cidx[B_HEAD] < 0 || (cidx[B_EYE_L] < 0 && cidx[B_EYE_R] < 0)) return 0;
    *mats = rd64(skel + 0x20);
    if (!*mats || !mem_guest_readable(*mats, n * 64u)) return 0;
    memcpy(idx, cidx, sizeof cidx);
    found_skel = skel;
    {   // the Head's parent (ResBone +0x22)
        uint64_t res = rd64(rs + 0x10);
        int16_t par = -1;
        if (res && mem_guest_readable(res + 0x58ull * cidx[B_HEAD] + 0x22, 2))
            memcpy(&par, (const void *)(uintptr_t)(res + 0x58ull * cidx[B_HEAD] + 0x22), 2);
        found_parent = par >= 0 && par < (int)n ? par : -1;
    }
    return 1;
}

// Rotation by angle a about the unit axis k (Rodrigues), as m[row][col] acting on column vectors.
static void axis_angle(float m[3][3], const float k[3], float a) {
    float c = cosf(a), s = sinf(a), t = 1 - c;
    m[0][0] = c + t * k[0] * k[0], m[0][1] = t * k[0] * k[1] - s * k[2], m[0][2] = t * k[0] * k[2] + s * k[1];
    m[1][0] = t * k[1] * k[0] + s * k[2], m[1][1] = c + t * k[1] * k[1], m[1][2] = t * k[1] * k[2] - s * k[0];
    m[2][0] = t * k[2] * k[0] - s * k[1], m[2][1] = t * k[2] * k[1] + s * k[0], m[2][2] = c + t * k[2] * k[2];
}

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

// ---- The head turn. The skeleton's world-matrix pass (1.2.1 main+0x80f2c, a virtual method; x0 the skeleton, [x0+0x18]
// its local poses of 0x60 bytes: flags at +0, the rotation as three 16-byte columns at +0x20, the translation at +0x50;
// [x0+0x20] the world matrices, 64 bytes, columns likewise) runs over the bones parent first. At its entry the animation
// has written this frame's local poses, so turning the Head's local rotation there turns the head, and the pass carries
// it to everything under the Head: the face rig, the eyes, the hair and the armour pieces, which copy the matrices
// after the pass. The camera hook (photo_look_frame) publishes the turn as a world rotation; the hook makes it local
// with the parent's world rotation of the frame before (L' = P^-1 Rw P L), so the pivot is the head's own joint.
static struct {
    float rw[2][9];      // the world rotation, row major, double buffered
    volatile int cur;    // which buffer is complete
    volatile int on;
    volatile uint64_t skel;
    volatile int head, parent;
} hk = {.head = -1, .parent = -1};

static struct {   // the last local rotation the hook wrote, and the one it replaced
    uint64_t addr;
    float orig[12], wrote[12];
} hk_last;

static void inv3(const float m[3][3], float o[3][3]) {
    float a = m[0][0], b = m[0][1], c = m[0][2], d = m[1][0], e = m[1][1], f = m[1][2], g = m[2][0], h = m[2][1],
          i = m[2][2];
    float A = e * i - f * h, B = -(d * i - f * g), C = d * h - e * g, det = a * A + b * B + c * C;
    if (!(fabsf(det) > 1e-12f)) det = 1;
    float r = 1 / det;
    o[0][0] = A * r, o[0][1] = -(b * i - c * h) * r, o[0][2] = (b * f - c * e) * r;
    o[1][0] = B * r, o[1][1] = (a * i - c * g) * r, o[1][2] = -(a * f - c * d) * r;
    o[2][0] = C * r, o[2][1] = -(a * h - b * g) * r, o[2][2] = (a * e - b * d) * r;
}

static void head_pass_hook(Cpu *c) {
    uint64_t skel = c->x[0];
    if (skel != hk.skel || !skel) return;
    int head = hk.head, parent = hk.parent;
    uint64_t locals = rd64(skel + 0x18), mats = rd64(skel + 0x20);
    if (head < 0 || !locals || !mats || !mem_guest_readable(locals + 0x60ull * head, 0x60)) return;
    float *L = (float *)(uintptr_t)(locals + 0x60ull * head + 0x20);
    float cur[12];
    memcpy(cur, L, sizeof cur);
    int stale = hk_last.addr == (uint64_t)(uintptr_t)L && !memcmp(cur, hk_last.wrote, sizeof cur);
    if (stale) memcpy(cur, hk_last.orig, sizeof cur);   // not animated since: start from what the animation gave
    uint32_t flags;
    memcpy(&flags, (const void *)(uintptr_t)(locals + 0x60ull * head), 4);
    if (!hk.on || (~flags & 0xc000000u) == 0 || parent < 0 || !mem_guest_readable(mats + 64ull * parent, 64)) {
        if (stale) memcpy(L, cur, sizeof cur), hk_last.addr = 0;   // off: put back what the animation gave
        return;
    }
    int b = hk.cur;
    float rw[3][3], pm[3][3], pi[3][3], t[3][3], m[3][3];
    memcpy(rw, hk.rw[b], sizeof rw);
    const float *w = (const float *)(uintptr_t)(mats + 64ull * parent);
    for (int r = 0; r < 3; r++)
        for (int k = 0; k < 3; k++) pm[r][k] = w[4 * k + r];
    inv3(pm, pi);
    for (int r = 0; r < 3; r++)
        for (int k = 0; k < 3; k++) t[r][k] = rw[r][0] * pm[0][k] + rw[r][1] * pm[1][k] + rw[r][2] * pm[2][k];
    for (int r = 0; r < 3; r++)
        for (int k = 0; k < 3; k++) m[r][k] = pi[r][0] * t[0][k] + pi[r][1] * t[1][k] + pi[r][2] * t[2][k];
    float out[12];
    for (int col = 0; col < 3; col++) {
        for (int r = 0; r < 3; r++)
            out[4 * col + r] = m[r][0] * cur[4 * col] + m[r][1] * cur[4 * col + 1] + m[r][2] * cur[4 * col + 2];
        out[4 * col + 3] = cur[4 * col + 3];
    }
    memcpy(L, out, sizeof out);
    hk_last.addr = (uint64_t)(uintptr_t)L;
    memcpy(hk_last.orig, cur, sizeof cur), memcpy(hk_last.wrote, out, sizeof out);
}

// The sites call the hook by the name of its guest address (recomp/patches.py @call): page +0xd70 on 1.2.1
// (main+0x472bd70) and on 1.4.3 (main+0x3adfd70)
void f_700472bd70(Cpu *c) { head_pass_hook(c); }
void f_7003adfd70(Cpu *c) { head_pass_hook(c); }

// What was last written to each eyeball, so a second call in the same frame (the hook can run for more than one
// camera component) does not turn the already turned matrix again.
static struct {
    uint64_t addr;
    float wrote[12];
} last[B_COUNT];


void photo_look_frame(Cpu *c, int on, const double eye[3]) {
    (void)c;
    static float yaw, pitch;   // the eyes' current turn, eased
    static float hyaw, hpitch;   // the head's, eased more slowly; the eyes cover the rest
    static int behind, active;
    static uint64_t prev_ns, on_ns;
    uint64_t now = plat_now_ns();
    // freecam_hook runs for every camera component the game updates and calls this with on = 0 for the ones the free
    // camera does not drive, in the same frame as the driven one: an "off" within 100 ms of an "on" is one of those.
    if (on && eye) on_ns = now;
    else if (on_ns && now - on_ns < 100000000ull) return;
    float dt = prev_ns ? clampf((float)((now - prev_ns) * 1e-9), 0.0f, 0.1f) : 0.0f;
    prev_ns = now;
    int mode = setting_mode(), look = on && eye && mode != MODE_OFF;
    if (!active && !look) return;

    uint64_t actor = frame_player_actor(), mats = 0;
    int idx[B_COUNT];
    if (!actor || !mem_guest_readable(actor + 0x2b4, 0x30) || !find_bones(actor, &mats, idx)) {
        active = 0, yaw = pitch = hyaw = hpitch = 0, hk.on = 0;
        return;
    }
    // Facing: the actor's local +Z in world space (column 2 of the row-major Matrix33f at actor + 0x2c0), level.
    float pos[3], rot[9];
    memcpy(pos, (const void *)(uintptr_t)(actor + 0x2b4), sizeof pos);
    memcpy(rot, (const void *)(uintptr_t)(actor + 0x2c0), sizeof rot);
    float f[3] = {rot[2], 0, rot[8]}, fl = sqrtf(f[0] * f[0] + f[2] * f[2]);
    if (!(fl > 1e-4f)) return;
    f[0] /= fl, f[2] /= fl;

    float want_yaw = 0, want_pitch = 0, want_hyaw = 0, want_hpitch = 0, ta = 0, tp = 0;
    int have = 0;
    if (look) {
        const float *hm = (const float *)(uintptr_t)(mats + 64ull * idx[B_HEAD]), *rm = (const float *)(uintptr_t)mats;
        float d[3] = {(float)eye[0] - (pos[0] + hm[12] - rm[12]), (float)eye[1] - (pos[1] + hm[13] - rm[13]),
                      (float)eye[2] - (pos[2] + hm[14] - rm[14])};
        float dh = sqrtf(d[0] * d[0] + d[2] * d[2]);
        if (isfinite(dh) && dh > 0.05f) {
            // signed angle from the facing to the camera about world up, positive toward up x f = (f.z, 0, -f.x)
            float a = atan2f(f[2] * d[0] - f[0] * d[2], f[0] * d[0] + f[2] * d[2]);
            behind = behind ? fabsf(a) > BEHIND_OFF_DEG * DEG : fabsf(a) > BEHIND_ON_DEG * DEG;
            if (!behind) {
                ta = a, tp = atan2f(d[1], dh), have = 1;
                if (mode == MODE_HEAD) {
                    want_hyaw = clampf(ta, -HEAD_YAW_MAX_DEG * DEG, HEAD_YAW_MAX_DEG * DEG);
                    want_hpitch = clampf(tp, -HEAD_PITCH_MAX_DEG * DEG, HEAD_PITCH_MAX_DEG * DEG);
                }
            }
        }
    }
    float kh = 1 - expf(-dt / HEAD_EASE_S);
    hyaw += (want_hyaw - hyaw) * kh, hpitch += (want_hpitch - hpitch) * kh;
    if (have) {   // the eyes: what the head does not turn yet
        want_yaw = clampf(ta - hyaw, -EYE_YAW_MAX_DEG * DEG, EYE_YAW_MAX_DEG * DEG);
        want_pitch = clampf(tp - hpitch, -EYE_DOWN_MAX_DEG * DEG, EYE_UP_MAX_DEG * DEG);
    }
    float k = 1 - expf(-dt / EASE_S);
    yaw += (want_yaw - yaw) * k, pitch += (want_pitch - pitch) * k;
    int was = active;
    active = look || fabsf(yaw) + fabsf(pitch) + fabsf(hyaw) + fabsf(hpitch) > 0.05f * DEG;
    // the head's world rotation for the pass hook: pitch about the level side axis, then yaw about world up
    {
        float side[3] = {-f[2], 0, f[0]}, up[3] = {0, 1, 0}, p[3][3], y[3][3];
        axis_angle(p, side, hpitch);
        axis_angle(y, up, hyaw);
        int nb = !hk.cur;
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 3; j++) hk.rw[nb][3 * i + j] = y[i][0] * p[0][j] + y[i][1] * p[1][j] + y[i][2] * p[2][j];
        __atomic_store_n(&hk.cur, nb, __ATOMIC_RELEASE);
        hk.head = idx[B_HEAD], hk.parent = found_parent, hk.skel = found_skel;
        hk.on = active && fabsf(hyaw) + fabsf(hpitch) > 0.01f * DEG;
    }
    if (!active) {
        yaw = pitch = hyaw = hpitch = 0, hk.on = 0;
        memset(last, 0, sizeof last);
        rt_log("photo_look: eyes back to straight ahead");
        return;
    }
    if (!was) rt_log("photo_look: eyes follow the free camera");

    // The turn: pitch about the level axis f x up (positive raises the gaze), then yaw about world up.
    float side[3] = {-f[2], 0, f[0]}, up[3] = {0, 1, 0}, p[3][3], y[3][3], r[3][3];
    axis_angle(p, side, pitch);
    axis_angle(y, up, yaw);
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) r[i][j] = y[i][0] * p[0][j] + y[i][1] * p[1][j] + y[i][2] * p[2][j];
    for (int b = B_EYE_L; b <= B_EYE_R; b++) {
        if (idx[b] < 0) continue;
        float *m = (float *)(uintptr_t)(mats + 64ull * idx[b]);
        float cur[12];
        for (int ax = 0; ax < 3; ax++) memcpy(cur + 4 * ax, m + 4 * ax, 3 * sizeof(float)), cur[4 * ax + 3] = 0;
        if (last[b].addr == (uint64_t)(uintptr_t)m && !memcmp(cur, last[b].wrote, sizeof cur)) continue;
        if (found_shells) {   // the bone's position goes round the shell's centre: p' = p + o - r o, o from bone to centre
            float back = EYE_BACK * sqrtf(yaw * yaw + pitch * pitch), o[3];
            const float *e = eye_centre[b];
            for (int i = 0; i < 3; i++) o[i] = cur[i] * e[0] + cur[4 + i] * e[1] + cur[8 + i] * e[2];
            for (int i = 0; i < 3; i++)
                m[12 + i] += o[i] - (r[i][0] * o[0] + r[i][1] * o[1] + r[i][2] * o[2]) - cur[4 + i] * back;
        }
        for (int ax = 0; ax < 3; ax++) {   // each axis turned by r
            float v[3] = {m[4 * ax], m[4 * ax + 1], m[4 * ax + 2]};
            for (int i = 0; i < 3; i++) m[4 * ax + i] = r[i][0] * v[0] + r[i][1] * v[1] + r[i][2] * v[2];
        }
        for (int ax = 0; ax < 3; ax++) memcpy(last[b].wrote + 4 * ax, m + 4 * ax, 3 * sizeof(float)), last[b].wrote[4 * ax + 3] = 0;
        last[b].addr = (uint64_t)(uintptr_t)m;
    }
}
