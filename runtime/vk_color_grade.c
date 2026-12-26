// Scene-stage Colour Grading (Milestone 1 — Plan C):
//   - Stage 1: swaps TotK's SDR tonemap FS in-memory with shaders/sdr_tonemap.frag (Game/Filmic/AgX + linear exp/WB).
//   - 16F alias A: backs the tonemap target with VK_FORMAT_R16G16B16A16_SFLOAT (scoped tonemap -> next G-buffer),
//     eliminating B10G11R11 quantization before grading, upscaling, HUD compositing and 10-bit output.
//   - Stage 2: runs shaders/scene_grade.comp (A -> C -> A) immediately at the end of the tonemap pass (pre-HUD!),
//     applying levels, contrast/pivot, shadows/highlights, S-curve, gamma/brightness, display temp/tint,
//     saturation/vibrance/hue/RGB gain/monochrome, tetrahedral/trilinear .cube 3D LUT, and Clarity.
//   - HDR parity: feeds SupportBuffer bytes 1488..1551 into hdr_tonemap.frag from the dedicated HDR profile.
//   - 10-bit SDR: selects A2B10G10R10_UNORM + SRGB_NONLINEAR when available, encoding float HUD targets via
//     shaders/sdr_encode.comp with Ordered/Triangular dithering and clean 8-bit fallback.
#include "vk_color_grade.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#endif

#include "cfg.h"
#include "host.h"
#include "platform/platform.h"
#include "scene_auto_spv.h"
#include "scene_bloom_blur_spv.h"
#include "scene_grade_spv.h"
#include "sdr_encode_spv.h"
#include "sdr_tonemap_spv.h"
#include "ui/menu.h"
#include "ui_text.h"
#include "vk_exec.h"
#include "vk_pass.h"
#include "vk_prof.h"
#include "vk_smaa.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define SLOTS 8
#define UBO_SLOTS 64
#define UBO_STRIDE 512   // bytes a GradeUBO copy takes in the ring: over its size, a multiple of every GPU's alignment
#define ALIAS_CACHE 4
#define NVN_FMT_RGBA16F 0x71

// ---- Live parameter snapshot (double-buffered, atomic read on hot path)

typedef struct {
    int bypass;
    int curve;           // 0=game, 1=filmic, 2=agx
    int game_grade;      // 1=apply c3[0]
    float sdr_exp, sdr_stemp, sdr_stint;
    float sdr_black, sdr_white, sdr_contrast, sdr_pivot;
    float sdr_shadows, sdr_highlights, sdr_scurve, sdr_gamma, sdr_bright;
    float sdr_sat, sdr_vib, sdr_chroma, sdr_hue_rad, sdr_temp, sdr_tint;
    float sdr_gr, sdr_gg, sdr_gb;
    int sdr_mono;
    // HDR profile
    float hdr_exp, hdr_temp, hdr_tint;
    float hdr_contrast, hdr_pivot, hdr_gamma;
    float hdr_sat, hdr_vib, hdr_chroma, hdr_hue_rad, hdr_gr, hdr_gg, hdr_gb;
    int hdr_mono;
    // LUT & Clarity (SDR v1)
    char lut_name[128];
    float lut_strength;
    int lut_tetra;
    float clarity_strength, clarity_radius, clarity_thresh, clarity_limit;
    // Automatic colour correction (SDR v1): black, white and midtone strengths 0..1, and the time in seconds the
    // correction takes to follow a change of the picture
    float auto_black, auto_white, auto_mid, auto_time;
    // Bloom (SDR v1): mix 0..1 (0 = off), brightness threshold 0..1, blur sigma in pixels at 1080 lines
    float bloom_mix, bloom_thresh, bloom_width;
    // Film look (SDR v1): each 0..1, 0 = off
    float vignette, grain, chromatic;
    // Colour ranges (SDR v1): chroma scale and hue turn (radians) of red, yellow, green, cyan, blue, magenta
    float band_sat[6], band_hue[6];
    int bands_on;
    // Split toning (SDR v1): the two tints as RGB offsets without brightness, the balance exponent; the fade, 0..1
    float split_sh[3], split_hi[3], split_bal, fade;
    int split_on;
    // Output & dither
    int output_depth;    // 0=auto, 1=8bit, 2=10bit
    int dither;          // 0=off, 1=ordered, 2=triangular
    // Fast check: whether Stage 2 compute has any non-identity work to do
    int stage2_active;
} ColorSnap;

static struct {
    unsigned seen;
    int cur;
    ColorSnap snap[2];
    PlatMutex lock;
} P = {.seen = ~0u, .lock = PLAT_MUTEX_INIT};

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
// A setting that is still in totk.ini under its former name alone, with no look preset over it (look_presets.c).
static int old_name_counts(const char *now, const char *old) {
    return !cfg_is_set(now) && !cfg_overlaid(now) && cfg_is_set(old);
}

// A tint of split toning: the pure colour of hue_deg (0 red, 120 green, 240 blue) less its own brightness, at amount
// (0..1). Full strength moves a channel by up to about a third of the range.
static void split_tint(float hue_deg, float amount, float out[3]) {
    float h = fmodf(hue_deg, 360.0f) / 60.0f, rgb[3];
    if (h < 0.0f) h += 6.0f;
    rgb[0] = clampf(fabsf(h - 3.0f) - 1.0f, 0.0f, 1.0f);
    rgb[1] = clampf(2.0f - fabsf(h - 2.0f), 0.0f, 1.0f);
    rgb[2] = clampf(2.0f - fabsf(h - 4.0f), 0.0f, 1.0f);
    float l = 0.2126f * rgb[0] + 0.7152f * rgb[1] + 0.0722f * rgb[2];
    for (int k = 0; k < 3; k++) out[k] = (rgb[k] - l) * amount * 0.35f;
}

static int parse_curve(const char *s) {
    if (!strcmp(s, "filmic")) return 1;
    if (!strcmp(s, "agx")) return 2;
    return 0;
}
static int parse_depth(const char *s) {
    if (!strcmp(s, "8bit")) return 1;
    if (!strcmp(s, "10bit")) return 2;
    return 0;
}
static int parse_dither(const char *s) {
    if (!strcmp(s, "off")) return 0;
    if (!strcmp(s, "triangular")) return 2;
    return 1;
}

