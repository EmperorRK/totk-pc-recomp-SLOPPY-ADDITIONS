// Phase 10B — reads a fragment shader's SPIR-V for the two things the alpha cutout needs: whether it can discard, and
// which texture an input varying is sampled as. TotK's translator gives the stage one UniformConstant variable per
// texture (Binding), one Input variable per varying (Location), reads inputs component by component through
// OpAccessChain and rarely names anything, so the UV has to be recovered from the sample instructions themselves: for
// every plain (non-Dref) texture sample, the coordinate operand is traced back through loads, component extracts,
// vector shuffles, selects and arithmetic to the Input Location it came from. The location a majority of samples use
// is the stage's UV, and the lowest texture binding sampled with it is the material texture the cutout tests.
//
// The scan reads the module the translator produced for the answers this draw uses (the pipeline's own GfxShader), so
// it is exact for that stage: no heuristics over binding order beyond "the material texture is the lowest binding",
// and no dependence on names. A module with no plain texture sample, or whose coordinates are projected/computed rather
// than interpolated, yields uv_loc 0xff and has_tex 0 and keeps the old opaque behaviour.
#include "vk_rt_shader.h"

#include <stdlib.h>
#include <string.h>

#include "gfx.h"

enum {
    OP_TYPE_FLOAT = 22, OP_TYPE_VECTOR = 23, OP_TYPE_IMAGE = 25, OP_TYPE_SAMPLED_IMAGE = 27,
    OP_TYPE_POINTER = 32, OP_CONSTANT = 43, OP_VARIABLE = 59, OP_LOAD = 61, OP_STORE = 62,
    OP_ACCESS_CHAIN = 65, OP_IN_BOUNDS_ACCESS_CHAIN = 66, OP_VECTOR_SHUFFLE = 79, OP_COMPOSITE_CONSTRUCT = 80,
    OP_COMPOSITE_EXTRACT = 81, OP_COMPOSITE_INSERT = 82, OP_COPY_OBJECT = 83, OP_SAMPLED_IMAGE = 86,
    OP_SAMPLE = 87, OP_SAMPLE_EXPLICIT = 88, OP_SAMPLE_DREF = 89, OP_SAMPLE_DREF_EXPLICIT = 90,
    OP_SAMPLE_PROJ = 91, OP_SAMPLE_PROJ_EXPLICIT = 92, OP_FETCH = 95, OP_GATHER = 96, OP_DREF_GATHER = 97,
    OP_SELECT = 169, OP_KILL = 252, OP_DEMOTE = 5380,
    DEC_LOCATION = 30, DEC_BINDING = 33, SC_INPUT = 1, SC_UNIFORM_CONSTANT = 0,
};

#define RT_SCAN_MAX_BOUND (1u << 21)

typedef struct {
    const uint32_t *w;
    uint64_t n;
    uint32_t bound;
    const uint32_t **def;     // result id -> its instruction (first word), NULL none
    uint8_t *var_kind;        // variable id -> storage class + 1 (0: not a variable)
    uint32_t *var_type;       // variable id -> result type id
    uint32_t *var_loc;        // variable id -> Location + 1
    uint32_t *var_bind;       // variable id -> Binding + 1
    uint32_t *const_u;        // constant id -> value
    uint8_t *is_const;
    uint8_t *type_img_float;  // OpTypeImage id -> float, non-depth image
    uint32_t *mem_val;        // load result id -> value stored to its pointer before the load
    uint32_t *vis;            // resolver visit marks
    uint32_t vis_epoch;
} Scan;

static uint32_t *rt_u32(size_t n) { return calloc(n ? n : 1, sizeof(uint32_t)); }
static uint8_t *rt_u8(size_t n) { return calloc(n ? n : 1, sizeof(uint8_t)); }

// One resolved value: the single Input Location it derives from (or -1), the components touched (bit per component, 0
// when unknown), and whether leaves came from different locations (then it is not a UV).
typedef struct { int loc, amb; uint32_t mask; } Res;

static void res_merge(Res *d, Res s) {
    if (s.loc < 0) return;
    if (d->loc < 0) { d->loc = s.loc; d->mask = s.mask; d->amb = s.amb; return; }
    if (d->loc != s.loc) d->amb = 1;
    d->mask |= s.mask;
}

