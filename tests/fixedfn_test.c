// Runs runtime/vk_fixedfn.c and runtime/vk_dynamic.c on a pretend device and command buffer. Formats must have the size
// NVN gives them; a command buffer that gets only what changed must hold what one that gets everything holds, and that
// must be the state asked for; a pipeline must be built with exactly what no command sets.
// Compile with a runtime file's flags: clang <flags> tests/fixedfn_test.c runtime/vk_fixedfn.c runtime/vk_dynamic.c
//   runtime/vk_formats.c <platform files> -o t && ./t
#include "vk_dynamic.h"
#include "host.h"
#include "tex.h"
#include "vk_rec.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { printf("line %d, step %d: %s\n", __LINE__, step, #c); fflush(stdout); _Exit(1); } } while (0)
static int step;
static uint64_t x = 88172645463325252ull;
static uint32_t rnd(uint32_t n) { x ^= x << 13, x ^= x >> 7, x ^= x << 17; return (uint32_t)(x >> 24) % n; }

// ---- the rest of the program
VkCaps vk_caps;
static VkCtx ctx;
static int with_ctx, ready = 1, logged;
VkCtx *vk_ctx(void) { return with_ctx ? &ctx : NULL; }
int vk_pipeline_ready(void) { return ready; }
int vk_astc_native(VkFormat f) { return (void)f, 0; }
int vk_astc_bc(void) { return 0; }
int rt_knob(const char *n, const char *d) { return (void)n, atoi(d); }
int rt_ab(void) { return 0; }
void rt_log(const char *f, ...) { (void)f, logged++; }
void rt_fatal(const char *f, ...) { puts(f); fflush(stdout); _Exit(2); }
int vk_memx_mode = 1, vk_mem_counting, vk_mem_census_on;
void vk_memx_bad(const char *f, int l, size_t n) { (void)f, (void)l, (void)n; }

static VkFormat lacks[8];               // formats without vertex buffers and without blending
void vkGetPhysicalDeviceFormatProperties(VkPhysicalDevice d, VkFormat f, VkFormatProperties *p) {
    (void)d;
    *p = (VkFormatProperties){.bufferFeatures = VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT, .optimalTilingFeatures = ~0u};
    for (int i = 0; i < 8; i++)
        if (lacks[i] == f) p->bufferFeatures = 0, p->optimalTilingFeatures &= ~(VkFormatFeatureFlags)VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT;
}

typedef struct { uint32_t in, out; int type[32]; } Sh;
static Sh sh[12];
uint32_t gfx_shader_inputs(const GfxShader *s, GfxShaderIo io[32]) {
    const Sh *h = (const Sh *)s;
    for (int i = 0; io && i < 32; i++) io[i] = (GfxShaderIo){.type = (uint8_t)h->type[i], .comps = 4};
    return h->in;
}
uint32_t gfx_shader_outputs(const GfxShader *s, GfxShaderIo io[32]) { return (void)io, ((const Sh *)s)->out; }