static ColorSnap read_snap(void) {
    unsigned v = cfg_version();
    if (__atomic_load_n(&P.seen, __ATOMIC_ACQUIRE) != v) {
        plat_mutex_lock(&P.lock);
        if (P.seen != v) {
            ColorSnap *s = &P.snap[!P.cur];
            memset(s, 0, sizeof *s);
            s->bypass = cfg_bool("TOTK_COLOR_BYPASS");
            s->curve = parse_curve(cfg_value("TOTK_COLOR_CURVE"));
            s->game_grade = cfg_bool("TOTK_COLOR_GAME_GRADE");

            s->sdr_exp = clampf((float)cfg_double("TOTK_COLOR_SDR_EXPOSURE"), -2.0f, 2.0f);
            s->sdr_stemp = clampf((float)cfg_double("TOTK_COLOR_SDR_SCENE_TEMP"), -50.0f, 50.0f) / 100.0f;
            s->sdr_stint = clampf((float)cfg_double("TOTK_COLOR_SDR_SCENE_TINT"), -50.0f, 50.0f) / 100.0f;

            s->sdr_black = clampf((float)cfg_double("TOTK_COLOR_SDR_BLACK"), -10.0f, 20.0f) / 100.0f;
            s->sdr_white = clampf((float)cfg_double("TOTK_COLOR_SDR_WHITE"), 80.0f, 110.0f) / 100.0f;
            s->sdr_contrast = clampf((float)cfg_double("TOTK_COLOR_SDR_CONTRAST"), 50.0f, 200.0f) / 100.0f;
            s->sdr_pivot = clampf((float)cfg_double("TOTK_COLOR_SDR_PIVOT"), 0.30f, 0.70f);
            s->sdr_shadows = clampf((float)cfg_double("TOTK_COLOR_SDR_SHADOWS"), -50.0f, 50.0f) / 100.0f;
            s->sdr_highlights = clampf((float)cfg_double("TOTK_COLOR_SDR_HIGHLIGHTS"), -50.0f, 50.0f) / 100.0f;
            s->sdr_scurve = clampf((float)cfg_double("TOTK_COLOR_SDR_SCURVE"), 0.0f, 100.0f) / 100.0f;
            s->sdr_gamma = clampf((float)cfg_double("TOTK_COLOR_SDR_GAMMA"), 0.50f, 2.00f);
            s->sdr_bright = clampf((float)cfg_double("TOTK_COLOR_SDR_BRIGHTNESS"), -30.0f, 30.0f) / 100.0f;
            s->sdr_sat = clampf((float)cfg_double("TOTK_COLOR_SDR_SATURATION"), 0.0f, 200.0f) / 100.0f;
            s->sdr_vib = clampf((float)cfg_double("TOTK_COLOR_SDR_VIBRANCE"), -100.0f, 100.0f) / 100.0f;
            s->sdr_chroma = clampf((float)cfg_double("TOTK_COLOR_SDR_CHROMA"), 0.0f, 200.0f) / 100.0f;
            s->sdr_hue_rad = clampf((float)cfg_double("TOTK_COLOR_SDR_HUE"), -30.0f, 30.0f) * (float)(M_PI / 180.0);
            s->sdr_temp = clampf((float)cfg_double("TOTK_COLOR_SDR_TEMP"), -50.0f, 50.0f) / 100.0f;
            s->sdr_tint = clampf((float)cfg_double("TOTK_COLOR_SDR_TINT"), -50.0f, 50.0f) / 100.0f;
            s->sdr_gr = clampf((float)cfg_double("TOTK_COLOR_SDR_GAIN_R"), 0.80f, 1.20f);
            s->sdr_gg = clampf((float)cfg_double("TOTK_COLOR_SDR_GAIN_G"), 0.80f, 1.20f);
            s->sdr_gb = clampf((float)cfg_double("TOTK_COLOR_SDR_GAIN_B"), 0.80f, 1.20f);
            s->sdr_mono = cfg_bool("TOTK_COLOR_SDR_MONO");

            // Legacy migration: if old TOTK_COLOR_* keys are set and the new SDR keys are not, honour the legacy values
            if (old_name_counts("TOTK_COLOR_SDR_BRIGHTNESS", "TOTK_COLOR_BRIGHTNESS"))
                s->sdr_bright = clampf((float)cfg_double("TOTK_COLOR_BRIGHTNESS"), -30.0f, 30.0f) / 100.0f;
            if (old_name_counts("TOTK_COLOR_SDR_CONTRAST", "TOTK_COLOR_CONTRAST"))
                s->sdr_contrast = clampf((float)cfg_double("TOTK_COLOR_CONTRAST"), 50.0f, 200.0f) / 100.0f;
            if (old_name_counts("TOTK_COLOR_SDR_SATURATION", "TOTK_COLOR_SATURATION"))
                s->sdr_sat = clampf((float)cfg_double("TOTK_COLOR_SATURATION"), 0.0f, 200.0f) / 100.0f;
            if (old_name_counts("TOTK_COLOR_SDR_GAMMA", "TOTK_COLOR_GAMMA"))
                s->sdr_gamma = clampf((float)cfg_double("TOTK_COLOR_GAMMA"), 0.50f, 2.00f);

            // HDR profile
            s->hdr_exp = clampf((float)cfg_double("TOTK_COLOR_HDR_EXPOSURE"), -2.0f, 2.0f);
            s->hdr_temp = clampf((float)cfg_double("TOTK_COLOR_HDR_TEMP"), -50.0f, 50.0f) / 100.0f;
            s->hdr_tint = clampf((float)cfg_double("TOTK_COLOR_HDR_TINT"), -50.0f, 50.0f) / 100.0f;
            s->hdr_contrast = clampf((float)cfg_double("TOTK_COLOR_HDR_CONTRAST"), 50.0f, 200.0f) / 100.0f;
            s->hdr_pivot = clampf((float)cfg_double("TOTK_COLOR_HDR_PIVOT"), 0.30f, 0.70f);
            s->hdr_gamma = clampf((float)cfg_double("TOTK_COLOR_HDR_GAMMA"), 0.50f, 2.00f);
            s->hdr_sat = clampf((float)cfg_double("TOTK_COLOR_HDR_SATURATION"), 0.0f, 200.0f) / 100.0f;
            s->hdr_vib = clampf((float)cfg_double("TOTK_COLOR_HDR_VIBRANCE"), -100.0f, 100.0f) / 100.0f;
            s->hdr_chroma = clampf((float)cfg_double("TOTK_COLOR_HDR_CHROMA"), 0.0f, 200.0f) / 100.0f;
            s->hdr_hue_rad = clampf((float)cfg_double("TOTK_COLOR_HDR_HUE"), -30.0f, 30.0f) * (float)(M_PI / 180.0);
            s->hdr_gr = clampf((float)cfg_double("TOTK_COLOR_HDR_GAIN_R"), 0.80f, 1.20f);
            s->hdr_gg = clampf((float)cfg_double("TOTK_COLOR_HDR_GAIN_G"), 0.80f, 1.20f);
            s->hdr_gb = clampf((float)cfg_double("TOTK_COLOR_HDR_GAIN_B"), 0.80f, 1.20f);
            s->hdr_mono = cfg_bool("TOTK_COLOR_HDR_MONO");

            // LUT & Clarity
            const char *ln = cfg_value("TOTK_COLOR_LUT");
            if (ln && *ln && strcmp(ln, "none") != 0)
                snprintf(s->lut_name, sizeof s->lut_name, "%s", ln);
            s->lut_strength = clampf((float)cfg_double("TOTK_COLOR_LUT_STRENGTH"), 0.0f, 100.0f) / 100.0f;
            s->lut_tetra = strcmp(cfg_value("TOTK_COLOR_LUT_INTERP"), "trilinear") != 0;
            s->clarity_strength = clampf((float)cfg_double("TOTK_COLOR_CLARITY"), 0.0f, 100.0f) / 100.0f;
            s->clarity_radius = clampf((float)cfg_double("TOTK_COLOR_CLARITY_RADIUS"), 1.0f, 8.0f);
            s->clarity_thresh = clampf((float)cfg_double("TOTK_COLOR_CLARITY_THRESH"), 0.0f, 20.0f) / 100.0f;
            s->clarity_limit = clampf((float)cfg_double("TOTK_COLOR_CLARITY_LIMIT"), 1.0f, 18.0f) / 100.0f;
            s->auto_black = clampf((float)cfg_double("TOTK_COLOR_AUTO_BLACK"), 0.0f, 100.0f) / 100.0f;
            s->auto_white = clampf((float)cfg_double("TOTK_COLOR_AUTO_WHITE"), 0.0f, 100.0f) / 100.0f;
            s->auto_mid = clampf((float)cfg_double("TOTK_COLOR_AUTO_MID"), 0.0f, 100.0f) / 100.0f;
            s->auto_time = clampf((float)cfg_double("TOTK_COLOR_AUTO_TIME"), 0.1f, 5.0f);
            s->bloom_mix = clampf((float)cfg_double("TOTK_COLOR_BLOOM"), 0.0f, 100.0f) / 100.0f;
            s->bloom_thresh = clampf((float)cfg_double("TOTK_COLOR_BLOOM_THRESHOLD"), 0.0f, 100.0f) / 100.0f;
            s->bloom_width = clampf((float)cfg_double("TOTK_COLOR_BLOOM_WIDTH"), 5.0f, 60.0f);
            s->vignette = clampf((float)cfg_double("TOTK_COLOR_VIGNETTE"), 0.0f, 100.0f) / 100.0f;
            s->grain = clampf((float)cfg_double("TOTK_COLOR_GRAIN"), 0.0f, 100.0f) / 100.0f;
            s->chromatic = clampf((float)cfg_double("TOTK_COLOR_CHROMATIC"), 0.0f, 100.0f) / 100.0f;

            s->band_sat[0] = clampf((float)cfg_double("TOTK_COLOR_RED_SAT"), 0.0f, 200.0f) / 100.0f;
            s->band_hue[0] = clampf((float)cfg_double("TOTK_COLOR_RED_HUE"), -45.0f, 45.0f) * (float)(M_PI / 180.0);
            s->band_sat[1] = clampf((float)cfg_double("TOTK_COLOR_YELLOW_SAT"), 0.0f, 200.0f) / 100.0f;
            s->band_hue[1] = clampf((float)cfg_double("TOTK_COLOR_YELLOW_HUE"), -45.0f, 45.0f) * (float)(M_PI / 180.0);
            s->band_sat[2] = clampf((float)cfg_double("TOTK_COLOR_GREEN_SAT"), 0.0f, 200.0f) / 100.0f;
            s->band_hue[2] = clampf((float)cfg_double("TOTK_COLOR_GREEN_HUE"), -45.0f, 45.0f) * (float)(M_PI / 180.0);
            s->band_sat[3] = clampf((float)cfg_double("TOTK_COLOR_CYAN_SAT"), 0.0f, 200.0f) / 100.0f;
            s->band_hue[3] = clampf((float)cfg_double("TOTK_COLOR_CYAN_HUE"), -45.0f, 45.0f) * (float)(M_PI / 180.0);
            s->band_sat[4] = clampf((float)cfg_double("TOTK_COLOR_BLUE_SAT"), 0.0f, 200.0f) / 100.0f;
            s->band_hue[4] = clampf((float)cfg_double("TOTK_COLOR_BLUE_HUE"), -45.0f, 45.0f) * (float)(M_PI / 180.0);
            s->band_sat[5] = clampf((float)cfg_double("TOTK_COLOR_MAGENTA_SAT"), 0.0f, 200.0f) / 100.0f;
            s->band_hue[5] = clampf((float)cfg_double("TOTK_COLOR_MAGENTA_HUE"), -45.0f, 45.0f) * (float)(M_PI / 180.0);
            for (int k = 0; k < 6; k++) s->bands_on |= s->band_sat[k] != 1.0f || s->band_hue[k] != 0.0f;
            float split_s = clampf((float)cfg_double("TOTK_COLOR_SPLIT_SHADOWS"), 0.0f, 100.0f) / 100.0f;
            float split_h = clampf((float)cfg_double("TOTK_COLOR_SPLIT_HIGHLIGHTS"), 0.0f, 100.0f) / 100.0f;
            split_tint(clampf((float)cfg_double("TOTK_COLOR_SPLIT_SHADOW_HUE"), 0.0f, 360.0f), split_s, s->split_sh);
            split_tint(clampf((float)cfg_double("TOTK_COLOR_SPLIT_HIGHLIGHT_HUE"), 0.0f, 360.0f), split_h, s->split_hi);
            s->split_bal = exp2f(-clampf((float)cfg_double("TOTK_COLOR_SPLIT_BALANCE"), -100.0f, 100.0f) / 100.0f);
            s->split_on = split_s > 0.0f || split_h > 0.0f;
            s->fade = clampf((float)cfg_double("TOTK_COLOR_FADE"), 0.0f, 100.0f) / 100.0f;

            s->output_depth = parse_depth(cfg_value("TOTK_COLOR_OUTPUT_DEPTH"));
            s->dither = parse_dither(cfg_value("TOTK_COLOR_DITHER"));

            s->stage2_active = !s->bypass && (
                s->sdr_black != 0.0f || s->sdr_white != 1.0f || s->sdr_contrast != 1.0f ||
                s->sdr_shadows != 0.0f || s->sdr_highlights != 0.0f || s->sdr_scurve != 0.0f ||
                s->sdr_gamma != 1.0f || s->sdr_bright != 0.0f || s->sdr_sat != 1.0f ||
                s->sdr_vib != 0.0f || s->sdr_chroma != 1.0f || s->sdr_hue_rad != 0.0f || s->sdr_temp != 0.0f ||
                s->sdr_tint != 0.0f || s->sdr_gr != 1.0f || s->sdr_gg != 1.0f || s->sdr_gb != 1.0f ||
                s->sdr_mono != 0 || (s->lut_name[0] != 0 && s->lut_strength > 0.0f) ||
                s->clarity_strength > 0.0f || s->vignette > 0.0f || s->grain > 0.0f || s->chromatic > 0.0f ||
                s->auto_black > 0.0f || s->auto_white > 0.0f || s->auto_mid > 0.0f || s->bloom_mix > 0.0f ||
                s->bands_on || s->split_on || s->fade > 0.0f);

            __atomic_store_n(&P.cur, !P.cur, __ATOMIC_RELEASE);
            __atomic_store_n(&P.seen, v, __ATOMIC_RELEASE);
        }
        plat_mutex_unlock(&P.lock);
    }
    return P.snap[__atomic_load_n(&P.cur, __ATOMIC_ACQUIRE)];
}

static float u32_as_f32(uint32_t u) {
    float f;
    memcpy(&f, &u, 4);
    return f;
}

void vk_color_support(float out[16]) {
    ColorSnap s = read_snap();
    memset(out, 0, 16 * sizeof(float));
    if (vk_hdr_wanted()) {
        uint32_t flags = (1u << 16) | (s.bypass ? 1u : 0u);
        out[0] = exp2f(s.hdr_exp);
        out[1] = s.hdr_temp;
        out[2] = s.hdr_tint;
        out[3] = u32_as_f32(flags);
        out[4] = s.hdr_contrast;
        out[5] = s.hdr_pivot;
        out[6] = s.hdr_sat;
        out[7] = s.hdr_vib;
        out[8] = s.hdr_hue_rad;
        out[9] = s.hdr_gr;
        out[10] = s.hdr_gg;
        out[11] = s.hdr_gb;
        out[12] = 0.0f;
        out[13] = s.hdr_chroma;   // cg[3].y: OkLab chroma scale (hdr_tonemap.frag oklab_chroma)
        out[14] = s.hdr_gamma;
        out[15] = s.hdr_mono ? 1.0f : 0.0f;
    } else {
        uint32_t flags = (1u << 16) | (s.bypass ? 1u : 0u) | (s.game_grade ? 2u : 0u) | ((uint32_t)(s.curve & 3) << 2);
        out[0] = exp2f(s.sdr_exp);
        out[1] = s.sdr_stemp;
        out[2] = s.sdr_stint;
        out[3] = u32_as_f32(flags);
    }
}

// ---- Stage 1: SDR tonemap fragment shader swap (same 4-constant / 5-resource signature as vk_hdr.c)

enum { SPV_OP_NAME = 5, SPV_OP_TYPE_FLOAT = 22, SPV_OP_CONSTANT = 43, SPV_OP_DECORATE = 71, SPV_DEC_BINDING = 33, SPV_DEC_SET = 34 };
static const char *const tm_names[5] = {"support_buffer", "fp_t_tcb_8", "fp_t_tcb_A", "fp_c1", "fp_c3"};
static volatile int32_t g_tm_swaps;

static int spv_name_is(const uint32_t *a, uint32_t len, const char *s) {
    size_t n = strlen(s);
    return (len - 2) * 4 >= n + 1 && !memcmp(a + 1, s, n + 1);
}

int vk_color_tonemap_matched(void) { return plat_cas32(&g_tm_swaps, 0, 0) > 0 || vk_hdr_wanted(); }

void vk_color_shader_swap(uint32_t **spirv, uint64_t *words) {
    if (vk_hdr_wanted() || !*spirv || *words < 5) return;
    const uint32_t *w = *spirv;
    uint64_t n = *words;
    static const float want[4] = {0.298900008f, -1.44269502f, 0.666666687f, 10000.0f};
    uint32_t float_type = 0, found = 0, ids[5] = {0}, bind[5], set[5];
    int has_bind[5] = {0};
    for (uint64_t i = 5; i < n;) {
        uint32_t op = w[i] & 0xffff, len = w[i] >> 16;
        if (!len || i + len > n) return;
        const uint32_t *a = w + i + 1;
        if (op == SPV_OP_TYPE_FLOAT && len == 3 && a[1] == 32) float_type = a[0];
        else if (op == SPV_OP_CONSTANT && len == 4 && a[0] == float_type && float_type) {
            float f;
            memcpy(&f, &a[2], 4);
            for (int k = 0; k < 4; k++) if (f == want[k]) found |= 1u << k;
        } else if (op == SPV_OP_NAME && len >= 3) {
            for (int k = 0; k < 5; k++) if (spv_name_is(a, len, tm_names[k])) ids[k] = a[0];
        }
        i += len;
    }
    if (found != 15) return;
    for (int k = 0; k < 5; k++) if (!ids[k]) return;
    for (uint64_t i = 5; i < n;) {
        uint32_t op = w[i] & 0xffff, len = w[i] >> 16;
        const uint32_t *a = w + i + 1;
        if (op == SPV_OP_DECORATE && len == 4)
            for (int k = 0; k < 5; k++)
                if (a[0] == ids[k]) {
                    if (a[1] == SPV_DEC_BINDING) bind[k] = a[2], has_bind[k] |= 1;
                    else if (a[1] == SPV_DEC_SET) set[k] = a[2], has_bind[k] |= 2;
                }
        i += len;
    }
    for (int k = 0; k < 5; k++) if (has_bind[k] != 3) return;
    uint64_t m = sizeof sdr_tonemap_spv / 4;
    uint32_t *out = malloc(sizeof sdr_tonemap_spv);
    if (!out) return;
    memcpy(out, sdr_tonemap_spv, sizeof sdr_tonemap_spv);
    uint32_t bound = out[3], *ours = calloc(bound ? bound : 1, sizeof *ours);
    if (!ours) { free(out); return; }
    for (uint64_t i = 5; i < m;) {
        uint32_t op = out[i] & 0xffff, len = out[i] >> 16;
        uint32_t *a = out + i + 1;
        if (op == SPV_OP_DECORATE && len == 4 && a[1] == SPV_DEC_BINDING && a[2] < 5) {
            if (a[0] < bound) ours[a[0]] = a[2] + 1;
            a[2] = bind[a[2]];
        }
        i += len;
    }
    for (uint64_t i = 5; i < m;) {
        uint32_t op = out[i] & 0xffff, len = out[i] >> 16;
        uint32_t *a = out + i + 1;
        if (op == SPV_OP_DECORATE && len == 4 && a[1] == SPV_DEC_SET && a[0] < bound && ours[a[0]])
            a[2] = set[ours[a[0]] - 1];
        i += len;
    }
    free(ours);
    free(*spirv);
    *spirv = out;
    *words = m;
    rt_log("vk_color: SDR tonemap shader runs as shaders/sdr_tonemap.frag (#%d)", plat_inc32(&g_tm_swaps));
}

