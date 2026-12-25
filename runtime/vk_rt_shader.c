// Phase 10B — reads a fragment shader's SPIR-V for the two things the alpha cutout needs: whether it can discard, and
// which texture an input varying is sampled as. TotK's translator gives the stage one UniformConstant variable per
// texture (Binding), one Input variable per varying (Location), reads inputs component by component through
// OpAccessChain, and rarely names anything, so the UV has to be recovered from the sample instructions themselves: for
// a plain (non-shadow) texture sample the coordinate operand is traced back through loads, component extracts, vector
// shuffles, selects and arithmetic to the Input Location it came from.
//
// The material texture is the lowest binding sampled as a float image — TotK's base-colour slot. If that texture's
// coordinate is an interpolated varying, the draw can be cut out from the vertex stream; if it is computed in the
// fragment stage (projected, scrolled, triplanar) there is nothing reliable to capture and the draw keeps the opaque
// path rather than being cut with a wrong UV. A module whose fragment stage also carries OpKill or
// OpDemoteToHelperInvocation is reported as alpha-tested even when no cutout texture was found, so the log can tell the
// two cases apart.
//
// Index convention: s.def[id] is the instruction's first word. Operands of a result-bearing instruction begin at
// index 3 (opcode, result type, result id, first operand); OpStore and OpDecorate have no result and their operands
// begin at index 1.
#include "vk_rt_shader.h"

#include <stdlib.h>
#include <string.h>

#include "gfx.h"
#include "host.h"
#include "platform/platform.h"

enum {
    OP_TYPE_VOID = 19, OP_TYPE_BOOL = 20, OP_TYPE_INT = 21, OP_TYPE_FLOAT = 22, OP_TYPE_VECTOR = 23,
    OP_TYPE_MATRIX = 24, OP_TYPE_IMAGE = 25, OP_TYPE_SAMPLER = 26, OP_TYPE_SAMPLED_IMAGE = 27,
    OP_TYPE_ARRAY = 28, OP_TYPE_RUNTIME_ARRAY = 29, OP_TYPE_STRUCT = 30, OP_TYPE_OPAQUE = 31,
    OP_TYPE_POINTER = 32, OP_TYPE_FUNCTION = 33,
    OP_CONSTANT = 43, OP_VARIABLE = 59, OP_LOAD = 61, OP_STORE = 62, OP_ACCESS_CHAIN = 65,
    OP_IN_BOUNDS_ACCESS_CHAIN = 66, OP_VECTOR_SHUFFLE = 79, OP_COMPOSITE_CONSTRUCT = 80,
    OP_COMPOSITE_EXTRACT = 81, OP_COMPOSITE_INSERT = 82, OP_COPY_OBJECT = 83, OP_SAMPLED_IMAGE = 86,
    OP_SAMPLE = 87, OP_SAMPLE_EXPLICIT = 88, OP_SAMPLE_DREF = 89, OP_SAMPLE_DREF_EXPLICIT = 90,
    OP_SAMPLE_PROJ = 91, OP_SAMPLE_PROJ_EXPLICIT = 92, OP_FETCH = 95, OP_GATHER = 96, OP_DREF_GATHER = 97,
    OP_SELECT = 169, OP_FORD_EQUAL = 180, OP_KILL = 252, OP_DEMOTE = 5380,
    DEC_LOCATION = 30, DEC_BINDING = 33, SC_INPUT = 1, SC_UNIFORM_CONSTANT = 0,
};

#define RT_SCAN_MAX_BOUND (1u << 21)
#define ONE_F 0x3f800000u   // 1.0f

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

// Result-bearing opcodes that carry a result type and a result id (operands from index 3). Type declarations have the
// result id first and are recorded separately.
static int instr_result(uint32_t op) {
    switch (op) {
    case OP_CONSTANT: case 44: case 46: case OP_VARIABLE: case OP_LOAD: case OP_ACCESS_CHAIN:
    case OP_IN_BOUNDS_ACCESS_CHAIN: case OP_VECTOR_SHUFFLE: case OP_COMPOSITE_CONSTRUCT: case OP_COMPOSITE_EXTRACT:
    case OP_COMPOSITE_INSERT: case OP_COPY_OBJECT: case OP_SAMPLED_IMAGE: case OP_SAMPLE: case OP_SAMPLE_EXPLICIT:
    case OP_SAMPLE_DREF: case OP_SAMPLE_DREF_EXPLICIT: case OP_SAMPLE_PROJ: case OP_SAMPLE_PROJ_EXPLICIT:
    case OP_FETCH: case OP_GATHER: case OP_DREF_GATHER: case 98: case OP_SELECT:
    case 124: case 126: case 127: case 128: case 129: case 130: case 131: case 132: case 133: case 134: case 136:
    case 138: case 139: case 140: case 141: case 142: case 143: case 144: case 145: case 146: case 148:
    case 154: case 155: case 156: case 157: case 168: case 170: case 171: case 176: case 177: case 180: case 184:
    case 186: case 188: case 190: case 207: case 208: case 209: case 245:
        return 1;
    default: return 0;
    }
}

