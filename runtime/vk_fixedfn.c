#include "vk_fixedfn.h"

#include <string.h>

#include "host.h"
#include "platform/platform.h"
#include "tex.h"

#define LOG_ONCE(...) do { static volatile int32_t once_; if (!plat_xchg32(&once_, 1)) rt_log(__VA_ARGS__); } while (0)

static VkfHas has;
void vkf_open(const VkfHas *h) { has = *h; }

// ---- formats. Vulkan numbers those of one component size in runs, a run per count of components and in it one format
// per way to read them; so does NVN, with other sizes of run and another order.

enum { UNORM, SNORM, USCALED, SSCALED, UINT, SINT, SFLOAT };

static VkFormat plain(int bits, int components, int kind) {
    static const VkFormat first8[] = {VK_FORMAT_R8_UNORM, VK_FORMAT_R8G8_UNORM, VK_FORMAT_R8G8B8_UNORM, VK_FORMAT_R8G8B8A8_UNORM};
    int c = components - 1;
    return (VkFormat)(bits == 8 ? (int)first8[c] + kind : bits == 16 ? VK_FORMAT_R16_UNORM + 7 * c + kind : VK_FORMAT_R32_UINT + 3 * c + kind - UINT);
}

typedef struct { uint8_t bits, components, kind; VkFormat format; } Attr;    // bits 0: not one of the runs

static Attr attribute(int nvn) {
    static const uint8_t bits[] = {8, 8, 8, 8, 16, 16, 16, 16, 16, 32, 32, 32}, scaled_bits[] = {8, 8, 16, 16, 32, 32},
                         kind[] = {UNORM, SNORM, UINT, SINT, SFLOAT, UNORM, SNORM, UINT, SINT, SFLOAT, UINT, SINT},
                         scaled_kind[] = {USCALED, SSCALED, USCALED, SSCALED, UINT, SINT};   // 32 bits: no such format, read as integers
    static const struct { uint8_t nvn, kind; VkFormat format; } single[] = {
        {0x3d, UNORM, VK_FORMAT_A2B10G10R10_UNORM_PACK32},     {0x3e, UINT, VK_FORMAT_A2B10G10R10_UINT_PACK32},
        {0x3f, SFLOAT, VK_FORMAT_B10G11R11_UFLOAT_PACK32},     {0x69, SNORM, VK_FORMAT_A2B10G10R10_SNORM_PACK32},
        {0x6a, SINT, VK_FORMAT_A2B10G10R10_SINT_PACK32},       {0x6b, USCALED, VK_FORMAT_A2B10G10R10_USCALED_PACK32},
        {0x6c, SSCALED, VK_FORMAT_A2B10G10R10_SSCALED_PACK32}, {NVN_FORMAT_BGRA8, UNORM, VK_FORMAT_B8G8R8A8_UNORM}};
    Attr a = {0};
    int i = nvn - 1, scaled = nvn - 0x51;
    if (i >= 0 && i < 48) a = (Attr){bits[i % 12], (uint8_t)(1 + i / 12), kind[i % 12], 0};
    else if (scaled >= 0 && scaled < 24) a = (Attr){scaled_bits[scaled % 6], (uint8_t)(1 + scaled / 6), scaled_kind[scaled % 6], 0};
    if (a.bits) a.format = plain(a.bits, a.components, a.kind);
    for (size_t k = 0; k < sizeof single / sizeof *single; k++)
        if (single[k].nvn == nvn) a.kind = single[k].kind, a.format = single[k].format;
    return a;
}

static uint8_t gfx_type(int kind) { return kind == UINT ? GFX_TYPE_UINT : kind == SINT ? GFX_TYPE_SINT : GFX_TYPE_FLOAT; }

static uint8_t target_type(VkFormat format) {
    int f = (int)format;
    return gfx_type(f >= VK_FORMAT_R8_UNORM && f < VK_FORMAT_A2R10G10B10_UNORM_PACK32 ? (f - VK_FORMAT_R8_UNORM) % 7
                    : f >= VK_FORMAT_A2R10G10B10_UNORM_PACK32 && f < VK_FORMAT_R16_UNORM ? (f - VK_FORMAT_A2R10G10B10_UNORM_PACK32) % 6
                    : f >= VK_FORMAT_R16_UNORM && f < VK_FORMAT_R32_UINT ? (f - VK_FORMAT_R16_UNORM) % 7
                    : f >= VK_FORMAT_R32_UINT && f <= VK_FORMAT_R32G32B32A32_SFLOAT ? UINT + (f - VK_FORMAT_R32_UINT) % 3 : UNORM);
}