// ---- Stage 2 + 16F alias A/C + 3D LUT + 10-bit SDR encoder state

typedef struct {
    int32_t size_flags[4];
    float tone0[4];
    float tone1[4];
    float col0[4];
    float col1[4];
    float gain_cl[4];
    float lut_dom[4];
    float lut_inv[4];
    float film[4];   // vignette, grain, chromatic aberration (each 0..1), the grain's frame number
    float autoc[4];  // auto black, white, midtones (each 0..1), how far the measured state moves this frame
    float bloom[4];  // bloom mix, threshold, blur sigma in bloom pixels, job (0 grade, 1 source, 2/3 blur H/V)
    float extra[4];  // clarity limit, bloom image width and height, fade
    float split_sh[4];   // shadow tint, balance exponent
    float split_hi[4];   // highlight tint, unused
    float band_sat[4], band_hue[4], band_rest[4];   // red to cyan; then blue and magenta as chroma, chroma, hue, hue
} GradeUBO;
_Static_assert(sizeof(GradeUBO) <= UBO_STRIDE, "a GradeUBO copy outgrew its ring slot");

typedef struct {
    VkImage a_img, c_img;
    VmaAllocation a_alloc, c_alloc;
    VkImageView a_view, c_view;
    // Bloom images at a quarter of the size, made the first time the bloom runs at this size: the bloom's source and
    // the two passes of its blur ping-pong between them, the grade reads b[0]
    VkImage b_img[2];
    VmaAllocation b_alloc[2];
    VkImageView b_view[2];
    uint32_t bw, bh;
    struct { VkImageViewType vt; uint32_t swz; VkImageView view; } a_swz[32];
    int a_swz_n;
    uint32_t w, h;
    uint64_t last_use;
} AliasSlot;

static struct {
    PlatMutex lock;
    int tried, ok;
    PFN_vkCmdPushDescriptorSetKHR push;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    VkPipeline grade_pipe, auto_pipe, blur_pipe;
    VkSampler lin_samp;

    // The automatic colour correction's state (scene_auto.comp): four vec4, zeroed at the start, kept on the GPU
    VkBuffer auto_buf;
    VmaAllocation auto_alloc;
    uint64_t auto_last_ns;

    // 16F alias A (replaces tonemap target) and scratch C (read input of Stage 2), cached by resolution so
    // mixed-size tonemap passes in one submission (e.g. DLSS world + 1080p inventory) do not reallocate or
    // destroy images still referenced by the command buffer being recorded.
    AliasSlot alias[ALIAS_CACHE];
    int alias_cur;
    uint64_t alias_tick;
    VkImage a_img, c_img;
    VkImageView a_view, c_view;
    uint32_t aw, ah;
    const VkTexImage *tm_src;
    int alias_write, alias_read;

    // Persistent host-visible GradeUBO ring: one slot per dispatch (up to five a frame), UBO_SLOTS deep
    VkBuffer ubo_buf;
    VmaAllocation ubo_alloc;
    uint8_t *ubo_ptr;
    uint32_t ubo_slot;

    // 3D LUT (1x1x1 dummy identity + optional loaded .cube 33^3/65^3)
    VkImage dummy_lut_img, lut_img;
    VmaAllocation dummy_lut_alloc, lut_alloc;
    VkImageView dummy_lut_view, lut_view;
    int lut_size;
    float lut_dmin[3], lut_dmax[3];
    char lut_loaded[128], lut_err[128];
    volatile int32_t lut_reload_gen;
    int32_t lut_seen_gen;

    // 10-bit SDR encoder (present path)
    int s10_tried, s10_ok;
    VkDescriptorSetLayout s10_dsl;
    VkPipelineLayout s10_layout;
    VkPipeline s10_pipe;
    VkSampler s10_samp;
    VkImage s10_img;
    VmaAllocation s10_alloc;
    VkImageView s10_view;
    uint32_t s10_w, s10_h;
    VkImageView s10_src_view[SLOTS];
    uint32_t s10_frame;
} G = {.lock = PLAT_MUTEX_INIT, .alias_cur = -1};

static volatile int32_t g_sdr10_active;

int vk_color_alias_ready(void) { return G.ok && G.a_img != VK_NULL_HANDLE; }

static void img_barrier(VkCommandBuffer cb, VkImage img, VkImageLayout old_l, VkImageLayout new_l,
                        VkPipelineStageFlags2 ss, VkAccessFlags2 sa, VkPipelineStageFlags2 ds, VkAccessFlags2 da) {
    VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                               .srcStageMask = ss, .srcAccessMask = sa,
                               .dstStageMask = ds, .dstAccessMask = da,
                               .oldLayout = old_l, .newLayout = new_l,
                               .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .image = img,
                               .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1,
                          .pImageMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &d);
}

// IEEE-754 float32 -> float16 (round-to-nearest-even) for RGBA16F 3D LUT upload
static uint16_t f32_to_f16(float v) {
    uint32_t x;
    memcpy(&x, &v, 4);
    uint32_t sign = (x >> 16) & 0x8000u;
    int exp = (int)((x >> 23) & 0xffu) - 127 + 15;
    uint32_t mant = x & 0x7fffffu;
    if (exp <= 0) return (uint16_t)sign;
    if (exp >= 31) return (uint16_t)(sign | 0x7bffu);
    return (uint16_t)(sign | ((uint32_t)exp << 10) | ((mant + 0x1000u) >> 13));
}

static int upload_3d_lut(VkCtx *c, int N, const float *rgb, VkImage *out_img, VmaAllocation *out_alloc, VkImageView *out_view) {
    size_t count = (size_t)N * (size_t)N * (size_t)N;
    size_t bytes = count * 4 * sizeof(uint16_t);
    VkBuffer stag = VK_NULL_HANDLE;
    VmaAllocation stag_alloc = NULL;
    VkBufferCreateInfo bci = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = bytes,
                              .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT};
    VmaAllocationCreateInfo sai = {.usage = VMA_MEMORY_USAGE_AUTO,
                                   .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT};
    VmaAllocationInfo sinfo = {0};
    if (vmaCreateBuffer(c->vma, &bci, &sai, &stag, &stag_alloc, &sinfo) != VK_SUCCESS) return 0;
    uint16_t *dst = (uint16_t *)sinfo.pMappedData;
    for (size_t i = 0; i < count; i++) {
        dst[i * 4 + 0] = f32_to_f16(rgb[i * 3 + 0]);
        dst[i * 4 + 1] = f32_to_f16(rgb[i * 3 + 1]);
        dst[i * 4 + 2] = f32_to_f16(rgb[i * 3 + 2]);
        dst[i * 4 + 3] = 0x3c00u; // 1.0
    }
    vmaFlushAllocation(c->vma, stag_alloc, 0, bytes);

    VkImageCreateInfo ici = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_3D,
                             .format = VK_FORMAT_R16G16B16A16_SFLOAT, .extent = {(uint32_t)N, (uint32_t)N, (uint32_t)N},
                             .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
                             .tiling = VK_IMAGE_TILING_OPTIMAL,
                             .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT};
    VmaAllocationCreateInfo iai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    VkImage img = VK_NULL_HANDLE;
    VmaAllocation alloc = NULL;
    if (vmaCreateImage(c->vma, &ici, &iai, &img, &alloc, NULL) != VK_SUCCESS) {
        vmaDestroyBuffer(c->vma, stag, stag_alloc);
        return 0;
    }
    VkImageViewCreateInfo vci = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img,
                                 .viewType = VK_IMAGE_VIEW_TYPE_3D, .format = VK_FORMAT_R16G16B16A16_SFLOAT,
                                 .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkImageView view = VK_NULL_HANDLE;
    if (vkCreateImageView(c->device, &vci, NULL, &view) != VK_SUCCESS) {
        vmaDestroyImage(c->vma, img, alloc);
        vmaDestroyBuffer(c->vma, stag, stag_alloc);
        return 0;
    }

    // One-shot upload command buffer on gfx_queue (safe under vk_queue_lock)
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cb = VK_NULL_HANDLE;
    VkCommandPoolCreateInfo pci = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                   .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT, .queueFamilyIndex = c->gfx_family};
    int ok = 0;
    if (vkCreateCommandPool(c->device, &pci, NULL, &pool) == VK_SUCCESS) {
        VkCommandBufferAllocateInfo cai = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                                           .commandPool = pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
        if (vkAllocateCommandBuffers(c->device, &cai, &cb) == VK_SUCCESS) {
            VkCommandBufferBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                           .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
            vkBeginCommandBuffer(cb, &bi);
            img_barrier(cb, img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
            VkBufferImageCopy rgn = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                                     .imageExtent = {(uint32_t)N, (uint32_t)N, (uint32_t)N}};
            vkCmdCopyBufferToImage(cb, stag, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &rgn);
            img_barrier(cb, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            vkEndCommandBuffer(cb);
            VkSubmitInfo si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb};
            vk_queue_lock();
            if (vkQueueSubmit(c->gfx_queue, 1, &si, VK_NULL_HANDLE) == VK_SUCCESS) {
                vkQueueWaitIdle(c->gfx_queue);
                ok = 1;
            }
            vk_queue_unlock();
        }
        vkDestroyCommandPool(c->device, pool, NULL);
    }
    vmaDestroyBuffer(c->vma, stag, stag_alloc);
    if (!ok) {
        vkDestroyImageView(c->device, view, NULL);
        vmaDestroyImage(c->vma, img, alloc);
        return 0;
    }
    *out_img = img, *out_alloc = alloc, *out_view = view;
    return 1;
}

static void destroy_alias_slot(VkCtx *c, AliasSlot *s) {
    if (s->a_img) vk_hdr_image_gone(s->a_img);
    for (int i = 0; i < s->a_swz_n; i++)
        if (s->a_swz[i].view) vkDestroyImageView(c->device, s->a_swz[i].view, NULL);
    if (s->a_view) vkDestroyImageView(c->device, s->a_view, NULL);
    if (s->c_view) vkDestroyImageView(c->device, s->c_view, NULL);
    if (s->a_img) vmaDestroyImage(c->vma, s->a_img, s->a_alloc);
    if (s->c_img) vmaDestroyImage(c->vma, s->c_img, s->c_alloc);
    for (int i = 0; i < 2; i++) {
        if (s->b_view[i]) vkDestroyImageView(c->device, s->b_view[i], NULL);
        if (s->b_img[i]) vmaDestroyImage(c->vma, s->b_img[i], s->b_alloc[i]);
    }
    memset(s, 0, sizeof *s);
}

// Defer destruction past the submission being recorded and any present reading it (vk_memory.c vk_defer_image).
static void defer_alias_slot(AliasSlot *s) {
    if (s->a_img) vk_hdr_image_gone(s->a_img);
    for (int i = 0; i < s->a_swz_n; i++)
        if (s->a_swz[i].view) vk_defer_view(s->a_swz[i].view);
    vk_defer_view(s->a_view);
    vk_defer_view(s->c_view);
    vk_defer_image(s->a_img, s->a_alloc);
    vk_defer_image(s->c_img, s->c_alloc);
    for (int i = 0; i < 2; i++) {
        if (s->b_view[i]) vk_defer_view(s->b_view[i]);
        if (s->b_img[i]) vk_defer_image(s->b_img[i], s->b_alloc[i]);
    }
    memset(s, 0, sizeof *s);
}