// ---- the command buffer: every value it holds, ~0 while unset
typedef struct {
    uint32_t cull, front, topology, dt, dw, op, st, sop[2][4], bias, discard, restart, clamp, a2c, polygon, on[8], write[8], n_attr, n_bind;
    VkColorBlendEquationEXT eq[8];
    VkVertexInputAttributeDescription2EXT a[32];
    VkVertexInputBindingDescription2EXT b[17];
} Cmd;
static int calls, inputs_set;
#define C ((Cmd *)cb)
void vkCmdSetCullMode(VkCommandBuffer cb, VkCullModeFlags v) { C->cull = v, calls++; }
void vkCmdSetFrontFace(VkCommandBuffer cb, VkFrontFace v) { C->front = v, calls++; }
void vkCmdSetPrimitiveTopology(VkCommandBuffer cb, VkPrimitiveTopology v) { C->topology = v, calls++; }
void vkCmdSetDepthTestEnable(VkCommandBuffer cb, VkBool32 v) { C->dt = v, calls++; }
void vkCmdSetDepthWriteEnable(VkCommandBuffer cb, VkBool32 v) { C->dw = v, calls++; }
void vkCmdSetDepthCompareOp(VkCommandBuffer cb, VkCompareOp v) { C->op = v, calls++; }
void vkCmdSetStencilTestEnable(VkCommandBuffer cb, VkBool32 v) { C->st = v, calls++; }
void vkCmdSetDepthBiasEnable(VkCommandBuffer cb, VkBool32 v) { C->bias = v, calls++; }
void vkCmdSetRasterizerDiscardEnable(VkCommandBuffer cb, VkBool32 v) { C->discard = v, calls++; }
void vkCmdSetPrimitiveRestartEnable(VkCommandBuffer cb, VkBool32 v) { C->restart = v, calls++; }
void vkCmdSetStencilOp(VkCommandBuffer cb, VkStencilFaceFlags f, VkStencilOp fail, VkStencilOp pass, VkStencilOp zfail, VkCompareOp op) {
    CHECK(f == VK_STENCIL_FACE_FRONT_BIT || f == VK_STENCIL_FACE_BACK_BIT);
    uint32_t v[4] = {fail, pass, zfail, op};
    memcpy(C->sop[f == VK_STENCIL_FACE_BACK_BIT], v, sizeof v), calls++;
}
static VKAPI_ATTR void VKAPI_CALL set_clamp(VkCommandBuffer cb, VkBool32 v) { (void)cb, (void)v; }
static VKAPI_ATTR void VKAPI_CALL set_a2c(VkCommandBuffer cb, VkBool32 v) { (void)cb, (void)v; __asm__ volatile("nop"); }
static VKAPI_ATTR void VKAPI_CALL set_any(void) { }
void rec_bool(PFN_vkCmdSetDepthClampEnableEXT fn, VkCommandBuffer cb, VkBool32 v) { *(fn == set_clamp ? &C->clamp : &C->a2c) = v, calls++; }
void rec_polygon_mode(PFN_vkCmdSetPolygonModeEXT fn, VkCommandBuffer cb, VkPolygonMode v) { CHECK(fn); C->polygon = v, calls++; }
void rec_blend_enable(PFN_vkCmdSetColorBlendEnableEXT fn, VkCommandBuffer cb, uint32_t i, uint32_t n, const VkBool32 *v) { CHECK(fn && !i && n); memcpy(C->on, v, n * sizeof *v), calls++; }
void rec_blend_equation(PFN_vkCmdSetColorBlendEquationEXT fn, VkCommandBuffer cb, uint32_t i, uint32_t n, const VkColorBlendEquationEXT *v) { CHECK(fn && !i && n); memcpy(C->eq, v, n * sizeof *v), calls++; }
void rec_write_mask(PFN_vkCmdSetColorWriteMaskEXT fn, VkCommandBuffer cb, uint32_t i, uint32_t n, const VkColorComponentFlags *v) { CHECK(fn && !i && n); memcpy(C->write, v, n * sizeof *v), calls++; }
void rec_vertex_input(PFN_vkCmdSetVertexInputEXT fn, VkCommandBuffer cb, uint32_t nb, const VkVertexInputBindingDescription2EXT *b, uint32_t na, const VkVertexInputAttributeDescription2EXT *a) {
    CHECK(fn);
    C->n_attr = na, C->n_bind = nb, memcpy(C->a, a, na * sizeof *a), memcpy(C->b, b, nb * sizeof *b), calls++, inputs_set++;
}
static void hold_nothing(Cmd *c) { memset(c, 0xff, sizeof *c); }

// ---- formats
static int bits_of(VkFormat f) {
    static const int per[4] = {1, 2, 3, 4};
    if (f >= VK_FORMAT_R8_UNORM && f < VK_FORMAT_B8G8R8_UNORM) return 8 * per[(f - VK_FORMAT_R8_UNORM) / 7];
    if (f >= VK_FORMAT_R8G8B8A8_UNORM && f < VK_FORMAT_R16_UNORM) return 32;
    if (f >= VK_FORMAT_R16_UNORM && f < VK_FORMAT_R32_UINT) return 16 * per[(f - VK_FORMAT_R16_UNORM) / 7];
    if (f >= VK_FORMAT_R32_UINT && f <= VK_FORMAT_R32G32B32A32_SFLOAT) return 32 * per[(f - VK_FORMAT_R32_UINT) / 3];
    return f == VK_FORMAT_B10G11R11_UFLOAT_PACK32 ? 32 : 0;
}