enum { WIDENED = 1, MISSING = 2, NOT_SCALED = 4 };
typedef struct {
    VkFormat target, vertex;
    uint8_t type, vertex_type, depth, stencil, blends, notes;
} Format;

static Format describe(int nvn) {
    Format f = {0};
    VkCtx *c = vk_ctx();
    VkFormatProperties p;
    TexVkFormat t;
    if (tex_vk_format(nvn, &t)) {
        f.target = t.vk, f.depth = t.depth, f.stencil = t.stencil, f.type = target_type(t.vk);
        if (c) vkGetPhysicalDeviceFormatProperties(c->phys, t.vk, &p), f.blends = !!(p.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT);
    }
    Attr a = attribute(nvn);
    if (!a.format) return f;
    f.vertex = a.format, f.vertex_type = gfx_type(a.kind);
    if (nvn >= 0x51 && a.bits == 32) f.notes |= NOT_SCALED;
    if (!c) return f;
    vkGetPhysicalDeviceFormatProperties(c->phys, f.vertex, &p);
    if (p.bufferFeatures & VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT) return f;
    // Three small components are optional: then four are read, and the shader ignores the last
    f.vertex = a.components == 3 && a.bits < 32 ? plain(a.bits, 4, a.kind) : VK_FORMAT_UNDEFINED;
    if (f.vertex) vkGetPhysicalDeviceFormatProperties(c->phys, f.vertex, &p);
    if (f.vertex && p.bufferFeatures & VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT) f.notes |= WIDENED;
    else f.vertex = VK_FORMAT_UNDEFINED, f.notes |= MISSING;
    return f;
}

static const Format *format_of(int nvn) {
    static Format all[256];
    static int ready;
    static PlatMutex lock = PLAT_MUTEX_INIT;
    if (!__atomic_load_n(&ready, __ATOMIC_ACQUIRE)) {
        plat_mutex_lock(&lock);
        if (!ready) {
            for (int i = 1; i < 256; i++) all[i] = describe(i);
            __atomic_store_n(&ready, vk_ctx() != NULL, __ATOMIC_RELEASE);
        }
        plat_mutex_unlock(&lock);
    }
    return &all[nvn > 0 && nvn < 256 ? nvn : 0];
}

VkFormat vkf_target(int nvn, int *depth, int *stencil) {
    const Format *f = format_of(nvn);
    *depth = f->depth, *stencil = f->stencil;
    return f->target;
}

VkFormat vk_vertex_format(int nvn, int *type) {
    const Format *f = format_of(nvn);
    if (type) *type = f->vertex_type;
    if (!f->notes) return f->vertex;
    if (f->notes & NOT_SCALED) LOG_ONCE("vk_pipeline: 32-bit *_UI2F/*_I2F vertex formats are read as integers (first: %#x)", nvn);
    if (f->notes & WIDENED) LOG_ONCE("vk_pipeline: a vertex format of three components unsupported, read as four (first: NVN %#x)", nvn);
    if (f->notes & MISSING) LOG_ONCE("vk_pipeline: vertex format unsupported (first: NVN %#x)", nvn);
    return f->vertex;
}

void vk_pipeline_answers(const VkPipeState *s, GfxShaderAnswers *vs, GfxShaderAnswers *fs) {
    for (int i = 0; vs && i < 16; i++) vs->attr_type[i] = format_of((int)(s->vattr[i] & 0xff))->vertex_type;   // va_st.fmt
    for (int i = 0; fs && i < 8; i++) fs->frag_out_type[i] = format_of(s->color_fmt[i])->type;
}

// ---- values

