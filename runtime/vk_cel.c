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
// vk_exec_draw.c calls vk_cel_select(fs) per draw so toggling Cel shading in Screen settings takes effect live on the
// very next frame without touching the disk shader cache or requiring a restart.
#include "vk.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "cel_off_spv.h"
#include "cfg.h"
#include "gfx.h"
#include "host.h"
#include "platform/platform.h"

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
    return __atomic_load_n(&C.enabled, __ATOMIC_RELAXED);
}

const GfxShader *vk_cel_select(const GfxShader *fs) {
    if (!fs || vk_cel_enabled()) return fs;
    const GfxShader *alt = gfx_shader_cel_off(fs);
    return alt ? alt : fs;
}

// Singleton smooth PBR deferred composite shader (runtime/shaders/cel_off.frag).
static const char CEL_OFF_RES[] =
    "{\"key\":\"cel_off\",\"stage\":\"ps\",\"notes\":[],"
    "\"cbufs\":[{\"binding\":10,\"slot\":4},{\"binding\":11,\"slot\":13},{\"binding\":12,\"slot\":9}],"
    "\"sbufs\":[],"
    "\"textures\":["
    "{\"binding\":1,\"type\":3,\"format\":\"Unknown\",\"cbuf_slot\":-1,\"handle\":10,\"array\":1,\"separate\":false,\"flags\":0},"
    "{\"binding\":2,\"type\":3,\"format\":\"Unknown\",\"cbuf_slot\":-1,\"handle\":16,\"array\":1,\"separate\":false,\"flags\":0},"
    "{\"binding\":3,\"type\":3,\"format\":\"Unknown\",\"cbuf_slot\":-1,\"handle\":18,\"array\":1,\"separate\":false,\"flags\":0},"
    "{\"binding\":4,\"type\":3,\"format\":\"Unknown\",\"cbuf_slot\":-1,\"handle\":44,\"array\":1,\"separate\":false,\"flags\":0},"
    "{\"binding\":5,\"type\":3,\"format\":\"Unknown\",\"cbuf_slot\":-1,\"handle\":8,\"array\":1,\"separate\":false,\"flags\":0},"
    "{\"binding\":6,\"type\":3,\"format\":\"Unknown\",\"cbuf_slot\":-1,\"handle\":40,\"array\":1,\"separate\":false,\"flags\":0},"
    "{\"binding\":7,\"type\":259,\"format\":\"Unknown\",\"cbuf_slot\":-1,\"handle\":64,\"array\":1,\"separate\":false,\"flags\":0},"
    "{\"binding\":8,\"type\":3,\"format\":\"Unknown\",\"cbuf_slot\":-1,\"handle\":42,\"array\":1,\"separate\":false,\"flags\":0},"
    "{\"binding\":9,\"type\":3,\"format\":\"Unknown\",\"cbuf_slot\":-1,\"handle\":30,\"array\":1,\"separate\":false,\"flags\":0}],"
    "\"images\":[]}";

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