static void formats(void) {
    static const struct { int nvn; VkFormat vk; int type; } known[] = {
        {0x01, VK_FORMAT_R8_UNORM, GFX_TYPE_FLOAT}, {0x04, VK_FORMAT_R8_SINT, GFX_TYPE_SINT}, {0x0a, VK_FORMAT_R32_SFLOAT, GFX_TYPE_FLOAT},
        {NVN_FORMAT_RG16F, VK_FORMAT_R16G16_SFLOAT, GFX_TYPE_FLOAT}, {NVN_FORMAT_RGB16F, VK_FORMAT_R16G16B16_SFLOAT, GFX_TYPE_FLOAT},
        {NVN_FORMAT_RGBA8, VK_FORMAT_R8G8B8A8_UNORM, GFX_TYPE_FLOAT}, {NVN_FORMAT_RGBA8UI, VK_FORMAT_R8G8B8A8_UINT, GFX_TYPE_UINT},
        {NVN_FORMAT_RGBA8I, VK_FORMAT_R8G8B8A8_SINT, GFX_TYPE_SINT}, {NVN_FORMAT_RGBA32F, VK_FORMAT_R32G32B32A32_SFLOAT, GFX_TYPE_FLOAT},
        {NVN_FORMAT_RGBA32UI, VK_FORMAT_R32G32B32A32_UINT, GFX_TYPE_UINT}, {NVN_FORMAT_RGBA32I, VK_FORMAT_R32G32B32A32_SINT, GFX_TYPE_SINT},
        {NVN_FORMAT_RGB10A2SN, VK_FORMAT_A2B10G10R10_SNORM_PACK32, GFX_TYPE_FLOAT}, {0x51, VK_FORMAT_R8_USCALED, GFX_TYPE_FLOAT},
        {0x5a, VK_FORMAT_R16G16_SSCALED, GFX_TYPE_FLOAT}, {0x67, VK_FORMAT_R32G32B32A32_UINT, GFX_TYPE_UINT}, {0x68, VK_FORMAT_R32G32B32A32_SINT, GFX_TYPE_SINT},
        {NVN_FORMAT_BGRA8, VK_FORMAT_B8G8R8A8_UNORM, GFX_TYPE_FLOAT}, {NVN_FORMAT_NONE, VK_FORMAT_UNDEFINED, GFX_TYPE_FLOAT},
        {NVN_FORMAT_DEPTH16, VK_FORMAT_UNDEFINED, GFX_TYPE_FLOAT}, {NVN_FORMAT_RGBA_DXT5_SRGB, VK_FORMAT_UNDEFINED, GFX_TYPE_FLOAT}};
    for (size_t i = 0; i < sizeof known / sizeof *known; i++) {
        int type = 9;
        CHECK(vk_vertex_format(known[i].nvn, &type) == known[i].vk && type == known[i].type && vk_vertex_format(known[i].nvn, NULL) == known[i].vk);
    }
    CHECK(!vk_vertex_format(-1, NULL) && !vk_vertex_format(257, NULL) && !vk_vertex_format(1 << 20, NULL));
    // Where a format is both, a texel and an attribute of it are the same, and so is what a shader reads
    int same = 0;
    for (step = 1; step < 0x51; step++) {
        TexVkFormat t;
        VkFormat v = vk_vertex_format(step, NULL);
        if (!v || !tex_vk_format(step, &t)) continue;
        if (t.expand_rgb) CHECK(bits_of(v) % 3 == 0 && bits_of(v) / 3 * 4 == bits_of(t.vk));
        else CHECK(t.vk == v);
        same++;
        int type, d, st;
        VkPipeState s = {.color_fmt[3] = step};
        GfxShaderAnswers fs = {0};
        vk_vertex_format(step, &type), vk_pipeline_answers(&s, NULL, &fs);
        CHECK(fs.frag_out_type[3] == type && vkf_target(step, &d, &st) == t.vk && !d && !st);
    }
    CHECK(same > 35);
    int d, st;
    CHECK(vkf_target(NVN_FORMAT_DEPTH16, &d, &st) && d && !st);
    CHECK(vkf_target(NVN_FORMAT_DEPTH24_STENCIL8, &d, &st) && d && st);
    CHECK(!vkf_target(0, &d, &st) && !d && !st);
}