// Result-bearing opcodes this scan walks. Opcodes without a result (stores, branches, decorations) must not be
// recorded, or the resolver would read one instruction's operands as another's result id.
static int instr_result(uint32_t op) {
    switch (op) {
    case OP_TYPE_FLOAT: case OP_TYPE_VECTOR: case OP_TYPE_IMAGE: case OP_TYPE_SAMPLED_IMAGE: case OP_TYPE_POINTER:
    case 19: case 20: case 21: case 24: case 28: case 29: case 30: case 33: case 41: case 42: case OP_CONSTANT:
    case 44: case 46: case OP_VARIABLE: case OP_LOAD: case OP_ACCESS_CHAIN: case OP_IN_BOUNDS_ACCESS_CHAIN:
    case OP_VECTOR_SHUFFLE: case OP_COMPOSITE_CONSTRUCT: case OP_COMPOSITE_EXTRACT: case OP_COMPOSITE_INSERT:
    case OP_COPY_OBJECT: case OP_SAMPLED_IMAGE: case OP_SAMPLE: case OP_SAMPLE_EXPLICIT: case OP_SAMPLE_DREF:
    case OP_SAMPLE_DREF_EXPLICIT: case OP_SAMPLE_PROJ: case OP_SAMPLE_PROJ_EXPLICIT: case OP_FETCH: case OP_GATHER:
    case OP_DREF_GATHER: case 98: case OP_SELECT:
    case 124: case 126: case 127: case 128: case 129: case 130: case 131: case 132: case 133: case 134: case 136:
    case 138: case 139: case 140: case 141: case 142: case 143: case 144: case 145: case 146: case 148:
    case 154: case 155: case 156: case 157: case 168: case 170: case 171: case 176: case 177: case 180: case 184:
    case 186: case 188: case 190: case 207: case 208: case 209: case 245:
        return 1;
    default: return 0;
    }
}

// A literal operand is an id for most instructions and a literal count/index for the composites; only constants are
// looked up, so a literal that happens to name a constant id is a rare misfire, not a misread of the module.
static int const_u32(Scan *s, uint32_t id, uint32_t *v) {
    if (id >= s->bound || !s->is_const[id]) return 0;
    *v = s->const_u[id];
    return 1;
}

// The Input Location a pointer value names: the variable itself, or one component of it through OpAccessChain.
static int ptr_loc(Scan *s, uint32_t id, uint32_t *mask, int depth) {
    if (depth > 6 || id >= s->bound) return -1;
    if (s->var_kind[id] && s->var_kind[id] - 1 == SC_INPUT && s->var_loc[id]) {
        *mask = 0;
        return (int)s->var_loc[id] - 1;
    }
    const uint32_t *in = s->def[id];
    if (!in) return -1;
    uint32_t op = in[0] & 0xffff, l = in[0] >> 16;
    if (op == OP_ACCESS_CHAIN || op == OP_IN_BOUNDS_ACCESS_CHAIN) {
        if (l < 5) return -1;
        int loc = ptr_loc(s, in[2], mask, depth + 1);   // a[0] type, a[1] result, a[2] base, a[3..] indices
        if (loc < 0) return -1;
        uint32_t idx = 0;
        if (const_u32(s, in[3], &idx)) {
            if (idx < 4) *mask |= 1u << idx;
            else return -1;
        }
        return loc;
    }
    if (op == OP_COPY_OBJECT && l >= 4) return ptr_loc(s, in[2], mask, depth + 1);
    return -1;
}