static int is_type_op(uint32_t op) { return op >= OP_TYPE_VOID && op <= OP_TYPE_FUNCTION; }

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
    const uint32_t *ins = s->def[id];
    if (!ins) return -1;
    uint32_t op = ins[0] & 0xffff;
    if (op == OP_ACCESS_CHAIN || op == OP_IN_BOUNDS_ACCESS_CHAIN) {
        int loc = ptr_loc(s, ins[3], mask, depth + 1);   // ins[3] = base
        if (loc < 0) return -1;
        uint32_t idx = 0;
        if (const_u32(s, ins[4], &idx)) {               // ins[4] = first index
            if (idx < 4) *mask |= 1u << idx;
            else return -1;
        }
        return loc;
    }
    if (op == OP_COPY_OBJECT) return ptr_loc(s, ins[3], mask, depth + 1);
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
    const uint32_t *ins = s->def[id];
    if (!ins) return;
    uint32_t op = ins[0] & 0xffff, l = ins[0] >> 16;
    if (op == OP_LOAD) {
        uint32_t mask = 0;
        int loc = ptr_loc(s, ins[3], &mask, 0);
        if (loc >= 0) res_merge(out, (Res){loc, 0, mask});
        return;
    }
    if (op == OP_COMPOSITE_EXTRACT) {
        Res r = {-1, 0, 0};
        value_loc(s, ins[3], &r, depth + 1);
        if (r.loc >= 0 && ins[4] < 4) r.mask = 1u << ins[4];   // ins[4] is a literal component
        res_merge(out, r);
        return;
    }
    if (op == OP_VECTOR_SHUFFLE) {
        Res r1 = {-1, 0, 0}, r2 = {-1, 0, 0};
        value_loc(s, ins[3], &r1, depth + 1);
        value_loc(s, ins[4], &r2, depth + 1);
        res_merge(out, r1), res_merge(out, r2);
        return;
    }
    if (op == OP_COMPOSITE_CONSTRUCT || op == OP_SAMPLED_IMAGE) {
        for (uint32_t i = 3; i < l; i++) {   // constituents / the image operand
            Res r = {-1, 0, 0};
            value_loc(s, ins[i], &r, depth + 1);
            res_merge(out, r);
        }
        return;
    }
    if (op == OP_SELECT) {   // ins[3] is the condition; the two objects are ins[4], ins[5]
        for (uint32_t i = 4; i <= 5 && i < l; i++) {
            Res r = {-1, 0, 0};
            value_loc(s, ins[i], &r, depth + 1);
            res_merge(out, r);
        }
        return;
    }
    // Arithmetic, conversions, Phi, copies: a component set passes through. Constant operands resolve to nothing.
    for (uint32_t i = 3; i < l; i++) {
        Res r = {-1, 0, 0};
        value_loc(s, ins[i], &r, depth + 1);
        res_merge(out, r);
    }
}

// The descriptor Binding of a sampled-image value (OpLoad of a UniformConstant sampled-image variable, usually through
// OpSampledImage or a copy).
static int sampled_binding(Scan *s, uint32_t id, int depth) {
    if (depth > 5 || id >= s->bound || !id) return -1;
    const uint32_t *ins = s->def[id];
    if (!ins) return -1;
    uint32_t op = ins[0] & 0xffff;
    if (op == OP_LOAD) {
        uint32_t p = ins[3];
        if (p < s->bound && s->var_kind[p] && s->var_kind[p] - 1 == SC_UNIFORM_CONSTANT && s->var_bind[p])
            return (int)s->var_bind[p] - 1;
        return -1;
    }
    if (op == OP_SAMPLED_IMAGE || op == OP_COPY_OBJECT) return sampled_binding(s, ins[3], depth + 1);
    return -1;
}