// A device that lacks some: read with four components, or not at all
static void lacking(void) {
    CHECK(vk_vertex_format(NVN_FORMAT_RGB16F, NULL) == VK_FORMAT_R16G16B16A16_SFLOAT && logged == 1);
    CHECK(vk_vertex_format(NVN_FORMAT_RGB16F, NULL) == VK_FORMAT_R16G16B16A16_SFLOAT && logged == 1);
    CHECK(vk_vertex_format(0x1c, NULL) == VK_FORMAT_R8G8B8A8_SINT && vk_vertex_format(0x19, NULL) == VK_FORMAT_R8G8B8_UNORM);
    CHECK(!vk_vertex_format(0x21, NULL) && !vk_vertex_format(0x22, NULL) && !vk_vertex_format(0x3f, NULL));      // no four either; 32 bits; packed
}

// ---- states
static const int FORMATS[] = {0, 0, NVN_FORMAT_RGBA8, NVN_FORMAT_RG16F, NVN_FORMAT_RGBA32F, NVN_FORMAT_RGBA8UI, 0x3f, NVN_FORMAT_BGRA8, NVN_FORMAT_RGBA8_SRGB};
static uint32_t factor(void) { static const uint8_t f[] = {1, 2, 5, 6, 9, 0x10, 0x13, 0x61, 0x64}; return f[rnd(9)]; }
static void change(VkPipeState *s) {
    int t = (int)rnd(8);
    va_st a = {.fmt = rnd(5) ? 0x20 + rnd(0x14) : 0, .offset = rnd(200), .stream = rnd(9) ? rnd(16) : rnd(32)};
    switch (rnd(24)) {
    case 0: s->vs = rnd(20) ? (const GfxShader *)&sh[rnd(6)] : NULL; break;
    case 1: s->fs = rnd(9) ? (const GfxShader *)&sh[6 + rnd(6)] : NULL; break;
    case 2: case 3: s->color_fmt[t] = FORMATS[rnd(9)]; break;
    case 4: if (rnd(3) == 0) memset(s->color_fmt, 0, sizeof s->color_fmt); break;
    case 5: s->color.blend_en ^= 1u << t; break;
    case 6: case 7: s->blend[t] = (blend_st){(uint64_t)t, factor(), factor(), factor(), factor(), 1 + rnd(5), 1 + rnd(5)}; break;
    case 8: s->chmask.mask ^= 1u << rnd(32); break;
    case 9: s->poly.cull = rnd(4); break;
    case 10: s->poly.front ^= 1; break;
    case 11: s->poly.mode = rnd(3); break;
    case 12: s->poly.offset_en ^= 1u << rnd(3); break;
    case 13: s->ds.dt ^= 1; break;
    case 14: s->ds.dw ^= 1; break;
    case 15: s->ds.df = 1 + rnd(8), s->ds.st ^= 1; break;
    case 16: s->ds.sf_f = 1 + rnd(8), s->ds.zpass_f = 1 + rnd(8); break;
    case 17: s->ds.sf_b = 1 + rnd(8), s->ds.fail_b = 1 + rnd(8), s->ds.zfail_b = 1 + rnd(8); break;
    case 18: s->depth_clamp ^= 1; break;
    case 19: s->raster_discard ^= 1, s->ms.a2c ^= rnd(2); break;
    case 20: s->prim = (uint8_t)rnd(15), s->prim_restart = (uint8_t)rnd(2); break;
    case 21: memcpy(&s->vattr[rnd(16)], &a, sizeof a); break;
    case 22: s->vstream[rnd(16)] = (vs_st){rnd(64), rnd(3)}; break;
    case 23: s->color.logic_op = rnd(16); break;
    }
}

static uint32_t factor_of(unsigned f) {
    return f == 1 ? VK_BLEND_FACTOR_ZERO : f == 2 ? VK_BLEND_FACTOR_ONE : f == 5 ? VK_BLEND_FACTOR_SRC_ALPHA : f == 6 ? VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA
           : f == 9 ? VK_BLEND_FACTOR_DST_COLOR : f == 0x10 ? VK_BLEND_FACTOR_SRC1_COLOR : f == 0x13 ? VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA
           : f == 0x61 ? VK_BLEND_FACTOR_CONSTANT_COLOR : VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA;
}

