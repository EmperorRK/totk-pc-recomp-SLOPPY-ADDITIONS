#include "vk_spirv.h"

#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "vk_hwrt.h"
#include "vk_rt_shader.h"

// Only what is looked at here (SPIR-V specification, chapter 3)
enum {
    OP_MEMBER_NAME = 6, OP_EXTENSION = 10, SPV_OP_ENTRY_POINT = 15, OP_EXECUTION_MODE = 16, OP_CAPABILITY = 17,
    SPV_OP_TYPE_INT = 21, SPV_OP_TYPE_FLOAT = 22, SPV_OP_TYPE_VECTOR = 23, OP_TYPE_ARRAY = 28, OP_TYPE_STRUCT = 30,
    SPV_OP_TYPE_POINTER = 32, OP_TYPE_PIPE = 38, OP_CONSTANT_TRUE = 41, SPV_OP_CONSTANT = 43, OP_CONSTANT_COMPOSITE = 44,
    OP_CONSTANT_NULL = 46, OP_SPEC_CONSTANT_OP = 52, SPV_OP_FUNCTION = 54, OP_FUNCTION_END = 56, OP_FUNCTION_CALL = 57,
    SPV_OP_VARIABLE = 59, OP_ACCESS_CHAIN = 65, OP_IN_BOUNDS_ACCESS_CHAIN = 66, SPV_OP_DECORATE = 71, OP_MEMBER_DECORATE = 72,
    OP_GROUP_MEMBER_DECORATE = 75, OP_IMAGE_QUERY_LOD = 105, OP_DPDX = 207, OP_FWIDTH_COARSE = 215, OP_SELECTION_MERGE = 247,
    OP_LABEL = 248, OP_BRANCH = 249, OP_BRANCH_CONDITIONAL = 250, OP_KILL = 252, OP_DECORATE_ID = 332,
    OP_BEGIN_INTERLOCK = 5364, OP_END_INTERLOCK = 5365, OP_DEMOTE = 5380, OP_DECORATE_STRING = 5632, OP_MEMBER_DECORATE_STRING = 5633,
};
enum { SPV_DEC_BUILTIN = 11, SPV_DEC_LOCATION = 30, SPV_DEC_INDEX = 32, SPV_DEC_BINDING = 33, SPV_DEC_DESCRIPTOR_SET = 34 };
enum { SPV_SC_OUTPUT = 3, CLIP_DISTANCE = 3, CULL_DISTANCE = 4, CAP_DEMOTE = 5379 };
enum { HEADER = 5, BOUND = 3, MOST_IDS = 1 << 22 };

// ---- a module that is being changed

typedef struct { uint32_t *w; uint64_t n, room; } Mod;

#define EACH(m, i) for (uint64_t i = HEADER; i < (m)->n; i += (m)->w[i] >> 16)
static uint32_t op_at(const Mod *m, uint64_t i) { return m->w[i] & 0xffff; }
static uint32_t len_at(const Mod *m, uint64_t i) { return m->w[i] >> 16; }
#define INS(op, len) ((uint32_t)(len) << 16 | (op))

static void *need(void *p) {
    if (!p) rt_fatal("vk: out of memory (shader module)");
    return p;
}

// At word `at`, k words of `with` take the place of `out` words.
static void splice(Mod *m, uint64_t at, uint64_t out, const uint32_t *with, uint64_t k) {
    if (m->n - out + k > m->room) m->room = m->n + k + 1024, m->w = need(realloc(m->w, m->room * sizeof *m->w));
    memmove(m->w + at + k, m->w + at + out, (m->n - at - out) * sizeof *m->w);
    if (k) memcpy(m->w + at, with, k * sizeof *m->w);
    m->n += k - out;
}
#define INSERT(m, at, ...) do { const uint32_t in_[] = {__VA_ARGS__}; splice(m, at, 0, in_, sizeof in_ / sizeof *in_); } while (0)