// The image type id behind a sampled-image value: OpLoad -> pointer -> OpTypeSampledImage -> OpTypeImage.
static uint32_t sampled_image_type(Scan *s, uint32_t id, int depth) {
    if (depth > 5 || id >= s->bound || !id) return 0;
    const uint32_t *ins = s->def[id];
    if (!ins) return 0;
    uint32_t op = ins[0] & 0xffff;
    if (op == OP_LOAD) {
        uint32_t v = ins[3];
        if (v >= s->bound) return 0;
        uint32_t pt = s->var_type[v];                     // the variable's pointer type id
        if (!pt || pt >= s->bound) return 0;
        const uint32_t *p = s->def[pt];
        if (!p || (p[0] & 0xffff) != OP_TYPE_POINTER) return 0;
        uint32_t si = p[3];                               // OpTypePointer: ins[3] = pointee type id
        if (!si || si >= s->bound) return 0;
        const uint32_t *t = s->def[si];
        if (!t || (t[0] & 0xffff) != OP_TYPE_SAMPLED_IMAGE) return 0;
        uint32_t it = t[2];                               // OpTypeSampledImage: [1] result, [2] image type
        if (!it || it >= s->bound) return 0;
        const uint32_t *im = s->def[it];
        if (!im || (im[0] & 0xffff) != OP_TYPE_IMAGE) return 0;
        return it;
    }
    if (op == OP_SAMPLED_IMAGE || op == OP_COPY_OBJECT) return sampled_image_type(s, ins[3], depth + 1);
    return 0;
}

// 1 when the sampled image is a float, non-depth image: integer and shadow samplers are not material textures.
static int sampled_is_float(Scan *s, uint32_t id, int depth) {
    uint32_t it = sampled_image_type(s, id, depth);
    if (!it) return 0;
    const uint32_t *im = s->def[it];
    uint32_t sampled_type = im[2];                        // OpTypeImage: [2] sampled type, [3] dim, [4] depth
    uint32_t depth_flag = im[4];
    if (depth_flag != 0) return 0;
    if (!sampled_type || sampled_type >= s->bound) return 0;
    const uint32_t *st = s->def[sampled_type];
    return st && (st[0] & 0xffff) == OP_TYPE_FLOAT;
}

// Is this value one component of a plain sample whose coordinate is projected: an Input's components divided by its own
// w, which is how a fragment stage reads a screen-sized texture at its own pixel?
static int projected_sample(Scan *s, uint32_t id, int depth) {
    if (depth > 5 || id >= s->bound || !id) return 0;
    if (s->mem_val[id]) return projected_sample(s, s->mem_val[id], depth + 1);
    const uint32_t *ins = s->def[id];
    if (!ins) return 0;
    uint32_t op = ins[0] & 0xffff;
    if (op == OP_COMPOSITE_EXTRACT || op == OP_COPY_OBJECT) return projected_sample(s, ins[3], depth + 1);
    if ((op != OP_SAMPLE && op != OP_SAMPLE_EXPLICIT) || !sampled_is_float(s, ins[3], 0)) return 0;
    s->vis_epoch++;
    Res r = {-1, 0, 0};
    value_loc(s, ins[4], &r, 0);
    return r.loc >= 0 && !r.amb && (r.mask & 8u);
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
    s.mem_val = rt_u32(bound);
    s.vis = rt_u32(bound);
    if (!s.def || !s.var_kind || !s.var_type || !s.var_loc || !s.var_bind || !s.const_u || !s.is_const ||
        !s.mem_val || !s.vis)
        goto done;

    // Pass 1: definitions, variables, decorations, constants.
    for (uint64_t i = 5; i < n;) {
        uint32_t op = w[i] & 0xffff, l = w[i] >> 16;
        if (!l || i + l > n) break;
        const uint32_t *a = w + i + 1;
        if (is_type_op(op)) {
            if (a[0] < bound) s.def[a[0]] = w + i;        // type declarations: the result id is the first operand
        } else if (instr_result(op) && a[1] < bound) {
            s.def[a[1]] = w + i;
        }
        switch (op) {
        case OP_VARIABLE:
            if (l >= 4 && a[1] < bound) s.var_kind[a[1]] = (uint8_t)(a[2] + 1), s.var_type[a[1]] = a[0];
            break;
        case OP_CONSTANT:
            if (l >= 4 && a[1] < bound) s.const_u[a[1]] = a[2], s.is_const[a[1]] = 1;
            break;
        case 71:   // OpDecorate: a[0] target, a[1] decoration, a[2] value (no result)
            if (l >= 3 && a[0] < bound) {
                if (a[1] == DEC_LOCATION && l >= 4) s.var_loc[a[0]] = a[2] + 1;
                else if (a[1] == DEC_BINDING && l >= 4) s.var_bind[a[0]] = a[2] + 1;
            }
            break;
        default: break;
        }
        i += l;
    }

    // Pass 2 (ordered): the last store to each pointer, for the translator's load/store temporaries. Stored values that
    // are themselves loads of the same pointer are skipped so a load cannot shadow itself.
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

    // Pass 3: the material texture (lowest binding sampled as a float image) and its UV location.
    int mat_bind = -1, any_kill = 0, hole = 0;
    for (uint64_t i = 5; i < n;) {
        uint32_t op = w[i] & 0xffff, l = w[i] >> 16;
        if (!l || i + l > n) break;
        const uint32_t *a = w + i + 1;
        if (op == OP_KILL || op == OP_DEMOTE) any_kill = 1;
        if (op == OP_FORD_EQUAL && l >= 5) {
            uint32_t v = 0;
            if ((const_u32(&s, a[3], &v) && v == ONE_F && projected_sample(&s, a[2], 0)) ||
                (const_u32(&s, a[2], &v) && v == ONE_F && projected_sample(&s, a[3], 0)))
                hole = 1;
        }
        int plain = op == OP_SAMPLE || op == OP_SAMPLE_EXPLICIT || op == OP_SAMPLE_PROJ || op == OP_SAMPLE_PROJ_EXPLICIT ||
                    op == OP_FETCH || op == OP_GATHER;
        if (plain && l >= 5 && sampled_is_float(&s, a[2], 0)) {
            int bind = sampled_binding(&s, a[2], 0);
            if (bind > 0 && bind < 64 && (mat_bind < 0 || bind < mat_bind)) mat_bind = bind;
        }
        i += l;
    }
    out->alpha = any_kill ? 1 : 0;
    out->hole = any_kill && hole;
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
    free(s.mem_val), free(s.vis);
}