static void sync_alias_cur(void) {
    if (G.alias_cur >= 0 && G.alias_cur < ALIAS_CACHE && G.alias[G.alias_cur].a_img) {
        const AliasSlot *s = &G.alias[G.alias_cur];
        G.a_img = s->a_img;
        G.c_img = s->c_img;
        G.a_view = s->a_view;
        G.c_view = s->c_view;
        G.aw = s->w;
        G.ah = s->h;
    } else {
        G.a_img = G.c_img = VK_NULL_HANDLE;
        G.a_view = G.c_view = VK_NULL_HANDLE;
        G.aw = G.ah = 0;
    }
}

static void free_alias(VkCtx *c) {
    for (int i = 0; i < ALIAS_CACHE; i++) destroy_alias_slot(c, &G.alias[i]);
    G.alias_cur = -1;
    sync_alias_cur();
}

static int make_pipe(VkCtx *c, const uint32_t *code, size_t size, VkPipeline *out) {
    VkShaderModuleCreateInfo mi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = size, .pCode = code};
    VkShaderModule m = VK_NULL_HANDLE;
    if (vkCreateShaderModule(c->device, &mi, NULL, &m) != VK_SUCCESS) {
        rt_log("vk_color: Stage 2 shader module failed");
        return 0;
    }
    VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                      .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"},
                                      .layout = G.layout};
    VkResult r = vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &ci, NULL, out);
    vkDestroyShaderModule(c->device, m, NULL);
    if (r != VK_SUCCESS) {
        rt_log("vk_color: Stage 2 compute pipeline failed (%d)", (int)r);
        return 0;
    }
    return 1;
}

static int init_grade(VkCtx *c) {
    G.tried = 1;
    G.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    // One layout for the grade, the auto colour measurement and the bloom blur: 0 source, 1 target, 2 3D LUT,
    // 3 parameters, 4 auto colour state, 5 bloom image
    VkDescriptorSetLayoutBinding b[6] = {
        {.binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 2, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 3, .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 4, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 5, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
    };
    VkDescriptorSetLayoutCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                           .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                           .bindingCount = 6, .pBindings = b};
    VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                     .setLayoutCount = 1, .pSetLayouts = &G.dsl};
    VkSamplerCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
                              .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR,
                              .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
                              .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = 0};
    if (!G.push || vkCreateDescriptorSetLayout(c->device, &dci, NULL, &G.dsl) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &li, NULL, &G.layout) != VK_SUCCESS ||
        vkCreateSampler(c->device, &si, NULL, &G.lin_samp) != VK_SUCCESS) {
        rt_log("vk_color: Stage 2 grade pipeline init failed");
        return 0;
    }
    if (!make_pipe(c, scene_grade_spv, sizeof scene_grade_spv, &G.grade_pipe) ||
        !make_pipe(c, scene_auto_spv, sizeof scene_auto_spv, &G.auto_pipe) ||
        !make_pipe(c, scene_bloom_blur_spv, sizeof scene_bloom_blur_spv, &G.blur_pipe))
        return 0;
    // The auto colour state, zeroed: valid = 0 until the first measurement
    VkBufferCreateInfo abci = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 64,
                               .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT};
    VmaAllocationCreateInfo aai = {.usage = VMA_MEMORY_USAGE_AUTO,
                                   .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT};
    VmaAllocationInfo ainfo = {0};
    if (vmaCreateBuffer(c->vma, &abci, &aai, &G.auto_buf, &G.auto_alloc, &ainfo) != VK_SUCCESS) return 0;
    memset(ainfo.pMappedData, 0, 64);
    vmaFlushAllocation(c->vma, G.auto_alloc, 0, 64);
    // Persistent UBO ring (UBO_SLOTS * UBO_STRIDE bytes, minUniformBufferOffsetAlignment-safe)
    VkBufferCreateInfo bci = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = UBO_SLOTS * UBO_STRIDE,
                              .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT};
    VmaAllocationCreateInfo bai = {.usage = VMA_MEMORY_USAGE_AUTO,
                                   .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT};
    VmaAllocationInfo binfo = {0};
    if (vmaCreateBuffer(c->vma, &bci, &bai, &G.ubo_buf, &G.ubo_alloc, &binfo) != VK_SUCCESS) return 0;
    G.ubo_ptr = (uint8_t *)binfo.pMappedData;

    // 2x2x2 identity dummy 3D LUT so descriptor binding 2 is always valid
    float id_lut[8 * 3];
    for (int b_i = 0; b_i < 2; b_i++)
        for (int g_i = 0; g_i < 2; g_i++)
            for (int r_i = 0; r_i < 2; r_i++) {
                int idx = (b_i * 4 + g_i * 2 + r_i) * 3;
                id_lut[idx + 0] = (float)r_i;
                id_lut[idx + 1] = (float)g_i;
                id_lut[idx + 2] = (float)b_i;
            }
    if (!upload_3d_lut(c, 2, id_lut, &G.dummy_lut_img, &G.dummy_lut_alloc, &G.dummy_lut_view)) return 0;
    G.lut_dmin[0] = G.lut_dmin[1] = G.lut_dmin[2] = 0.0f;
    G.lut_dmax[0] = G.lut_dmax[1] = G.lut_dmax[2] = 1.0f;
    return G.ok = 1;
}

static int ensure_alias(VkCtx *c, uint32_t w, uint32_t h) {
    for (int i = 0; i < ALIAS_CACHE; i++) {
        if (G.alias[i].a_img && G.alias[i].w == w && G.alias[i].h == h) {
            G.alias[i].last_use = ++G.alias_tick;
            G.alias_cur = i;
            sync_alias_cur();
            return 1;
        }
    }
    int pick = -1;
    for (int i = 0; i < ALIAS_CACHE; i++) {
        if (!G.alias[i].a_img) { pick = i; break; }
        if (pick < 0 || G.alias[i].last_use < G.alias[pick].last_use) pick = i;
    }
    AliasSlot ns = {0};
    VkImageCreateInfo ai = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                            .format = VK_FORMAT_R16G16B16A16_SFLOAT, .extent = {w, h, 1}, .mipLevels = 1, .arrayLayers = 1,
                            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                     VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                     VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                     (c->feedback == VK_FEEDBACK_LAYOUT ? VK_IMAGE_USAGE_ATTACHMENT_FEEDBACK_LOOP_BIT_EXT : 0)};
    VkImageCreateInfo ci = ai;
    ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VmaAllocationCreateInfo vai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(c->vma, &ai, &vai, &ns.a_img, &ns.a_alloc, NULL) != VK_SUCCESS ||
        vmaCreateImage(c->vma, &ci, &vai, &ns.c_img, &ns.c_alloc, NULL) != VK_SUCCESS) {
        destroy_alias_slot(c, &ns);
        return 0;
    }
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = ns.a_img,
                                .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R16G16B16A16_SFLOAT,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (vkCreateImageView(c->device, &vi, NULL, &ns.a_view) != VK_SUCCESS) { destroy_alias_slot(c, &ns); return 0; }
    vi.image = ns.c_img;
    if (vkCreateImageView(c->device, &vi, NULL, &ns.c_view) != VK_SUCCESS) { destroy_alias_slot(c, &ns); return 0; }

    // Transition A and C once to GENERAL so attachments & barriers always start in a defined layout
    VkCommandBuffer cb = vk_upload_begin();
    img_barrier(cb, ns.a_img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0);
    img_barrier(cb, ns.c_img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0);
    vk_upload_end();

    if (G.alias[pick].a_img) defer_alias_slot(&G.alias[pick]);
    ns.w = w;
    ns.h = h;
    ns.last_use = ++G.alias_tick;
    G.alias[pick] = ns;
    G.alias_cur = pick;
    sync_alias_cur();
    rt_log("vk_color: allocated 16F scene alias A + scratch C (%ux%u, RGBA16F, slot %d)", w, h, pick);
    return 1;
}

// ---- .cube 3D LUT file loader (color-luts/<name>)

static void maybe_load_lut(VkCtx *c, const ColorSnap *s) {
    int32_t rg = plat_cas32(&G.lut_reload_gen, 0, 0);
    if (!strcmp(s->lut_name, G.lut_loaded) && rg == G.lut_seen_gen) return;
    G.lut_seen_gen = rg;
    snprintf(G.lut_loaded, sizeof G.lut_loaded, "%s", s->lut_name);
    G.lut_err[0] = 0;

    if (G.lut_view || G.lut_img) {
        vk_defer_view(G.lut_view);
        vk_defer_image(G.lut_img, G.lut_alloc);
        G.lut_view = VK_NULL_HANDLE;
        G.lut_img = VK_NULL_HANDLE;
        G.lut_alloc = NULL;
        G.lut_size = 0;
    }
    if (!s->lut_name[0]) return;

    char path[512];
    snprintf(path, sizeof path, "color-luts/%s", s->lut_name);
    FILE *f = fopen(path, "r");
    if (!f) {
        snprintf(G.lut_err, sizeof G.lut_err, "cannot open %s", path);
        rt_log("vk_color: LUT load failed: %s", G.lut_err);
        return;
    }
    int N = 0;
    float dmin[3] = {0, 0, 0}, dmax[3] = {1, 1, 1};
    float *data = NULL;
    size_t cap = 0, got = 0;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        char *p = line;
        while (*p && isspace((unsigned char)*p)) p++;
        if (!*p || *p == '#') continue;
        if (!strncmp(p, "LUT_3D_SIZE", 11)) {
            N = atoi(p + 11);
            if (N < 2 || N > 65) { snprintf(G.lut_err, sizeof G.lut_err, "unsupported LUT_3D_SIZE %d (2..65)", N); break; }
            cap = (size_t)N * (size_t)N * (size_t)N;
            free(data);
            data = malloc(cap * 3 * sizeof(float));
            if (!data) { snprintf(G.lut_err, sizeof G.lut_err, "out of memory"); break; }
            got = 0;
        } else if (!strncmp(p, "DOMAIN_MIN", 10)) {
            sscanf(p + 10, "%f %f %f", &dmin[0], &dmin[1], &dmin[2]);
        } else if (!strncmp(p, "DOMAIN_MAX", 10)) {
            sscanf(p + 10, "%f %f %f", &dmax[0], &dmax[1], &dmax[2]);
        } else if (isalpha((unsigned char)*p)) {
            continue; // TITLE, LUT_1D_SIZE, etc.
        } else if (data && got < cap) {
            float r, g, b;
            if (sscanf(p, "%f %f %f", &r, &g, &b) == 3) {
                data[got * 3 + 0] = r;
                data[got * 3 + 1] = g;
                data[got * 3 + 2] = b;
                got++;
            }
        }
    }
    fclose(f);
    if (!G.lut_err[0] && (!data || got != cap))
        snprintf(G.lut_err, sizeof G.lut_err, "expected %zu entries, got %zu", cap, got);
    if (!G.lut_err[0]) {
        if (upload_3d_lut(c, N, data, &G.lut_img, &G.lut_alloc, &G.lut_view)) {
            G.lut_size = N;
            memcpy(G.lut_dmin, dmin, sizeof dmin);
            memcpy(G.lut_dmax, dmax, sizeof dmax);
            rt_log("vk_color: loaded 3D LUT %s (%d^3, domain [%.2f..%.2f])", path, N, dmin[0], dmax[0]);
        } else {
            snprintf(G.lut_err, sizeof G.lut_err, "GPU upload failed");
        }
    }
    free(data);
    if (G.lut_err[0]) rt_log("vk_color: LUT %s error: %s", path, G.lut_err);
}

void vk_color_lut_reload(void) { plat_inc32(&G.lut_reload_gen); }

int vk_color_lut_info(int *size, float dmin[3], float dmax[3], char *err, size_t err_cap) {
    if (size) *size = G.lut_size;
    if (dmin) memcpy(dmin, G.lut_dmin, sizeof G.lut_dmin);
    if (dmax) memcpy(dmax, G.lut_dmax, sizeof G.lut_dmax);
    if (err && err_cap) snprintf(err, err_cap, "%s", G.lut_err);
    return G.lut_size > 0;
}

// ---- Alias public API

int vk_color_alias_active(void) {
    return __atomic_load_n(&G.alias_read, __ATOMIC_ACQUIRE) ||
           __atomic_load_n(&G.alias_write, __ATOMIC_ACQUIRE);
}

void vk_color_alias_begin_frame(void) {
    plat_mutex_lock(&G.lock);
    __atomic_store_n(&G.alias_read, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&G.alias_write, 0, __ATOMIC_RELEASE);
    plat_mutex_unlock(&G.lock);
}