static uint8_t blend_factor(unsigned f) {
    static const uint8_t low[] = {[1] = VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_SRC_COLOR, VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR,
                                  VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_FACTOR_DST_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA,
                                  VK_BLEND_FACTOR_DST_COLOR, VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR, VK_BLEND_FACTOR_SRC_ALPHA_SATURATE};
    if (f && f < sizeof low) return low[f];
    if (f >= NVN_BLEND_FUNC_SRC1_COLOR && f <= NVN_BLEND_FUNC_ONE_MINUS_SRC1_ALPHA) return (uint8_t)(VK_BLEND_FACTOR_SRC1_COLOR + f - NVN_BLEND_FUNC_SRC1_COLOR);
    if (f >= 0x61 && f <= 0x64) return (uint8_t)(VK_BLEND_FACTOR_CONSTANT_COLOR + f - 0x61);
    LOG_ONCE("vk_pipeline: unknown NVN blend factor %#x, using ONE", f);
    return VK_BLEND_FACTOR_ONE;
}

// Of the enumerations that NVN has in Vulkan's order but counts from one; `other` for a value that is none
static uint8_t from_one(unsigned v, unsigned most, uint8_t other) { return v && v <= most ? (uint8_t)(v - 1) : other; }
static uint8_t blend_op(unsigned e) { return from_one(e, 5, VK_BLEND_OP_ADD); }
static uint8_t compare(unsigned f) { return from_one(f, 8, VK_COMPARE_OP_ALWAYS); }
static uint8_t stencil_op(unsigned o) { return from_one(o, 8, VK_STENCIL_OP_KEEP); }

// Quads are drawn as triangles through an index buffer of the replay's, a line loop as a strip with one line more; a
// strip of quads has the triangles of a triangle strip.
VkPrimitiveTopology vk_pipeline_topology(int prim) {
    static const uint8_t of[] = {
        [NVN_DRAW_PRIMITIVE_POINTS] = VK_PRIMITIVE_TOPOLOGY_POINT_LIST,
        [NVN_DRAW_PRIMITIVE_LINES] = VK_PRIMITIVE_TOPOLOGY_LINE_LIST,
        [NVN_DRAW_PRIMITIVE_LINE_LOOP] = VK_PRIMITIVE_TOPOLOGY_LINE_STRIP,
        [NVN_DRAW_PRIMITIVE_LINE_STRIP] = VK_PRIMITIVE_TOPOLOGY_LINE_STRIP,
        [NVN_DRAW_PRIMITIVE_TRIANGLES] = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
        [NVN_DRAW_PRIMITIVE_TRIANGLE_STRIP] = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
        [NVN_DRAW_PRIMITIVE_TRIANGLE_FAN] = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN,
        [NVN_DRAW_PRIMITIVE_QUADS] = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
        [NVN_DRAW_PRIMITIVE_QUAD_STRIP] = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
        [NVN_DRAW_PRIMITIVE_POLYGON] = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN,
        [NVN_DRAW_PRIMITIVE_LINES_ADJACENCY] = VK_PRIMITIVE_TOPOLOGY_LINE_LIST_WITH_ADJACENCY,
        [NVN_DRAW_PRIMITIVE_LINE_STRIP_ADJACENCY] = VK_PRIMITIVE_TOPOLOGY_LINE_STRIP_WITH_ADJACENCY,
        [NVN_DRAW_PRIMITIVE_TRIANGLES_ADJACENCY] = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST_WITH_ADJACENCY,
        [NVN_DRAW_PRIMITIVE_TRIANGLE_STRIP_ADJACENCY] = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP_WITH_ADJACENCY,
        [NVN_DRAW_PRIMITIVE_PATCHES] = VK_PRIMITIVE_TOPOLOGY_PATCH_LIST};
    return prim >= 0 && prim < (int)sizeof of ? (VkPrimitiveTopology)of[prim] : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
}

int vkf_topology_class(int t) {
    enum { LINES = 1 << VK_PRIMITIVE_TOPOLOGY_LINE_LIST | 1 << VK_PRIMITIVE_TOPOLOGY_LINE_STRIP | 1 << VK_PRIMITIVE_TOPOLOGY_LINE_LIST_WITH_ADJACENCY |
                   1 << VK_PRIMITIVE_TOPOLOGY_LINE_STRIP_WITH_ADJACENCY };
    return t == VK_PRIMITIVE_TOPOLOGY_POINT_LIST ? VKF_POINTS : t == VK_PRIMITIVE_TOPOLOGY_PATCH_LIST ? VKF_PATCHES : LINES >> t & 1 ? VKF_LINES : VKF_TRIANGLES;
}

