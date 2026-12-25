// Live cel-shading toggle (TOTK_CEL_SHADING, default 1 = on, Screen settings tab).
//
// TotK renders terrain/world/shrines/trees with smooth PBR shaders (system_shading behave=2/105) and characters,
// armor, weapons, enemies and NPCs with cel-shaded shaders:
//   1. Main opaque deferred composite (6 variants: system_shading pre=0 type=0 behave=0/1/10/100/101/103):
//      replaced when TOTK_CEL_SHADING=0 by shaders/cel_off.frag (smooth Lambertian + GGX Cook-Torrance PBR matching
//      TotK's own behave=2 tile_shadow=2 composite shader, reading the exact same G-buffer, half-res lighting/shadow/fog
//      and scene UBO bindings).
//   2. Direct-shadow / Pause-Menu / XLU deferred shaders (system_shading pre=1) and forward translucent cel shaders
//      (material.bfsha / modded material.bfsha such as ZGW): detected by TotK's universal cel-ramp signature
//      `fma(inv_depth, 7.5, 75.0)` and cloned in memory with their hard-step ramps (-0.4 * 75, -0.14 * 70, -0.5 * 40,
//      -0.75 * 16) neutralized in-place into smooth shading.
//
// Each cel-shaded GfxShader keeps a companion `cel_off` GfxShader created via gfx_shader_own() once at shader load;
// the cel shading draw hook (vk_pass.c cel_draw) calls vk_cel_select(fs) per draw so toggling Cel shading in Screen settings takes effect live on the
// very next frame without touching the disk shader cache or requiring a restart.
#include "vk.h"
#include "vk_matlayer.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "cel_off_spv.h"
#include "cel_material_spv.h"
#include "cel_material_debug_spv.h"
#include "cfg.h"
#include "gfx.h"
#include "host.h"
#include "platform/platform.h"
#include "shader_groups.h"

// Live setting cache (one atomic load per draw on the hot path).
static struct {
    unsigned seen;
    int enabled;
} C = {.seen = ~0u, .enabled = 1};

int vk_cel_enabled(void) {
    unsigned v = cfg_version();
    if (__atomic_load_n(&C.seen, __ATOMIC_ACQUIRE) != v) {
        int en = cfg_bool("TOTK_CEL_SHADING");
        __atomic_store_n(&C.enabled, en, __ATOMIC_RELAXED);
        __atomic_store_n(&C.seen, v, __ATOMIC_RELEASE);
    }
    return __atomic_load_n(&C.enabled, __ATOMIC_RELAXED) && !shader_group_off(SG_CEL);   // or the Shader manager page
}

const GfxShader *vk_cel_select(const GfxShader *fs) {
    if (!fs || vk_cel_enabled()) return fs;
    const GfxShader *alt = gfx_shader_cel_off(fs);
    return alt ? alt : fs;
}

// Singleton smooth PBR deferred composite shader (runtime/shaders/cel_off.frag).
#define CEL_OFF_INPUTS \
    "{\"key\":\"cel_off\",\"stage\":\"ps\",\"notes\":[]," \
    "\"cbufs\":[{\"binding\":10,\"slot\":4},{\"binding\":11,\"slot\":13},{\"binding\":12,\"slot\":9}]," \
    "\"sbufs\":[]," \
    "\"textures\":[" \
    "{\"binding\":1,\"type\":3,\"format\":\"Unknown\",\"cbuf_slot\":-1,\"handle\":10,\"array\":1,\"separate\":false,\"flags\":0}," \
    "{\"binding\":2,\"type\":3,\"format\":\"Unknown\",\"cbuf_slot\":-1,\"handle\":16,\"array\":1,\"separate\":false,\"flags\":0}," \
    "{\"binding\":3,\"type\":3,\"format\":\"Unknown\",\"cbuf_slot\":-1,\"handle\":18,\"array\":1,\"separate\":false,\"flags\":0}," \
    "{\"binding\":4,\"type\":3,\"format\":\"Unknown\",\"cbuf_slot\":-1,\"handle\":44,\"array\":1,\"separate\":false,\"flags\":0}," \
    "{\"binding\":5,\"type\":3,\"format\":\"Unknown\",\"cbuf_slot\":-1,\"handle\":8,\"array\":1,\"separate\":false,\"flags\":0}," \
    "{\"binding\":6,\"type\":3,\"format\":\"Unknown\",\"cbuf_slot\":-1,\"handle\":40,\"array\":1,\"separate\":false,\"flags\":0}," \
    "{\"binding\":7,\"type\":259,\"format\":\"Unknown\",\"cbuf_slot\":-1,\"handle\":64,\"array\":1,\"separate\":false,\"flags\":0}," \
    "{\"binding\":8,\"type\":3,\"format\":\"Unknown\",\"cbuf_slot\":-1,\"handle\":42,\"array\":1,\"separate\":false,\"flags\":0}," \
    "{\"binding\":9,\"type\":3,\"format\":\"Unknown\",\"cbuf_slot\":-1,\"handle\":30,\"array\":1,\"separate\":false,\"flags\":0}"
