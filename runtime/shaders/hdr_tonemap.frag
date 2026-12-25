#version 450
// Clean-room HDR tonemap fragment shader for TotK (runtime/vk_hdr_shader.c vk_hdr_shader_swap puts it in place of the
// translated tonemap pass when TOTK_HDR=1).
//
// Inputs match the game's translated tonemap shader so vk_hdr_shader.c can remap bindings by name:
// - fp_t_tcb_8: bloom (clamped to 10000 as the game does)
// - fp_t_tcb_A: linear scene radiance
// - fp_c1.v[0]: tonemap weights, fp_c3.v[0]: saturation grade parameters
// - support_buffer.hdr: x = game white / HUD white, y = peak / game white, z = TOTK_HDR_HUE (0..1)
// - support_buffer.cg[4]: HDR colour grading parity (exposure, WB, contrast, gamma, sat/vib, OkLab chroma, hue, RGB, mono)
//
// Pipeline:
// 1. Pre-tonemap exposure and white balance (when HDR colour grading is enabled).
// 2. Extend TotK's native 1 - e^-x tone curve along its C1 tangent above mid-grey (0.18) while also computing the
//    bounded SDR curve as a perceptual colour reference.
// 3. Transfer highlight hue and relative chroma from the SDR reference in OkLab space (scaled by TOTK_HDR_HUE),
//    preserving linear BT.709 luminance while preventing oversaturated highlights.
// 4. Apply TotK's native saturation grade inside a bounded [0, 1) rational compression envelope, then restore scale.
// 5. Apply post-grade HDR colour grading parity.
// 6. Roll highlights off smoothly to display peak per channel in linear ITU-R BT.2020 using a C1 hyperbolic shoulder
//    so extreme highlights desaturate naturally toward white, then return linear BT.709 scaled to game/HUD white.
layout(location = 0) in vec4 uv;
layout(location = 0) out vec4 color;

layout(set = 0, binding = 0, std140) uniform SupportBuffer {
    vec4 pad[92];
    vec4 hdr;     // byte 1472 (vk_exec_draw.c support_fill): game white / HUD white, peak / game white, hue correction
    vec4 cg[4];   // bytes 1488..1551: HDR colour grading parity (Milestone 1 Phase 1.5); cg[3].y = OkLab chroma
} support_buffer;
layout(set = 0, binding = 1) uniform sampler2D fp_t_tcb_8;
layout(set = 0, binding = 2) uniform sampler2D fp_t_tcb_A;
layout(set = 0, binding = 3, std140) uniform C1 { vec4 v[4096]; } fp_c1;
layout(set = 0, binding = 4, std140) uniform C3 { vec4 v[4096]; } fp_c3;

const float PIVOT = 0.18;
const vec3 BT709_LUMA = vec3(0.2126, 0.7152, 0.0722);
const vec3 BT601_LUMA = vec3(0.299, 0.587, 0.114);

// ITU-R BT.2087 linear Rec. 709 <-> Rec. 2020 conversion matrices (column-major).
const mat3 BT709_TO_BT2020 = mat3(
    vec3(0.6274040, 0.0690970, 0.0163916),
    vec3(0.3292820, 0.9195400, 0.0880132),
    vec3(0.0433136, 0.0113612, 0.8955950));
const mat3 BT2020_TO_BT709 = mat3(
    vec3(1.6604910, -0.1245505, -0.0181508),
    vec3(-0.5876411, 1.1328999, -0.1005789),
    vec3(-0.0728499, -0.0083494, 1.1187297));

float maxc(vec3 c) { return max(c.r, max(c.g, c.b)); }
float minc(vec3 c) { return min(c.r, min(c.g, c.b)); }

// ---- TotK SDR tone curve and C1 linear-shoulder HDR extension ----

float sdr_curve(float x) { return 1.0 - exp(-max(x, 0.0)); }