// SPIR-V opcodes and GLSL.std.450 instructions for shader classification & in-place ramp softening.
enum {
    SPV_OP_NAME = 5,
    SPV_OP_EXT_INST_IMPORT = 11,
    SPV_OP_EXT_INST = 12,
    SPV_OP_TYPE_FLOAT = 22,
    SPV_OP_CONSTANT = 43,
    SPV_OP_FADD = 129,
    SPV_OP_FMUL = 133,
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

// Clones the SPIR-V and neutralizes TotK's hard cel-shading ramp instructions in-place (constant word count,
// SSA-preserving). Returns a new owned GfxShader, or NULL if no cel-shading ramp pattern is present.
static const GfxShader *soften_cel_spirv(const GfxShader *s, const uint32_t *w, uint64_t n, const char *res_json) {
    if (n < 5 || !res_json) return NULL;
    uint32_t bound = w[3];
    if (!bound || bound > (1u << 20)) return NULL;

    uint32_t glsl = 0, f32 = 0;
    uint32_t id_0 = 0, id_1 = 0, id_7_5 = 0, id_75 = 0, id_70 = 0, id_40 = 0, id_16 = 0;
    uint32_t id_n04 = 0, id_n014 = 0, id_n05 = 0, id_n075 = 0;
    const uint32_t b_0 = 0x00000000u, b_1 = 0x3f800000u;
    const uint32_t b_7_5 = f32_bits(7.5f), b_75 = f32_bits(75.0f), b_70 = f32_bits(70.0f);
    const uint32_t b_40 = f32_bits(40.0f), b_16 = f32_bits(16.0f);
    const uint32_t b_n04 = f32_bits(-0.4f), b_n014 = f32_bits(-0.14f);
    const uint32_t b_n05 = f32_bits(-0.5f), b_n075 = f32_bits(-0.75f);

    int has_fma75 = 0;
    for (uint64_t i = 5; i < n;) {
        uint32_t op = w[i] & 0xffff, len = w[i] >> 16;
        if (!len || i + len > n) return NULL;
        const uint32_t *a = w + i + 1;
        if (op == SPV_OP_EXT_INST_IMPORT && len >= 3 && name_is(a, len, "GLSL.std.450")) glsl = a[0];
        else if (op == SPV_OP_TYPE_FLOAT && len == 3 && a[1] == 32) f32 = a[0];
        else if (op == SPV_OP_CONSTANT && len == 4 && f32 && a[0] == f32) {
            uint32_t v = a[2], id = a[1];
            if (v == b_0) id_0 = id;
            else if (v == b_1) id_1 = id;
            else if (v == b_7_5) id_7_5 = id;
            else if (v == b_75) id_75 = id;
            else if (v == b_70) id_70 = id;
            else if (v == b_40) id_40 = id;
            else if (v == b_16) id_16 = id;
            else if (v == b_n04) id_n04 = id;
            else if (v == b_n014) id_n014 = id;
            else if (v == b_n05) id_n05 = id;
            else if (v == b_n075) id_n075 = id;
        } else if (op == SPV_OP_EXT_INST && len == 8 && glsl && a[2] == glsl && a[3] == GLSL_FMA &&
                   id_7_5 && id_75 && a[5] == id_7_5 && a[6] == id_75) {
            has_fma75 = 1;
        }
        i += len;
    }

    if (!has_fma75 || !id_0 || !id_1) return NULL;

    uint32_t *out = malloc(n * sizeof *out);
    uint64_t *add_pos = calloc(bound, sizeof *add_pos);
    uint8_t *add_kind = calloc(bound, 1); // 1: -0.4, 2: -0.14, 3: -0.5, 4: -0.75
    uint8_t *is_fma75 = calloc(bound, 1);
    if (!out || !add_pos || !add_kind || !is_fma75) {
        free(out), free(add_pos), free(add_kind), free(is_fma75);
        return NULL;
    }
    memcpy(out, w, n * sizeof *out);

    int edits = 0;
    for (uint64_t i = 5; i < n;) {
        uint32_t op = out[i] & 0xffff, len = out[i] >> 16;
        uint32_t *a = out + i + 1;
        if (op == SPV_OP_EXT_INST && len == 8 && a[2] == glsl && a[3] == GLSL_FMA &&
            a[5] == id_7_5 && a[6] == id_75) {
            // fma(inv_depth, 7.5, 75.0) -> fma(0.0, 0.0, 1.0) = 1.0 (smooth linear diffuse)
            a[4] = id_0, a[5] = id_0, a[6] = id_1;
            if (a[1] < bound) is_fma75[a[1]] = 1;
            edits++;
        } else if (op == SPV_OP_FADD && len == 5 && a[0] == f32 && a[1] < bound) {
            uint8_t k = 0;
            if (id_n04 && (a[2] == id_n04 || a[3] == id_n04)) k = 1;
            else if (id_n014 && (a[2] == id_n014 || a[3] == id_n014)) k = 2;
            else if (id_n05 && (a[2] == id_n05 || a[3] == id_n05)) k = 3;
            else if (id_n075 && (a[2] == id_n075 || a[3] == id_n075)) k = 4;
            if (k) add_pos[a[1]] = i, add_kind[a[1]] = k;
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
                }
            }
        }
        i += len;
    }

    free(add_pos), free(add_kind), free(is_fma75);
    if (!edits) {
        free(out);
        return NULL;
    }
    const GfxShader *res = gfx_shader_own(out, n, res_json);
    free(out);
    if (res) {
        static volatile int32_t n_soft;
        int32_t c = plat_inc32(&n_soft);
        if (c <= 8) rt_log("vk_cel: prepared smooth variant #%d (%d cel-ramp edits)", c, edits);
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