static const char CEL_OFF_RES[] = CEL_OFF_INPUTS "],\"images\":[]}";
// handle 70 maps to fragment slot 31 (object classes), handle 68 to slot 30 (32x3 RGBA32F live profile LUT).
static const char MATL_RES[] = CEL_OFF_INPUTS
    ",{\"binding\":13,\"type\":3,\"format\":\"Unknown\",\"cbuf_slot\":-1,\"handle\":70,\"array\":1,\"separate\":false,\"flags\":0}"
    ",{\"binding\":14,\"type\":3,\"format\":\"Unknown\",\"cbuf_slot\":-1,\"handle\":68,\"array\":1,\"separate\":false,\"flags\":0}],"
    "\"images\":[]}";
#undef CEL_OFF_INPUTS

static PlatOnce pbr_once = PLAT_ONCE_INIT;
static const GfxShader *pbr_shader;

static void init_pbr_shader(void *arg) {
    (void)arg;
    pbr_shader = gfx_shader_own(cel_off_spv, sizeof cel_off_spv / 4, CEL_OFF_RES);
    if (!pbr_shader) rt_log("vk_cel: smooth PBR composite shader failed validation");
}

static const GfxShader *get_pbr_shader(void) {
    plat_once(&pbr_once, init_pbr_shader, NULL);
    return pbr_shader;
}

static const GfxShader *material_shader;
static const GfxShader *material_debug_shader;

static void init_material_shader(void *arg) {
    (void)arg;
    material_shader = gfx_shader_own(cel_material_spv, sizeof cel_material_spv / 4, MATL_RES);
    if (!material_shader) rt_log("vk_cel: material composite shader failed validation");
    material_debug_shader = gfx_shader_own(cel_material_debug_spv, sizeof cel_material_debug_spv / 4, MATL_RES);
    if (!material_debug_shader) rt_log("vk_cel: material debug composite shader failed validation");
}

const GfxShader *vk_cel_with_marks(const GfxShader *s) {
    if (!s || s != get_pbr_shader()) return NULL;
    static PlatOnce once = PLAT_ONCE_INIT;
    plat_once(&once, init_material_shader, NULL);
    return vk_matlayer_debug_get() && material_debug_shader ? material_debug_shader : material_shader;
}

int vk_cel_is_composite(const GfxShader *s) {
    if (!s) return 0;
    const GfxShader *pbr = get_pbr_shader();
    return s == pbr || s == material_shader || s == material_debug_shader || (pbr && gfx_shader_cel_off(s) == pbr);
}

// SPIR-V opcodes and GLSL.std.450 instructions for shader classification & in-place ramp softening.
enum {
    SPV_OP_NAME = 5,
    SPV_OP_EXT_INST_IMPORT = 11,
    SPV_OP_EXT_INST = 12,
    SPV_OP_TYPE_BOOL = 20,
    SPV_OP_TYPE_INT = 21,
    SPV_OP_TYPE_FLOAT = 22,
    SPV_OP_CONSTANT = 43,
    SPV_OP_CONVERT_S_TO_F = 111,
    SPV_OP_CONVERT_U_TO_F = 112,
    SPV_OP_FADD = 129,
    SPV_OP_FMUL = 133,
    SPV_OP_SELECT = 169,
    SPV_OP_IEQUAL = 170,
    SPV_OP_BITWISE_AND = 199,
    GLSL_FMA = 50,
};

static int name_is(const uint32_t *a, uint32_t len, const char *s) {
    size_t n = strlen(s);
    return (len - 2) * 4 >= n + 1 && !memcmp(a + 1, s, n + 1);
}