// Where the types, constants and global variables end.
static uint64_t first_function(const Mod *m) {
    EACH(m, i) if (op_at(m, i) == SPV_OP_FUNCTION) return i;
    return 0;
}

// Per id the word its type, constant or global variable is declared at, 0 for the others.
static uint32_t *declarations(const Mod *m) {
    uint32_t *at = need(calloc(m->w[BOUND] + 1u, sizeof *at)), bound = m->w[BOUND];
    EACH(m, i) {
        uint32_t op = op_at(m, i), len = len_at(m, i);
        if (op == SPV_OP_FUNCTION) break;
        int typed = (op >= OP_CONSTANT_TRUE && op <= OP_SPEC_CONSTANT_OP) || op == SPV_OP_VARIABLE;    // its type comes first
        if ((typed || (op >= 19 && op <= OP_TYPE_PIPE)) && len > 1u + (uint32_t)typed && m->w[i + 1 + typed] < bound) at[m->w[i + 1 + typed]] = (uint32_t)i;
    }
    return at;
}
static const uint32_t *declared(const Mod *m, const uint32_t *decl, uint32_t id, uint32_t op, uint32_t len) {
    static const uint32_t NOTHING[8];
    uint32_t at = id < m->w[BOUND] ? decl[id] : 0;
    return at && op_at(m, at) == op && len_at(m, at) >= len ? m->w + at : NOTHING;
}

// ---- vertex outputs nobody wrote

typedef struct { Mod *m; uint32_t w[32 * 40]; uint64_t n; } Added;      // global declarations to come

static uint32_t new_id(Added *a) { return a->m->w[BOUND]++; }
static void add(Added *a, const uint32_t *ins) { memcpy(a->w + a->n, ins, (ins[0] >> 16) * sizeof *ins), a->n += ins[0] >> 16; }

// A declaration like `ins` but for its id at word `id`; 0 when there is none among n words.
static uint32_t find(const uint32_t *w, uint64_t from, uint64_t to, const uint32_t *ins, uint32_t id) {
    for (uint64_t i = from; i < to; i += w[i] >> 16) {
        uint32_t len = ins[0] >> 16, same = w[i] == ins[0];
        for (uint32_t k = 1; same && k < len; k++) same = k == id || w[i + k] == ins[k];
        if (same) return w[i + id];
    }
    return 0;
}

// SPIR-V has one declaration for each type, so what the module has already is used.
static uint32_t type_id(Added *a, uint32_t op, uint32_t len, uint32_t x, uint32_t y) {
    uint32_t ins[4] = {INS(op, len), 0, x, y};
    uint32_t have = find(a->m->w, HEADER, first_function(a->m), ins, 1);
    if (!have) have = find(a->w, 0, a->n, ins, 1);
    if (have) return have;
    ins[1] = new_id(a), add(a, ins);
    return ins[1];
}
static uint32_t constant_id(Added *a, uint32_t type, uint32_t value) {
    uint32_t ins[4] = {INS(SPV_OP_CONSTANT, 4), type, 0, value}, have = find(a->w, 0, a->n, ins, 2);
    if (have) return have;
    ins[2] = new_id(a), add(a, ins);
    return ins[2];
}

static int is_annotation(uint32_t op) {
    return (op >= SPV_OP_DECORATE && op <= OP_GROUP_MEMBER_DECORATE) || op == OP_DECORATE_ID || op == OP_DECORATE_STRING || op == OP_MEMBER_DECORATE_STRING;
}