float hdr_curve(float x) {
    float v = max(x, 0.0);
    if (v <= PIVOT) return 1.0 - exp(-v);
    float slope = exp(-PIVOT);
    return (1.0 - slope) + slope * (v - PIVOT);
}

vec3 totk_sdr_tonemap(vec3 x) {
    float lum = dot(x, BT601_LUMA);
    float lum_out = sdr_curve(lum);
    vec3 by_lum = lum > 1e-6 ? x * (lum_out / lum) : vec3(0.0);
    vec3 by_ch = vec3(sdr_curve(x.r), sdr_curve(x.g), sdr_curve(x.b));
    float w = clamp(lum_out, 0.0, 1.0);
    return mix(by_lum, by_ch, w * w);
}

vec3 totk_hdr_tonemap(vec3 x) {
    float lum = dot(x, BT601_LUMA);
    float lum_out = hdr_curve(lum);
    vec3 by_lum = lum > 1e-6 ? x * (lum_out / lum) : vec3(0.0);
    vec3 by_ch = vec3(hdr_curve(x.r), hdr_curve(x.g), hdr_curve(x.b));
    float w = clamp(sdr_curve(lum), 0.0, 1.0);
    return mix(by_lum, by_ch, w * w);
}

vec3 saturation_grade(vec3 c, vec4 w, vec4 g) {
    float d = c.r * 0.6666667 + (c.g + c.b) * w.z - 1.0;
    float grade = g.y * (1.0 - d * d) + g.x;
    float m = maxc(c);
    return vec3(m) + (c - vec3(m)) * grade;
}

// ---- OkLab (Björn Ottosson, https://bottosson.github.io/posts/oklab/, public domain) ----

float oklab_cbrt(float x) { return sign(x) * pow(abs(x), 1.0 / 3.0); }

vec3 lin_to_oklab(vec3 c) {
    float l = oklab_cbrt(0.4122214708 * c.r + 0.5363325363 * c.g + 0.0514459929 * c.b);
    float m = oklab_cbrt(0.2119034982 * c.r + 0.6806995451 * c.g + 0.1073969566 * c.b);
    float s = oklab_cbrt(0.0883024619 * c.r + 0.2817188376 * c.g + 0.6299787005 * c.b);
    return vec3(0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s,
                1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s,
                0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s);
}

vec3 oklab_to_lin(vec3 lab) {
    float l = lab.x + 0.3963377774 * lab.y + 0.2158037573 * lab.z;
    float m = lab.x - 0.1055613458 * lab.y - 0.0638541728 * lab.z;
    float s = lab.x - 0.0894841775 * lab.y - 1.2914855480 * lab.z;
    l = l * l * l; m = m * m * m; s = s * s * s;
    return vec3(4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s,
                -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s,
                -0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s);
}

bool oklab_in_gamut(vec3 c, float top) {
    return all(greaterThanEqual(c, vec3(-1e-4))) && all(lessThanEqual(c, vec3(top * (1.0 + 1e-4))));
}