static void value_loc(Scan *s, uint32_t id, Res *out, int depth) {
    if (depth > 12 || id >= s->bound || !id) return;
    if (s->vis[id] == s->vis_epoch) return;
    s->vis[id] = s->vis_epoch;
    if (s->mem_val[id]) {
        Res r = {-1, 0, 0};
        value_loc(s, s->mem_val[id], &r, depth + 1);
        res_merge(out, r);
    }
    const uint32_t *in = s->def[id];
    if (!in) return;
    uint32_t op = in[0] & 0xffff, l = in[0] >> 16;
    if (op == OP_LOAD) {
        if (l < 4) return;
        uint32_t mask = 0;
        int loc = ptr_loc(s, in[2], &mask, 0);
        if (loc >= 0) res_merge(out, (Res){loc, 0, mask});
        return;
    }
    if (op == OP_COMPOSITE_EXTRACT) {
        if (l < 5) return;
        Res r = {-1, 0, 0};
        value_loc(s, in[2], &r, depth + 1);
        if (r.loc >= 0 && in[3] < 4) r.mask = 1u << in[3];   // the index is a literal
        res_merge(out, r);
        return;
    }
    if (op == OP_VECTOR_SHUFFLE) {
        if (l < 6) return;
        Res r1 = {-1, 0, 0}, r2 = {-1, 0, 0};
        value_loc(s, in[2], &r1, depth + 1);
        value_loc(s, in[3], &r2, depth + 1);
        res_merge(out, r1), res_merge(out, r2);
        return;
    }
    if (op == OP_COMPOSITE_CONSTRUCT || op == OP_SAMPLED_IMAGE) {
        for (uint32_t i = 2; i + 1 < l; i++) {   // constituents / the image operand, a[2..l-2]
            Res r = {-1, 0, 0};
            value_loc(s, in[i], &r, depth + 1);
            res_merge(out, r);
        }
        return;
    }
    if (op == OP_SELECT) {   // a[2] is the condition; the two objects are a[3], a[4]
        for (uint32_t i = 3; i <= 4 && i + 1 < l; i++) {
            Res r = {-1, 0, 0};
            value_loc(s, in[i], &r, depth + 1);
            res_merge(out, r);
        }
        return;
    }
    // Arithmetic, conversions, Phi: a component set passes through. Constant operands resolve to nothing.
    for (uint32_t i = 2; i + 1 < l; i++) {
        Res r = {-1, 0, 0};
        value_loc(s, in[i], &r, depth + 1);
        res_merge(out, r);
    }
}

// The descriptor Binding of a sampled-image value (OpLoad of a UniformConstant sampled-image variable, usually through
// OpSampledImage or a copy).
static int sampled_binding(Scan *s, uint32_t id, int depth) {
    if (depth > 5 || id >= s->bound || !id) return -1;
    const uint32_t *in = s->def[id];
    if (!in) return -1;
    uint32_t op = in[0] & 0xffff, l = in[0] >> 16;
    if (op == OP_LOAD) {
        if (l < 4) return -1;
        uint32_t p = in[2];
        if (p < s->bound && s->var_kind[p] && s->var_kind[p] - 1 == SC_UNIFORM_CONSTANT && s->var_bind[p])
            return (int)s->var_bind[p] - 1;
        return -1;
    }
    if (op == OP_SAMPLED_IMAGE || op == OP_COPY_OBJECT) {
        if (l < 4) return -1;
        return sampled_binding(s, in[2], depth + 1);
    }
    return -1;
}

// 1 when the sampled image is a float, non-depth image: integer and shadow samplers are not material textures.
static int sampled_is_float(Scan *s, uint32_t id, int depth) {
    if (depth > 5 || id >= s->bound || !id) return 0;
    const uint32_t *in = s->def[id];
    if (!in) return 0;
    uint32_t op = in[0] & 0xffff, l = in[0] >> 16;
    if (op == OP_LOAD) {
        if (l < 4) return 0;
        uint32_t p = in[2];
        if (p >= s->bound) return 0;
        uint32_t ty = s->var_type[p];
        if (!ty || ty >= s->bound) return 0;
        const uint32_t *td = s->def[ty];
        if (!td || (td[0] & 0xffff) != OP_TYPE_SAMPLED_IMAGE || (td[0] >> 16) < 3) return 0;
        uint32_t it = td[1];
        return it < s->bound && s->type_img_float[it];
    }
    if (op == OP_SAMPLED_IMAGE || op == OP_COPY_OBJECT) {
        if (l < 4) return 0;
        return sampled_is_float(s, in[2], depth + 1);
    }
    return 0;
}