static struct { uint64_t scanned, kill, cuttable; } RTS;

void vk_rt_shader_stats(uint64_t *scanned, uint64_t *kill, uint64_t *cuttable) {
    if (scanned) *scanned = RTS.scanned;
    if (kill) *kill = RTS.kill;
    if (cuttable) *cuttable = RTS.cuttable;
}

uint32_t vk_rt_shader_vs_uv_output(const uint32_t *w, uint64_t n, int uv_loc) {
    enum { OP_CAPABILITY = 17, OP_DECORATE = 71, OP_FUNCTION = 54, CAP_XFB = 53, DEC_LOCATION = 30, SC_OUTPUT = 3 };
    if (!w || n < 5 || uv_loc < 0 || uv_loc > 31) return 0;
    // A vertex module uses one Location number for an attribute it reads and for a varying it writes, so every
    // variable decorated with the Location is a candidate until its storage class and type are known.
    uint32_t cand[8], nc = 0, found = 0;
    for (int pass = 0; pass < 2 && !found; pass++) {
        for (uint64_t i = 5; i < n;) {
            uint32_t op = w[i] & 0xffff, l = w[i] >> 16;
            if (!l || i + l > n) return 0;
            const uint32_t *a = w + i + 1;
            if (op == OP_FUNCTION) break;
            if (pass == 0) {
                if (op == OP_CAPABILITY && l >= 2 && a[0] == CAP_XFB) return 0;
                if (op == OP_DECORATE && l >= 4 && a[1] == DEC_LOCATION && (int)a[2] == uv_loc && nc < 8) cand[nc++] = a[0];
            } else if (op == OP_VARIABLE && l >= 4 && a[2] == SC_OUTPUT) {
                for (uint32_t c = 0; c < nc && !found; c++) {
                    if (cand[c] != a[1]) continue;
                    // Variable -> its pointer type -> the pointee, which must be a vector of floats
                    uint32_t pointee = 0, comp = 0, count = 0;
                    int is_float = 0;
                    for (uint64_t k = 5; k < n;) {
                        uint32_t o2 = w[k] & 0xffff, l2 = w[k] >> 16;
                        if (!l2 || k + l2 > n || o2 == OP_FUNCTION) break;
                        const uint32_t *b = w + k + 1;
                        if (o2 == OP_TYPE_POINTER && l2 >= 4 && b[0] == a[0]) pointee = b[2];
                        k += l2;
                    }
                    for (uint64_t k = 5; pointee && k < n;) {
                        uint32_t o2 = w[k] & 0xffff, l2 = w[k] >> 16;
                        if (!l2 || k + l2 > n || o2 == OP_FUNCTION) break;
                        const uint32_t *b = w + k + 1;
                        if (o2 == OP_TYPE_VECTOR && l2 >= 4 && b[0] == pointee) comp = b[1], count = b[2];
                        k += l2;
                    }
                    for (uint64_t k = 5; comp && k < n;) {
                        uint32_t o2 = w[k] & 0xffff, l2 = w[k] >> 16;
                        if (!l2 || k + l2 > n || o2 == OP_FUNCTION) break;
                        const uint32_t *b = w + k + 1;
                        if (o2 == OP_TYPE_FLOAT && l2 >= 3 && b[0] == comp && b[1] == 32) is_float = 1;
                        k += l2;
                    }
                    if (is_float && count >= 2 && count <= 4) found = a[1];
                }
            }
            i += l;
        }
        if (!nc) return 0;
    }
    return found;
}