int vk_color_alias_arm(const VkTexImage *tm_src) {
    if (vk_hdr_wanted() || !tm_src || tm_src->format != VK_FORMAT_B10G11R11_UFLOAT_PACK32 ||
        tm_src->width < 640 || tm_src->height < 360 || tm_src->samples != 1) return 0;
    ColorSnap snap = read_snap();
    if (snap.bypass && !vk_smaa_wanted() && !vk_color_sdr10_active()) return 0;
    VkCtx *c = vk_ctx();
    if (!c) return 0;
    plat_mutex_lock(&G.lock);
    if (!G.tried) init_grade(c);
    int ok = G.ok && ensure_alias(c, tm_src->width, tm_src->height);
    if (ok) {
        G.tm_src = tm_src;
        // Write alias turns on immediately so the tonemap draw renders into A, while read alias stays 0
        // until the tonemap pass ends because TotK's tonemap reads and writes the same NVN target in place.
        __atomic_store_n(&G.alias_read, 0, __ATOMIC_RELEASE);
        __atomic_store_n(&G.alias_write, 1, __ATOMIC_RELEASE);
    }
    plat_mutex_unlock(&G.lock);
    return ok;
}

void vk_color_alias_rt(VkExecTarget *t) {
    if (!t || !t->img || !__atomic_load_n(&G.alias_write, __ATOMIC_ACQUIRE)) return;
    if (t->img == G.tm_src && G.a_img && t->width == G.aw && t->height == G.ah && t->level == 0) {
        t->image = G.a_img;
        t->format = VK_FORMAT_R16G16B16A16_SFLOAT;
        t->nvn_format = NVN_FMT_RGBA16F;
    }
}

VkImageView vk_color_alias_view(VkImage img) {
    if (!img) return VK_NULL_HANDLE;
    if (img == G.a_img) return G.a_view;
    for (int i = 0; i < ALIAS_CACHE; i++)
        if (G.alias[i].a_img == img) return G.alias[i].a_view;
    return VK_NULL_HANDLE;
}

int vk_color_is_alias(VkImage img) {
    if (!img) return 0;
    if (img == G.a_img) return 1;
    for (int i = 0; i < ALIAS_CACHE; i++)
        if (G.alias[i].a_img == img) return 1;
    return 0;
}

int vk_color_alias_reading(void) { return __atomic_load_n(&G.alias_read, __ATOMIC_ACQUIRE); }

int vk_color_alias_sample(const VkTexImage *tex, VkImageView *out_view, VkImage *out_img, VkFormat *out_fmt) {
    if (!tex || !__atomic_load_n(&G.alias_read, __ATOMIC_ACQUIRE)) return 0;
    if (tex == G.tm_src && G.a_view) {
        if (out_view) *out_view = G.a_view;
        if (out_img) *out_img = G.a_img;
        if (out_fmt) *out_fmt = VK_FORMAT_R16G16B16A16_SFLOAT;
        return 1;
    }
    return 0;
}

static VkComponentSwizzle alias_swz_vk(uint8_t s) {
    switch (s) {
    case 0: return VK_COMPONENT_SWIZZLE_ZERO;
    case 1: return VK_COMPONENT_SWIZZLE_ONE;
    case 2: return VK_COMPONENT_SWIZZLE_R;
    case 3: return VK_COMPONENT_SWIZZLE_G;
    case 4: return VK_COMPONENT_SWIZZLE_B;
    case 5: return VK_COMPONENT_SWIZZLE_A;
    default: return VK_COMPONENT_SWIZZLE_IDENTITY;
    }
}

VkImageView vk_color_alias_sample_view(VkImageViewType vt, const uint8_t sw[4]) {
    plat_mutex_lock(&G.lock);
    if (!G.a_img || !G.a_view) {
        plat_mutex_unlock(&G.lock);
        return VK_NULL_HANDLE;
    }
    if (vt != VK_IMAGE_VIEW_TYPE_2D && vt != VK_IMAGE_VIEW_TYPE_2D_ARRAY) vt = VK_IMAGE_VIEW_TYPE_2D;
    if (vt == VK_IMAGE_VIEW_TYPE_2D && sw[0] == 2 && sw[1] == 3 && sw[2] == 4 && sw[3] == 5) {
        VkImageView out = G.a_view;
        plat_mutex_unlock(&G.lock);
        return out;
    }
    uint32_t key = (uint32_t)sw[0] | ((uint32_t)sw[1] << 8) | ((uint32_t)sw[2] << 16) | ((uint32_t)sw[3] << 24);
    AliasSlot *s = (G.alias_cur >= 0 && G.alias_cur < ALIAS_CACHE) ? &G.alias[G.alias_cur] : NULL;
    if (!s || !s->a_img) { plat_mutex_unlock(&G.lock); return VK_NULL_HANDLE; }
    for (int i = 0; i < s->a_swz_n; i++) {
        if (s->a_swz[i].vt == vt && s->a_swz[i].swz == key) {
            VkImageView hit = s->a_swz[i].view;
            plat_mutex_unlock(&G.lock);
            return hit;
        }
    }
    VkImageView out = s->a_view;
    if (s->a_swz_n < (int)(sizeof s->a_swz / sizeof *s->a_swz)) {
        VkCtx *c = vk_ctx();
        VkImageViewCreateInfo vi = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image = s->a_img,
            .viewType = vt,
            .format = VK_FORMAT_R16G16B16A16_SFLOAT,
            .components = {alias_swz_vk(sw[0]), alias_swz_vk(sw[1]), alias_swz_vk(sw[2]), alias_swz_vk(sw[3])},
            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
        };
        VkImageView nv = VK_NULL_HANDLE;
        if (c && vkCreateImageView(c->device, &vi, NULL, &nv) == VK_SUCCESS) {
            s->a_swz[s->a_swz_n].vt = vt;
            s->a_swz[s->a_swz_n].swz = key;
            s->a_swz[s->a_swz_n].view = nv;
            s->a_swz_n++;
            out = nv;
        }
    }
    plat_mutex_unlock(&G.lock);
    return out;
}

int vk_color_alias_write_target(const VkTexImage *tex, VkImage *out_img, VkFormat *out_fmt) {
    if (!tex || !__atomic_load_n(&G.alias_write, __ATOMIC_ACQUIRE)) return 0;
    if (tex == G.tm_src && G.a_img) {
        if (out_img) *out_img = G.a_img;
        if (out_fmt) *out_fmt = VK_FORMAT_R16G16B16A16_SFLOAT;
        return 1;
    }
    return 0;
}

void vk_color_alias_get_active(const VkTexImage **src_tex, VkImageView *view, VkImage *img) {
    if (__atomic_load_n(&G.alias_read, __ATOMIC_ACQUIRE) && G.tm_src && G.a_view) {
        if (src_tex) *src_tex = G.tm_src;
        if (view) *view = G.a_view;
        if (img) *img = G.a_img;
    } else {
        if (src_tex) *src_tex = NULL;
        if (view) *view = VK_NULL_HANDLE;
        if (img) *img = VK_NULL_HANDLE;
    }
}

void vk_color_image_gone(const VkTexImage *tex) {
    if (!tex) return;
    if (G.tm_src == tex) {
        plat_mutex_lock(&G.lock);
        if (G.tm_src == tex) {
            G.tm_src = NULL;
            __atomic_store_n(&G.alias_read, 0, __ATOMIC_RELEASE);
            __atomic_store_n(&G.alias_write, 0, __ATOMIC_RELEASE);
        }
        plat_mutex_unlock(&G.lock);
    }
}

void vk_color_image_gone_vk(VkImage img) {
    if (!img || !G.tm_src) return;
    if (G.tm_src->image == img) vk_color_image_gone(G.tm_src);
}

// ---- Stage 2 Pre-HUD Compute Grade Execution (A -> C -> A)

// The current size's two bloom images, a quarter of the picture each way, made on first use and kept with the size's
// alias slot (destroyed with it).
static int ensure_bloom(VkCtx *c) {
    if (G.alias_cur < 0) return 0;
    AliasSlot *sl = &G.alias[G.alias_cur];
    if (sl->b_img[0]) return 1;
    uint32_t bw = (sl->w + 3) / 4, bh = (sl->h + 3) / 4;
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                            .format = VK_FORMAT_R16G16B16A16_SFLOAT, .extent = {bw, bh, 1}, .mipLevels = 1,
                            .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT};
    VmaAllocationCreateInfo vai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    VkCommandBuffer cb = VK_NULL_HANDLE;
    for (int i = 0; i < 2; i++) {
        if (vmaCreateImage(c->vma, &ii, &vai, &sl->b_img[i], &sl->b_alloc[i], NULL) != VK_SUCCESS) goto fail;
        VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = sl->b_img[i],
                                    .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R16G16B16A16_SFLOAT,
                                    .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        if (vkCreateImageView(c->device, &vi, NULL, &sl->b_view[i]) != VK_SUCCESS) goto fail;
    }
    cb = vk_upload_begin();
    for (int i = 0; i < 2; i++)
        img_barrier(cb, sl->b_img[i], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                    VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0);
    vk_upload_end();
    sl->bw = bw, sl->bh = bh;
    rt_log("vk_color: allocated bloom images (%ux%u, RGBA16F, slot %d)", bw, bh, G.alias_cur);
    return 1;
fail:
    for (int i = 0; i < 2; i++) {
        if (sl->b_view[i]) vkDestroyImageView(c->device, sl->b_view[i], NULL);
        if (sl->b_img[i]) vmaDestroyImage(c->vma, sl->b_img[i], sl->b_alloc[i]);
        sl->b_view[i] = VK_NULL_HANDLE, sl->b_img[i] = VK_NULL_HANDLE, sl->b_alloc[i] = NULL;
    }
    return 0;
}

// Writes the parameters for one dispatch into the next ring slot and pushes the six descriptors.
static void push_grade(VkCommandBuffer cb, VkCtx *c, const GradeUBO *u, VkImageView src, VkImageView dst,
                       VkImageView lut, VkImageView bloom) {
    uint32_t slot = G.ubo_slot++ % UBO_SLOTS;
    memcpy(G.ubo_ptr + slot * UBO_STRIDE, u, sizeof *u);
    vmaFlushAllocation(c->vma, G.ubo_alloc, slot * UBO_STRIDE, sizeof *u);
    VkDescriptorImageInfo si = {G.lin_samp, src, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo di = {VK_NULL_HANDLE, dst, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo li = {G.lin_samp, lut, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkDescriptorBufferInfo bi = {G.ubo_buf, slot * UBO_STRIDE, sizeof *u};
    VkDescriptorBufferInfo ai = {G.auto_buf, 0, 64};
    VkDescriptorImageInfo bl = {G.lin_samp, bloom, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet w[6] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &si},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &di},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 2, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &li},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 3, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .pBufferInfo = &bi},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 4, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &ai},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 5, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &bl},
    };
    rec_push(G.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, G.layout, 0, 6, w);
}

// A compute-to-compute dependency on all memory (the auto colour buffer between frames and between its write and reads).
static void cs_mem_barrier(VkCommandBuffer cb, VkAccessFlags2 src, VkAccessFlags2 dst) {
    VkMemoryBarrier2 m = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                          .srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, .srcAccessMask = src,
                          .dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, .dstAccessMask = dst};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &m};
    vkCmdPipelineBarrier2(cb, &d);
}

// The colour grade's draw hook (vk_pass.c): at the game's tonemap draw in SDR, its target is swapped for the stand-in
// (the pass ends and begins again with the stand-in resolved in its place), and the grade runs when that pass ends.
void vk_color_grade_scan_draw(VkExec *s, const GfxShader *fs) {
    if (!fs || !gfx_shader_is_tonemap(fs) || s->pass_ncolor < 1 || !s->color[0].img || vk_hdr_wanted()) return;
    vk_exec_color_alias_live_set(s);
    vk_exec_color_grade_scan(s);
}

int vk_color_grade_draw(VkExec *ex, VkFxDraw *d) {
    if (!d->has_fs || !gfx_shader_is_tonemap(d->fs) || ex->pass_ncolor < 1 || !ex->color[0].img || vk_hdr_wanted())
        return 0;
    if (!vk_color_is_alias(ex->color[0].image)) {
        // The global alias must not change while an earlier chunk is still recording.
        if (ex->chunked) vk_exec_chunk_settle();
        if (vk_color_alias_arm(ex->color[0].img)) {
            vk_exec_pass_end(ex);
            ex->rt_resolved = 0;
            vk_exec_pass_begin(ex);
        }
    }
    return vk_color_is_alias(ex->color[0].image) ? VK_FX_DRAW_PASS_END : 0;
}