// Highlight hue and relative-chroma transfer in OkLab from the bounded SDR reference onto the extended HDR colour.
vec3 oklab_match_sdr_highlights(vec3 hdr_rgb, vec3 sdr_rgb, float strength) {
    if (strength <= 0.0) return hdr_rgb;
    vec3 hdr_pos = max(hdr_rgb, vec3(0.0));
    float hdr_lum = dot(hdr_pos, BT709_LUMA);
    if (hdr_lum <= 1e-6) return hdr_pos;

    vec3 lab_h = lin_to_oklab(hdr_pos);
    vec3 lab_s = lin_to_oklab(clamp(sdr_rgb, vec3(0.0), vec3(1.0)));
    float c_h = length(lab_h.yz);
    float c_s = length(lab_s.yz);
    if (c_h <= 1e-6) return hdr_pos;

    // Gate hue rotation smoothly near neutrals so greys never pick up noise angles.
    float hue_gate = smoothstep(0.015, 0.08, c_s);
    vec2 dir_h = lab_h.yz / c_h;
    vec2 dir_s = c_s > 1e-6 ? lab_s.yz / c_s : dir_h;
    float hue_w = clamp(strength, 0.0, 1.0) * hue_gate;
    vec2 dir_mix = mix(dir_h, dir_s, hue_w);
    float dir_len = length(dir_mix);
    vec2 dir_out = dir_len > 1e-5 ? dir_mix / dir_len : (hue_w >= 0.5 ? dir_s : dir_h);

    // Match the SDR highlight desaturation ratio in perceptual OkLab space without exceeding the HDR carrier chroma.
    float matched_c = lab_s.x > 1e-4 ? c_s * (lab_h.x / lab_s.x) : c_h;
    float target_c = mix(c_h, min(c_h, matched_c), clamp(strength, 0.0, 1.0) * 0.85);

    vec3 out_rgb = max(oklab_to_lin(vec3(lab_h.x, dir_out * target_c)), vec3(0.0));
    float out_lum = dot(out_rgb, BT709_LUMA);
    if (out_lum > 1e-6) out_rgb *= hdr_lum / out_lum;
    return out_rgb;
}

// The Chroma setting: scales the OkLab chroma of linear c by k, at the same lightness and hue, easing raised chroma
// into the [0, top] gamut along 1 - e^-x past 80% of the gamut edge found by bisection.
vec3 oklab_chroma(vec3 c, float k, float top) {
    vec3 lab = lin_to_oklab(c);
    float chroma = length(lab.yz);
    if (chroma < 1e-6) return c;
    vec2 hue = lab.yz / chroma;
    float want = chroma * k;
    if (k > 1.0) {
        if (!oklab_in_gamut(c, top) || !oklab_in_gamut(oklab_to_lin(vec3(lab.x, 0.0, 0.0)), top)) {
            want = chroma;
        } else {
            float hi = want * 1.5 + 1e-4;
            if (!oklab_in_gamut(oklab_to_lin(vec3(lab.x, hue * hi)), top)) {
                float lo = chroma;
                for (int i = 0; i < 16; i++) {
                    float mid = 0.5 * (lo + hi);
                    if (oklab_in_gamut(oklab_to_lin(vec3(lab.x, hue * mid)), top)) lo = mid; else hi = mid;
                }
                float knee = max(chroma, 0.8 * lo), room = lo - knee;
                if (want > knee) want = room > 1e-6 ? knee + room * (1.0 - exp(-(want - knee) / room)) : knee;
            }
        }
    }
    return oklab_to_lin(vec3(lab.x, hue * want));
}

// ---- Display peak roll-off in Rec. 2020 ----

// C1-continuous hyperbolic shoulder: identity on [0, knee], asymptotic to peak with unit slope at knee.
float hyperbolic_shoulder(float x, float knee, float peak) {
    if (x <= knee) return x;
    float head = max(peak - knee, 1e-4);
    float t = (x - knee) / head;
    return knee + head * (t / (1.0 + t));
}

vec3 display_rolloff_bt2020(vec3 c709, float peak) {
    vec3 c2020 = max(BT709_TO_BT2020 * c709, vec3(0.0));
    float knee = min(0.5 * peak, 1.0);
    c2020 = vec3(
        hyperbolic_shoulder(c2020.r, knee, peak),
        hyperbolic_shoulder(c2020.g, knee, peak),
        hyperbolic_shoulder(c2020.b, knee, peak));
    return max(BT2020_TO_BT709 * c2020, vec3(0.0));
}

// ---- HDR colour grading helpers ----

vec3 hdr_linear_wb(vec3 c, float temp, float tint) {
    if (temp == 0.0 && tint == 0.0) return c;
    vec3 mul = vec3(exp2(temp * 0.45 + tint * 0.22), exp2(-tint * 0.35), exp2(-temp * 0.45 + tint * 0.22));
    float l0 = max(dot(mul, BT709_LUMA), 1e-4);
    return max(c * (mul / l0), vec3(0.0));
}