// 1 when the pipeline streams the fragment stage's UV varying of this vertex stage (vk_rt_shader_vs_uv_output).
static int vs_streams_uv(const GfxShader *vs, int uv_loc) {
    if (!vs || uv_loc > 31 || !(gfx_shader_outputs(vs, NULL) >> uv_loc & 1u)) return 0;
    uint64_t vw = 0;
    const uint32_t *vc = gfx_shader_spirv(vs, &vw);
    return vk_rt_shader_vs_uv_output(vc, vw, uv_loc) != 0;
}

// (vs, fs) pointer memo: a hash table, since direct mapping thrashed over the thousands of G-buffer pipeline pairs.
#define RT_INFO_SLOTS 8192u
typedef struct {
    const GfxShader *vs, *fs;
    VkRtPipeInfo info;
    uint8_t used;
} RtInfoEnt;
static RtInfoEnt I[RT_INFO_SLOTS];
static PlatMutex rt_info_lock = PLAT_MUTEX_INIT;

void vk_rt_shader_info(const GfxShader *vs, const GfxShader *fs, VkRtPipeInfo *out) {
    memset(out, 0, sizeof *out);
    out->uv_loc = 0xff, out->uv_off = 0xff, out->stride = 16;
    if (!fs) return;
    uint64_t h = ((uintptr_t)vs * 0x9E3779B97F4A7C15ull) ^ ((uintptr_t)fs * 0xC2B2AE3D27D4EB4Full);
    h ^= h >> 29, h *= 0xBF58476D1CE4E5B9ull, h ^= h >> 32;
    plat_mutex_lock(&rt_info_lock);
    uint32_t k = (uint32_t)h & (RT_INFO_SLOTS - 1);
    for (uint32_t n = 0; n < 8; n++, k = (k + 1) & (RT_INFO_SLOTS - 1)) {
        if (!I[k].used) {
            uint64_t fw = 0;
            const uint32_t *fc = gfx_shader_spirv(fs, &fw);
            VkRtPipeInfo info;
            vk_rt_shader_fs_scan(fc, fw, &info);
            RTS.scanned++;
            if (info.alpha) RTS.kill++;
            // The XFB patch can only stream a varying the vertex stage actually writes; a location the pipeline's
            // spirv_add_outputs invented holds undefined data and must not be used as a UV.
            if (vs_streams_uv(vs, info.uv_loc)) {
                info.stride = 32, info.uv_off = 16;
            } else {
                info.uv_loc = 0xff, info.uv_off = 0xff, info.stride = 16;
            }
            if (!info.alpha) info.has_tex = 0, info.tex_binding = 0;   // no discard: nothing to cut
            if (info.has_tex) RTS.cuttable++;
            I[k].vs = vs, I[k].fs = fs, I[k].info = info, I[k].used = 1;
            *out = info;
            plat_mutex_unlock(&rt_info_lock);
            return;
        }
        if (I[k].vs == vs && I[k].fs == fs) {
            *out = I[k].info;
            plat_mutex_unlock(&rt_info_lock);
            return;
        }
    }
    // Table pressure: answer without caching rather than overwrite an entry another pair may share.
    uint64_t fw = 0;
    const uint32_t *fc = gfx_shader_spirv(fs, &fw);
    VkRtPipeInfo info;
    vk_rt_shader_fs_scan(fc, fw, &info);
    if (vs_streams_uv(vs, info.uv_loc)) info.stride = 32, info.uv_off = 16;
    else info.uv_loc = 0xff, info.uv_off = 0xff, info.stride = 16;
    if (!info.alpha) info.has_tex = 0, info.tex_binding = 0;
    plat_mutex_unlock(&rt_info_lock);
    *out = info;
}