static int has_deferred_cel_resources(const GfxShader *s) {
    if (gfx_shader_stage(s) != GFX_STAGE_FS) return 0;
    GfxShaderIo io[32];
    if (gfx_shader_outputs(s, io) != 1u) return 0; // single colour output (location 0)
    // Require vertex inputs 0, 2, 4, 5 (matching cel_off.frag's in_ray, in_half, in_uv, in_amb)
    uint32_t in_mask = gfx_shader_inputs(s, io);
    uint32_t want_in = (1u << 0) | (1u << 2) | (1u << 4) | (1u << 5);
    if ((in_mask & want_in) != want_in) return 0;

    // Must bind UBO slots 4, 9, 13
    const GfxShaderRes *ubos = NULL;
    int nubos = gfx_shader_resources(s, GFX_RES_UBO, &ubos);
    uint32_t cb_bits = 0;
    for (int i = 0; i < nubos; i++)
        if (ubos[i].slot >= 0 && ubos[i].slot < 32) cb_bits |= 1u << ubos[i].slot;
    if ((cb_bits & ((1u << 4) | (1u << 9) | (1u << 13))) != ((1u << 4) | (1u << 9) | (1u << 13))) return 0;

    // Must bind all 8 PBR composite textures + fp_t_tcb_1E (handle 30, unique to cel-shaded deferred shaders)
    const GfxShaderRes *texs = NULL;
    int ntexs = gfx_shader_resources(s, GFX_RES_TEX, &texs);
    uint32_t req = 0;
    for (int i = 0; i < ntexs; i++) {
        if (texs[i].cbuf_slot != -1 || texs[i].separate) continue;
        switch (texs[i].handle) {
        case 8:  req |= 1u << 0; break;  // tcb_8  (albedo)
        case 10: req |= 1u << 1; break;  // tcb_A  (normal)
        case 16: req |= 1u << 2; break;  // tcb_10 (linear depth)
        case 18: req |= 1u << 3; break;  // tcb_12 (half linear depth)
        case 30: req |= 1u << 4; break;  // tcb_1E (cel env/skin tint)
        case 40: req |= 1u << 5; break;  // tcb_28 (shadow/AO)
        case 42: req |= 1u << 6; break;  // tcb_2A (fog inscatter)
        case 44: req |= 1u << 7; break;  // tcb_2C (fog trans/SSAO)
        case 64: if (texs[i].type == 259) req |= 1u << 8; break; // tcb_40 (2DArray light prepass)
        }
    }
    return req == 0x1ffu;
}

static uint32_t f32_bits(float v) {
    uint32_t u;
    memcpy(&u, &v, 4);
    return u;
}

