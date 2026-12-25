// The game's per-frame uniform blocks under names (vk_frame.h).
#include "vk_frame.h"

#include <math.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "vk_skycolor.h"

void vk_frame_view_to_world(const VkFrame *f, const float v[3], float out[3]) {
    // The view rows are a rotation R and a translation: a direction goes back through R's transpose
    const float *m = f->view;
    out[0] = m[0] * v[0] + m[4] * v[1] + m[8] * v[2];
    out[1] = m[1] * v[0] + m[5] * v[1] + m[9] * v[2];
    out[2] = m[2] * v[0] + m[6] * v[1] + m[10] * v[2];
}

void vk_frame_tint(float hue, float amount, float rgb[3]) {
    for (int i = 0; i < 3; i++) {
        float d = fabsf(fmodf(hue - 120.0f * (float)i + 540.0f, 360.0f) - 180.0f);   // degrees from this channel's hue
        rgb[i] = 1.0f + (fminf(fmaxf(2.0f - d / 60.0f, 0.0f), 1.0f) - 1.0f) * amount;
    }
    // Luminance back to 1, so the tint changes the colour and not the brightness; a full blue may at most triple
    float y = 0.2126f * rgb[0] + 0.7152f * rgb[1] + 0.0722f * rgb[2], k = fminf(1.0f / fmaxf(y, 0.01f), 3.0f);
    for (int i = 0; i < 3; i++) rgb[i] *= k;
}

float vk_depth_near(float znear) {
    static int mode = -1;
    int m = __atomic_load_n(&mode, __ATOMIC_RELAXED);
    if (m < 0) m = rt_knob("DEPTH_NEAR", "1"), __atomic_store_n(&mode, m, __ATOMIC_RELAXED);
    return RT_KNOB_ON(m) && znear > 0.0f ? znear : 0.0f;
}

static void read_fog(const float *u, float o[6][4]) {
    double v = cfg_double("TOTK_FOG");   // the edit below is made in the snapshot, not in the guest memory read here
    float k = (float)((v < 0 ? 0 : v > 400 ? 400 : v) / 100.0);
    static const uint8_t row[3] = {VK_C9_FOG_NEAR, VK_C9_FOG_FAR, VK_C9_FOG_HEIGHT};
    for (int i = 0; i < 3; i++) {
        memcpy(o[2 * i], u + row[i] * 4, sizeof o[0]);
        o[2 * i][3] = fminf(o[2 * i][3] * k, 1.0f);
        vk_skycolor_fog(o[2 * i]);   // made in the snapshot too
        const float *r = u + (row[i] + 1) * 4, *h = u + 28 * 4;
        if (i < 2) o[2 * i + 1][0] = r[4] * k, o[2 * i + 1][1] = r[3], o[2 * i + 1][2] = r[5];
        else o[5][0] = h[0], o[5][1] = -h[1], o[5][2] = h[4];
    }
}