int vk_pipeline_tex_type(int target) {
    static const uint8_t of[] = {
        [NVN_TEXTURE_TARGET_1D] = GFX_TEX_1D, [NVN_TEXTURE_TARGET_1D_ARRAY] = GFX_TEX_1D_ARRAY, [NVN_TEXTURE_TARGET_BUFFER] = GFX_TEX_BUFFER,
        [NVN_TEXTURE_TARGET_2D] = GFX_TEX_2D, [NVN_TEXTURE_TARGET_2D_ARRAY] = GFX_TEX_2D_ARRAY, [NVN_TEXTURE_TARGET_RECTANGLE] = GFX_TEX_2D,
        [NVN_TEXTURE_TARGET_2D_MULTISAMPLE] = GFX_TEX_2D_MS, [NVN_TEXTURE_TARGET_2D_MULTISAMPLE_ARRAY] = GFX_TEX_2D_MS_ARRAY,
        [NVN_TEXTURE_TARGET_3D] = GFX_TEX_3D, [NVN_TEXTURE_TARGET_CUBEMAP] = GFX_TEX_CUBE, [NVN_TEXTURE_TARGET_CUBEMAP_ARRAY] = GFX_TEX_CUBE_ARRAY};
    return target >= 0 && target < (int)sizeof of ? of[target] : GFX_TEX_2D;
}

void vk_pipe_state_defaults(VkPipeState *s) {
    enum { KEEP = NVN_STENCIL_OP_KEEP, ONE = NVN_BLEND_FUNC_ONE, ZERO = NVN_BLEND_FUNC_ZERO, ADD = NVN_BLEND_EQUATION_ADD };
    *s = (VkPipeState){.samples = 1, .prim = NVN_DRAW_PRIMITIVE_TRIANGLES, .chmask = {~0u}, .ms = {.enable = 1},
                       .color = {.logic_op = NVN_LOGIC_OP_COPY, .alpha_func = NVN_ALPHA_FUNC_ALWAYS},
                       .poly = {.cull = NVN_FACE_NONE, .front = NVN_FRONT_FACE_CCW, .mode = NVN_POLYGON_MODE_FILL},
                       .ds = {.dw = 1, .df = NVN_DEPTH_FUNC_LESS, .sf_f = NVN_STENCIL_FUNC_ALWAYS, .sf_b = NVN_STENCIL_FUNC_ALWAYS,
                              .fail_f = KEEP, .zfail_f = KEEP, .zpass_f = KEEP, .fail_b = KEEP, .zfail_b = KEEP, .zpass_b = KEEP}};
    for (unsigned i = 0; i < 8; i++) s->blend[i] = (blend_st){.target = i, .src_rgb = ONE, .dst_rgb = ZERO, .src_a = ONE, .dst_a = ZERO, .eq_rgb = ADD, .eq_a = ADD};
}

// ---- targets

static unsigned blending(const VkPipeState *s) {        // one bit per target that has a format that can blend
    unsigned on = 0;
    for (unsigned left = s->color.blend_en; left; left &= left - 1) {
        int i = __builtin_ctz(left);
        if (format_of(s->color_fmt[i])->blends) on |= 1u << i;
    }
    return on;
}

static int second_source(unsigned f) { return f >= NVN_BLEND_FUNC_SRC1_COLOR && f <= NVN_BLEND_FUNC_ONE_MINUS_SRC1_ALPHA; }
int vkf_two_sources(const VkPipeState *s) {
    if (!s->fs || !has.two_sources) return 0;
    for (unsigned left = blending(s); left; left &= left - 1) {
        blend_st b = s->blend[__builtin_ctz(left)];
        if (second_source(b.src_rgb) || second_source(b.dst_rgb) || second_source(b.src_a) || second_source(b.dst_a)) return 1;
    }
    return 0;
}