static int add_outputs(Mod *m, uint32_t locations, const GfxShaderIo *io) {
    uint64_t entry = 0, annotated = 0, fn = first_function(m);
    for (uint64_t i = HEADER; i < fn; i += len_at(m, i)) {
        if (op_at(m, i) == SPV_OP_ENTRY_POINT && !entry) entry = i;
        if (is_annotation(op_at(m, i))) annotated = i + len_at(m, i);
    }
    if (!entry || annotated < entry) return 0;

    Added a = {.m = m};
    uint32_t vars[32], where[32 * 4], n = 0;
    for (uint32_t left = locations; left; left &= left - 1, n++) {
        uint32_t l = (uint32_t)__builtin_ctz(left), comps = io[l].comps ? io[l].comps : 4;
        int integer = io[l].type == GFX_TYPE_SINT || io[l].type == GFX_TYPE_UINT;
        uint32_t scalar = integer ? type_id(&a, SPV_OP_TYPE_INT, 4, 32, io[l].type == GFX_TYPE_SINT) : type_id(&a, SPV_OP_TYPE_FLOAT, 3, 32, 0);
        uint32_t type = comps > 1 ? type_id(&a, SPV_OP_TYPE_VECTOR, 4, scalar, comps) : scalar;
        uint32_t pointer = type_id(&a, SPV_OP_TYPE_POINTER, 4, SPV_SC_OUTPUT, type), start = new_id(&a), var = new_id(&a);
        if (comps == 4) {       // attributes have no type of their own: the 1 is a float's in any case
            uint32_t zero = constant_id(&a, scalar, 0), one = constant_id(&a, scalar, 0x3f800000);
            add(&a, (uint32_t[]){INS(OP_CONSTANT_COMPOSITE, 7), type, start, zero, zero, zero, one});
        } else {
            add(&a, (uint32_t[]){INS(OP_CONSTANT_NULL, 3), type, start});
        }
        add(&a, (uint32_t[]){INS(SPV_OP_VARIABLE, 5), pointer, var, SPV_SC_OUTPUT, start});
        memcpy(where + 4 * n, (uint32_t[]){INS(SPV_OP_DECORATE, 4), var, SPV_DEC_LOCATION, l}, 16);
        vars[n] = var;
    }
    splice(m, fn, 0, a.w, a.n);             // from the end, so that the places before stay
    splice(m, annotated, 0, where, 4 * n);
    splice(m, entry + len_at(m, entry), 0, vars, n);
    m->w[entry] += n << 16;
    return 1;
}

// ---- fragment resources and outputs

static void decorate(Mod *m, uint32_t what, uint32_t from, uint32_t add_to, uint32_t keep) {
    EACH(m, i) {
        uint32_t *w = m->w + i;
        if (op_at(m, i) == SPV_OP_FUNCTION) return;
        if (op_at(m, i) == SPV_OP_DECORATE && len_at(m, i) >= 4 && w[2] == what && w[3] >= from) w[3] = w[3] * keep + add_to;
    }
}

// Vulkan has the second blend source at location 0, index 1.
static int second_source(Mod *m) {
    uint32_t *decl = declarations(m);
    uint64_t at = 0;
    EACH(m, i) {
        const uint32_t *w = m->w + i;
        if (op_at(m, i) != SPV_OP_DECORATE || len_at(m, i) != 4 || w[2] != SPV_DEC_LOCATION || w[3] != 1) continue;
        if (declared(m, decl, w[1], SPV_OP_VARIABLE, 4)[3] == SPV_SC_OUTPUT) { at = i; break; }
    }
    free(decl);
    if (!at) return 0;
    m->w[at + 3] = 0;
    INSERT(m, at + 4, INS(SPV_OP_DECORATE, 4), m->w[at + 1], SPV_DEC_INDEX, 1);
    return 1;
}

// ---- what the translator declares and the shader has no use for

static int interlock_capability(const Mod *m, uint64_t i) {
    uint32_t c = m->w[i + 1];
    return op_at(m, i) == OP_CAPABILITY && (c == 5363 || c == 5372 || c == 5378);   // sample, shading rate, pixel
}

