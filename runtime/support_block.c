#include "support_block.h"
#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include "cfg.h"
#include "host.h"
#include "vk_color_grade.h"
#include "vk_shader_sel.h"
#include "vk_transient.h"

_Static_assert(offsetof(SupBlock, view_inverse) == 144 && offsetof(SupBlock, render_scale) == 192 && offsetof(SupBlock, point_size) == 1392 &&
               offsetof(SupBlock, pcss) == 1408 && offsetof(SupBlock, hdr) == 1472 && sizeof(SupBlock) == 1552, "the translator's offsets");

// What a block is made of; the HDR and colour values are taken along whenever it is made, at least once a command buffer.
typedef struct { float width, height, point, softness, depth[4], scale[4]; } Inputs;

struct VkSupport {
    int made;
    Inputs in;
    VkDescriptorBufferInfo at;
    struct { uint64_t block; float key[8]; float depth[4], scale[4]; } sun;     // the last answer of sup_cascades
};

VkSupport *sup_new(void) {
    VkSupport *s = calloc(1, sizeof *s);
    if (!s) rt_fatal("vk: out of memory (support block)");
    return s;
}

void sup_forget(VkSupport *s) { s->made = 0, s->sun.block = 0; }

// ---- soft sun shadows (TOTK_PCSS)
//
// The lighting shaders compare the shadow map at some places around a pixel; how far around grows with the distance
// between the pixel and what shades it, times the softness. All widths are in parts of the map (UV), so they hold for
// every size of map.

// The cascades. A map of the sun's shadows is four, each for a further part of the view: on 1.4.3 they end at some 4 to
// 8, 30, 120 and 450 m, and each spans 3.5 to 5 times the ground of the one before. One width in UV would therefore get
// that much softer at each border, which wanders with the camera (#1291). TOTK_PCSS means the second one, which has most
// of the shadows one sees; the others are brought to the same width on the ground.
//
// The camera block has for each cascade a projective matrix from the view to its map (rows u, v, depth, w; the further
// maps are warped, to give what is near more of the map), and the distances they end at.
enum { CASCADES = 4, CAMERA_BYTES = 0x940, MATRIX = 4 * 42, ENDS = 4 * 58 };

typedef struct { float across, deep; } Rate;     // of the map per metre on the ground

static int believable(float x) { return x > 1e-7f && x < 1e4f; }

// Straight ahead, `away` metres from the camera
static int rate_at(const float m[16], float away, Rate *out) {
    float v[4], slope[3];
    for (int r = 0; r < 4; r++) v[r] = m[4 * r + 2] * -away + m[4 * r + 3];
    if (!(v[3] > 1e-6f)) return 0;
    for (int r = 0; r < 3; r++) {       // the quotient rule, on value / w
        float q = v[r] / v[3], sum = 0;
        for (int k = 0; k < 3; k++) {
            float d = (m[4 * r + k] - q * m[12 + k]) / v[3];
            sum += d * d;
        }
        slope[r] = sqrtf(sum);
    }
    *out = (Rate){sqrtf(slope[0] * slope[1]), slope[2]};
    return believable(out->across) && believable(out->deep);
}

int sup_cascades(const float camera[], float depth[4], float scale[4]) {
    const float *end = camera + ENDS;
    Rate rate[CASCADES];
    for (int c = 0; c < CASCADES; c++) depth[c] = scale[c] = 1;
    for (int c = 0; c < CASCADES; c++) {
        float from = c ? end[c - 1] : 0, to = end[c];
        Rate a, b;
        if (!(to > from) || !(to < 1e5f)) return 0;
        // The first begins at the camera itself, where the ground is not
        if (!rate_at(camera + MATRIX + 16 * c, c ? from : to / 2, &a) || !rate_at(camera + MATRIX + 16 * c, to, &b)) return 0;
        rate[c] = (Rate){sqrtf(a.across * b.across), sqrtf(a.deep * b.deep)};
    }
    float d[CASCADES], s[CASCADES];
    for (int c = 0; c < CASCADES; c++) {
        s[c] = rate[c].across / rate[1].across;
        d[c] = (rate[c].across / rate[c].deep) / (rate[1].across / rate[1].deep);
        if (!(s[c] > 1e-4f && s[c] < 1e2f && d[c] > 1e-3f && d[c] < 1e3f)) return 0;
    }
    memcpy(depth, d, sizeof d), memcpy(scale, s, sizeof s);
    return 1;
}

