#include "vk_support.h"

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "memx.h"
#include "vk_color_grade.h"
#include "vk_shader_sel.h"
#include "vk_transient.h"

typedef struct {
    int32_t alpha_test[4], swapped[8][4];       // left zero: neither is asked of the shaders
    float per_pixel[4], viewport[4];            // 2 / size, size
    int32_t scales[4];
    float scale[73][4];                         // of the target, the textures and the images: x, always 1
    int32_t feedback[2][4];
    float point[4];
    float soft[4], spread[4], depth[4], cascade[4];     // tools/xlate/totk/SunShadow.cs
    float hdr[4];                               // shaders/hdr_tonemap.frag
    float grade[16];                            // vk_color_grade.c
} Block;
_Static_assert(sizeof(Block) == 1552 && offsetof(Block, per_pixel) == 144 && offsetof(Block, scale) == 192 &&
               offsetof(Block, point) == 1392 && offsetof(Block, soft) == 1408 && offsetof(Block, hdr) == 1472, "as the shaders have it");

// ---- soft sun shadows (TOTK_PCSS, percent, 0 = off)

// What a metre between a blocker and its shadow adds to the shadow's edge, in widths of the second cascade's map. At 200
// percent the edges reach the widest there is (fill).
static float softness(void) {
    static unsigned version = ~0u;
    static float kept;
    unsigned now = cfg_version();
    float f;
    if (__atomic_load_n(&version, __ATOMIC_ACQUIRE) == now) {
        __atomic_load(&kept, &f, __ATOMIC_RELAXED);
        return f;
    }
    int percent = cfg_int("TOTK_PCSS");
    const char *own = cfg_get("TOTK_PCSS_K");
    float before;
    percent = percent < 0 ? 0 : percent > 200 ? 200 : percent;
    f = (own && *own ? (float)atof(own) : 0.025f) * (float)percent / 100.0f;
    __atomic_exchange(&kept, &f, &before, __ATOMIC_RELAXED);
    if (f != before) rt_log("vk: soft shadows (PCSS) at %d%% (depth factor %g)", percent, f);
    __atomic_store_n(&version, now, __ATOMIC_RELEASE);
    return f;
}

// The game's lighting shaders have the cascades in c4 (fragment stage, 0x940 bytes): rows 42 + 4c on take a place in the
// camera's space to cascade c's map (u, v, depth, w; the far maps are warped, so w counts), row 58 is where the
// cascades end. A map spans 3.5 to 5 times the ground of the one before, so the same width in all of them would make a
// shadow softer at every step to the next, and the steps move with the camera (#1291).
enum { C4_BYTES = 0x940, MAPS = 42, ENDS = 58 };

// How fast u and v (as one) and the depth change per metre at dist in front of the camera; 0: that is no cascade
static int slopes(const float *map, float dist, float *uv, float *depth) {
    float at[4], length[3];
    for (int r = 0; r < 4; r++) at[r] = map[4 * r + 3] - map[4 * r + 2] * dist;
    if (!(at[3] > 1e-6f)) return 0;
    for (int r = 0; r < 3; r++) {               // of the quotient at[r] / at[3]
        float sum = 0;
        for (int axis = 0; axis < 3; axis++) {
            float d = (map[4 * r + axis] - at[r] / at[3] * map[12 + axis]) / at[3];
            sum += d * d;
        }
        length[r] = sqrtf(sum);
    }
    *uv = sqrtf(length[0] * length[1]), *depth = length[2];
    return *uv > 1e-7f && *uv < 1e4f && *depth > 1e-7f && *depth < 1e4f;
}

// What the widths, made for the second cascade, are multiplied by in each: scale for the same width on the ground, depth
// for the same edge per metre to the blocker. Most of what is on the screen is in the second one. A cascade is taken as the
// mean of where it begins and ends. Left alone, at 1, unless all four make sense.
static void cascades(const float *c4, float depth[4], float scale[4]) {
    const float *end = c4 + 4 * ENDS;
    float uv[4], deep[4];
    for (int c = 0; c < 4; c++) {
        float from = c ? end[c - 1] : 0.0f, to = end[c], uv2, deep2;
        const float *map = c4 + 4 * (MAPS + 4 * c);
        if (!(to > from) || !(to < 1e5f)) return;
        if (!slopes(map, c ? from : 0.5f * to, &uv[c], &deep[c]) || !slopes(map, to, &uv2, &deep2)) return;
        uv[c] = sqrtf(uv[c] * uv2), deep[c] = sqrtf(deep[c] * deep2);
    }
    float s[4], d[4];
    for (int c = 0; c < 4; c++) {
        s[c] = uv[c] / uv[1], d[c] = uv[c] / deep[c] / (uv[1] / deep[1]);
        if (!(s[c] > 1e-4f && s[c] < 1e2f && d[c] > 1e-3f && d[c] < 1e3f)) return;
    }
    memcpy(scale, s, sizeof s), memcpy(depth, d, sizeof d);
    static int32_t said;
    if (!__atomic_exchange_n(&said, 1, __ATOMIC_RELAXED))
        rt_log("vk: soft shadows per cascade (cascades end at %.1f, %.1f, %.1f and %.1f m): ground scale %.3f, 1, %.3f, %.3f; "
               "penumbra factor %.3f, 1, %.3f, %.3f", end[0], end[1], end[2], end[3], s[0], s[2], s[3], d[0], d[2], d[3]);
}