// Every fragment shader gets the interlock capabilities; the device is not asked for them.
static void drop_interlock(Mod *m) {
    static const char NAME[] = "SPV_EXT_fragment_shader_interlock";
    int declares = 0;
    EACH(m, i) {
        uint32_t op = op_at(m, i);
        declares |= interlock_capability(m, i);
        if (op == OP_BEGIN_INTERLOCK || op == OP_END_INTERLOCK || (op == OP_EXECUTION_MODE && m->w[i + 2] >= 5366 && m->w[i + 2] <= 5371)) return;
    }
    if (!declares) return;
    for (uint64_t i = HEADER; i < m->n;) {
        uint32_t len = len_at(m, i), op = op_at(m, i);
        if (op != OP_CAPABILITY && op != OP_EXTENSION) return;      // they come first
        if (interlock_capability(m, i) || (op == OP_EXTENSION && len > sizeof NAME / 4 && !memcmp(m->w + i + 1, NAME, sizeof NAME))) splice(m, i, len, NULL, 0);
        else i += len;
    }
}

// The vertex block has 8 clip distances and a cull distance, one more than many devices take together, and no shader of
// the game's writes the last. It goes if it is the block's last member and nothing gets at it.
static void drop_cull_distance(Mod *m, uint32_t most) {
    uint32_t block = 0, cull = 0, clip = ~0u;
    EACH(m, i) {
        const uint32_t *w = m->w + i;
        if (op_at(m, i) != OP_MEMBER_DECORATE || len_at(m, i) < 5 || w[3] != SPV_DEC_BUILTIN) continue;
        if (w[4] == CULL_DISTANCE) block = w[1], cull = w[2];
        if (w[4] == CLIP_DISTANCE) clip = w[2];
    }
    if (!block) return;
    uint32_t *decl = declarations(m);
    const uint32_t *s = declared(m, decl, block, OP_TYPE_STRUCT, 2);
    uint32_t members = s[0] ? (s[0] >> 16) - 2 : 0, n[2] = {0};
    int drop = members && cull == members - 1 && clip < members;
    for (int k = 0; drop && k < 2; k++)     // the elements of the two arrays
        n[k] = declared(m, decl, declared(m, decl, s[2 + (k ? cull : clip)], OP_TYPE_ARRAY, 4)[3], SPV_OP_CONSTANT, 4)[3];
    if (n[0] > most || n[0] + n[1] <= most) drop = 0;
    EACH(m, i) {
        const uint32_t *w = m->w + i;
        uint32_t len = len_at(m, i), first = 4;     // the word of the index that picks the block's member
        if (!drop) break;
        if (op_at(m, i) != OP_ACCESS_CHAIN && op_at(m, i) != OP_IN_BOUNDS_ACCESS_CHAIN) continue;
        uint32_t type = declared(m, decl, declared(m, decl, w[3], SPV_OP_VARIABLE, 4)[1], SPV_OP_TYPE_POINTER, 4)[3];
        const uint32_t *array = declared(m, decl, type, OP_TYPE_ARRAY, 4);
        if (array[0]) type = array[2], first = 5;
        if (type == block && first < len && declared(m, decl, w[first], SPV_OP_CONSTANT, 4)[3] == cull) drop = 0;
    }
    uint64_t at = decl[block < m->w[BOUND] ? block : 0];
    free(decl);
    if (!drop) return;
    splice(m, at + 1 + members, 1, NULL, 0);
    m->w[at] -= 1u << 16;
    for (uint64_t i = HEADER; i < m->n && op_at(m, i) != SPV_OP_FUNCTION;) {
        uint32_t op = op_at(m, i), len = len_at(m, i);
        if ((op == OP_MEMBER_DECORATE || op == OP_MEMBER_NAME) && m->w[i + 1] == block && m->w[i + 2] == cull) splice(m, i, len, NULL, 0);
        else i += len;
    }
}