int vk_frame_read(uint64_t c4, uint64_t c9, VkFrame *f) {
    memset(f, 0, sizeof *f);
    if (!c4 || !mem_guest_readable(c4, VK_C4_BYTES)) return 0;
    const float *u = (const float *)(uintptr_t)c4;
    f->px = u[VK_C4_PROJ * 4], f->py = u[(VK_C4_PROJ + 1) * 4 + 1];
    float znear = u[VK_C4_NEAR_FAR * 4];
    f->zfar = u[VK_C4_NEAR_FAR * 4 + 1];
    if (!(f->px > 0) || !(f->py > 0) || !(f->zfar > 1)) return 0;
    f->znear = znear > 0.001f ? znear : 0.1f;
    memcpy(f->view, u + VK_C4_VIEW * 4, sizeof f->view);
    memcpy(f->view_proj, u + VK_C4_VIEW_PROJ * 4, sizeof f->view_proj);
    memcpy(f->proj, u + VK_C4_PROJ * 4, sizeof f->proj);
    memcpy(f->shadow_m, u + VK_C4_SHADOW * 4, sizeof f->shadow_m);
    memcpy(f->shadow_split, u + VK_C4_SHADOW_SPLIT * 4, sizeof f->shadow_split);
    // The camera's place is -R^T t, its forward direction R^T (0, 0, -1)
    const float *m = f->view;
    f->cam_world[0] = -(m[0] * m[3] + m[4] * m[7] + m[8] * m[11]);
    f->cam_world[1] = -(m[1] * m[3] + m[5] * m[7] + m[9] * m[11]);
    f->cam_world[2] = -(m[2] * m[3] + m[6] * m[7] + m[10] * m[11]);
    f->cam_fwd[0] = -m[8], f->cam_fwd[1] = -m[9], f->cam_fwd[2] = -m[10];
    // The first cascade's depth row points from the sun into the scene
    const float *d = f->shadow_m + 8;
    float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (l > 1e-6f) {
        f->sun_view[0] = -d[0] / l, f->sun_view[1] = -d[1] / l, f->sun_view[2] = -d[2] / l;
        f->sun_ok = 1;
    } else {
        f->sun_view[1] = 1;
    }
    vk_frame_view_to_world(f, f->sun_view, f->sun_world);
    l = sqrtf(f->sun_world[0] * f->sun_world[0] + f->sun_world[1] * f->sun_world[1] +
              f->sun_world[2] * f->sun_world[2]);
    if (l > 1e-6f) f->sun_world[0] /= l, f->sun_world[1] /= l, f->sun_world[2] /= l;
    f->sun_cube[0] = f->sun_world[0], f->sun_cube[1] = f->sun_world[1], f->sun_cube[2] = -f->sun_world[2];
    if (c9 && mem_guest_readable(c9, VK_C9_BYTES)) {
        memcpy(f->sun_color, (const float *)(uintptr_t)c9 + VK_C9_SUN_COLOR * 4, sizeof f->sun_color);
        read_fog((const float *)(uintptr_t)c9, f->fog);
        vk_skycolor_sun(f->sun_color);   // this reads guest memory, where the environment colour's change is not made
        memcpy(f->cave_tint, (const float *)(uintptr_t)c9 + VK_C9_CAVE_TINT * 4, sizeof f->cave_tint);
        f->light_ok = 1;
    }
    return f->ok = 1;
}

uint32_t vk_frame_env_bytes(void) { return RT_V143 ? VK_C13_BYTES_143 : VK_C13_BYTES; }

void vk_frame_read_env(uint64_t c13, VkFrame *f) {
    // Read in a village by day (2026-12-17); the Lightning Temple has 0.86 for the first
    static const float day[4] = {0.05f, 1.75f, 2.0f, 0.0f};
    memcpy(f->occ_curve, day, sizeof day);
    f->env_scale = 1.0f;
    if (c13 && mem_guest_readable(c13, vk_frame_env_bytes())) {
        const float *e = (const float *)(uintptr_t)c13;
        memcpy(f->occ_curve, e + (RT_V143 ? VK_C13_OCC_CURVE_143 : VK_C13_OCC_CURVE) * 4, sizeof f->occ_curve);
        const float scale = e[VK_C13_ENV_SCALE * 4];
        if (scale >= 0.0f && scale < 100.0f) f->env_scale = scale;   // false for a NaN too
        memcpy(f->char_amb, e + VK_C13_CHAR_AMB * 4, sizeof f->char_amb);
        f->char_amb_ok = 1;
        f->rain = fminf(fmaxf(e[VK_C13_RAIN * 4 + 3], 0.0f) / 0.8f, 1.0f);
        f->wet = fminf(fmaxf(e[VK_C13_WET * 4 + 3], 0.0f), 1.0f);
    }
}

// ---- Live edits of the light block
//
// A setting that changes what the game's own shaders compute changes the numbers they read. The replay binds uniform
// blocks from a copy taken when a submission starts (vk_usnap.c vk_usnap_begin), so the edit is made in that copy:
// guest memory stays the game's, every draw of the submission that binds the block reads the edited rows (the
// lighting passes and the forward passes alike), and a setting moved in the menu shows in the next frame.
//
// The light blocks of a submission are the ones its own bind list names: every uniform binding the snapshot collects
// passes vk_usnap.c bind_ranges, which reports a slot 6 binding of the block's size here (vk_frame_light_bound). The
// game binds one block at slot 6 of every stage (vertex shaders fog forward-drawn things from the same rows) and at
// other slots of a few passes, all at one address, so the edit by address reaches every reader. It keeps one or two
// such blocks a frame and moves them between frames, so nothing is remembered from one submission to the next. With TOTK_UBO_SNAPSHOT=0 there is no copy and no edit.
// All three functions run on the thread that builds the snapshot, one submission at a time.