void vk_rt_shader_fs_scan(const uint32_t *w, uint64_t n, VkRtPipeInfo *out) {
    memset(out, 0, sizeof *out);
    out->uv_loc = 0xff, out->uv_off = 0xff, out->stride = 16;
    if (!w || n < 5) return;
    uint32_t bound = w[3] < RT_SCAN_MAX_BOUND ? w[3] : RT_SCAN_MAX_BOUND;
    Scan s;
    memset(&s, 0, sizeof s);
    s.w = w, s.n = n, s.bound = bound;
    s.def = calloc(bound ? bound : 1, sizeof *s.def);
    s.var_kind = rt_u8(bound);
    s.var_type = rt_u32(bound);
    s.var_loc = rt_u32(bound);
    s.var_bind = rt_u32(bound);
    s.const_u = rt_u32(bound);
    s.is_const = rt_u8(bound);
    s.type_img_float = rt_u8(bound);
    s.mem_val = rt_u32(bound);
    s.vis = rt_u32(bound);
    if (!s.def || !s.var_kind || !s.var_type || !s.var_loc || !s.var_bind || !s.const_u || !s.is_const ||
        !s.type_img_float || !s.mem_val || !s.vis)
        goto done;

    // Pass 1: definitions, types, variables, decorations, constants.
    for (uint64_t i = 5; i < n;) {
        uint32_t op = w[i] & 0xffff, l = w[i] >> 16;
        if (!l || i + l > n) break;
        const uint32_t *a = w + i + 1;
        if (instr_result(op) && l >= 2 && a[1] < bound) s.def[a[1]] = w + i;
        switch (op) {
        case OP_TYPE_IMAGE:   // a[0] result, a[1] sampled type, a[2] dim, a[3] depth, ...
            if (l >= 9 && a[0] < bound && a[3] == 0) {
                const uint32_t *st = a[1] < bound ? s.def[a[1]] : NULL;
                if (st && (st[0] & 0xffff) == OP_TYPE_FLOAT) s.type_img_float[a[0]] = 1;
            }
            break;
        case OP_VARIABLE:
            if (l >= 4 && a[1] < bound) s.var_kind[a[1]] = (uint8_t)(a[2] + 1), s.var_type[a[1]] = a[0];
            break;
        case OP_CONSTANT:
            if (l >= 4 && a[1] < bound) s.const_u[a[1]] = a[2], s.is_const[a[1]] = 1;
            break;
        case 71:   // OpDecorate: a[0] target, a[1] decoration, a[2] value
            if (l >= 3 && a[0] < bound) {
                if (a[1] == DEC_LOCATION && l >= 4) s.var_loc[a[0]] = a[2] + 1;
                else if (a[1] == DEC_BINDING && l >= 4) s.var_bind[a[0]] = a[2] + 1;
            }
            break;
        default: break;
        }
        i += l;
    }

    // Pass 2 (ordered): the last store to each pointer, for the translator's load/store temporaries.
    {
        uint32_t *last = rt_u32(bound);
        if (!last) goto done;
        for (uint64_t i = 5; i < n;) {
            uint32_t op = w[i] & 0xffff, l = w[i] >> 16;
            if (!l || i + l > n) break;
            const uint32_t *a = w + i + 1;
            if (op == OP_STORE && l >= 3 && a[0] < bound && a[1] < bound) last[a[0]] = a[1];
            else if (op == OP_LOAD && l >= 4 && a[1] < bound && a[2] < bound && last[a[2]] && last[a[2]] != a[1])
                s.mem_val[a[1]] = last[a[2]];
            i += l;
        }
        free(last);
    }

    // Pass 3: the material texture is the lowest binding sampled as a float image. Its coordinate must be an
    // interpolated varying to be cut out from the vertex stream; when it is computed (projected, scrolled, triplanar)
    // there is nothing reliable to capture, so the draw keeps the opaque path instead of cutting with a wrong UV.
    int mat_bind = -1, any_kill = 0;
    for (uint64_t i = 5; i < n;) {
        uint32_t op = w[i] & 0xffff, l = w[i] >> 16;
        if (!l || i + l > n) break;
        const uint32_t *a = w + i + 1;
        if (op == OP_KILL || op == OP_DEMOTE) any_kill = 1;
        int plain = op == OP_SAMPLE || op == OP_SAMPLE_EXPLICIT || op == OP_SAMPLE_PROJ || op == OP_SAMPLE_PROJ_EXPLICIT ||
                    op == OP_FETCH || op == OP_GATHER;
        if (plain && l >= 5 && sampled_is_float(&s, a[2], 0)) {
            int bind = sampled_binding(&s, a[2], 0);
            if (bind > 0 && bind < 64 && (mat_bind < 0 || bind < mat_bind)) mat_bind = bind;
        }
        i += l;
    }
    out->alpha = any_kill ? 1 : 0;
    if (mat_bind > 0) {
        uint32_t votes[32] = {0};
        for (uint64_t i = 5; i < n;) {
            uint32_t op = w[i] & 0xffff, l = w[i] >> 16;
            if (!l || i + l > n) break;
            const uint32_t *a = w + i + 1;
            int plain = op == OP_SAMPLE || op == OP_SAMPLE_EXPLICIT || op == OP_SAMPLE_PROJ || op == OP_SAMPLE_PROJ_EXPLICIT ||
                        op == OP_FETCH || op == OP_GATHER;
            if (plain && l >= 5 && sampled_is_float(&s, a[2], 0) && sampled_binding(&s, a[2], 0) == mat_bind) {
                s.vis_epoch++;
                Res r = {-1, 0, 0};
                value_loc(&s, a[3], &r, 0);
                if (r.loc >= 0 && !r.amb && r.loc < 32 && (r.mask == 0 || (r.mask & 3u))) votes[r.loc]++;
            }
            i += l;
        }
        int uv_loc = -1;
        for (int i = 0; i < 32; i++)
            if (votes[i] && (uv_loc < 0 || votes[i] > votes[uv_loc])) uv_loc = i;
        if (uv_loc >= 0) {
            out->uv_loc = (uint8_t)uv_loc;
            out->tex_binding = (uint8_t)mat_bind;
            out->has_tex = 1;
        }
    }

done:
    free((void *)s.def);
    free(s.var_kind), free(s.var_type), free(s.var_loc), free(s.var_bind), free(s.const_u), free(s.is_const);
    free(s.type_img_float), free(s.mem_val), free(s.vis);
}