// ---- discards
// A fragment Maxwell kills runs on as a helper, so its quad's derivatives stay right. OpKill ends it, and AMD's Windows
// compiler makes use of that: the clouds, which discard and then ask for a level of detail, had a light fringe along
// every silhouette (#164). A discard that stands alone in an arm of a selection becomes a demotion and a jump to the end
// of the selection. Those no derivative follows are left, as helpers that run on cost time in every alpha-tested draw.

static int derives(uint32_t op) {       // or may do so in what it calls
    return op == OP_IMAGE_QUERY_LOD || (op >= OP_DPDX && op <= OP_FWIDTH_COARSE) || op == OP_FUNCTION_CALL;
}

typedef struct { uint64_t at; uint32_t to; } Kill;

static int demote(Mod *m) {
    enum { SHARED = ~0u };
    int found = 0;
    EACH(m, i) {
        if (op_at(m, i) == OP_CAPABILITY && m->w[i + 1] == CAP_DEMOTE) return 0;    // the translator does so itself
        found |= op_at(m, i) == OP_KILL;
    }
    if (!found) return 0;

    uint32_t bound = m->w[BOUND], *merge = need(calloc(bound + 1u, sizeof *merge));     // per block: the end of the selection it is an arm of
    Kill *kills = NULL;
    uint32_t n = 0, sure = 0, room = 0, block = 0, selection = 0;       // kills[sure..n): no derivative so far
    EACH(m, i) {
        const uint32_t *w = m->w + i;
        uint32_t op = op_at(m, i), end = selection;
        selection = op == OP_SELECTION_MERGE ? w[1] : 0;
        if (op == OP_LABEL) block = w[1];
        if (op == OP_BRANCH_CONDITIONAL && end)
            for (int k = 2; k <= 3; k++)
                if (w[k] < bound && w[k] != end) merge[w[k]] = merge[w[k]] ? SHARED : end;
        if (op == OP_KILL && block < bound && merge[block] && merge[block] != SHARED && merge[block] != block) {
            if (n == room) kills = need(realloc(kills, (room = room * 2 + 16) * sizeof *kills));
            kills[n++] = (Kill){i, merge[block]};
        }
        if (derives(op)) sure = n;
        if (op == OP_FUNCTION_END) n = sure;
    }
    n = sure;
    for (uint32_t k = n; k--;) splice(m, kills[k].at, 1, (uint32_t[]){INS(OP_DEMOTE, 1), INS(OP_BRANCH, 2), kills[k].to}, 3);
    free(kills), free(merge);
    if (!n) return VKSP_DISCARDS;

    uint32_t head[2 + 10] = {INS(OP_CAPABILITY, 2), CAP_DEMOTE, INS(OP_EXTENSION, 10)};
    memcpy(head + 3, "SPV_EXT_demote_to_helper_invocation", 36);
    uint64_t at = HEADER;
    while (at < m->n && op_at(m, at) == OP_CAPABILITY) at += len_at(m, at);
    splice(m, at, 0, head, 12);
    return VKSP_DISCARDS | VKSP_DEMOTED;
}

// ---- the position stream of hardware ray tracing