void vk_color_grade_exec(VkExec *ex) {
    if (!ex || vk_hdr_wanted() || !__atomic_load_n(&G.alias_write, __ATOMIC_ACQUIRE))
        return;
    ColorSnap s = read_snap();
    VkCtx *c = vk_ctx();
    plat_mutex_lock(&G.lock);
    if (!__atomic_load_n(&G.alias_write, __ATOMIC_ACQUIRE) || !G.ok || !G.a_img || !G.c_img) {
        plat_mutex_unlock(&G.lock);
        return;
    }
    // Tonemap draw has finished writing A: subsequent passes now read A instead of tm_src.
    __atomic_store_n(&G.alias_read, 1, __ATOMIC_RELEASE);
    maybe_load_lut(c, &s);
    int smaa_on = vk_smaa_wanted();
    if (!s.stage2_active && !smaa_on) {
        plat_mutex_unlock(&G.lock);
        return;
    }
    // Ensure A is back in VK_IMAGE_LAYOUT_GENERAL (ex->fbl_img may hold A in FEEDBACK_LOOP layout)
    if (ex->nfbl) vk_exec_barrier(ex);
    if (!s.stage2_active) {
        vk_smaa_exec(ex, G.a_img, G.a_view, G.c_img, G.c_view, G.aw, G.ah);
        vk_exec_draw_new_cb(ex);
        plat_mutex_unlock(&G.lock);
        return;
    }
    VkCommandBuffer cb = ex->cb;
    VkProfSpan p_cg = vk_prof_begin(cb, PROF_COLOR_STAGE2);
    const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                XF = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;

    // 1. Barrier A (color attachment write -> transfer read) and C (discard -> transfer write)
    img_barrier(cb, G.a_img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                XF, VK_ACCESS_2_TRANSFER_READ_BIT);
    img_barrier(cb, G.c_img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                ALL, 0, XF, VK_ACCESS_2_TRANSFER_WRITE_BIT);

    // 2. Copy A -> C
    VkImageCopy cp = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                      .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                      .extent = {G.aw, G.ah, 1}};
    vkCmdCopyImage(cb, G.a_img, VK_IMAGE_LAYOUT_GENERAL, G.c_img, VK_IMAGE_LAYOUT_GENERAL, 1, &cp);

    // 3. Barrier C (transfer write -> compute sampled) and A (transfer read -> compute storage write)
    img_barrier(cb, G.c_img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                XF, VK_ACCESS_2_TRANSFER_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    img_barrier(cb, G.a_img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                XF, VK_ACCESS_2_TRANSFER_READ_BIT, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

    // 4. Fill the parameters and dispatch: auto colour measurement, bloom source and blur, then scene_grade.comp
    GradeUBO u = {0};
    int auto_on = s.auto_black > 0.0f || s.auto_white > 0.0f || s.auto_mid > 0.0f;
    int bloom_on = s.bloom_mix > 0.0f && ensure_bloom(c);
    const AliasSlot *sl = &G.alias[G.alias_cur];
    int lut_on = (G.lut_view != VK_NULL_HANDLE && G.lut_size >= 2 && s.lut_strength > 0.0f);
    u.size_flags[0] = (int32_t)G.aw;
    u.size_flags[1] = (int32_t)G.ah;
    u.size_flags[2] = (lut_on ? 1 : 0) | (s.lut_tetra ? 2 : 0) | (s.sdr_mono ? 4 : 0) | (s.clarity_strength > 0.0f ? 8 : 0) |
                      (auto_on ? 16 : 0) | (bloom_on ? 32 : 0) | (s.bands_on ? 64 : 0) | (s.split_on ? 128 : 0);
    u.size_flags[3] = lut_on ? G.lut_size : 0;
    u.tone0[0] = s.sdr_black;      u.tone0[1] = s.sdr_white;
    u.tone0[2] = s.sdr_contrast;   u.tone0[3] = s.sdr_pivot;
    u.tone1[0] = s.sdr_shadows;    u.tone1[1] = s.sdr_highlights;
    u.tone1[2] = s.sdr_scurve;     u.tone1[3] = s.sdr_gamma;
    u.col0[0]  = s.sdr_bright;     u.col0[1]  = s.sdr_sat;
    u.col0[2]  = s.sdr_vib;        u.col0[3]  = s.sdr_hue_rad;
    u.col1[0]  = s.sdr_temp;       u.col1[1]  = s.sdr_tint;
    u.col1[2]  = s.lut_strength;   u.col1[3]  = s.clarity_strength;
    u.gain_cl[0] = s.sdr_gr;       u.gain_cl[1] = s.sdr_gg;
    u.gain_cl[2] = s.sdr_gb;       u.gain_cl[3] = s.clarity_radius;
    for (int k = 0; k < 3; k++) {
        u.lut_dom[k] = G.lut_dmin[k];
        float span = G.lut_dmax[k] - G.lut_dmin[k];
        u.lut_inv[k] = span > 1e-5f ? 1.0f / span : 1.0f;
    }
    u.lut_dom[3] = s.clarity_thresh;
    u.lut_inv[3] = s.sdr_chroma;   // OkLab chroma scale (scene_grade.comp step 7)
    u.film[0] = s.vignette, u.film[1] = s.grain, u.film[2] = s.chromatic;
    u.film[3] = (float)(G.ubo_slot & 1023);   // changes each graded frame: the grain moves, also in a paused game
    u.autoc[0] = s.auto_black, u.autoc[1] = s.auto_white, u.autoc[2] = s.auto_mid;
    u.bloom[0] = s.bloom_mix, u.bloom[1] = s.bloom_thresh;
    u.bloom[2] = s.bloom_width * ((float)G.ah / 1080.0f) * 0.25f;   // the width is set at 1080 lines, the image is 1/4
    u.extra[0] = s.clarity_limit;
    u.extra[3] = s.fade;
    memcpy(u.split_sh, s.split_sh, sizeof s.split_sh), u.split_sh[3] = s.split_bal;
    memcpy(u.split_hi, s.split_hi, sizeof s.split_hi);
    memcpy(u.band_sat, s.band_sat, sizeof u.band_sat);
    memcpy(u.band_hue, s.band_hue, sizeof u.band_hue);
    for (int k = 0; k < 2; k++) u.band_rest[k] = s.band_sat[4 + k], u.band_rest[2 + k] = s.band_hue[4 + k];
    u.extra[1] = (float)sl->bw, u.extra[2] = (float)sl->bh;
    VkImageView lut = lut_on ? G.lut_view : G.dummy_lut_view;

    if (auto_on) {
        // How far the measured state moves toward this frame's: it covers 95 % of a change in auto_time seconds,
        // whatever the frame rate (three time constants). The first frame after a pause of over half a second
        // counts as half a second.
        uint64_t now = plat_now_ns();
        double dt = G.auto_last_ns ? (double)(now - G.auto_last_ns) * 1e-9 : 0.0;
        G.auto_last_ns = now;
        if (dt > 0.5) dt = 0.5;
        GradeUBO ua = u;
        ua.autoc[3] = (float)(1.0 - exp(-dt * 3.0 / s.auto_time));
        cs_mem_barrier(cb, VK_ACCESS_2_SHADER_STORAGE_READ_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, G.auto_pipe);
        push_grade(cb, c, &ua, G.c_view, G.a_view, lut, G.c_view);
        vkCmdDispatch(cb, 1, 1, 1);
        cs_mem_barrier(cb, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    }

    if (bloom_on) {
        // Source into b0, blur b0 -> b1 across, b1 -> b0 down; the grade reads b0. Each image waits for the reads of
        // the step (or frame) before it ends before it is written again.
        VkImage b0 = sl->b_img[0], b1 = sl->b_img[1];
        VkImageView v0 = sl->b_view[0], v1 = sl->b_view[1];
        uint32_t gx = (sl->bw + 7) / 8, gy = (sl->bh + 7) / 8;
        GradeUBO ub = u;
        img_barrier(cb, b0, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                    CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        ub.bloom[3] = 1.0f;
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, G.grade_pipe);
        push_grade(cb, c, &ub, G.c_view, v0, lut, v1);
        vkCmdDispatch(cb, gx, gy, 1);
        img_barrier(cb, b0, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                    CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        img_barrier(cb, b1, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                    CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        ub.bloom[3] = 2.0f;
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, G.blur_pipe);
        push_grade(cb, c, &ub, v0, v1, lut, v0);
        vkCmdDispatch(cb, gx, gy, 1);
        img_barrier(cb, b1, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                    CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        img_barrier(cb, b0, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                    CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        ub.bloom[3] = 3.0f;
        push_grade(cb, c, &ub, v1, v0, lut, v1);
        vkCmdDispatch(cb, gx, gy, 1);
        img_barrier(cb, b0, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                    CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }

    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, G.grade_pipe);
    push_grade(cb, c, &u, G.c_view, G.a_view, lut, bloom_on ? sl->b_view[0] : G.c_view);
    vkCmdDispatch(cb, (G.aw + 7) / 8, (G.ah + 7) / 8, 1);

    // 5. Barrier A (compute storage write -> SMAA or later upscale / HUD / sample reads)
    img_barrier(cb, G.a_img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, ALL,
                VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    vk_prof_end(cb, &p_cg, 1);
    ex->recorded += 8;
    if (smaa_on) vk_smaa_exec(ex, G.a_img, G.a_view, G.c_img, G.c_view, G.aw, G.ah);
    vk_exec_draw_new_cb(ex);
    plat_mutex_unlock(&G.lock);
}

// ---- 10-bit SDR Output (gfx_present.c)

int vk_color_sdr10_wanted(void) {
    if (vk_hdr_wanted()) return 0;
    return read_snap().output_depth != 1; // auto (0) or 10bit (2)
}

void vk_color_sdr10_set_active(int on) { plat_xchg32(&g_sdr10_active, on); }
int vk_color_sdr10_active(void) { return plat_cas32(&g_sdr10_active, 0, 0); }

int vk_color_sdr10_surface_format(const VkSurfaceFormatKHR *fmts, uint32_t n, VkSurfaceFormatKHR *out) {
    if (!vk_color_sdr10_wanted()) return 0;
    VkCtx *c = vk_ctx();
    static int logged;
    for (uint32_t i = 0; i < n; i++) {
        if (fmts[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR &&
            fmts[i].format == VK_FORMAT_A2B10G10R10_UNORM_PACK32) {
            VkFormatProperties fp;
            vkGetPhysicalDeviceFormatProperties(c->phys, fmts[i].format, &fp);
            VkFormatFeatureFlags need = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT;
            if ((fp.optimalTilingFeatures & need) != need) continue;
            *out = fmts[i];
            if (!logged) logged = 1, rt_log("vk_color: 10-bit SDR swapchain selected (A2B10G10R10_UNORM + SRGB_NONLINEAR)");
            return 1;
        }
    }
    if (!logged) logged = 1, rt_log("vk_color: 10-bit SDR format unavailable, using 8-bit SDR");
    return 0;
}

static int init_s10(VkCtx *c) {
    G.s10_tried = 1;
    PFN_vkCmdPushDescriptorSetKHR push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    VkDescriptorSetLayoutBinding b[2] = {
        {.binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
    };
    VkDescriptorSetLayoutCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                           .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                           .bindingCount = 2, .pBindings = b};
    VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 32};
    VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                     .setLayoutCount = 1, .pSetLayouts = &G.s10_dsl,
                                     .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    VkSamplerCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
                              .magFilter = VK_FILTER_NEAREST, .minFilter = VK_FILTER_NEAREST,
                              .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
                              .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
    VkShaderModuleCreateInfo mi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                   .codeSize = sizeof sdr_encode_spv, .pCode = sdr_encode_spv};
    VkShaderModule m = VK_NULL_HANDLE;
    if (!push || vkCreateDescriptorSetLayout(c->device, &dci, NULL, &G.s10_dsl) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &li, NULL, &G.s10_layout) != VK_SUCCESS ||
        vkCreateSampler(c->device, &si, NULL, &G.s10_samp) != VK_SUCCESS ||
        vkCreateShaderModule(c->device, &mi, NULL, &m) != VK_SUCCESS)
        return 0;
    G.push = push;
    VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                      .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"},
                                      .layout = G.s10_layout};
    VkResult r = vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &ci, NULL, &G.s10_pipe);
    vkDestroyShaderModule(c->device, m, NULL);
    return (r == VK_SUCCESS) ? (G.s10_ok = 1) : 0;
}

static int ensure_s10_img(VkCtx *c, uint32_t w, uint32_t h) {
    if (G.s10_img && G.s10_w == w && G.s10_h == h) return 1;
    VkImage img = VK_NULL_HANDLE;
    VmaAllocation alloc = NULL;
    VkImageView view = VK_NULL_HANDLE;
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                            .format = VK_FORMAT_R16G16B16A16_SFLOAT, .extent = {w, h, 1}, .mipLevels = 1, .arrayLayers = 1,
                            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(c->vma, &ii, &ai, &img, &alloc, NULL) != VK_SUCCESS) return 0;
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img,
                                .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R16G16B16A16_SFLOAT,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (vkCreateImageView(c->device, &vi, NULL, &view) != VK_SUCCESS) {
        vmaDestroyImage(c->vma, img, alloc);
        return 0;
    }
    vk_defer_view(G.s10_view);
    vk_defer_image(G.s10_img, G.s10_alloc);
    G.s10_img = img;
    G.s10_alloc = alloc;
    G.s10_view = view;
    G.s10_w = w, G.s10_h = h;
    return 1;
}

static int is_float_fmt(VkFormat f) {
    return f == VK_FORMAT_B10G11R11_UFLOAT_PACK32 || f == VK_FORMAT_R16G16B16A16_SFLOAT || f == VK_FORMAT_R32G32B32A32_SFLOAT;
}

VkImage vk_color_sdr10_encode(VkCommandBuffer cb, unsigned slot, VkImage src, VkFormat fmt, const int crop[4]) {
    int is_lin = is_float_fmt(fmt);
    ColorSnap s = read_snap();
    // If 8-bit swapchain with 8-bit source and no dithering, skip compute pass completely
    if (!vk_color_sdr10_active() && !is_lin && s.dither == 0) return VK_NULL_HANDLE;
    if (!is_lin && !vk_color_sdr10_active()) return VK_NULL_HANDLE;

    VkCtx *c = vk_ctx();
    if (!G.s10_tried) init_s10(c);
    if (!G.s10_ok || !ensure_s10_img(c, (uint32_t)crop[2], (uint32_t)crop[3])) return VK_NULL_HANDLE;
    slot %= SLOTS;
    if (G.s10_src_view[slot]) vk_defer_view(G.s10_src_view[slot]);
    G.s10_src_view[slot] = VK_NULL_HANDLE;
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = src,
                                .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = fmt,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (vkCreateImageView(c->device, &vi, NULL, &G.s10_src_view[slot]) != VK_SUCCESS) {
        G.s10_src_view[slot] = VK_NULL_HANDLE;
        return VK_NULL_HANDLE;
    }
    const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    img_barrier(cb, src, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, ALL, VK_ACCESS_2_MEMORY_WRITE_BIT,
                CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    img_barrier(cb, G.s10_img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, ALL, 0,
                CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    VkDescriptorImageInfo ii = {G.s10_samp, G.s10_src_view[slot], VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo oi = {VK_NULL_HANDLE, G.s10_view, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet w[2] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &oi},
    };
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, G.s10_pipe);
    rec_push(G.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, G.s10_layout, 0, 2, w);
    struct { int32_t ox, oy, cw, ch, is_lin, dither; float qstep; uint32_t frame; } pc = {
        crop[0], crop[1], crop[2], crop[3], is_lin, s.dither,
        vk_color_sdr10_active() ? (1.0f / 1023.0f) : (1.0f / 255.0f), G.s10_frame++};
    vkCmdPushConstants(cb, G.s10_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
    vkCmdDispatch(cb, ((uint32_t)crop[2] + 7) / 8, ((uint32_t)crop[3] + 7) / 8, 1);
    img_barrier(cb, src, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, CS, 0, ALL, 0);
    img_barrier(cb, G.s10_img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, ALL, VK_ACCESS_2_MEMORY_READ_BIT);
    return G.s10_img;
}

void vk_color_sdr10_to_srgb8(const uint8_t *in, uint8_t *out, size_t px, int a2r) {
    for (size_t i = 0; i < px; i++) {
        uint32_t v;
        memcpy(&v, in + i * 4, 4);
        uint32_t c0 = v & 0x3ffu, c1 = (v >> 10) & 0x3ffu, c2 = (v >> 20) & 0x3ffu;
        uint32_t r = a2r ? c2 : c0, g = c1, b = a2r ? c0 : c2;
        out[i * 4 + 0] = (uint8_t)((r * 255u + 511u) / 1023u);
        out[i * 4 + 1] = (uint8_t)((g * 255u + 511u) / 1023u);
        out[i * 4 + 2] = (uint8_t)((b * 255u + 511u) / 1023u);
        out[i * 4 + 3] = 255;
    }
}

// ---- Folder browsers & Presets (color-luts/, color-presets/)

static int list_ext(const char *dir, const char *ext, char names[][128], int max_names) {
    int n = 0;
    size_t elen = strlen(ext);
#ifdef _WIN32
    char pat[256];
    snprintf(pat, sizeof pat, "%s\\*%s", dir, ext);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        size_t l = strlen(fd.cFileName);
        if (l > elen && !strcasecmp(fd.cFileName + l - elen, ext) && n < max_names)
            snprintf(names[n++], 128, "%s", fd.cFileName);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    DIR *d = opendir(dir);
    if (!d) return 0;
    struct dirent *e;
    while ((e = readdir(d)) && n < max_names) {
        size_t l = strlen(e->d_name);
        if (l > elen && !strcasecmp(e->d_name + l - elen, ext))
            snprintf(names[n++], 128, "%s", e->d_name);
    }
    closedir(d);
#endif
    return n;
}

int vk_color_lut_list(char names[][128], int max_names) { return list_ext("color-luts", ".cube", names, max_names); }
int vk_color_preset_list(char names[][128], int max_names) { return list_ext("color-presets", ".ini", names, max_names); }

static const char *const k_sdr_keys[] = {
    "COLOR_CURVE", "COLOR_GAME_GRADE", "COLOR_SDR_EXPOSURE", "COLOR_SDR_SCENE_TEMP", "COLOR_SDR_SCENE_TINT",
    "COLOR_SDR_BLACK", "COLOR_SDR_WHITE", "COLOR_SDR_CONTRAST", "COLOR_SDR_PIVOT",
    "COLOR_SDR_SHADOWS", "COLOR_SDR_HIGHLIGHTS", "COLOR_SDR_SCURVE", "COLOR_SDR_GAMMA", "COLOR_SDR_BRIGHTNESS",
    "COLOR_SDR_SATURATION", "COLOR_SDR_VIBRANCE", "COLOR_SDR_CHROMA", "COLOR_SDR_HUE", "COLOR_SDR_TEMP", "COLOR_SDR_TINT",
    "COLOR_SDR_GAIN_R", "COLOR_SDR_GAIN_G", "COLOR_SDR_GAIN_B", "COLOR_SDR_MONO",
    "COLOR_LUT", "COLOR_LUT_STRENGTH", "COLOR_LUT_INTERP",
    "COLOR_CLARITY", "COLOR_CLARITY_RADIUS", "COLOR_CLARITY_THRESH", "COLOR_CLARITY_LIMIT",
    "COLOR_AUTO_BLACK", "COLOR_AUTO_WHITE", "COLOR_AUTO_MID", "COLOR_AUTO_TIME",
    "COLOR_BLOOM", "COLOR_BLOOM_THRESHOLD", "COLOR_BLOOM_WIDTH",
    "COLOR_VIGNETTE", "COLOR_GRAIN", "COLOR_CHROMATIC",
    "COLOR_RED_HUE", "COLOR_RED_SAT",
    "COLOR_YELLOW_HUE", "COLOR_YELLOW_SAT",
    "COLOR_GREEN_HUE", "COLOR_GREEN_SAT",
    "COLOR_CYAN_HUE", "COLOR_CYAN_SAT",
    "COLOR_BLUE_HUE", "COLOR_BLUE_SAT",
    "COLOR_MAGENTA_HUE", "COLOR_MAGENTA_SAT",
    "COLOR_SPLIT_SHADOW_HUE", "COLOR_SPLIT_SHADOWS", "COLOR_SPLIT_HIGHLIGHT_HUE", "COLOR_SPLIT_HIGHLIGHTS",
    "COLOR_SPLIT_BALANCE", "COLOR_FADE",
    "COLOR_BRIGHTNESS", "COLOR_CONTRAST", "COLOR_SATURATION", "COLOR_GAMMA",
};

static const char *const k_hdr_keys[] = {
    "COLOR_HDR_EXPOSURE", "COLOR_HDR_TEMP", "COLOR_HDR_TINT",
    "COLOR_HDR_CONTRAST", "COLOR_HDR_PIVOT", "COLOR_HDR_GAMMA",
    "COLOR_HDR_SATURATION", "COLOR_HDR_VIBRANCE", "COLOR_HDR_CHROMA", "COLOR_HDR_HUE",
    "COLOR_HDR_GAIN_R", "COLOR_HDR_GAIN_G", "COLOR_HDR_GAIN_B", "COLOR_HDR_MONO",
};

void vk_color_reset_defaults(int hdr_profile) {
    if (hdr_profile) cfg_reset(k_hdr_keys, (int)(sizeof k_hdr_keys / sizeof *k_hdr_keys));
    else cfg_reset(k_sdr_keys, (int)(sizeof k_sdr_keys / sizeof *k_sdr_keys));
    cfg_set("TOTK_COLOR_PRESET", "default");
    cfg_set("TOTK_COLOR_BYPASS", "0");
    cfg_save();
}

void vk_color_apply_builtin_preset(const char *name, int hdr_profile) {
    vk_color_reset_defaults(hdr_profile);
    if (!strcmp(name, "default")) return;
    cfg_set("TOTK_COLOR_PRESET", name);
    if (!hdr_profile) {
        if (!strcmp(name, "neutral")) {
            cfg_set("TOTK_COLOR_CURVE", "game");
            cfg_set("TOTK_COLOR_GAME_GRADE", "0");
            cfg_set("TOTK_COLOR_SDR_CONTRAST", "105");
            cfg_set("TOTK_COLOR_SDR_SATURATION", "105");
        } else if (!strcmp(name, "punchy")) {
            cfg_set("TOTK_COLOR_CURVE", "filmic");
            cfg_set("TOTK_COLOR_SDR_BLACK", "2");
            cfg_set("TOTK_COLOR_SDR_CONTRAST", "114");
            cfg_set("TOTK_COLOR_SDR_SCURVE", "25");
            cfg_set("TOTK_COLOR_SDR_SATURATION", "118");
            cfg_set("TOTK_COLOR_SDR_VIBRANCE", "20");
            cfg_set("TOTK_COLOR_CLARITY", "18");
        } else if (!strcmp(name, "filmic")) {
            cfg_set("TOTK_COLOR_CURVE", "agx");
            cfg_set("TOTK_COLOR_SDR_EXPOSURE", "0.15");
            cfg_set("TOTK_COLOR_SDR_CONTRAST", "110");
            cfg_set("TOTK_COLOR_SDR_SHADOWS", "-8");
            cfg_set("TOTK_COLOR_SDR_HIGHLIGHTS", "8");
            cfg_set("TOTK_COLOR_SDR_SCURVE", "30");
            cfg_set("TOTK_COLOR_SDR_SATURATION", "112");
            cfg_set("TOTK_COLOR_SDR_VIBRANCE", "15");
        } else if (!strcmp(name, "lulu")) {
            cfg_set("TOTK_COLOR_SDR_BLACK", "5.8");
            cfg_set("TOTK_COLOR_SDR_WHITE", "96.4");
            cfg_set("TOTK_COLOR_SDR_GAMMA", "1.43");
            cfg_set("TOTK_COLOR_SDR_SATURATION", "61");
            cfg_set("TOTK_COLOR_SDR_VIBRANCE", "18");
            cfg_set("TOTK_COLOR_CLARITY", "57");
            cfg_set("TOTK_COLOR_CLARITY_RADIUS", "1");
            cfg_set("TOTK_COLOR_CLARITY_THRESH", "0");
            cfg_set("TOTK_COLOR_CLARITY_LIMIT", "3.5");
            cfg_set("TOTK_COLOR_AUTO_BLACK", "100");
            cfg_set("TOTK_COLOR_AUTO_WHITE", "100");
            cfg_set("TOTK_COLOR_AUTO_MID", "50");
            cfg_set("TOTK_COLOR_AUTO_TIME", "0.5");
            cfg_set("TOTK_COLOR_BLOOM", "50");
            cfg_set("TOTK_COLOR_BLOOM_THRESHOLD", "33");
            cfg_set("TOTK_COLOR_BLOOM_WIDTH", "30");
            cfg_set("TOTK_FXAA", "1");
            cfg_set("TOTK_SMAA", "high");
        } else if (!strcmp(name, "daydream")) {
            cfg_set("TOTK_COLOR_SDR_EXPOSURE", "-0.25");
            cfg_set("TOTK_COLOR_SDR_SCENE_TEMP", "10");
            cfg_set("TOTK_COLOR_SDR_SCENE_TINT", "20");
            cfg_set("TOTK_COLOR_SDR_BLACK", "20");
            cfg_set("TOTK_COLOR_SDR_CONTRAST", "94");
            cfg_set("TOTK_COLOR_SDR_SHADOWS", "50");
            cfg_set("TOTK_COLOR_SDR_HIGHLIGHTS", "30");
            cfg_set("TOTK_COLOR_SDR_SCURVE", "72");
            cfg_set("TOTK_COLOR_SDR_BRIGHTNESS", "-12");
            cfg_set("TOTK_COLOR_SDR_SATURATION", "68");
            cfg_set("TOTK_COLOR_SDR_VIBRANCE", "14");
            cfg_set("TOTK_COLOR_SDR_CHROMA", "94");
            cfg_set("TOTK_COLOR_SDR_TEMP", "14");
            cfg_set("TOTK_COLOR_SDR_GAIN_R", "1.2");
            cfg_set("TOTK_COLOR_SDR_GAIN_G", "1.07");
            cfg_set("TOTK_COLOR_SDR_GAIN_B", "1.1");
            cfg_set("TOTK_COLOR_CLARITY", "80");
            cfg_set("TOTK_COLOR_CLARITY_RADIUS", "1");
            cfg_set("TOTK_COLOR_CLARITY_THRESH", "0");
            cfg_set("TOTK_COLOR_CLARITY_LIMIT", "3.5");
            cfg_set("TOTK_COLOR_AUTO_BLACK", "100");
            cfg_set("TOTK_COLOR_AUTO_WHITE", "100");
            cfg_set("TOTK_COLOR_AUTO_MID", "50");
            cfg_set("TOTK_COLOR_BLOOM", "50");
            cfg_set("TOTK_COLOR_VIGNETTE", "5");
            cfg_set("TOTK_COLOR_GRAIN", "40");
            cfg_set("TOTK_COLOR_RED_HUE", "1");
            cfg_set("TOTK_COLOR_RED_SAT", "130");
            cfg_set("TOTK_COLOR_YELLOW_HUE", "8");
            cfg_set("TOTK_COLOR_GREEN_HUE", "20");
            cfg_set("TOTK_COLOR_CYAN_HUE", "1");
            cfg_set("TOTK_COLOR_BLUE_HUE", "10");
            cfg_set("TOTK_COLOR_BLUE_SAT", "105");
            cfg_set("TOTK_COLOR_MAGENTA_SAT", "155");
            cfg_set("TOTK_COLOR_SPLIT_SHADOW_HUE", "210");
            cfg_set("TOTK_COLOR_SPLIT_SHADOWS", "65");
            cfg_set("TOTK_COLOR_SPLIT_HIGHLIGHT_HUE", "30");
            cfg_set("TOTK_COLOR_SPLIT_BALANCE", "-45");
            cfg_set("TOTK_COLOR_FADE", "5");
        }
    } else {
        if (!strcmp(name, "neutral")) {
            cfg_set("TOTK_COLOR_HDR_CONTRAST", "104");
            cfg_set("TOTK_COLOR_HDR_SATURATION", "105");
        } else if (!strcmp(name, "punchy")) {
            cfg_set("TOTK_COLOR_HDR_CONTRAST", "112");
            cfg_set("TOTK_COLOR_HDR_SATURATION", "116");
            cfg_set("TOTK_COLOR_HDR_VIBRANCE", "18");
        } else if (!strcmp(name, "filmic")) {
            cfg_set("TOTK_COLOR_HDR_EXPOSURE", "0.10");
            cfg_set("TOTK_COLOR_HDR_CONTRAST", "108");
            cfg_set("TOTK_COLOR_HDR_SATURATION", "110");
            cfg_set("TOTK_COLOR_HDR_VIBRANCE", "12");
        }
    }
    cfg_save();
}

void vk_color_copy_sdr_to_hdr(void) {
    cfg_set("TOTK_COLOR_HDR_EXPOSURE", cfg_stored("TOTK_COLOR_SDR_EXPOSURE"));
    cfg_set("TOTK_COLOR_HDR_TEMP", cfg_stored("TOTK_COLOR_SDR_TEMP"));
    cfg_set("TOTK_COLOR_HDR_TINT", cfg_stored("TOTK_COLOR_SDR_TINT"));
    cfg_set("TOTK_COLOR_HDR_CONTRAST", cfg_stored("TOTK_COLOR_SDR_CONTRAST"));
    cfg_set("TOTK_COLOR_HDR_PIVOT", cfg_stored("TOTK_COLOR_SDR_PIVOT"));
    cfg_set("TOTK_COLOR_HDR_GAMMA", cfg_stored("TOTK_COLOR_SDR_GAMMA"));
    cfg_set("TOTK_COLOR_HDR_SATURATION", cfg_stored("TOTK_COLOR_SDR_SATURATION"));
    cfg_set("TOTK_COLOR_HDR_VIBRANCE", cfg_stored("TOTK_COLOR_SDR_VIBRANCE"));
    cfg_set("TOTK_COLOR_HDR_CHROMA", cfg_stored("TOTK_COLOR_SDR_CHROMA"));
    cfg_set("TOTK_COLOR_HDR_HUE", cfg_stored("TOTK_COLOR_SDR_HUE"));
    cfg_set("TOTK_COLOR_HDR_GAIN_R", cfg_stored("TOTK_COLOR_SDR_GAIN_R"));
    cfg_set("TOTK_COLOR_HDR_GAIN_G", cfg_stored("TOTK_COLOR_SDR_GAIN_G"));
    cfg_set("TOTK_COLOR_HDR_GAIN_B", cfg_stored("TOTK_COLOR_SDR_GAIN_B"));
    cfg_set("TOTK_COLOR_HDR_MONO", cfg_stored("TOTK_COLOR_SDR_MONO"));
    cfg_save();
}

int vk_color_preset_save(const char *name) {
    if (!name || !*name) return 0;
#ifdef _WIN32
    CreateDirectoryA("color-presets", NULL);
#else
    mkdir("color-presets", 0755);
#endif
    char path[256];
    snprintf(path, sizeof path, "color-presets/%s%s", name, strstr(name, ".ini") ? "" : ".ini");
    FILE *f = fopen(path, "w");
    if (!f) return 0;
    for (size_t i = 0; i < sizeof k_sdr_keys / sizeof *k_sdr_keys; i++) {
        char fk[96];
        snprintf(fk, sizeof fk, "TOTK_%s", k_sdr_keys[i]);
        fprintf(f, "%s = %s\n", k_sdr_keys[i], cfg_stored(fk));
    }
    for (size_t i = 0; i < sizeof k_hdr_keys / sizeof *k_hdr_keys; i++) {
        char fk[96];
        snprintf(fk, sizeof fk, "TOTK_%s", k_hdr_keys[i]);
        fprintf(f, "%s = %s\n", k_hdr_keys[i], cfg_stored(fk));
    }
    fclose(f);
    return 1;
}

int vk_color_preset_load(const char *name) {
    if (!name || !*name) return 0;
    char path[256];
    snprintf(path, sizeof path, "color-presets/%s", name);
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char line[256];
    // The file names only part of the grade (a look from Setup is a LUT, an older file lacks the newer settings): the rest
    // goes back to its defaults first, or it would keep what the last preset set
    cfg_reset(k_sdr_keys, (int)(sizeof k_sdr_keys / sizeof *k_sdr_keys));
    while (fgets(line, sizeof line, f)) {
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        char *k = line, *v = eq + 1;
        while (*k && isspace((unsigned char)*k)) k++;
        char *ke = k + strlen(k);
        while (ke > k && isspace((unsigned char)ke[-1])) *--ke = 0;
        while (*v && isspace((unsigned char)*v)) v++;
        char *ve = v + strlen(v);
        while (ve > v && isspace((unsigned char)ve[-1])) *--ve = 0;
        if (!*k || !cfg_meta(k)) continue;
        char fk[96];
        snprintf(fk, sizeof fk, "TOTK_%s", k);
        cfg_set(fk, v);
    }
    fclose(f);
    cfg_set("TOTK_COLOR_PRESET", name);
    cfg_save();
    return 1;
}

int vk_color_preset_delete(const char *name) {
    if (!name || !*name) return 0;
    char path[256];
    snprintf(path, sizeof path, "color-presets/%s", name);
    return remove(path) == 0;
}

// The next colour look (Y in the free camera): none, then each .cube file of color-luts/ in name order, and around.
void vk_color_look_next(void) {
    if (vk_hdr_wanted()) {
        menu_toast(UI_MENU_CG_LUT_SDR_ONLY, 2000);
        return;
    }
    char names[64][128];
    int n = vk_color_lut_list(names, 64), next = 0;
    if (!n) {
        menu_toast(UI_LOOK_NO_FILES, 2500);
        return;
    }
    const char *cur = cfg_stored("TOTK_COLOR_LUT");
    for (int i = 0; i < n; i++)
        if (!strcasecmp(cur, names[i])) next = i + 1;
    char show[128];
    snprintf(show, sizeof show, "%s", next < n ? names[next] : ui_text(UI_MENU_CG_LUT_NONE));
    char *ext = next < n ? strrchr(show, '.') : NULL;
    if (ext) *ext = 0;
    cfg_set("TOTK_COLOR_LUT", next < n ? names[next] : "none");
    cfg_set("TOTK_COLOR_PRESET", "custom");
    cfg_save();
    rt_log("color: look %s", show);
    menu_toast_name(UI_LOOK_NOW, show, 1500);
}

void vk_color_bypass_toggle(void) {
    int next = !cfg_bool("TOTK_COLOR_BYPASS");
    cfg_set("TOTK_COLOR_BYPASS", next ? "1" : "0");
    rt_log("color: bypass %s", next ? "on (vanilla)" : "off (graded)");
    menu_toast(next ? UI_CG_BYPASS_ON : UI_CG_BYPASS_OFF, 1500);
}

void vk_color_grade_release(void) {
    vk_smaa_release();
    VkCtx *c = vk_ctx();
    if (!c) return;
    free_alias(c);
    if (G.ubo_buf) vmaDestroyBuffer(c->vma, G.ubo_buf, G.ubo_alloc), G.ubo_buf = VK_NULL_HANDLE;
    if (G.dummy_lut_view) vkDestroyImageView(c->device, G.dummy_lut_view, NULL);
    if (G.dummy_lut_img) vmaDestroyImage(c->vma, G.dummy_lut_img, G.dummy_lut_alloc);
    if (G.lut_view) vkDestroyImageView(c->device, G.lut_view, NULL);
    if (G.lut_img) vmaDestroyImage(c->vma, G.lut_img, G.lut_alloc);
    if (G.grade_pipe) vkDestroyPipeline(c->device, G.grade_pipe, NULL);
    if (G.auto_pipe) vkDestroyPipeline(c->device, G.auto_pipe, NULL);
    if (G.blur_pipe) vkDestroyPipeline(c->device, G.blur_pipe, NULL);
    if (G.auto_buf) vmaDestroyBuffer(c->vma, G.auto_buf, G.auto_alloc);
    if (G.lin_samp) vkDestroySampler(c->device, G.lin_samp, NULL);
    if (G.layout) vkDestroyPipelineLayout(c->device, G.layout, NULL);
    if (G.dsl) vkDestroyDescriptorSetLayout(c->device, G.dsl, NULL);
    for (int i = 0; i < SLOTS; i++)
        if (G.s10_src_view[i]) vkDestroyImageView(c->device, G.s10_src_view[i], NULL);
    if (G.s10_view) vkDestroyImageView(c->device, G.s10_view, NULL);
    if (G.s10_img) vmaDestroyImage(c->vma, G.s10_img, G.s10_alloc);
    if (G.s10_pipe) vkDestroyPipeline(c->device, G.s10_pipe, NULL);
    if (G.s10_samp) vkDestroySampler(c->device, G.s10_samp, NULL);
    if (G.s10_layout) vkDestroyPipelineLayout(c->device, G.s10_layout, NULL);
    if (G.s10_dsl) vkDestroyDescriptorSetLayout(c->device, G.s10_dsl, NULL);
    memset(&G, 0, sizeof G);
    G.lock = (PlatMutex)PLAT_MUTEX_INIT;
    G.alias_cur = -1;
}