static struct { uint64_t scanned, kill, cuttable; } RTS;

void vk_rt_shader_stats(uint64_t *scanned, uint64_t *kill, uint64_t *cuttable) {
    if (scanned) *scanned = RTS.scanned;
    if (kill) *kill = RTS.kill;
    if (cuttable) *cuttable = RTS.cuttable;
}

// (vs, fs) pointer memo: the pipeline cache keeps both shaders alive for the session.
#define RT_INFO_SLOTS 1024u
static struct {
    const GfxShader *vs, *fs;
    VkRtPipeInfo info;
} I[RT_INFO_SLOTS];

void vk_rt_shader_info(const GfxShader *vs, const GfxShader *fs, VkRtPipeInfo *out) {
    memset(out, 0, sizeof *out);
    out->uv_loc = 0xff, out->uv_off = 0xff, out->stride = 16;
    if (!fs) return;
    uint32_t k = (uint32_t)((((uintptr_t)vs * 0x9E3779B97F4A7C15ull) ^ (uintptr_t)fs) >> 3) & (RT_INFO_SLOTS - 1);
    if (I[k].vs == vs && I[k].fs == fs) { *out = I[k].info; return; }
    uint64_t fw = 0;
    const uint32_t *fc = gfx_shader_spirv(fs, &fw);
    VkRtPipeInfo info;
    vk_rt_shader_fs_scan(fc, fw, &info);
    RTS.scanned++;
    if (info.alpha) RTS.kill++;
    // The XFB patch can only stream a varying the vertex stage actually writes; a location the pipeline's
    // spirv_add_outputs invented holds undefined data and must not be used as a UV.
    if (info.uv_loc < 32 && vs && (gfx_shader_outputs(vs, NULL) >> info.uv_loc & 1u)) {
        info.stride = 32, info.uv_off = 16;
    } else {
        info.uv_loc = 0xff, info.uv_off = 0xff, info.stride = 16;
    }
    if (!info.alpha) info.has_tex = 0, info.tex_binding = 0;   // no discard: nothing to cut
    if (info.has_tex) RTS.cuttable++;
    I[k].vs = vs, I[k].fs = fs, I[k].info = info;
    *out = info;
}