// Phase 10B Hardware RT: the transform-feedback patch. Phase 10A streamed BuiltIn Position alone (XfbStride 16); with
// `uv_loc` in 0..31 the Output variable at that Location is streamed beside it (XfbBuffer 0 / XfbStride 32 / Offset 16),
// which is what the alpha cutout interpolates its texture coordinate from. The Location comes from the fragment stage
// (vk_rt_shader.c): the varying its material texture is sampled with. When the vertex stage does not write it, or the
// module already streams, only Position is patched (stride 16), exactly as before.
static uint32_t *spirv_xfb_uv(const uint32_t *w, uint64_t n, uint64_t *out_n, int uv_loc) {
    if (!vk_hwrt_xfb_enabled() || n < 5) return NULL;
    enum { OP_EXEC_MODE = 16, OP_CAP = 17, OP_MEM_DEC = 72, CAP_XFB = 53, EM_XFB = 11,
           DEC_OFFSET = 35, DEC_XFB_BUF = 36, DEC_XFB_STRIDE = 37, OP_TYPE_POINTER2 = 32, OP_TYPE_VECTOR2 = 23,
           OP_TYPE_FLOAT2 = 22, SC_OUTPUT2 = 3 };
    uint32_t bound = w[3] < (1u << 22) ? w[3] : (1u << 22);
    uint32_t entry_id = 0, pos_struct = 0, pos_mem = 0, pos_var = 0, direct_pos_var = 0;
    int is_vs = 0, has_xfb = 0, has_offset = 0;
    uint32_t uv_target = 0;
    uint32_t *type_op = calloc(bound ? bound : 1, sizeof *type_op);
    uint32_t *type_a1 = calloc(bound ? bound : 1, sizeof *type_a1);
    uint32_t *type_a2 = calloc(bound ? bound : 1, sizeof *type_a2);
    uint32_t *var_sc = calloc(bound ? bound : 1, sizeof *var_sc);
    uint32_t *var_type = calloc(bound ? bound : 1, sizeof *var_type);
    if (!type_op || !type_a1 || !type_a2 || !var_sc || !var_type) {
        free(type_op), free(type_a1), free(type_a2), free(var_sc), free(var_type);
        return NULL;
    }
    for (uint64_t i = 5; i < n;) {
        uint32_t op = w[i] & 0xffff, l = w[i] >> 16;
        if (!l || i + l > n) { is_vs = 0; break; }
        const uint32_t *a = w + i + 1;
        if (op == SPV_OP_ENTRY_POINT && l >= 3) {
            if (a[0] == 0) is_vs = 1, entry_id = a[1];
            else { is_vs = 0; break; }   // not a vertex shader
        } else if (op == OP_CAP && l >= 2 && a[0] == CAP_XFB) {
            has_xfb = 1;
        } else if (op == OP_MEM_DEC && l >= 5 && a[2] == SPV_DEC_BUILTIN && a[3] == 0) {
            pos_struct = a[0], pos_mem = a[1];
        } else if (op == SPV_OP_DECORATE && l >= 4 && a[1] == SPV_DEC_BUILTIN && a[2] == 0) {
            direct_pos_var = a[0];
        } else if (op == SPV_OP_VARIABLE && l >= 4 && a[1] < bound) {
            var_sc[a[1]] = a[2], var_type[a[1]] = a[0];
        } else if (op == SPV_OP_TYPE_POINTER && l >= 4 && a[0] < bound) {
            type_op[a[0]] = OP_TYPE_POINTER2, type_a1[a[0]] = a[1], type_a2[a[0]] = a[2];
        } else if (op == OP_TYPE_VECTOR2 && l >= 4 && a[0] < bound) {
            type_op[a[0]] = OP_TYPE_VECTOR2, type_a1[a[0]] = a[1], type_a2[a[0]] = a[2];
        } else if (op == OP_TYPE_FLOAT2 && l >= 2 && a[0] < bound) {
            type_op[a[0]] = OP_TYPE_FLOAT2;
        } else if (op == OP_MEM_DEC && l >= 5 && a[0] == pos_struct && a[1] == pos_mem && a[2] == DEC_OFFSET) {
            has_offset = 1;
        } else if (op == SPV_OP_FUNCTION) {
            break;
        }
        i += l;
    }
    // The Position output variable: the one whose pointer type names the built-in output struct, or the variable the
    // BuiltIn Position decoration sits on.
    if (pos_struct) {
        for (uint32_t id = 1; id < bound; id++) {
            if (var_sc[id] != SC_OUTPUT2 || !var_type[id]) continue;
            uint32_t pt = var_type[id];
            if (type_op[pt] == OP_TYPE_POINTER2 && type_a2[pt] == pos_struct) { pos_var = id; break; }
        }
    } else {
        pos_var = direct_pos_var;
    }
    // The UV output: an Output variable at that Location whose type is a float vector of 2 to 4 components. The draw
    // side takes the record size from the same function (vk_rt_shader.c vk_rt_shader_info). Until 2026-12-16 the type
    // was looked up by the variable's id instead of its type's, so no module ever streamed a UV while the draws of
    // every textured material were read as 32-byte records: their triangles were made of every other vertex.
    uv_target = is_vs ? vk_rt_shader_vs_uv_output(w, n, uv_loc) : 0;
    int have_uv = uv_target && uv_target < bound && uv_target != pos_var;
    if (!is_vs || has_xfb || !entry_id || (!pos_struct && !direct_pos_var)) {
        free(type_op), free(type_a1), free(type_a2), free(var_sc), free(var_type);
        return NULL;
    }
    uint32_t stride = have_uv ? 32u : 16u;
    uint32_t *o = malloc((n + 40) * 4);
    if (!o) { free(type_op), free(type_a1), free(type_a2), free(var_sc), free(var_type); return NULL; }
    uint64_t on = 5;
    memcpy(o, w, 5 * 4);
    int added_cap = 0, added_em = 0, added_dec = 0;
    for (uint64_t i = 5; i < n;) {
        uint32_t op = w[i] & 0xffff, l = w[i] >> 16;
        const uint32_t *a = w + i + 1;
        if (!added_cap && op != OP_CAP) {
            o[on++] = (2u << 16) | OP_CAP, o[on++] = CAP_XFB;
            added_cap = 1;
        }
        memcpy(o + on, w + i, l * 4);
        on += l;
        if (!added_em && op == SPV_OP_ENTRY_POINT) {
            o[on++] = (3u << 16) | OP_EXEC_MODE, o[on++] = entry_id, o[on++] = EM_XFB;
            added_em = 1;
        }
        if (!added_dec && pos_struct && op == OP_MEM_DEC && l >= 5 &&
            a[0] == pos_struct && a[1] == pos_mem && a[2] == SPV_DEC_BUILTIN && a[3] == 0) {
            o[on++] = (4u << 16) | SPV_OP_DECORATE, o[on++] = pos_var, o[on++] = DEC_XFB_BUF, o[on++] = 0;
            o[on++] = (4u << 16) | SPV_OP_DECORATE, o[on++] = pos_var, o[on++] = DEC_XFB_STRIDE, o[on++] = stride;
            if (!has_offset) {
                o[on++] = (5u << 16) | OP_MEM_DEC, o[on++] = pos_struct, o[on++] = pos_mem, o[on++] = DEC_OFFSET, o[on++] = 0;
            }
            added_dec = 1;
        } else if (!added_dec && !pos_struct && op == SPV_OP_DECORATE && l >= 4 &&
                   a[0] == pos_var && a[1] == SPV_DEC_BUILTIN && a[2] == 0) {
            o[on++] = (4u << 16) | SPV_OP_DECORATE, o[on++] = pos_var, o[on++] = DEC_XFB_BUF, o[on++] = 0;
            o[on++] = (4u << 16) | SPV_OP_DECORATE, o[on++] = pos_var, o[on++] = DEC_XFB_STRIDE, o[on++] = stride;
            o[on++] = (4u << 16) | SPV_OP_DECORATE, o[on++] = pos_var, o[on++] = DEC_OFFSET, o[on++] = 0;
            added_dec = 1;
        }
        if (have_uv && op == SPV_OP_DECORATE && l >= 4 && a[0] == uv_target && a[1] == SPV_DEC_LOCATION) {
            o[on++] = (4u << 16) | SPV_OP_DECORATE, o[on++] = uv_target, o[on++] = DEC_XFB_BUF, o[on++] = 0;
            o[on++] = (4u << 16) | SPV_OP_DECORATE, o[on++] = uv_target, o[on++] = DEC_XFB_STRIDE, o[on++] = stride;
            o[on++] = (4u << 16) | SPV_OP_DECORATE, o[on++] = uv_target, o[on++] = DEC_OFFSET, o[on++] = 16;
        }
        i += l;
    }
    free(type_op), free(type_a1), free(type_a2), free(var_sc), free(var_type);
    if (!added_dec) { free(o); return NULL; }
    *out_n = on;
    return o;
}