// Clones the SPIR-V and neutralizes TotK's hard cel-shading ramp instructions in-place (SSA-preserving). The ramp
// edits keep the word count; the smoothness edit adds two instructions per decode (and an OpTypeBool if the module
// has none). Returns a new owned GfxShader, or NULL if no cel-shading ramp pattern is present.
static const GfxShader *soften_cel_spirv(const GfxShader *s, const uint32_t *w, uint64_t n, const char *res_json) {
    if (n < 5 || !res_json) return NULL;
    uint32_t bound = w[3];
    if (!bound || bound > (1u << 20)) return NULL;

    uint32_t glsl = 0, f32 = 0, i32[2] = {0, 0}, id_252[2] = {0, 0}, id_inv252 = 0, bool_t = 0;
    uint64_t f32_end = 0; // word after the OpTypeFloat 32, where a missing OpTypeBool is declared
    uint32_t id_0 = 0, id_1 = 0, id_7_5 = 0, id_75 = 0, id_70 = 0, id_40 = 0, id_16 = 0;
    uint32_t id_n04 = 0, id_n014 = 0, id_n05 = 0, id_n075 = 0, id_6 = 0, id_0_08 = 0;
    const uint32_t b_0 = 0x00000000u, b_1 = 0x3f800000u;
    const uint32_t b_7_5 = f32_bits(7.5f), b_75 = f32_bits(75.0f), b_70 = f32_bits(70.0f);
    const uint32_t b_40 = f32_bits(40.0f), b_16 = f32_bits(16.0f);
    const uint32_t b_6 = f32_bits(6.0f), b_0_08 = f32_bits(0.08f);
    const uint32_t b_n04 = f32_bits(-0.4f), b_n014 = f32_bits(-0.14f);
    const uint32_t b_n05 = f32_bits(-0.5f), b_n075 = f32_bits(-0.75f);
    const uint32_t b_inv252 = f32_bits(0.0039682541973888874f);

    int has_fma75 = 0;
    for (uint64_t i = 5; i < n;) {
        uint32_t op = w[i] & 0xffff, len = w[i] >> 16;
        if (!len || i + len > n) return NULL;
        const uint32_t *a = w + i + 1;
        if (op == SPV_OP_EXT_INST_IMPORT && len >= 3 && name_is(a, len, "GLSL.std.450")) glsl = a[0];
        else if (op == SPV_OP_TYPE_FLOAT && len == 3 && a[1] == 32) f32 = a[0], f32_end = i + len;
        else if (op == SPV_OP_TYPE_BOOL && len == 2) bool_t = a[0];
        // Both 32-bit int types (signed and unsigned): the decode may use either, and OpIEqual takes any signedness.
        else if (op == SPV_OP_TYPE_INT && len == 4 && a[1] == 32) i32[a[2] != 0] = a[0];
        else if (op == SPV_OP_CONSTANT && len == 4 && a[2] == 252 && (a[0] == i32[0] || a[0] == i32[1]) && a[0])
            id_252[a[0] == i32[1]] = a[1];
        else if (op == SPV_OP_CONSTANT && len == 4 && f32 && a[0] == f32) {
            uint32_t v = a[2], id = a[1];
            if (v == b_0) id_0 = id;
            else if (v == b_1) id_1 = id;
            else if (v == b_7_5) id_7_5 = id;
            else if (v == b_75) id_75 = id;
            else if (v == b_70) id_70 = id;
            else if (v == b_40) id_40 = id;
            else if (v == b_16) id_16 = id;
            else if (v == b_6) id_6 = id;
            else if (v == b_0_08) id_0_08 = id;
            else if (v == b_n04) id_n04 = id;
            else if (v == b_n014) id_n014 = id;
            else if (v == b_n05) id_n05 = id;
            else if (v == b_n075) id_n075 = id;
            else if (v == b_inv252) id_inv252 = id;
        } else if (op == SPV_OP_EXT_INST && len == 8 && glsl && a[2] == glsl && a[3] == GLSL_FMA &&
                   id_7_5 && id_75 && a[5] == id_7_5 && a[6] == id_75) {
            has_fma75 = 1;
        }
        i += len;
    }

    if (!has_fma75 || !id_0 || !id_1) return NULL;
    // The inventory character's hair shader: the only one with these constants and a stored smoothness. Its highlight is
    // N.H to the power 6 times the squared smoothness.
    int hair = id_6 && id_0_08 && id_70 && id_inv252 && (id_252[0] || id_252[1]);

    uint32_t *out = malloc(n * sizeof *out);
    uint64_t *add_pos = calloc(bound, sizeof *add_pos);
    uint64_t *fma_pos = calloc(bound, sizeof *fma_pos);
    uint8_t *add_kind = calloc(bound, 1); // 1: -0.4, 2: -0.14, 3: -0.5, 4: -0.75
    uint8_t *is_fma75 = calloc(bound, 1);
    uint8_t *smooth_bits = calloc(bound, 1); // 1: int(x) & 252, 2: float(int(x) & 252)
    uint32_t *and_c252 = calloc(bound, sizeof *and_c252); // int(x) & 252 -> the matching 252 constant id
    uint32_t *conv_src = calloc(bound, sizeof *conv_src); // float(int(x) & 252) -> its int(x) & 252
    if (!out || !add_pos || !fma_pos || !add_kind || !is_fma75 || !smooth_bits || !and_c252 || !conv_src) {
        free(out), free(add_pos), free(fma_pos), free(add_kind), free(is_fma75), free(smooth_bits), free(and_c252), free(conv_src);
        return NULL;
    }
    // Smoothness decodes to rewrite with an eye test: the FMUL's position, its int, float and 252 operands, new ids.
    enum { MAX_EYE = 16 };
    struct { uint64_t pos; uint32_t bits, conv, c252, eq, sel; } eye[MAX_EYE];
    int n_eye = 0, n_smooth = 0;
    uint32_t next_id = bound, new_bool = 0;
    memcpy(out, w, n * sizeof *out);

    int edits = 0, n_hair75 = 0;
    for (uint64_t i = 5; i < n;) {
        uint32_t op = out[i] & 0xffff, len = out[i] >> 16;
        uint32_t *a = out + i + 1;
        if (op == SPV_OP_EXT_INST && len == 8 && a[2] == glsl && a[3] == GLSL_FMA &&
            a[5] == id_7_5 && a[6] == id_75) {
            // fma(inv_depth, 7.5, 75.0) -> fma(0.0, 0.0, 1.0) = 1.0 (smooth linear diffuse)
            a[4] = id_0, a[5] = id_0, a[6] = id_1;
            if (a[1] < bound) is_fma75[a[1]] = 1;
            edits++;
        } else if (op == SPV_OP_EXT_INST && len == 8 && a[2] == glsl && a[3] == GLSL_FMA && a[1] < bound) {
            fma_pos[a[1]] = i;
        } else if (op == SPV_OP_FADD && len == 5 && a[0] == f32 && a[1] < bound) {
            uint8_t k = 0;
            if (id_n04 && (a[2] == id_n04 || a[3] == id_n04)) k = 1;
            else if (id_n014 && (a[2] == id_n014 || a[3] == id_n014)) k = 2;
            else if (id_n05 && (a[2] == id_n05 || a[3] == id_n05)) k = 3;
            else if (id_n075 && (a[2] == id_n075 || a[3] == id_n075)) k = 4;
            if (k) add_pos[a[1]] = i, add_kind[a[1]] = k;
        } else if (op == SPV_OP_BITWISE_AND && len == 5 && a[1] < bound) {
            uint32_t c252 = 0;
            if (id_252[0] && (a[2] == id_252[0] || a[3] == id_252[0])) c252 = id_252[0];
            else if (id_252[1] && (a[2] == id_252[1] || a[3] == id_252[1])) c252 = id_252[1];
            if (c252) smooth_bits[a[1]] = 1, and_c252[a[1]] = c252;
        } else if ((op == SPV_OP_CONVERT_S_TO_F || op == SPV_OP_CONVERT_U_TO_F) && len == 4 && a[0] == f32 && a[1] < bound && a[2] < bound &&
                   smooth_bits[a[2]] == 1) {
            smooth_bits[a[1]] = 2;
            conv_src[a[1]] = a[2];
        } else if (op == SPV_OP_FMUL && len == 5 && a[0] == f32 && id_inv252 &&
                   ((a[2] < bound && smooth_bits[a[2]] == 2 && a[3] == id_inv252) ||
                    (a[3] < bound && smooth_bits[a[3]] == 2 && a[2] == id_inv252))) {
            // Smoothness decode float(int(gbuf_normal.w * 255) & 252) / 252 -> 75 / 252 = 0.30. The character
            // smoothness channel carries painted highlight strokes that these shaders square and boost into white
            // hatching (Pause-Menu inventory preview); a constant satin value removes the strokes. 75.0 is the
            // cel-step constant every softened shader has (has_fma75). Eyes are written at exactly 252 and the
            // strokes never reach it, so 252 keeps its full smoothness, as cel_off.frag does: the operand becomes
            // select(bits == 252, float(bits), 75.0), inserted before the FMUL after this pass. Hair is written at 252 as
            // well, which made its highlight a mirror's: the hair variant, which draws no eyes, takes 75 throughout.
            int side = a[2] == id_inv252 ? 3 : 2;
            uint32_t conv = a[side];
            n_smooth++;
            if (!hair && n_eye < MAX_EYE && conv_src[conv] && and_c252[conv_src[conv]]) {
                if (!bool_t && !new_bool) new_bool = next_id++;
                eye[n_eye].pos = i, eye[n_eye].bits = conv_src[conv], eye[n_eye].conv = conv;
                eye[n_eye].c252 = and_c252[conv_src[conv]];
                eye[n_eye].eq = next_id++, eye[n_eye].sel = next_id++;
                a[side] = eye[n_eye++].sel;
            } else {
                a[side] = id_75;
            }
            edits++;
        } else if (op == SPV_OP_FMUL && len == 5 && a[0] == f32) {
            // Check each operand pair (x, slope)
            for (int side = 0; side < 2; side++) {
                uint32_t slope = a[2 + side], val = a[3 - side];
                if (val >= bound) continue;
                if (((slope < bound && is_fma75[slope]) || slope == id_75) && add_kind[val] == 1) {
                    // (x - 0.4) * (fma75 or 75.0) -> (x + 0.0) * 1.0
                    if (slope == id_75) a[2 + side] = id_1;
                    uint64_t p = add_pos[val];
                    if (out[p + 3] == id_n04) out[p + 3] = id_0;
                    if (out[p + 4] == id_n04) out[p + 4] = id_0;
                    edits++;
                    break;
                } else if (id_70 && slope == id_70 && add_kind[val] == 2) {
                    // (spec - 0.14) * 70.0 -> (spec + 0.0) * 1.0
                    a[2 + side] = id_1;
                    uint64_t p = add_pos[val];
                    if (out[p + 3] == id_n014) out[p + 3] = id_0;
                    if (out[p + 4] == id_n014) out[p + 4] = id_0;
                    edits++;
                    break;
                } else if (id_40 && slope == id_40 && add_kind[val] == 3) {
                    // (rim - 0.5) * 40.0 -> 0.0 (suppress hard cartoon rim edge)
                    a[2 + side] = id_0;
                    edits++;
                    break;
                } else if (id_16 && slope == id_16 && add_kind[val] == 4) {
                    // (backlit - 0.75) * 16.0 -> 0.0 (suppress hard backlit rim band)
                    a[2 + side] = id_0;
                    edits++;
                    break;
                } else if (hair && fma_pos[val] && (slope == id_70 || (slope == id_75 && n_hair75++))) {
                    // Two hard-edged hair effects -> 0: the flat bright patch, (highlight * light + a) * 70, and the
                    // thin white backlight rim, the second of the two (x * y + b) * 75. The first of those is the
                    // edge of the shaded side and stays.
                    a[2 + side] = id_0;
                    edits++;
                    break;
                }
            }
        }
        i += len;
    }

    free(add_pos), free(fma_pos), free(add_kind), free(is_fma75), free(smooth_bits), free(and_c252), free(conv_src);
    if (!edits) {
        free(out);
        return NULL;
    }
    uint64_t n_out = n;
    if (n_eye) {
        uint32_t b_t = bool_t ? bool_t : new_bool;
        uint64_t m = n + (uint64_t)n_eye * 11 + (new_bool ? 2 : 0);
        uint32_t *grown = malloc(m * sizeof *grown);
        if (!grown || (new_bool && !f32_end)) {
            free(grown), free(out);
            return NULL;
        }
        uint64_t k = 0, from = 0;
        int need_bool = new_bool != 0;
        for (int e = 0; e <= n_eye; e++) {
            uint64_t at = e < n_eye ? eye[e].pos : n;
            if (need_bool && f32_end <= at) { // types come before code, so this is the first gap
                need_bool = 0;
                memcpy(grown + k, out + from, (f32_end - from) * sizeof *out);
                k += f32_end - from, from = f32_end;
                grown[k++] = 2u << 16 | SPV_OP_TYPE_BOOL, grown[k++] = new_bool;
            }
            memcpy(grown + k, out + from, (at - from) * sizeof *out);
            k += at - from, from = at;
            if (e == n_eye) break;
            uint32_t ins[11] = {5u << 16 | SPV_OP_IEQUAL, b_t, eye[e].eq, eye[e].bits, eye[e].c252,
                                6u << 16 | SPV_OP_SELECT, f32, eye[e].sel, eye[e].eq, eye[e].conv, id_75};
            memcpy(grown + k, ins, sizeof ins);
            k += 11;
        }
        grown[3] = next_id;
        free(out);
        out = grown, n_out = k;
    }
    const GfxShader *res = gfx_shader_own(out, n_out, res_json);
    free(out);
    if (res) {
        static volatile int32_t n_soft;
        int32_t c = plat_inc32(&n_soft);
        // A variant with no smoothness decode keeps the game's stroke hatching: the count shows which ones.
        if (c <= 8 || hair) rt_log("vk_cel: prepared smooth variant #%d (%d cel-ramp edits, %d smoothness decodes, %d eye tests%s)",
                           c, edits, n_smooth, n_eye, hair ? ", hair" : "");
    }
    return res;
}

