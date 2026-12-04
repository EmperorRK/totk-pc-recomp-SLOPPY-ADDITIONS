#version 450
// Stage 1 SDR scene tonemap fragment shader (Milestone 1 — Colour Grading Plan C).
// Replaces TotK's vanilla tonemap in-memory when TOTK_HDR=0 (same 4-constant / 5-resource signature as hdr_tonemap.frag).
// Writes linear BT.709 [0..1] into the 16F scene alias A before Stage 2 scene_grade.comp and before HUD drawing.
// When bypass=1 or (curve=Game, exposure=0, wb=0, game_grade=1), output matches TotK's vanilla tonemap identically.

layout(location = 0) in vec4 uv;
layout(location = 0) out vec4 color;

layout(set = 0, binding = 0, std140) uniform SupportBuffer {
    vec4 pad[92];
    vec4 hdr;     // byte 1472: unused in SDR
    vec4 cg[4];   // bytes 1488..1551: cg[0] = (exposure_mul, scene_temp, scene_tint, flags)
} support_buffer;

layout(set = 0, binding = 1) uniform sampler2D fp_t_tcb_8;    // bloom (clamped to 10000)
layout(set = 0, binding = 2) uniform sampler2D fp_t_tcb_A;    // HDR scene colour
layout(set = 0, binding = 3, std140) uniform C1 { vec4 v[4096]; } fp_c1;
layout(set = 0, binding = 4, std140) uniform C3 { vec4 v[4096]; } fp_c3;

float maxc(vec3 c) { return max(c.r, max(c.g, c.b)); }
float div_safe(float a, float b, float fb) { return b > 1e-12 ? a / b : fb; }
float bt601_luma(vec3 c) { return dot(c, vec3(0.298900008, 0.5866198547, 0.1144770751)); }

// Vanilla TotK 1 - e^-x tonemap (blended from luma-preserving to per-channel by lum_out^2)
float vanilla_curve(float x) { return 1.0 - exp(-x); }
vec3 vanilla_tonemap(vec3 x) {
    float lum_in = bt601_luma(x);
    float lum_out = vanilla_curve(lum_in);
    vec3 by_lum = x * div_safe(lum_out, lum_in, 0.0);
    vec3 by_ch = vec3(vanilla_curve(x.r), vanilla_curve(x.g), vanilla_curve(x.b));
    float b = clamp(lum_out, 0.0, 1.0);
    return mix(by_lum, by_ch, b * b);
}

// Game's built-in saturation grade (fp_c1[0], fp_c3[0])
vec3 saturation_grade(vec3 c, vec4 w, vec4 g) {
    float d = c.r * 0.666666687 + (c.g + c.b) * w.z - 1.0;
    float grade = g.y * (1.0 - d * d) + g.x;
    float m = maxc(c);
    return vec3(m) + (c - vec3(m)) * grade;
}

// Scene-linear white balance (LMS/Bradford-inspired perceptual channel scaling, neutral at 0,0)
vec3 apply_linear_wb(vec3 c, float temp, float tint) {
    if (temp == 0.0 && tint == 0.0) return c;
    // Temp shifts warm (R+/B-) vs cool (B+/R-); tint shifts green vs magenta; luminance-preserving
    vec3 mul = vec3(
        exp2(temp * 0.45 + tint * 0.22),
        exp2(-tint * 0.35),
        exp2(-temp * 0.45 + tint * 0.22)
    );
    float l0 = max(dot(mul, vec3(0.2126, 0.7152, 0.0722)), 1e-4);
    return max(c * (mul / l0), vec3(0.0));
}

// Hable / Uncharted 2 Filmic curve with toe + shoulder, exposure-matched to vanilla mid-grey (0.18)
vec3 hable_partial(vec3 x) {
    const float A = 0.22, B = 0.30, C = 0.10, D = 0.20, E = 0.01, F = 0.30;
    return ((x * (A * x + C * B) + D * E) / (x * (A * x + B) + D * F)) - E / F;
}
vec3 filmic_tonemap(vec3 x) {
    const float W = 6.0;
    vec3 curr = hable_partial(max(x, vec3(0.0)) * 2.15);
    vec3 white_scale = 1.0 / hable_partial(vec3(W));
    return clamp(curr * white_scale, vec3(0.0), vec3(1.0));
}

// AgX tonemap (Troy Sobotka inset/outset + sigmoid curve, clean highlight desaturation, linear BT.709 output)
vec3 agx_default_contrast(vec3 x) {
    vec3 x2 = x * x;
    vec3 x4 = x2 * x2;
    return + 15.5     * x4 * x2
           - 40.14    * x4 * x
           + 31.96    * x4
           - 6.868    * x2 * x
           + 0.4298   * x2
           + 0.1191   * x
           - 0.00232;
}
vec3 agx_tonemap(vec3 x) {
    const mat3 agx_mat = mat3(
        0.842479062253094, 0.0423282422610123, 0.0423756549057051,
        0.0784335999999992, 0.878468636469772, 0.0784336,
        0.0792237451477643, 0.0791661274605434, 0.879142973793104
    );
    const mat3 agx_mat_inv = mat3(
        1.19687900512017, -0.0528968517574562, -0.0529716355144438,
        -0.0980208811401368, 1.15190312990417, -0.0980434501171241,
        -0.0990297440797205, -0.0989611768448433, 1.15107367264116
    );
    const float min_ev = -12.47393;
    const float max_ev = 4.026069;
    vec3 v = max(agx_mat * max(x, vec3(0.0)), vec3(1e-10));
    v = clamp(log2(v), min_ev, max_ev);
    v = (v - min_ev) / (max_ev - min_ev);
    v = agx_default_contrast(v);
    v = agx_mat_inv * v;
    v = clamp(v, vec3(0.0), vec3(1.0));
    // AgX curve outputs ~2.2 encoded values; convert back to linear BT.709 for Stage 2
    return pow(v, vec3(2.2));
}

void main() {
    vec3 x = min(texture(fp_t_tcb_8, uv.xy).rgb, vec3(10000.0)) + texture(fp_t_tcb_A, uv.xy).rgb;
    vec4 w = fp_c1.v[0], g = fp_c3.v[0];

    float exp_mul = support_buffer.cg[0].x;
    float s_temp  = support_buffer.cg[0].y;
    float s_tint  = support_buffer.cg[0].z;
    uint flags    = floatBitsToUint(support_buffer.cg[0].w);

    // If SupportBuffer wasn't populated (flags==0) or bypass bit 0 is set: exact vanilla path
    bool bypass = (flags == 0u) || ((flags & 1u) != 0u);
    bool use_game_grade = bypass || ((flags & 2u) != 0u);
    uint curve = bypass ? 0u : ((flags >> 2u) & 3u);

    if (!bypass) {
        if (exp_mul > 0.0) x *= exp_mul;
        x = apply_linear_wb(x, s_temp, s_tint);
    }

    vec3 c;
    if (curve == 1u)      c = filmic_tonemap(x);
    else if (curve == 2u) c = agx_tonemap(x);
    else                  c = vanilla_tonemap(x);

    if (use_game_grade) c = saturation_grade(c, w, g);

    color = vec4(max(c, vec3(0.0)), 1.0);
}