static void stream(Mod *m, int uv) {
    uint64_t n;
    uint32_t *w = spirv_xfb_uv(m->w, m->n, &n, uv);
    if (w) free(m->w), *m = (Mod){w, n, n};
}

// ---- all of it

static void mark(Mod *m, uint32_t value) {
    uint64_t fn = first_function(m);
    for (uint64_t i = HEADER; i < fn; i += len_at(m, i)) {
        uint32_t op = op_at(m, i);
        if ((op != SPV_OP_TYPE_INT && op != SPV_OP_TYPE_FLOAT) || m->w[i + 2] != 32) continue;
        INSERT(m, fn, INS(SPV_OP_CONSTANT, 4), m->w[i + 1], m->w[BOUND]++, value);
        return;
    }
}

// gfx_reflect.c checks what it reads from files; this keeps a wrong length from leading anywhere.
static int whole(const uint32_t *w, uint64_t n) {
    if (n < HEADER || w[BOUND] > MOST_IDS) return 0;
    uint64_t i = HEADER;
    while (i < n) {
        uint32_t len = w[i] >> 16, op = w[i] & 0xffff;
        uint32_t least = op == OP_MEMBER_NAME || op == OP_EXECUTION_MODE || op == OP_SELECTION_MERGE || op == OP_MEMBER_DECORATE || op == SPV_OP_TYPE_INT ||
                         op == SPV_OP_TYPE_FLOAT ? 3 : op == OP_BRANCH_CONDITIONAL || op == OP_ACCESS_CHAIN || op == OP_IN_BOUNDS_ACCESS_CHAIN ? 4
                         : op == OP_CAPABILITY || op == OP_LABEL ? 2 : 1;
        if (len < least) return 0;
        i += len;
    }
    return i == n;
}