const GfxShader *vk_cel_make_variant(const GfxShader *s, const char *res_json) {
    if (!s || gfx_shader_stage(s) != GFX_STAGE_FS) return NULL;
    uint64_t words = 0;
    const uint32_t *w = gfx_shader_spirv(s, &words);
    if (!w || words < 5) return NULL;

    // Case A: Main opaque deferred cel-shaded composite shader (var[0,3,6,9,12,15])
    if (has_deferred_cel_resources(s)) {
        // Confirm presence of the 75.0f cel-step constant so non-cel shaders can never match
        uint32_t f32 = 0, b75 = f32_bits(75.0f);
        int has75 = 0;
        for (uint64_t i = 5; i < words;) {
            uint32_t op = w[i] & 0xffff, len = w[i] >> 16;
            if (!len || i + len > words) break;
            if (op == SPV_OP_TYPE_FLOAT && len == 3 && w[i + 2] == 32) f32 = w[i + 1];
            else if (op == SPV_OP_CONSTANT && len == 4 && f32 && w[i + 1] == f32 && w[i + 3] == b75) {
                has75 = 1;
                break;
            }
            i += len;
        }
        if (has75) {
            static volatile int32_t n_def;
            int32_t c = plat_inc32(&n_def);
            if (c <= 8) rt_log("vk_cel: matched main deferred cel-shading composite shader #%d -> PBR", c);
            return get_pbr_shader();
        }
    }

    // Case B: Direct-shadow / menu / XLU deferred shaders and forward translucent cel shaders
    return soften_cel_spirv(s, w, words, res_json);
}