vec3 hdr_rotate_hue(vec3 c, float angle) {
    if (abs(angle) < 1e-5) return c;
    float s = sin(angle), co = cos(angle);
    const vec3 k = vec3(0.577350269);
    return max(c * co + cross(k, c) * s + k * dot(k, c) * (1.0 - co), vec3(0.0));
}

void main() {
    vec3 x = max(min(texture(fp_t_tcb_8, uv.xy).rgb, vec3(10000.0)) + texture(fp_t_tcb_A, uv.xy).rgb, vec3(0.0));
    vec4 w = fp_c1.v[0], g = fp_c3.v[0];
    float game = support_buffer.hdr.x > 0.0 ? support_buffer.hdr.x : 1.0;
    float peak = support_buffer.hdr.y > 1.0 ? support_buffer.hdr.y : 1.0;

    uint cg_flags = floatBitsToUint(support_buffer.cg[0].w);
    bool cg_on = (cg_flags != 0u) && ((cg_flags & 1u) == 0u);
    if (cg_on) {
        if (support_buffer.cg[0].x > 0.0) x *= support_buffer.cg[0].x;
        x = hdr_linear_wb(x, support_buffer.cg[0].y, support_buffer.cg[0].z);
    }

    // Extended HDR carrier and bounded SDR colour reference, matched in perceptual OkLab space.
    vec3 c = totk_hdr_tonemap(x);
    vec3 sdr = clamp(totk_sdr_tonemap(x), vec3(0.0), vec3(1.0));
    float hue_amt = clamp(support_buffer.hdr.z, 0.0, 1.0);
    c = oklab_match_sdr_highlights(c, sdr, hue_amt);

    // Compress the largest channel into [0, 1) with a smooth rational scale while TotK's SDR-authored saturation grade
    // runs, then expand back out so bright highlights never push the quadratic grade polynomial negative.
    float top = maxc(max(c, vec3(0.0)));
    float grade_scale = 1.0 / (1.0 + top);
    c = saturation_grade(c * grade_scale, w, g) / grade_scale;

    // HDR colour grading parity (linear contrast around 0.18 pivot, gamma, saturation/vibrance/OkLab chroma/hue, RGB
    // gain, mono).
    if (cg_on) {
        float cont = support_buffer.cg[1].x;
        if (cont != 1.0 && cont > 0.0) {
            float piv = max(support_buffer.cg[1].y * 0.36, 0.05);
            c = max(c, vec3(0.0));
            c = piv * pow(c / piv + vec3(1e-6), vec3(cont));
        }
        float gm = support_buffer.cg[3].z;
        if (gm != 1.0 && gm > 0.0) c = pow(max(c, vec3(0.0)), vec3(gm));
        float sat = support_buffer.cg[1].z, vib = support_buffer.cg[1].w;
        if (sat != 1.0 || vib != 0.0) {
            float l = dot(c, BT709_LUMA);
            float mx = maxc(c), mn = minc(c);
            float cur_s = mx > 1e-4 ? (mx - mn) / mx : 0.0;
            c = max(mix(vec3(l), c, max(0.0, sat + vib * (1.0 - cur_s))), vec3(0.0));
        }
        float chroma = support_buffer.cg[3].y;
        if (chroma != 1.0) c = max(oklab_chroma(max(c, vec3(0.0)), chroma, 3.0e38), vec3(0.0));
        if (support_buffer.cg[2].x != 0.0) c = hdr_rotate_hue(c, support_buffer.cg[2].x);
        c *= support_buffer.cg[2].yzw;
        if (support_buffer.cg[3].w > 0.5) c = vec3(dot(c, BT709_LUMA));
    }

    // Clamp to non-negative linear BT.709, apply smooth per-channel Rec. 2020 peak roll-off, and scale to HUD white.
    c = display_rolloff_bt2020(max(c, vec3(0.0)), peak);
    color = vec4(c * game, 0.0);
}