uint32_t *vksp_module(const uint32_t *w, uint64_t n, const VkspAsk *ask, uint64_t *words, int *told) {
    Mod m = {need(malloc((n + 1024) * sizeof *w)), n, n + 1024};
    memcpy(m.w, w, n * sizeof *w);
    int t = 0;
    if (whole(w, n)) {
        if (ask->outputs && !add_outputs(&m, ask->outputs, ask->io)) t |= VKSP_NO_OUTPUTS;
        if (ask->second_source && !second_source(&m)) t |= VKSP_NO_SECOND_SOURCE;
        if (ask->set) decorate(&m, SPV_DEC_DESCRIPTOR_SET, 0, ask->set, 0);
        else if (ask->bindings) decorate(&m, SPV_DEC_BINDING, 1, ask->bindings, 1);       // 0: the support buffer, of both stages
        if (ask->stream && ask->uv >= 0) stream(&m, ask->uv);
        drop_interlock(&m);
        if (ask->distances) drop_cull_distance(&m, ask->distances);
        if (ask->demote) t |= demote(&m);
        if (ask->stream) stream(&m, -1);        // nothing to do if the texture coordinate's took place
        if (ask->mark) mark(&m, ask->mark);
    }
    *told = t, *words = m.n;
    return m.w;
}

int vksp_uses_subgroups(const uint32_t *w, uint64_t n) {
    for (uint64_t i = HEADER; i + 1 < n && (w[i] & 0xffff) == OP_CAPABILITY && w[i] >> 16; i += w[i] >> 16) {
        uint32_t c = w[i + 1];
        if ((c >= 61 && c <= 68) || c == 4423 || c == 4431) return 1;       // GroupNonUniform*, ballot, vote
    }
    return 0;
}