// The width per metre between the shading thing and the pixel, in the second cascade: 0 leaves the game's shadows as they
// are. The slider means 0.025 at 100 %: at 0.05 the widest radius is reached in play, so everything above would look alike.
static float softness(void) {
    static unsigned read_at = ~0u;
    static float value;
    unsigned v = cfg_version();
    if (__atomic_load_n(&read_at, __ATOMIC_ACQUIRE) != v) {
        int percent = cfg_int("TOTK_PCSS");
        percent = percent < 0 ? 0 : percent > 200 ? 200 : percent;
        const char *full = cfg_get("TOTK_PCSS_K");
        float now = (full && *full ? (float)atof(full) : 0.025f) * (float)percent / 100.0f, was;
        __atomic_exchange(&value, &now, &was, __ATOMIC_RELAXED);
        if (was != now) rt_log("vk: soft shadows (PCSS) at %d%% (depth factor %g)", percent, now);
        __atomic_store_n(&read_at, v, __ATOMIC_RELEASE);
    }
    float now;
    __atomic_load(&value, &now, __ATOMIC_RELAXED);
    return now;
}

// Asked for every draw that reads the block, and the answer changes once a frame.
static void cascades_of(VkSupport *s, const VkExec *ex, Inputs *in) {
    const p_bind_buf *b = &ex->ubo[NVN_STAGE_FS][4 - 3];
    if (!(in->softness > 0) || !b->addr || b->size != CAMERA_BYTES) return;
    const float *camera = (const float *)(uintptr_t)b->addr;
    float key[8];       // moves with the camera and the sun
    memcpy(key, camera + MATRIX, 16), memcpy(key + 4, camera + ENDS, 16);
    if (s->sun.block != b->addr || memcmp(key, s->sun.key, sizeof key)) {
        static int said;
        const float *end = camera + ENDS, *d = s->sun.depth, *g = s->sun.scale;
        if (sup_cascades(camera, s->sun.depth, s->sun.scale) && !__atomic_exchange_n(&said, 1, __ATOMIC_RELAXED))
            rt_log("vk: soft shadows per cascade (cascades end at %.1f, %.1f, %.1f and %.1f m): ground scale %.3f, 1, %.3f, "
                   "%.3f; penumbra factor %.3f, 1, %.3f, %.3f", end[0], end[1], end[2], end[3], g[0], g[2], g[3], d[0], d[2], d[3]);
        s->sun.block = b->addr, memcpy(s->sun.key, key, sizeof key);
    }
    memcpy(in->depth, s->sun.depth, sizeof in->depth), memcpy(in->scale, s->sun.scale, sizeof in->scale);
}

// The game spaces its own four samples for the texels of its own map. In a map TOTK_SHADOW_SCALE times as wide that would
// show as four edges. Read once, as the maps keep the size they were made with.
static float spread(void) {
    static float v;
    if (!v) {
        int scale = cfg_int("TOTK_SHADOW_SCALE");
        v = 1.0f / (float)(scale < 1 ? 1 : scale > 4 ? 4 : scale);
    }
    return v;
}

// ---- the block

static void fill(SupBlock *b, const Inputs *in) {
    *b = (SupBlock){
        .view_inverse = {in->width > 0 ? 2 / in->width : 0, in->height > 0 ? 2 / in->height : 0},
        .view_size = {in->width, in->height},
        .point_size = {in->point},
        .pcss = {in->softness, 0.35f / 960, 5.0f / 960, 4.0f / 960},
        .shadow_spread = {spread()},
    };
    for (int i = 0; i < 73; i++) b->render_scale[i][0] = 1;
    memcpy(b->cascade_depth, in->depth, sizeof in->depth), memcpy(b->cascade_scale, in->scale, sizeof in->scale);
    if (vk_hdr_wanted()) vk_hdr_support(b->hdr);
    vk_color_support(b->grade);
}

VkDescriptorBufferInfo sup_block(VkSupport *s, VkExec *ex) {
    int own = ex->in_pass && ex->has_vp;
    float times = ex->pass_scale > 1 ? (float)ex->pass_scale : 1;
    Inputs in = {
        .width = own ? ex->vp[0][2] * times : (float)ex->pass_w, .height = own ? ex->vp[0][3] * times : (float)ex->pass_h,
        .point = ex->point_size > 0 ? ex->point_size : 1, .softness = softness(),
        .depth = {1, 1, 1, 1}, .scale = {1, 1, 1, 1},
    };
    cascades_of(s, ex, &in);
    if (s->made && !memcmp(&in, &s->in, sizeof in)) return s->at;
    SupBlock b;
    fill(&b, &in);
    VkDescriptorBufferInfo at = {.range = sizeof b};
    memcpy(vkt_alloc(vk_exec_transient(ex), sizeof b, &at.buffer, &at.offset), &b, sizeof b);   // may forget: a new submission
    s->in = in, s->at = at, s->made = 1;
    return at;
}
