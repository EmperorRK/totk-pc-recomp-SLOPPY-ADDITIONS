// Runs runtime/vk_sampler.c without a device. Every sampler the game can describe is compared with rules written down from
// what NVN means; then slots are registered, looked up and moved by the two biases at random against a plain table.
// Compile with a runtime file's flags: clang <flags> tests/sampler_test.c runtime/vk_sampler.c -o t && ./t
#include "vk_sampler.h"
#include "nvn_api.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { printf("line %d: %s\n", __LINE__, #c); fflush(stdout); _Exit(1); } } while (0)

static VkCtx ctx;
VkCtx *vk_ctx(void) { return &ctx; }
void rt_fatal(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); fflush(stdout); _Exit(2); }
void rt_log(const char *f, ...) { (void)f; }
VkBindEpoch vk_bind_epoch;
int vk_memx_mode = 1;
void vk_memx_bad(const char *f, int l, size_t n) { (void)f, (void)l, (void)n; }
static int locked;
void vk_texture_lock(void) { locked++; }
void vk_texture_unlock(void) { locked--; }
uint64_t vk_sync_fence_done(void) { return 0; }
void rec_check_handle(int k, uint64_t h, int n, uint64_t f, uint64_t g) { (void)k, (void)h, (void)n, (void)f, (void)g; }
int vkx_shadow_scale(void) { return 1; }
static unsigned version;
static double lod_setting;
unsigned cfg_version(void) { return version; }
double cfg_double(const char *n) { CHECK(!strcmp(n, "TOTK_LOD_BIAS")); return lod_setting; }
const char *cfg_value(const char *n) { CHECK(!strcmp(n, "TOTK_ANISO")); return "16"; }
void vkGetPhysicalDeviceFeatures2(VkPhysicalDevice p, VkPhysicalDeviceFeatures2 *f) {
    (void)p;
    VkPhysicalDeviceVulkan12Features *v = f->pNext;
    v->samplerMirrorClampToEdge = v->samplerFilterMinmax = 1;
    CHECK(v->pNext);
    VkPhysicalDeviceCustomBorderColorFeaturesEXT *b = v->pNext;
    b->customBorderColors = b->customBorderColorWithoutFormat = 1;
}
static VkSamplerCreateInfo made[4000];
static float made_color[4000][4];
static int made_reduce[4000];
static int nmade, ngone;
VkResult vkCreateSampler(VkDevice d, const VkSamplerCreateInfo *c, const VkAllocationCallbacks *a, VkSampler *s) {
    (void)d, (void)a;
    CHECK(nmade < 4000);
    made[nmade] = *c;
    int reduce = 0;
    for (const VkBaseInStructure *p = c->pNext; p; p = p->pNext) {
        if (p->sType == VK_STRUCTURE_TYPE_SAMPLER_REDUCTION_MODE_CREATE_INFO) reduce = 1;
        else memcpy(made_color[nmade], &((const VkSamplerCustomBorderColorCreateInfoEXT *)p)->customBorderColor, 16);
    }
    CHECK(!(reduce && c->compareEnable));
    made_reduce[nmade] = reduce;
    *s = (VkSampler)(uintptr_t)++nmade;
    return VK_SUCCESS;
}
void vkDestroySampler(VkDevice d, VkSampler s, const VkAllocationCallbacks *a) { (void)d, (void)s, (void)a; ngone++; }

static uint64_t x = 88172645463325252ull;
static uint32_t rnd(uint32_t n) { x ^= x << 13, x ^= x >> 7, x ^= x << 17; return (uint32_t)(x >> 24) % n; }