// Asked for by every draw, while the camera's block changes once a frame: the first row and the ends tell.
static void sun_of(VksuKept *k, const p_bind_buf *b, float depth[4], float scale[4]) {
    for (int c = 0; c < 4; c++) depth[c] = scale[c] = 1.0f;
    if (!b->addr || b->size != C4_BYTES) return;
    const float *c4 = (const float *)(uintptr_t)b->addr;
    float rows[8];
    memcpy(rows, c4 + 4 * MAPS, 16), memcpy(rows + 4, c4 + 4 * ENDS, 16);
    if (k->sun.block != b->addr || memcmp(k->sun.rows, rows, sizeof rows)) {
        cascades(c4, depth, scale);
        k->sun.block = b->addr, memcpy(k->sun.rows, rows, sizeof rows);
        memcpy(k->sun.depth, depth, sizeof k->sun.depth), memcpy(k->sun.scale, scale, sizeof k->sun.scale);
    }
    memcpy(depth, k->sun.depth, sizeof k->sun.depth), memcpy(scale, k->sun.scale, sizeof k->sun.scale);
}

// ---- the block

static void ask(VksuKept *k, const VkExec *ex, VksuIn *in) {
    float larger = ex->pass_scale > 1 ? (float)ex->pass_scale : 1.0f;
    int own = ex->in_pass && ex->has_vp;        // else all of the pass
    in->width = own ? ex->vp[0][2] * larger : (float)ex->pass_w;
    in->height = own ? ex->vp[0][3] * larger : (float)ex->pass_h;
    in->point = ex->point_size > 0 ? ex->point_size : 1.0f;     // 0: the game never set one
    in->soft = softness();
    sun_of(k, in->soft > 0 ? &ex->ubo[NVN_STAGE_FS][1] : &(p_bind_buf){0}, in->depth, in->scale);
}

// The game's four compares are a texel of its own shadow map apart; in a map TOTK_SHADOW_SCALE times as large that is as many
// texels, and the edge would show four times. Read once, as the maps stay as they were made (vk_texture.c).
static float spread(void) {
    static float kept;
    float f;
    __atomic_load(&kept, &f, __ATOMIC_RELAXED);
    if (f == 0) {
        int scale = cfg_int("TOTK_SHADOW_SCALE");
        f = 1.0f / (float)(scale < 1 ? 1 : scale > 4 ? 4 : scale);
        __atomic_store(&kept, &f, __ATOMIC_RELAXED);
    }
    return f;
}

static void fill(Block *b, const VksuIn *in) {
    memset(b, 0, sizeof *b);
    b->viewport[0] = in->width, b->viewport[1] = in->height;
    b->per_pixel[0] = in->width > 0 ? 2.0f / in->width : 0, b->per_pixel[1] = in->height > 0 ? 2.0f / in->height : 0;
    for (int i = 0; i < 73; i++) b->scale[i][0] = 1.0f;         // larger targets are not the shaders' business
    b->point[0] = in->point;
    b->soft[0] = in->soft;
    b->soft[1] = 0.35f / 960, b->soft[2] = 5.0f / 960, b->soft[3] = 4.0f / 960;     // the narrowest and widest edge, the search
    b->spread[0] = spread();
    memcpy(b->depth, in->depth, sizeof b->depth), memcpy(b->cascade, in->scale, sizeof b->cascade);
    if (vk_hdr_wanted()) vk_hdr_support(b->hdr);
    vk_color_support(b->grade);
}

VkDescriptorBufferInfo vksu_block(VksuKept *k, VkExec *ex) {
    VksuIn in;
    ask(k, ex, &in);
    if (k->at.buffer && MX_EQ(&in, &k->in, sizeof in)) return k->at;    // fill makes the same of the same
    Block b;
    fill(&b, &in);
    MX_CPY(vkt_alloc(vk_exec_transient(ex), sizeof b, &k->at.buffer, &k->at.offset), &b, sizeof b);
    k->at.range = sizeof b;
    k->in = in;
    return k->at;
}