// ---- Characters' ambient light from the ray-traced probes (vk_hwrt.c char_ambient)
//
// Every composite shader of a character draw, the game's six and ours, takes the ambient light from vertex output 5 and
// tints it by the environment mask's blue (texture handle 0x1e). The changed copy samples the texture bound in that
// mask's place at the start of main, at the picture coordinates of vertex output 0, takes what it holds wherever the
// shader reads input 5, and sees a mask of zeros: the light there is final. One copy a source shader, kept for good.

enum {
    SPVA_ENTRY = 15, SPVA_TYPE_VECTOR = 23, SPVA_TYPE_POINTER = 32, SPVA_FUNCTION = 54, SPVA_VARIABLE = 59,
    SPVA_LOAD = 61, SPVA_ACCESS_CHAIN = 65, SPVA_DECORATE = 71, SPVA_SHUFFLE = 79, SPVA_CONSTRUCT = 80,
    SPVA_EXTRACT = 81, SPVA_COPY = 83, SPVA_SAMPLE = 87, SPVA_SAMPLE_LOD = 88, SPVA_LABEL = 248,
    SPVA_INBOUNDS_CHAIN = 66, SPVA_LINE = 8, SPVA_NO_LINE = 317,
};

static const GfxShader *make_ambient_variant(const GfxShader *s) {
    const GfxShaderRes *texs = NULL;
    int nt = gfx_shader_resources(s, GFX_RES_TEX, &texs), mask_b = -1;
    for (int i = 0; i < nt; i++)
        if (texs[i].cbuf_slot == -1 && !texs[i].separate && texs[i].handle == 30) mask_b = texs[i].binding;
    uint64_t n = 0;
    const uint32_t *w = gfx_shader_spirv(s, &n);
    if (mask_b < 0 || !w || n < 5 || !w[3] || w[3] > (1u << 20)) return NULL;
    const uint32_t bound = w[3];
    enum { K_NONE, K_CHAIN, K_MASK };   // a component of input 5, the loaded mask
    typedef struct { uint32_t loc1, bind1, konst, kind, comp, pointee; uint8_t is_int; } Id;   // loc1, bind1: + 1
    Id *id = calloc(bound, sizeof *id);
    uint32_t *out = malloc((n + 64 + n) * sizeof *out);   // no instruction grows past twice its size
    const GfxShader *res = NULL;
    uint32_t f32 = 0, v2 = 0, v4 = 0, zero = 0, amb = 0, ray = 0, mask = 0, mask_t = 0, entry = 0, fn = 0;
    uint64_t k = 5;
    int placed = 0, reads = 0, masks = 0;
    const uint32_t r_ray = bound, r_uv = bound + 1, r_img = bound + 2, r_amb = bound + 3;
    if (!id || !out) goto done;
    memcpy(out, w, 5 * sizeof *out);
    out[3] = bound + 4;
    for (uint64_t i = 5; i < n;) {
        const uint32_t op = w[i] & 0xffff, len = w[i] >> 16, *a = w + i + 1;
        if (!len || i + len > n) goto done;
        int copy = 1;
        if (op == SPVA_ENTRY && len >= 4) entry = a[1];
        else if (op == SPVA_DECORATE && len >= 4 && a[0] < bound) {
            if (a[1] == 30) id[a[0]].loc1 = a[2] + 1;
            else if (a[1] == 33) id[a[0]].bind1 = a[2] + 1;
        } else if (op == SPV_OP_TYPE_FLOAT && len == 3 && a[1] == 32) f32 = a[0];
        else if (op == SPV_OP_TYPE_INT && a[0] < bound) id[a[0]].is_int = 1;
        else if (op == SPVA_TYPE_VECTOR && f32 && a[1] == f32) {
            if (a[2] == 2) v2 = a[0];
            else if (a[2] == 4) v4 = a[0];
        }
        else if (op == SPVA_TYPE_POINTER && len == 4 && a[0] < bound) id[a[0]].pointee = a[2];
        else if (op == SPV_OP_CONSTANT && len == 4 && a[0] < bound && a[1] < bound) {
            if (a[0] == f32 && a[2] == 0) zero = a[1];
            else if (id[a[0]].is_int) id[a[1]].konst = a[2] + 1;
        } else if (op == SPVA_VARIABLE && len >= 4 && !fn && a[1] < bound && a[0] < bound) {
            if (a[2] == 1 && id[a[1]].loc1 == 6) amb = a[1];
            else if (a[2] == 1 && id[a[1]].loc1 == 1) ray = a[1];
            else if (a[2] == 0 && id[a[1]].bind1 == (uint32_t)mask_b + 1) mask = a[1], mask_t = id[a[0]].pointee;
        } else if (op == SPVA_FUNCTION && len == 5) fn = a[1];
        if (fn && fn == entry && !placed && op != SPVA_FUNCTION && op != SPVA_LABEL && op != SPVA_VARIABLE &&
            op != SPVA_LINE && op != SPVA_NO_LINE) {
            if (!f32 || !v2 || !v4 || !zero || !amb || !ray || !mask || !mask_t) goto done;
            const uint32_t ins[] = {4u << 16 | SPVA_LOAD, v4, r_ray, ray,
                                    7u << 16 | SPVA_SHUFFLE, v2, r_uv, r_ray, r_ray, 0, 1,
                                    4u << 16 | SPVA_LOAD, mask_t, r_img, mask,
                                    7u << 16 | SPVA_SAMPLE_LOD, v4, r_amb, r_img, r_uv, 2, zero};
            memcpy(out + k, ins, sizeof ins);
            k += sizeof ins / 4;
            placed = 1;
        }
        if (fn && op == SPVA_LOAD && len >= 4 && a[1] < bound) {
            if (a[2] == amb || (a[2] < bound && id[a[2]].kind == K_CHAIN)) {
                if (!placed || fn != entry) goto done;
                const int whole = a[2] == amb;
                const uint32_t ins[5] = {(whole ? 4u : 5u) << 16 | (whole ? SPVA_COPY : SPVA_EXTRACT), a[0], a[1],
                                         r_amb, whole ? 0 : id[a[2]].comp};
                memcpy(out + k, ins, (whole ? 4 : 5) * sizeof *ins);
                k += whole ? 4 : 5, copy = 0, reads++;
            } else if (a[2] == mask) {
                id[a[1]].kind = K_MASK;
            }
        } else if (fn && (op == SPVA_ACCESS_CHAIN || op == SPVA_INBOUNDS_CHAIN) && len >= 5 && a[2] == amb) {
            if (len != 5 || a[1] >= bound || a[3] >= bound || !id[a[3]].konst || id[a[3]].konst > 4) goto done;
            id[a[1]].kind = K_CHAIN, id[a[1]].comp = id[a[3]].konst - 1, copy = 0;
        } else if (fn && len >= 5 && a[2] < bound && id[a[2]].kind == K_MASK) {
            if (op != SPVA_SAMPLE || a[0] != v4) goto done;   // read some way this copy does not know
            const uint32_t ins[7] = {7u << 16 | SPVA_CONSTRUCT, v4, a[1], zero, zero, zero, zero};
            memcpy(out + k, ins, sizeof ins);
            k += 7, copy = 0, masks++;
        }
        if (copy) memcpy(out + k, w + i, len * sizeof *out), k += len;
        i += len;
    }
    if (placed && reads && masks) res = gfx_shader_own(out, k, gfx_shader_reflection(s));
done:
    free(id), free(out);
    return res;
}

const GfxShader *vk_cel_with_ambient(const GfxShader *s) {
    static struct { const GfxShader *from, *to; } v[24];
    static int nv;
    static PlatMutex lock = PLAT_MUTEX_INIT;
    if (!s) return NULL;
    const GfxShader *to = NULL;
    plat_mutex_lock(&lock);
    int i = 0;
    while (i < nv && v[i].from != s) i++;
    if (i < nv) to = v[i].to;
    else if (nv < (int)(sizeof v / sizeof *v)) {
        to = make_ambient_variant(s);
        v[nv].from = s, v[nv++].to = to;
        rt_log("vk_cel: composite shader #%d %s", nv, to ? "takes the characters' ambient light from the probes"
                                                        : "has an unknown shape: characters keep the game's ambient light");
    }
    plat_mutex_unlock(&lock);
    return to;
}