// ---- the rules. NVN's minification filters: texel filter and level filter, by name.
static const struct { int linear, mips, mip_linear; } filters[6] = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}, {0, 1, 1}, {1, 1, 1}};
// Wrap modes 0..7: what coordinate 1.25 and -0.25 read on a texture of width 1. 'b': the border.
static int address(int mode, float u) {   // position in hundredths, -1: border
    int in = (int)lroundf(u * 100);
    switch (mode) {
    case 0: case 7: return in < 0 ? 0 : in > 100 ? 100 : in;              // clamp, clamp to edge
    case 1: return ((in % 100) + 100) % 100;                               // repeat
    case 2: case 3: return abs(in) > 100 ? 100 : abs(in);                  // mirror once, then clamp
    case 4: case 5: return in < 0 || in > 100 ? -1 : in;                   // border
    default: { int k = ((in % 200) + 200) % 200; return k > 100 ? 200 - k : k; }   // mirrored repeat
    }
}
static int vk_address(int mode, float u) {
    int in = (int)lroundf(u * 100);
    switch (mode) {
    case VK_SAMPLER_ADDRESS_MODE_REPEAT: return ((in % 100) + 100) % 100;
    case VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT: { int k = ((in % 200) + 200) % 200; return k > 100 ? 200 - k : k; }
    case VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE: return in < 0 ? 0 : in > 100 ? 100 : in;
    case VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER: return in < 0 || in > 100 ? -1 : in;
    default: return abs(in) > 100 ? 100 : abs(in);
    }
}
static int compares(int nvn, int ref, int tex) {
    switch (nvn) {
    case 1: return 0; case 2: return ref < tex; case 3: return ref == tex; case 4: return ref <= tex;
    case 5: return ref > tex; case 6: return ref != tex; case 7: return ref >= tex; default: return 1;
    }
}
static int vk_compares(int op, int ref, int tex) {
    switch (op) {
    case VK_COMPARE_OP_NEVER: return 0; case VK_COMPARE_OP_LESS: return ref < tex; case VK_COMPARE_OP_EQUAL: return ref == tex;
    case VK_COMPARE_OP_LESS_OR_EQUAL: return ref <= tex; case VK_COMPARE_OP_GREATER: return ref > tex;
    case VK_COMPARE_OP_NOT_EQUAL: return ref != tex; case VK_COMPARE_OP_GREATER_OR_EQUAL: return ref >= tex; default: return 1;
    }
}

static samp_par some(void) {
    static const float lods[] = {-1000, 0, 0.5f, 2, 7, 1000, 1001}, borders[][4] = {{0, 0, 0, 0}, {0, 0, 0, 1}, {1, 1, 1, 1}, {1, 1, 1, 0}, {.5f, 0, 0, 1}};
    samp_par p = {.minf = (uint8_t)rnd(6), .magf = (uint8_t)rnd(2), .ws = (uint8_t)rnd(8), .wt = (uint8_t)rnd(8), .wr = (uint8_t)rnd(8),
                  .cmp_mode = !rnd(3), .cmp_func = (uint8_t)(1 + rnd(8)), .reduction = (uint8_t)rnd(3), .lod_min = lods[rnd(5)],
                  .lod_max = lods[rnd(7)], .lod_bias = (float)rnd(9) - 4, .aniso = (float)(1 << rnd(5))};
    memcpy(p.border, borders[rnd(5)], 16);
    return p;
}

static void check_spec(void) {
    samp_par p = some();
    VksHost h = {.max_bias = 3, .max_aniso = 8, .aniso = (float)(rnd(3) * 4), .bias = (float)rnd(3) / 4, .upscale_bias = (float)rnd(3) / -2,
                 .mirror_edge = !!rnd(4), .reduce = !!rnd(4), .any_border = !!rnd(4), .soft_compare = !rnd(4)};
    int nearest = !rnd(4), mips = filters[p.minf].mips;
    VksSpec s;
    vks_spec(&p, nearest, &h, &s);
    int soft = p.cmp_mode && h.soft_compare, tex_linear = filters[p.minf].linear && !nearest, mag_linear = p.magf && !nearest;
    CHECK(s.mag == (mag_linear || soft) && s.min == (tex_linear || soft));
    CHECK(s.mip == (filters[p.minf].mip_linear && !nearest));
    int uses_border = 0;
    for (int i = 0; i < 3; i++) {
        int w = (&p.ws)[i];
        uses_border |= address(w, 1.25f) < 0;
        if (!h.mirror_edge) CHECK(s.wrap[i] != VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE);   // the device has none
        for (float u = h.mirror_edge ? -2.5f : w == 2 || w == 3 ? -1 : -2.5f; u <= (h.mirror_edge || (w != 2 && w != 3) ? 2.5f : 1); u += .25f) {
            int a = address(w, u), b = vk_address(s.wrap[i], u);
            CHECK(a == b);
        }
    }
    CHECK(!s.compare == !p.cmp_mode);
    for (int r = 0; p.cmp_mode && r < 3; r++) CHECK(vk_compares(s.compare - 1, r, 1) == compares(p.cmp_func, r, 1));
    CHECK(s.reduce == (p.cmp_mode || !h.reduce ? 0 : p.reduction));   // average, min, max: both count alike
    CHECK(s.lod_min == p.lod_min && s.lod_max >= s.lod_min);
    if (!mips) CHECK(s.lod_max < p.lod_min + 0.5f);
    else CHECK(s.lod_max == fmaxf(p.lod_min, p.lod_max > 1000 ? VK_LOD_CLAMP_NONE : p.lod_max));
    int rs = p.ws == 1 || p.ws == 6, rt = p.wt == 1 || p.wt == 6, surface = mips && tex_linear && !p.cmp_mode;
    float bias = p.lod_bias + h.bias + (surface && (rs || rt) ? h.upscale_bias : 0);
    CHECK(s.lod_bias == (bias > 3 ? 3 : bias < -3 ? -3 : bias));
    float an = nearest ? 1 : surface && mag_linear && rs && rt && h.aniso > p.aniso ? h.aniso : p.aniso;
    CHECK(s.aniso == (an > 1 ? an > 8 ? 8 : an : 0));
    const float *b = p.border;
    int fixed = b[0] == b[1] && b[1] == b[2] && (b[0] == 0 || (b[0] == 1 && b[3] == 1));
    if (!uses_border || (!fixed && !h.any_border)) CHECK(s.border == VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK);
    else if (!fixed) CHECK(s.border == VK_BORDER_COLOR_FLOAT_CUSTOM_EXT && !memcmp(s.color, b, 16));
    else CHECK(s.border == (b[0] ? VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE : b[3] ? VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK : VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK));
}