static uint32_t nibbles(uint32_t bits) {                // four bits for each of eight
    bits = (bits | bits << 12) & 0x000f000fu, bits = (bits | bits << 6) & 0x03030303u, bits = (bits | bits << 3) & 0x11111111u;
    return bits * 15;
}

// Four bits a target. Maxwell leaves a target alone that the fragment shader has no output for; Vulkan would write
// anything, which on AMD made the grass in front of Link lime green. Nor may it be written with zeros: the pass that
// draws transparency at half size has its own linear depth bound as target 7 and reads it, and with zeros in it the fog
// over distant geometry had rectangles of clear sky. The placeholder of an empty slot is not written either.
static uint32_t writes(const VkPipeState *s) {
    uint32_t to = s->fs ? gfx_shader_outputs(s->fs, NULL) & 0xff : 0xff;
    if (to & 2 && vkf_two_sources(s)) to &= ~2u;
    for (int i = 0; vk_caps.null_attach && i < 8; i++)
        if (!s->color_fmt[i]) to &= ~(1u << i);
    return s->chmask.mask & nibbles(to);
}
uint32_t vk_pipeline_target_wmask(const VkPipeState *s, int i) { return writes(s) >> 4 * i & 15; }

// ---- the depth offset

static int polygon_mode(const VkPipeState *s) { return s->poly.mode < NVN_POLYGON_MODE_FILL ? (int)s->poly.mode : NVN_POLYGON_MODE_FILL; }
static int offset_on(const VkPipeState *s) { return s->poly.offset_en >> polygon_mode(s) & 1; }   // a switch for each mode

// TotK marks the pixels inside its water volumes (seen at puddles) in a quarter-size mask: it draws a volume's front
// faces with a LEQUAL depth test and no depth write, blending ONE/ONE with reverse subtract into one channel, against a
// depth it rebuilt at that size from its linear depth. The volume's top face lies on the water surface, so the test
// compares that surface with itself through two roundings and two sampling positions: on a puddle the face came out
// up to 7 ulp in front of or behind the rebuilt depth, and up to about 0.6 of a pixel of its depth slope (64 ulp) behind
// it. The camera's sub-millimetre idle motion moved that pattern every frame and the mask with it: the puddle's
// reflection, which the mask turns on, flickered over a few hundred pixels a frame, and more with DLAA, whose jitter
// moves the rebuilt depth but not the volume. Such a draw, when the game sets no polygon offset for it, gets a depth
// bias toward the viewer of VOLUME_BIAS_UNITS plus VOLUME_BIAS_SLOPE times its depth slope (one pixel of it), so a
// surface the face lies on counts as inside, as the test's equal case means; a surface farther from the face than a
// pixel of its slope is decided as before. Only tests whose equal case passes (LEQUAL, GEQUAL) get the bias, toward
// passing. The same pass also draws state-alike draws with GREATER, whose equal case fails: the volume's back faces
// into the same channel and, in towns and in rain, another shader's front faces into the red channel. Biasing those
// toward passing would turn the game's tie the other way, so they are left as the game sets them.
// TOTK_VOLUME_MASK_BIAS=0 (test) leaves every such draw as the game sets it.
int vk_pipeline_volume_bias(const VkPipeState *s) {
    static int knob = -1;
    if (knob < 0) knob = rt_knob("VOLUME_MASK_BIAS", "1");
    if (!RT_KNOB_ON(knob)) return 0;
    const ds_st *d = &s->ds;
    const blend_st *b = &s->blend[0];
    if (!d->dt || d->dw || offset_on(s) || !(s->color.blend_en & 1) ||
        b->eq_rgb != NVN_BLEND_EQUATION_REVERSE_SUB || b->src_rgb != NVN_BLEND_FUNC_ONE || b->dst_rgb != NVN_BLEND_FUNC_ONE)
        return 0;
    return d->df == NVN_DEPTH_FUNC_LEQUAL ? -1 : d->df == NVN_DEPTH_FUNC_GEQUAL;
}

// ---- the whole