// The environment block (slot 10) cannot be edited here: the game's GPU writes part of it in the middle of the frame
// (vk_skycolor.c).

enum { SUB_LIGHTS = 64 };
static uint64_t sub_light[SUB_LIGHTS];
static int sub_nlight;

void vk_frame_edit_begin(void) { sub_nlight = 0; }

void vk_frame_light_bound(uint64_t addr) {
    for (int i = 0; i < sub_nlight; i++)
        if (sub_light[i] == addr) return;   // a block is edited once however many draws bind it
    if (sub_nlight < SUB_LIGHTS) sub_light[sub_nlight++] = addr;
}

// Fog (TOTK_FOG), the light block: each term's opacity, and for the two distance layers and the sky haze the slope of
// the distance ramp, so more fog also starts nearer (the ramps' offsets stay as they are). Without the sky haze 0 %
// left the land hazy under an overcast sky, where that term is most of what shows. cap: the result is held at or below
// it (an opacity above 1 would overshoot the fog colour); 0: none.
static const struct { uint16_t row; uint8_t col; float cap; } fog_edits[] = {
    {VK_C9_FOG_FAR, 3, 1},     {VK_C9_FOG_FAR + 2, 0, 0},  {VK_C9_FOG_NEAR, 3, 1},   {VK_C9_FOG_NEAR + 2, 0, 0},
    {VK_C9_FOG_SKY + 1, 2, 1}, {VK_C9_FOG_SKY, 0, 0},      {VK_C9_FOG_HEIGHT, 3, 1}, {VK_C9_FOG_LOW, 3, 1},
};

static struct {
    unsigned seen;
    float fog;   // TOTK_FOG as a factor
    int any, logged_fog;
} E = {.seen = ~0u};

static void edits_cfg(void) {
    unsigned v = cfg_version();
    if (E.seen == v) return;
    E.fog = (float)(fmin(fmax(cfg_double("TOTK_FOG"), 0), 400) / 100.0);
    E.any = E.fog != 1.0f || vk_skycolor_wanted();
    E.seen = v;
}

static void edit_light(float *c9) {
    if (E.fog != 1.0f) {
        for (size_t e = 0; e < sizeof fog_edits / sizeof fog_edits[0]; e++) {
            float *v = &c9[fog_edits[e].row * 4 + fog_edits[e].col];
            *v *= E.fog;
            if (fog_edits[e].cap > 0 && *v > fog_edits[e].cap) *v = fog_edits[e].cap;
        }
        if (!E.logged_fog++) rt_log("vk_frame: the game's fog is scaled to %.0f%% in its light blocks", (double)E.fog * 100.0);
    }
    vk_skycolor_light(c9);
}

void vk_frame_edit(uint64_t lo, uint64_t hi, uint8_t *bytes) {
    if (!sub_nlight) return;
    edits_cfg();
    if (!E.any) return;
    for (int i = 0; i < sub_nlight; i++) {
        if (sub_light[i] < lo || sub_light[i] + VK_C9_BYTES > hi) continue;
        // The copy lies in memory the CPU reads slowly, so the numbers come from the game's block, which was copied just
        // now, and only the rows that changed are written
        float was[VK_C9_BYTES / 16][4], now[VK_C9_BYTES / 16][4];
        memcpy(was, (const void *)(uintptr_t)sub_light[i], sizeof was);
        memcpy(now, was, sizeof now);
        edit_light(now[0]);
        for (int r = 0; r < VK_C9_BYTES / 16; r++)
            if (memcmp(was[r], now[r], 16)) memcpy(bytes + (sub_light[i] - lo) + r * 16, now[r], 16);
    }
}