// ---- slots
static void check_slots(void) {
    enum { N = 40 };
    static samp_par bag[60], have[N];
    static int used[N];
    float upscale = 0, global = 0;
    for (int i = 0; i < 60; i++) bag[i] = some();
    for (int step = 0; step < 300000; step++) {
        int id = (int)rnd(N);
        uint32_t gen = vk_sampler_gen();
        uint64_t epoch = vk_bind_epoch.v;
        int moved = 1;
        switch (rnd(100)) {
        case 0: case 1: case 2: case 3: case 4: have[id] = bag[rnd(60)], used[id] = 1, vk_sampler_register(id, &have[id]); break;
        case 5: { float b = (float)rnd(3) / -2; moved = b != upscale, upscale = b, vk_sampler_dlss_bias(b); break; }
        case 6: {   // the player moves the slider; the next submission takes it over
            float b = (float)rnd(3) / 4;
            moved = b != global, lod_setting = global = b, version++;
            vks_new_submit();
            break;
        }
        default: {
            moved = 0;
            samp_par out;
            int nearest = (int)rnd(2);
            CHECK(vk_sampler_params(id, &out) == used[id]);
            VkSampler v = nearest ? vk_sampler_point_by_id_locked(id) : vk_sampler_by_id(id);
            CHECK(!v == !used[id]);
            if (!v) break;
            CHECK(!memcmp(&out, &have[id], sizeof out) && (nearest || v == vk_sampler_for(&have[id])));
            VksHost h = {.max_bias = 3, .max_aniso = 8, .aniso = 16, .bias = global, .upscale_bias = upscale, .mirror_edge = 1, .reduce = 1, .any_border = 1};
            VksSpec s;
            vks_spec(&have[id], nearest, &h, &s);
            const VkSamplerCreateInfo *c = &made[(uintptr_t)v - 1];
            CHECK(c->magFilter == (VkFilter)s.mag && c->minFilter == (VkFilter)s.min && c->mipLodBias == s.lod_bias && c->minLod == s.lod_min && c->maxLod == s.lod_max);
            CHECK(c->addressModeU == (VkSamplerAddressMode)s.wrap[0] && c->addressModeV == (VkSamplerAddressMode)s.wrap[1] && c->addressModeW == (VkSamplerAddressMode)s.wrap[2]);
            CHECK(c->mipmapMode == (VkSamplerMipmapMode)s.mip && c->borderColor == (VkBorderColor)s.border && c->anisotropyEnable == (s.aniso > 0) && c->maxAnisotropy == s.aniso);
            CHECK(c->compareEnable == (s.compare > 0) && (!s.compare || c->compareOp == (VkCompareOp)(s.compare - 1)));
            CHECK(made_reduce[(uintptr_t)v - 1] == (s.reduce != 0));
            if (s.border == VK_BORDER_COLOR_FLOAT_CUSTOM_EXT) CHECK(!memcmp(made_color[(uintptr_t)v - 1], s.color, 16));
        }
        }
        CHECK((vk_sampler_gen() != gen) == moved && (vk_bind_epoch.v != epoch) == moved && !locked);
    }
    CHECK(vk_sampler_by_id(-1) == 0 && vk_sampler_by_id(1 << 20) == 0);
    CHECK(nmade < 60 * 2 * 9);
    vks_shutdown();
    CHECK(ngone == nmade && !vk_sampler_by_id(0));
}

int main(void) {
    ctx.has_custom_border_color = 1;
    ctx.props.limits.maxSamplerLodBias = 3, ctx.props.limits.maxSamplerAnisotropy = 8;
    for (int i = 0; i < 1000000; i++) check_spec();
    check_slots();
    printf("ok: %d samplers made\n", nmade);
    return 0;
}