static void is_what_was_asked(const Cmd *c, const VkPipeState *s, const VkfHas *has, const VkdySet *set, const VkfState *fixed) {
    static const uint32_t MODE[] = {VK_POLYGON_MODE_POINT, VK_POLYGON_MODE_LINE, VK_POLYGON_MODE_FILL};
    static const uint32_t CLASS[] = {0, 1, 1, 1, 2, 2, 2, 2, 2, 2, 1, 1, 2, 2, 3};
    CHECK(c->cull == s->poly.cull && c->front == (s->poly.front == NVN_FRONT_FACE_CW ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE));
    CHECK(c->topology == vk_pipeline_topology(s->prim) && fixed->topology == CLASS[s->prim] && c->discard == s->raster_discard && c->restart == s->prim_restart);
    CHECK(c->dt == s->ds.dt && c->dw == s->ds.dw && c->op == s->ds.df - 1u && c->st == s->ds.st);
    CHECK(c->sop[0][0] == s->ds.fail_f - 1u && c->sop[0][1] == s->ds.zpass_f - 1u && c->sop[0][2] == s->ds.zfail_f - 1u && c->sop[0][3] == s->ds.sf_f - 1u);
    CHECK(c->sop[1][0] == s->ds.fail_b - 1u && c->sop[1][1] == s->ds.zpass_b - 1u && c->sop[1][2] == s->ds.zfail_b - 1u && c->sop[1][3] == s->ds.sf_b - 1u);
    CHECK(c->bias == ((s->poly.offset_en >> s->poly.mode & 1) || vk_pipeline_volume_bias(s)));
    uint32_t clamp = s->depth_clamp && has->depth_clamp, mode = has->fill_modes ? MODE[s->poly.mode] : VK_POLYGON_MODE_FILL;
    CHECK(set->clamp ? c->clamp == clamp && !fixed->clamp : c->clamp == ~0u && fixed->clamp == clamp);
    CHECK(set->polygon ? c->polygon == mode && !fixed->polygon : c->polygon == ~0u && fixed->polygon == mode);
    CHECK(set->a2c ? c->a2c == !!s->ms.a2c && !fixed->a2c : c->a2c == ~0u && fixed->a2c == !!s->ms.a2c);
    CHECK(fixed->logic == (has->logic_op && s->color.logic_op != NVN_LOGIC_OP_COPY ? s->color.logic_op + 1 : 0));
    CHECK(!fixed->cull && !fixed->front && !fixed->depth_test && !fixed->depth_write && !fixed->depth_op && !fixed->bias && !fixed->stencil[1][3]);
    int n = 0, two = 0;
    for (int i = 0; i < 8; i++)
        if (s->color_fmt[i]) n = i + 1;
    CHECK(fixed->targets == n);
    for (int i = 0; i < n; i++) {
        const blend_st *b = &s->blend[i];
        uint32_t on = s->color_fmt[i] && s->color_fmt[i] != 0x3f && s->color.blend_en >> i & 1;       // 0x3f: the device cannot blend it
        CHECK(set->blends ? c->on[i] == on && !fixed->blends : (fixed->blends >> i & 1) == on);
        uint32_t want[6] = {factor_of(b->src_rgb), factor_of(b->dst_rgb), b->eq_rgb - 1u, factor_of(b->src_a), factor_of(b->dst_a), b->eq_a - 1u};
        for (int k = 0; k < 6; k++) {
            CHECK(!set->blend || !on || ((const uint32_t *)&c->eq[i])[k] == want[k]);
            CHECK(fixed->blend[i][k] == (set->blend || !on ? 0 : want[k]));
            if (on && k % 3 != 2 && want[k] >= VK_BLEND_FACTOR_SRC1_COLOR) two = 1;
        }
    }
    two = two && s->fs && has->two_sources;
    CHECK(vkf_two_sources(s) == two);
    for (int i = 0; i < 8; i++) {
        uint32_t w = s->chmask.mask >> 4 * i & 15;
        if ((s->fs && !(((const Sh *)s->fs)->out >> i & 1)) || (i == 1 && two) || (vk_caps.null_attach && !s->color_fmt[i])) w = 0;
        CHECK(vk_pipeline_target_wmask(s, i) == w);
        if (i >= n) w = 0;
        CHECK(set->writes ? !fixed->writes && (i >= n || c->write[i] == w) : (fixed->writes >> 4 * i & 15) == w);
    }
}