void vkf_state(const VkPipeState *s, VkfState *to) {
    const ds_st d = s->ds;
    *to = (VkfState){
        .cull = s->poly.cull & VK_CULL_MODE_FRONT_AND_BACK,             // NVN_FACE_* are Vulkan's bits
        // The game's window origin is the upper left, and the viewport the replay turns over puts the pixels where NVN
        // has them, so the faces wind the same way too.
        .front = s->poly.front == NVN_FRONT_FACE_CW ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE,
        .topology = (uint8_t)vk_pipeline_topology(s->prim),
        .polygon = (uint8_t)(has.fill_modes ? NVN_POLYGON_MODE_FILL - polygon_mode(s) : VK_POLYGON_MODE_FILL),    // the reverse order
        .clamp = s->depth_clamp && has.depth_clamp, .a2c = !!s->ms.a2c, .discard = !!s->raster_discard, .restart = !!s->prim_restart,
        .depth_test = d.dt, .depth_write = d.dw, .depth_op = compare(d.df), .stencil_test = d.st,
        .bias = offset_on(s) || vk_pipeline_volume_bias(s),
        .logic = (uint8_t)(has.logic_op && s->color.logic_op != NVN_LOGIC_OP_COPY ? s->color.logic_op + 1 : 0),
        .stencil = {{stencil_op(d.fail_f), stencil_op(d.zpass_f), stencil_op(d.zfail_f), compare(d.sf_f)},
                    {stencil_op(d.fail_b), stencil_op(d.zpass_b), stencil_op(d.zfail_b), compare(d.sf_b)}}};
    for (int i = 0; i < 8; i++)
        if (s->color_fmt[i]) to->targets = (uint8_t)(i + 1);
    if (!to->targets) return;
    to->writes = writes(s) & nibbles((1u << to->targets) - 1);
    to->blends = (uint8_t)blending(s);
    for (unsigned left = to->blends; left; left &= left - 1) {
        int i = __builtin_ctz(left);
        blend_st b = s->blend[i];
        uint8_t v[6] = {blend_factor(b.src_rgb), blend_factor(b.dst_rgb), blend_op(b.eq_rgb), blend_factor(b.src_a), blend_factor(b.dst_a), blend_op(b.eq_a)};
        memcpy(to->blend[i], v, sizeof v);
    }
}

// ---- vertex input

void vkf_inputs(const VkPipeState *s, VkfInputs *to) {
    GfxShaderIo io[32];
    uint32_t reads = gfx_shader_inputs(s->vs, io);
    to->n_attr = to->n_bind = to->streams = 0;
    for (uint32_t left = reads; left; left &= left - 1) {
        uint32_t at = (uint32_t)__builtin_ctz(left);
        va_st from = {0};
        if (at < 16) memcpy(&from, &s->vattr[at], sizeof from);
        VkFormat f = from.stream < 16 ? vk_vertex_format((int)from.fmt, NULL) : VK_FORMAT_UNDEFINED;
        VkVertexInputAttributeDescription2EXT a = {VK_STRUCTURE_TYPE_VERTEX_INPUT_ATTRIBUTE_DESCRIPTION_2_EXT, NULL, at, from.stream, f, from.offset};
        // Maxwell gives an attribute without a format as one fixed component of 0, so the shader reads (0, 0, 0, 1). The
        // foliage shaders sway a vertex by one minus the alpha of its colour: what has no colour must stand still.
        if (!f) a.binding = VK_PIPE_ZERO_BINDING, a.offset = 0, a.format = io[at].type == GFX_TYPE_UINT ? VK_FORMAT_R32_UINT : io[at].type == GFX_TYPE_SINT ? VK_FORMAT_R32_SINT : VK_FORMAT_R32_SFLOAT;
        to->a[to->n_attr++] = a, to->streams |= 1u << a.binding;
    }
    for (uint32_t left = to->streams; left; left &= left - 1) {
        uint32_t i = (uint32_t)__builtin_ctz(left);
        vs_st from = i < 16 ? s->vstream[i] : (vs_st){0};
        if (from.divisor > 1) LOG_ONCE("vk_pipeline: instance divisor %u treated as 1 (no VK_EXT_vertex_attribute_divisor)", from.divisor);
        to->b[to->n_bind++] = (VkVertexInputBindingDescription2EXT){VK_STRUCTURE_TYPE_VERTEX_INPUT_BINDING_DESCRIPTION_2_EXT, NULL, i, from.stride,
                                                                    from.divisor ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX, 1};
    }
}