static void inputs(const Cmd *c, const VkPipeState *s, uint32_t streams, int dynamic) {
    VkfInputs in;
    vkf_inputs(s, &in);
    const Sh *h = (const Sh *)s->vs;
    CHECK((int)in.n_attr == __builtin_popcount(h->in) && in.streams == streams && (int)in.n_bind == __builtin_popcount(streams));
    uint32_t seen = 0;
    for (uint32_t i = 0; i < in.n_attr; i++) {
        const VkVertexInputAttributeDescription2EXT *a = &in.a[i];
        CHECK(h->in >> a->location & 1 && (!i || a->location > in.a[i - 1].location) && a->sType == VK_STRUCTURE_TYPE_VERTEX_INPUT_ATTRIBUTE_DESCRIPTION_2_EXT && !a->pNext);
        va_st from = {0};
        if (a->location < 16) memcpy(&from, &s->vattr[a->location], 4);
        VkFormat f = vk_vertex_format((int)from.fmt, NULL);
        static const VkFormat zero[] = {[GFX_TYPE_FLOAT] = VK_FORMAT_R32_SFLOAT, [GFX_TYPE_SINT] = VK_FORMAT_R32_SINT, [GFX_TYPE_UINT] = VK_FORMAT_R32_UINT};
        if (f && from.stream < 16) CHECK(a->binding == from.stream && a->offset == from.offset && a->format == f);
        else CHECK(a->binding == VK_PIPE_ZERO_BINDING && !a->offset && a->format == zero[h->type[a->location]]);
        seen |= 1u << a->binding;
    }
    CHECK(seen == streams);
    for (uint32_t i = 0; i < in.n_bind; i++) {
        const VkVertexInputBindingDescription2EXT *b = &in.b[i];
        vs_st from = b->binding < 16 ? s->vstream[b->binding] : (vs_st){0};
        CHECK(streams >> b->binding & 1 && (!i || b->binding > in.b[i - 1].binding) && b->stride == from.stride && b->divisor == 1);
        CHECK(b->inputRate == (from.divisor ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX) && b->sType == VK_STRUCTURE_TYPE_VERTEX_INPUT_BINDING_DESCRIPTION_2_EXT);
    }
    if (dynamic) CHECK(c->n_attr == in.n_attr && c->n_bind == in.n_bind && !memcmp(c->a, in.a, in.n_attr * sizeof *in.a) && !memcmp(c->b, in.b, in.n_bind * sizeof *in.b));
}

int main(int argc, char **argv) {
    int mode = argc > 1 ? atoi(argv[1]) : 0;
    if (mode < 2) {
        with_ctx = mode;
        formats();
        if (!mode) return puts("ok: formats without a device"), 0;
        puts("ok: formats");
        return 0;
    }
    CHECK(vk_vertex_format(NVN_FORMAT_RGB16F, NULL) == VK_FORMAT_R16G16B16_SFLOAT);      // the device is not there yet
    with_ctx = 1;
    VkFormat lack[] = {VK_FORMAT_R16G16B16_SFLOAT, VK_FORMAT_R8G8B8_SINT, VK_FORMAT_R16G16B16_SINT, VK_FORMAT_R16G16B16A16_SINT, VK_FORMAT_R32G32B32_SFLOAT, VK_FORMAT_B10G11R11_UFLOAT_PACK32};
    memcpy(lacks, lack, sizeof lack);
    lacking();
    for (int i = 0; i < 12; i++) {
        sh[i] = (Sh){.in = rnd(1 << 20) & rnd(1 << 20), .out = rnd(256) | rnd(256)};
        for (int k = 0; k < 32; k++) sh[i].type[k] = (int)rnd(3);
    }
    uint64_t made = 0, all = 0;
    int biased = 0;
    for (int run = 0; run < 64; run++) {            // each a device with other abilities
        VkfHas has = {(uint8_t)rnd(2), (uint8_t)rnd(2), (uint8_t)rnd(2), (uint8_t)rnd(2)};
        vk_caps.null_attach = rnd(2);
        VkdySet set = {0};
        if (rnd(2)) set.inputs = (PFN_vkCmdSetVertexInputEXT)set_any;
        if (rnd(2) && has.depth_clamp) set.clamp = set_clamp;
        if (rnd(2)) set.polygon = (PFN_vkCmdSetPolygonModeEXT)set_any;
        if (rnd(2)) set.blends = (PFN_vkCmdSetColorBlendEnableEXT)set_any;
        if (rnd(2)) set.blend = (PFN_vkCmdSetColorBlendEquationEXT)set_any;
        if (rnd(2)) set.writes = (PFN_vkCmdSetColorWriteMaskEXT)set_any;
        if (rnd(2)) set.a2c = set_a2c;
        vkf_open(&has), vkdy_open(&set);
        const VkDynamicState *list;
        uint32_t n = vkdy_list(&list), extra = !!set.clamp + !!set.polygon + !!set.blends + !!set.blend + !!set.writes + !!set.a2c;
        CHECK(n == 19 + extra);
        int in_list = 0;
        for (uint32_t i = 0; i < n; i++) in_list |= list[i] == VK_DYNAMIC_STATE_VERTEX_INPUT_EXT ? 1 : list[i] == VK_DYNAMIC_STATE_VERTEX_INPUT_BINDING_STRIDE ? 2 : 0;
        CHECK(in_list == (set.inputs ? 1 : 2));
        for (uint32_t i = 0; i < n; i++)
            for (uint32_t k = 0; k < i; k++) CHECK(list[i] != list[k]);
        VkPipeState s;
        vk_pipe_state_defaults(&s);
        Cmd held;
        hold_nothing(&held);
        VkVtxIn *kept = NULL;
        int valid = 0;
        for (int i = 0; i < 4000; i++, step++) {
            VkPipeState old = s;
            for (int k = (int)rnd(3); k; k--) change(&s);
            if (rnd(200) == 0) vk_pipe_state_defaults(&s);
            if (rnd(60) == 0) {                      // what a volume mask draw sets
                s.ds.dt = 1, s.ds.dw = 0, s.ds.df = rnd(2) ? NVN_DEPTH_FUNC_LEQUAL : NVN_DEPTH_FUNC_GEQUAL, s.color.blend_en |= 1, s.poly.offset_en = 0;
                s.blend[0].eq_rgb = NVN_BLEND_EQUATION_REVERSE_SUB, s.blend[0].src_rgb = s.blend[0].dst_rgb = NVN_BLEND_FUNC_ONE;
                CHECK(vk_pipeline_volume_bias(&s) == (s.ds.df == NVN_DEPTH_FUNC_LEQUAL ? -1 : 1));
                biased++;
            }
            if (rnd(100) == 0) valid = 0, hold_nothing(&held);
            if (memcmp(&old, &s, sizeof s)) free(kept), kept = NULL;
            calls = inputs_set = 0;
            uint32_t told = 99, streams = vk_pipeline_set_dynamic_delta((VkCommandBuffer)&held, &s, valid, &kept, &told);
            CHECK((int)told == calls);
            made += told;
            if (valid && !memcmp(&old, &s, sizeof s)) CHECK(!calls);
            Cmd whole;
            hold_nothing(&whole), calls = 0;
            CHECK(vk_pipeline_set_dynamic((VkCommandBuffer)&whole, &s) == streams);
            all += (uint64_t)calls;
            VkfState f;
            vkf_state(&s, &f);
            if (!s.vs) held.n_attr = whole.n_attr = 0;     // it reads none
            CHECK(!memcmp(&held, &whole, offsetof(Cmd, on)));
            vkdy_fixed(&f);
            is_what_was_asked(&held, &s, &has, &set, &f);
            is_what_was_asked(&whole, &s, &has, &set, &f);
            if (s.vs) inputs(&held, &s, streams, set.inputs != NULL); else CHECK(streams == VK_PIPE_ALL_BINDINGS);
            valid = 1;
        }
        free(kept);
    }
    ready = 0;
    VkVtxIn *none = NULL;
    uint32_t told;
    CHECK(vk_pipeline_set_dynamic(NULL, NULL) == VK_PIPE_ALL_BINDINGS && vk_pipeline_set_dynamic_delta(NULL, NULL, 1, &none, &told) == VK_PIPE_ALL_BINDINGS && !told);
    printf("ok: %d states, %d volume masks, %.2f commands a state instead of %.2f\n", step, biased, (double)made / step, (double)all / step);
    return 0;
}
