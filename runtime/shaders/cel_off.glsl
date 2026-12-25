// Smooth PBR deferred composite shader used in place of TotK's cel-shaded deferred composite shaders
// (system_shading pre=0 type=0 behave=0/1/10/100/101/103) when TOTK_CEL_SHADING=0.
// Reads the character G-buffer, vertex ambient light (location 5 + tcb_1E), half-res shadow/local-light/fog
// targets and scene UBOs already bound for cel-shaded draws, replacing hard cel bands and cartoon rim
// highlights with smooth hemisphere ambient + Lambertian diffuse + GGX Cook-Torrance specular lighting.

layout(binding = 1) uniform sampler2D fp_t_tcb_A;         // G-buffer normal + smoothness/AO flags (handle 0xa)
layout(binding = 2) uniform sampler2D fp_t_tcb_10;        // full-res linear depth (handle 0x10)
layout(binding = 3) uniform sampler2D fp_t_tcb_12;        // half-res linear depth (handle 0x12)
layout(binding = 4) uniform sampler2D fp_t_tcb_2C;        // half-res shadow (.y), SSAO (.z), fog trans (.w) (handle 0x2c)
layout(binding = 5) uniform sampler2D fp_t_tcb_8;         // G-buffer albedo + metallic/SSS/alpha flags (handle 0x8)
layout(binding = 6) uniform sampler2D fp_t_tcb_28;        // half-res AO (.x), rim mask (.z), sun shadow vis (.w) (handle 0x28)
layout(binding = 7) uniform sampler2DArray fp_t_tcb_40;   // half-res local lights [0] (handle 0x40)
layout(binding = 8) uniform sampler2D fp_t_tcb_2A;        // half-res fog inscattering (handle 0x2a)
layout(binding = 9) uniform sampler2D fp_t_tcb_1E;        // environment/interior ambient tint mask (.z) (handle 0x1e)

#ifdef MATERIAL_LAYER
layout(binding = 13) uniform sampler2D fp_t_class;
layout(binding = 14) uniform sampler2D fp_t_matl_lut;
#include "material.glsl"
#endif

layout(binding = 10, std140) uniform fp_c4  { vec4 m[4096]; } c4;    // camera / projection
layout(binding = 11, std140) uniform fp_c13 { vec4 m[4096]; } c13;   // shading params
layout(binding = 12, std140) uniform fp_c9  { vec4 m[4096]; } c9;    // sun / environment / fog

layout(location = 0) in vec4 in_ray;   // xy = full uv, zw = view ray xy
layout(location = 2) in vec4 in_half;  // xy = half-res pixel coords
layout(location = 4) in vec4 in_uv;    // zw = full uv
layout(location = 5) in vec4 in_amb;   // character hemisphere / cave / sky ambient light
layout(location = 0) out vec4 out_color;

// The model's baked occlusion at a texel, as its level: the three top bits of the normal target's blue. Levels 0 to 3
// darken, 4 and up all mean open (the game's shaders read it as bits / 112, clamped).
int ao_level(ivec2 p) {
    return min((int(round(texelFetch(fp_t_tcb_A, p, 0).z * 255.0)) & 224) >> 5, 4);
}

float ao_depth(vec2 uv) {
    return fma(textureLod(fp_t_tcb_10, uv, 0.0).x, c4.m[16].x, c4.m[14].x);
}

// One direction from a pixel of level lv: where its band ends (d1, with the level l1 beyond) and how wide the next
// band is (w, with the level l2 beyond that). l1 == lv says the band ends without a contour: nothing within r pixels
// (d1 == r), or the edge of the surface (another surface in front or behind: hair over the skin, the silhouette).
// px_m is the width of a pixel on the surface in metres, tz a texel of the depth target.
void ao_march(ivec2 p0, vec2 uv_z, vec2 tz, vec2 dir, int lv, float z0, float px_m, float r,
              out float d1, out int l1, out float w, out int l2) {
    const int STEPS = 10, STEPS2 = 6;
    d1 = r; l1 = lv; w = r; l2 = lv;
    vec2 side = vec2(-dir.y, dir.x);
    float prev = 0.0;
    for (int i = 1; i <= STEPS; i++) {
        float t = float(i) / float(STEPS);
        float d = mix(1.0, r, t * t);   // close contours matter most: dense near the pixel
        int l = ao_level(p0 + ivec2(round(dir * d)));
        if (l != lv) {
            float lo = prev, hi = d;
            for (int k = 0; k < 3; k++) {
                float mid = 0.5 * (lo + hi);
                int lm = ao_level(p0 + ivec2(round(dir * mid)));
                if (lm != lv) { hi = mid; l = lm; } else lo = mid;
            }
            // A line that only clips a corner of the next band's stepped edge has met no contour: a little further
            // on, the points one pixel to either side must have left this level too. (Without this a line along a
            // contour reads the steps of the pixel grid as bands two pixels wide, and prints specks along it.)
            vec2 on = dir * (hi + 2.5);
            if (ao_level(p0 + ivec2(round(on + side))) == lv || ao_level(p0 + ivec2(round(on - side))) == lv) {
                prev = d;
                continue;
            }
            d1 = hi;
            // a contour lies on one surface: no step in depth across it, and no further off than a steep surface gets
            float zh = ao_depth(uv_z + dir * hi * tz), zl = ao_depth(uv_z + dir * lo * tz);
            if (abs(zh - zl) > 0.004 + 6.0 * (hi - lo) * px_m || abs(zh - z0) > 0.01 + 3.0 * hi * px_m) return;
            l1 = l; l2 = l;
            float prev2 = hi;
            for (int j = 1; j <= STEPS2; j++) {
                float u = float(j) / float(STEPS2);
                float d2 = hi + r * u * u;
                int m = ao_level(p0 + ivec2(round(dir * d2)));
                if (m != l1) {
                    float lo2 = prev2, hi2 = d2;
                    for (int k = 0; k < 2; k++) {
                        float mid = 0.5 * (lo2 + hi2);
                        int lm = ao_level(p0 + ivec2(round(dir * mid)));
                        if (lm != l1) { hi2 = mid; m = lm; } else lo2 = mid;
                    }
                    w = max(hi2 - hi, 1.0); l2 = m;
                    return;
                }
                prev2 = d2;
            }
            return;
        }
        prev = d;
    }
}

// The slope a curve takes where two stretches of slopes x and y meet, so that it overshoots neither (Fritsch-Carlson)
float ao_tangent(float x, float y) { return x * y > 0.0 ? 2.0 * x * y / (x + y) : 0.0; }

// The slope (in levels per pixel, along the line) outside a contour at which the level changes by s: the next band is
// w wide, l the level in it and l2 the one beyond it. Level 4 is "open" and counts as flat: the value is 1 from the
// contour on. A change of two levels or more is an edge in the model's occlusion and continues the slope `own`.
float ao_slope_out(int lv, int l, int l2, float w, float s, float own) {
    if (l >= 4) return 0.0;
    if (abs(l - lv) > 1) return own;
    return (l2 == l ? 0.5 : 1.0) * s / w;
}

float ao_hermite(float p0, float p1, float m0, float m1, float len, float tau) {
    float t2 = tau * tau, t3 = t2 * tau;
    return (2.0 * t3 - 3.0 * t2 + 1.0) * p0 + (t3 - 2.0 * t2 + tau) * len * m0
         + (3.0 * t2 - 2.0 * t3) * p1 + (t3 - t2) * len * m1;
}

// The occlusion, in levels, at a pixel whose band of level lv runs from a pixels behind to b pixels ahead on a line:
// a monotone cubic through what is known. On a contour between two levels the value is halfway; where the band ends
// without one it is the level itself, flat; a band that is the bottom of a crease (darker than both neighbours, or the
// ridge between two) reaches `mid` in its middle. The slopes at the contours come from the bands on both sides, so
// the gradient has no kink there (a kink shows as a line, as banding does).
float ao_line(int lv, float a, int la, float wa, int la2, float b, int lb, float wb, int lb2, float mid) {
    float sa = float(sign(la - lv)), sb = float(sign(lb - lv));
    float ya = float(lv) + 0.5 * sa, yb = float(lv) + 0.5 * sb;
    if (sa == sb) {
        float len = 0.5 * (a + b);
        if (a < b) {
            float sec = (mid - ya) / len;
            return ao_hermite(ya, mid, ao_tangent(sec, ao_slope_out(lv, la, la2, wa, -sa, sec)), 0.0, len, a / len);
        }
        float sec = (yb - mid) / len;
        return ao_hermite(mid, yb, 0.0, ao_tangent(sec, ao_slope_out(lv, lb, lb2, wb, sb, sec)), len, 1.0 - b / len);
    }
    float len = a + b;
    float sec = (yb - ya) / len;
    float m0 = sa == 0.0 ? 0.0 : ao_tangent(sec, ao_slope_out(lv, la, la2, wa, -sa, sec));
    float m1 = sb == 0.0 ? 0.0 : ao_tangent(sec, ao_slope_out(lv, lb, lb2, wb, sb, sec));
    return ao_hermite(ya, yb, m0, m1, len, a / len);
}

// The baked occlusion without its steps. Three bits leave four levels of darkening, which the cel look turns into
// lines with a threshold; shaded smoothly they show as bands with hard edges wherever the occlusion fades out (under
// the chin, in an armpit, between fingers). The value is rebuilt along six lines through the pixel (ao_line), each
// from the contours it meets within r_px pixels on this surface. The lines that cross the bands the shortest way
// count most (for straight bands every line gives the same answer, so the result does not depend on the directions);
// the long ones, which run along a crease, say how deep its middle is, so that a crease fades out toward its end.
// p0 is the pixel in the normal target, uv_z in the depth target, lv its level (0..3), z0 its view distance.
float smooth_char_ao(ivec2 p0, vec2 uv_z, int lv, float z0, float px_m, float r_px) {
    const int LINES = 6;
    vec2 tz = 1.0 / vec2(textureSize(fp_t_tcb_10, 0));
    float a[LINES], wa[LINES], b[LINES], wb[LINES];
    int la[LINES], la2[LINES], lb[LINES], lb2[LINES];
    float fl = float(lv), ms = 0.0, mw = 0.0;
    for (int k = 0; k < LINES; k++) {
        float ang = (float(k) + 0.5) * (3.14159265 / float(LINES));
        vec2 dir = vec2(cos(ang), sin(ang));
        ao_march(p0, uv_z, tz, -dir, lv, z0, px_m, r_px, a[k], la[k], wa[k], la2[k]);
        ao_march(p0, uv_z, tz,  dir, lv, z0, px_m, r_px, b[k], lb[k], wb[k], lb2[k]);
        if (la[k] == lv && lb[k] == lv) continue;
        float wgt = (a[k] + b[k]) * (a[k] + b[k]);
        ms += wgt * ao_line(lv, a[k], la[k], wa[k], la2[k], b[k], lb[k], wb[k], lb2[k], fl);
        mw += wgt;
    }
    if (mw == 0.0) return clamp(fl * (32.0 / 112.0), 0.0, 1.0);
    float mid = clamp(ms / mw, fl - 0.5, fl + 0.5);
    float sum = 0.0, wsum = 0.0;
    for (int k = 0; k < LINES; k++) {
        if (la[k] == lv && lb[k] == lv) continue;
        float wgt = 1.0 / (a[k] + b[k] + 1.0);
        wgt *= wgt;
        sum += wgt * ao_line(lv, a[k], la[k], wa[k], la2[k], b[k], lb[k], wb[k], lb2[k], mid);
        wsum += wgt;
    }
    return clamp(sum / wsum * (32.0 / 112.0), 0.0, 1.0);
}

// How much of the sun reaches a pixel, read at a place in the half-size target tcb_28: its .w is the shadow (the
// game's shadow map and, with ray tracing, the traced shadows), its .x the game's own term for surfaces turned away.
float sun_tap(vec2 uv) {
    vec4 p = textureLod(fp_t_tcb_28, uv, 0.0);
    return clamp(min(p.w, p.x * c13.m[33].z), 0.0, 1.0);
}

// The same with a soft edge. The target holds the shadows of the cel look: on or off, at half size, so the edge of a
// shadow that hair or an arm throws on the body is a staircase two pixels high, and smooth shading shows every step
// of it (the cel look hides them in its own hard edges). Near an edge the term is averaged over a disc of 4.5 texels
// of that target (31 taps, bell-shaped weights, this surface only: a tap further than 6 cm off in depth is another
// surface); away from edges, where six probes on the rim agree with the centre, the centre is the answer. Between the
// two the result fades from the centre to the average as the probes spread (0.01 to 0.05): a hard switch made a pixel
// jump between the two answers whenever the camera's jitter moved a probe across that threshold, which flickered.
// v0 is sun_tap(uv), z0 the pixel's view distance.
// With detailed character shadows (vk_hwrt.c vk_hwrt_char_draw) tcb_28 is as large as the picture and its shadow edges
// are soft already: there the centre is the answer.
bool sun_full() { return textureSize(fp_t_tcb_28, 0).x > textureSize(fp_t_tcb_12, 0).x; }
float soft_sun(vec2 uv, float v0, float z0) {
    if (sun_full()) return v0;
    vec2 th = 2.0 * c4.m[18].zw;
    const float R = 4.5;
    float lo = v0, hi = v0, probe[6];
    for (int k = 0; k < 6; k++) {
        float ang = float(k) * (6.2831853 / 6.0);
        probe[k] = sun_tap(uv + vec2(cos(ang), sin(ang)) * R * th);
        lo = min(lo, probe[k]); hi = max(hi, probe[k]);
    }
    if (hi - lo < 0.01) return v0;
    const int NR = 3;
    const int COUNT[NR] = int[NR](6, 10, 14);
    const float RAD[NR] = float[NR](1.5, 3.0, 4.5);
    const float WGT[NR] = float[NR](0.79, 0.39, 0.12);   // exp(-r^2 / (2 * 2.2^2))
    float sum = v0, wsum = 1.0;
    for (int ring = 0; ring < NR; ring++) {
        for (int k = 0; k < COUNT[ring]; k++) {
            float ang = (float(k) + 0.5 * float(ring)) * (6.2831853 / float(COUNT[ring]));
            vec2 at = uv + vec2(cos(ang), sin(ang)) * RAD[ring] * th;
            float z = fma(textureLod(fp_t_tcb_12, at, 0.0).x, c4.m[16].x, c4.m[14].x);
            float w = WGT[ring] * (1.0 - smoothstep(0.03, 0.06, abs(z - z0)));
            sum += w * sun_tap(at);
            wsum += w;
        }
    }
    return mix(v0, sum / wsum, smoothstep(0.01, 0.05, hi - lo));
}

// Whether the sun reaches a thin part (an ear) whose camera side faces away from it. Every screen term is dark on such
// a side, the shadows included (the part shades itself), so the answer is read from what lies just beyond the part on
// screen: with the sun behind the part, the pixels around it that are farther away show what stands between the part
// and the sun. Sky and sunlit ground there say the way is open, a wall in its own shadow says it is not. 12 taps on a
// ring about 18 cm out at the part's distance (taken at a field of view near 50 degrees); taps on nearer or equally
// near surfaces (the head, the hair) are skipped.
float thin_sun(vec2 uv, float z0) {
    vec2 th = 2.0 * c4.m[18].zw;
    float r = 0.18 / (max(z0, 0.1) * 0.93);
    float sum = 0.0, n = 0.0;
    for (int k = 0; k < 12; k++) {
        float ang = float(k) * (6.2831853 / 12.0);
        vec2 at = uv + vec2(cos(ang) * th.x / th.y, sin(ang)) * r;
        float z = fma(textureLod(fp_t_tcb_12, at, 0.0).x, c4.m[16].x, c4.m[14].x);
        if (z > z0 + 0.25) { sum += sun_tap(at); n += 1.0; }
    }
    return n > 0.0 ? sum / n : 0.0;
}

void main() {
    vec2 uv_full = in_uv.zw;
    vec2 uv_pix  = in_ray.xy;

    vec4 gnorm = texture(fp_t_tcb_A, uv_full);
    float d_raw = textureGather(fp_t_tcb_10, uv_pix).w;
    vec4 d_half = textureGather(fp_t_tcb_12, uv_pix);

    // Decode view-space normal and baked character AO from G-buffer normal.xyz
    int nz_bits = int(round(gnorm.z * 255.0));
    float nx2y2 = dot(gnorm.xy, gnorm.xy);
    float root = sqrt(max(0.0, 1.0 - nx2y2));
    float sx = (nz_bits & 2) != 0 ? 2.0 : -2.0;
    float sy = (nz_bits & 1) != 0 ? 2.0 : -2.0;
    vec3 N = normalize(vec3(gnorm.x * root * sx, gnorm.y * root * sy, fma(nx2y2, -2.0, 1.0)));
    float char_ao = clamp(float(nz_bits & 224) * (1.0 / 112.0), 0.0, 1.0);   // stepped; smoothed below

    // Reconstruct view-space position, unit view vector (camera -> surface), and world-up axis
    float z_lin = fma(d_raw, c4.m[16].x, c4.m[14].x);
    vec3 vpos = vec3(in_ray.z * (-z_lin), in_ray.w * (-z_lin), -z_lin);
    vec3 V = vpos * inversesqrt(max(dot(vpos, vpos), 1e-12));

    // Baked occlusion below "open": rebuild the gradient between its levels over 4 cm of surface (in_ray.z is the view
    // ray's x, so its step from pixel to pixel times the distance is the width of a pixel on the surface)
    ivec2 ao_px = ivec2(uv_full * vec2(textureSize(fp_t_tcb_A, 0)));
    int ao_lv = ao_level(ao_px);
    float ray_dx = abs(dFdx(in_ray.z));   // outside the branch: a derivative needs uniform control flow
    // The surface's step per screen pixel (view space), for turning a direction on screen into one on the surface
    // (hair strands below).
    vec3 dp_dx = dFdx(vpos), dp_dy = dFdy(vpos);
    if (ao_lv < 4) {
        float px_m = abs(z_lin) * max(ray_dx, 1e-7);
        float r_px = clamp(0.04 / px_m, 0.0, 240.0);
        if (r_px >= 2.0) char_ao = smooth_char_ao(ao_px, uv_pix, ao_lv, z_lin, px_m, r_px);
    }
    vec3 world_up = normalize(c4.m[12].xyz + vec3(0.0, 1e-6, 0.0));

    // Depth-aware bilateral upsample coordinates for half-res lighting/shadow/fog targets (matches var_0/var_15)
    float depth_scale = c4.m[16].x / max(z_lin * c4.m[17].y, 1e-6);
    float wx = abs(d_half.x - d_raw) * depth_scale * 10.0;
    float wy = abs(d_half.y - d_raw) * depth_scale * 10.0;
    float wz = abs(d_half.z - d_raw) * depth_scale * 10.0;
    float ww = abs(d_half.w - d_raw) * depth_scale * 10.0;
    float dx = wx - wz;
    float dy = ww - wy;
    vec2 frac_h = fract(in_half.xy);
    vec2 uv_half = uv_pix + 2.0 * vec2(
        (clamp(dx + dy + frac_h.x, 0.0, 1.0) - frac_h.x) * c4.m[18].z,
        (clamp(-dx + dy + frac_h.y, 0.0, 1.0) - frac_h.y) * c4.m[18].w
    );

    // Sample albedo, half-res shadow/AO, local lights, fog, and character ambient tint
    vec4 galb = texture(fp_t_tcb_8, uv_full);
    vec3 pre28 = texture(fp_t_tcb_28, uv_half).xzw;   // x = AO/shadow, y(=z) = rim mask, z(=w) = sun shadow vis
    vec3 pre2C = texture(fp_t_tcb_2C, uv_half).yzw;   // x(=y) = shadow mask, y(=z) = SSAO, z(=w) = fog trans
    vec3 pre_diff = texture(fp_t_tcb_40, vec3(uv_half, 0.0)).xyz;
    vec3 fog_in = texture(fp_t_tcb_2A, uv_half).xyz;
    float env_m = texture(fp_t_tcb_1E, uv_pix).z * c9.m[81].w;

    // Character sky / cave / interior ambient color (location 5 tinted by tcb_1E)
    vec3 amb = mix(in_amb.rgb, in_amb.rgb * c9.m[81].rgb, env_m);

    float ssao = pre2C.y;
    float fog_t = pre2C.z;

    // Smooth sun visibility (without TotK's hard `(x - 0.35) * 8.0` cel shadow step). tcb_2C.y is not a shadow mask:
    // it is the game's own half-size lighting of the pixel for the cel look (the sun's angle on the surface, shadows
    // and, on hair, the hair's highlight), blurred through a quarter-size copy. Multiplied into the sun it squared the
    // sun's angle, which this shader takes from the full-size normal, and printed the blur on the surface as soft dark
    // smudges. The shadows are in tcb_28.w. Of the term only its dark end stays, as a guard where it says that no sun
    // reaches the pixel at all.
    if (sun_full()) pre28.z = textureLod(fp_t_tcb_28, uv_pix, 0.0).w;
    // On skin (material type 12, see type_f below) both of the game's terms bring its shadow map's coarse shadow along,
    // which would lie beside the traced one as a second, blurred shadow. Up to where the traced detail fades out
    // (hwrt_char_trace.comp fade) its answer stands alone there: it has the map's shadow of the world in it, and the sun's
    // angle comes from the normal below. Hair keeps the terms: without them light breaks through its strands in stripes.
    bool on_skin = abs(gl_FragCoord.z * 255.0 - 223.5) < 2.4;
    float traced = sun_full() && on_skin ? 1.0 - smoothstep(18.0, 28.0, z_lin) : 0.0;
    float sun_hard = clamp(min(pre28.z, mix(pre28.x * c13.m[33].z, 1.0, traced)), 0.0, 1.0);
    float sun_vis = soft_sun(uv_half, sun_hard, z_lin) * mix(smoothstep(0.0, 0.10, pre2C.x), 1.0, traced);

    // Direct sun vectors
    float sun_scale = c13.m[2].w;
    vec3 L_raw = c9.m[4].xyz;
    vec3 L_scaled = L_raw * sun_scale;
    float NdotL_raw = dot(N, -L_scaled);
    float NdotL = clamp(NdotL_raw, 0.0, 1.0);
    float NdotV = clamp(dot(N, -V), 0.0, 1.0);

    vec3 H_raw = V + L_raw;
    vec3 H = H_raw * inversesqrt(max(dot(H_raw, H_raw), 1e-12)) * sun_scale;
    float NdotH = clamp(dot(N, -H), 0.0, 1.0);
    float NdotH2 = NdotH * NdotH;
    float LdotH = clamp(dot(L_scaled, H), 0.0, 1.0);

    // Metallic & subsurface from G-buffer albedo.w
    int aw_bits = int(round(galb.w * 255.0));
    float m_val = float(aw_bits & 248) * (1.0 / 248.0);
    float is_sss = float(aw_bits & 2) * 0.5;
    float sss = m_val * is_sss;
    float metallic = m_val * (1.0 - is_sss);

    // Material type of this draw. The game draws the character composite once per material type, each draw at its
    // own depth with an equal test against a depth copy that holds the pixel's type, so the fragment depth names the
    // type: depth * 255 = 8 * type + 127.5 (measured on 1.2.1 on the ZGW player model: 8 to 10 cloth, wood and metals, hair 11,
    // skin 12, eyes 13). A depth outside that row (a draw without the type test) leaves all three flags clear and the
    // shading falls back to what the G-buffer alone tells.
    float type_f = (gl_FragCoord.z * 255.0 - 127.5) * 0.125;
    float hair = abs(type_f - 11.0) < 0.3 ? 1.0 : 0.0;
    float skin_type = abs(type_f - 12.0) < 0.3 ? 1.0 : 0.0;
    float typed = (type_f > 7.7 && type_f < 13.3) ? 1.0 : 0.0;

    // Roughness from G-buffer normal.w (bits 2..7 = smoothness)
    int nw_bits = int(round(gnorm.w * 255.0));
    float rough = clamp(fma(float(nw_bits & 252), -0.004, 1.0), 0.08, 1.0);
    // The character smoothness channel carries painted highlight strokes. On
    // unmarked dielectrics these turn into stripes in both GGX and the grazing
    // environment reflection. Use a satin response and keep tagged materials'
    // original smoothness, including metal trim and subsurface materials. Full smoothness (252) is the eyes' (and
    // nails'): no stroke reaches it on ZGW's or the game's skin, so it keeps its gloss and the eyes stay wet.
    if (m_val == 0.0 && is_sss == 0.0 && (nw_bits & 252) != 252) rough = 0.78;
    // Hair carries the eyes' full smoothness, which as a mirror makes it look like moulded plastic. Its gloss comes
    // from the strand highlights below instead; what is left of the plain lobe is broad. Skin gets the soft, wide
    // sheen of real skin in place of the satin of cloth.
    // Hair also carries a mask in albedo.w bits 3..7 (the game's angel-ring highlight), the bits that mean metallic on
    // other surfaces. Read as metallic they take the diffuse light away (1 - metallic) along the ring and leave dark
    // grey bands across the hair. Hair is never metal or subsurface-marked: both are cleared.
    if (hair > 0.0) {
        rough = 0.75;
        metallic = 0.0;
        sss = 0.0;
    }
    else if (skin_type > 0.0 && (nw_bits & 252) != 252) rough = 0.60;
#ifdef MATERIAL_LAYER
    // Slots 0 and 3 use the same pixel grid. Preserve the eyes, hair and nail highlights.
    MatProfile hp = material_profile_lut(fp_t_matl_lut, 18 << 3, 0.75, 0.0);
    MatProfile skp = material_profile_lut(fp_t_matl_lut, 6 << 3, 0.60, 0.0);
    if (hair > 0.0) {
        rough = hp.rough;
        metallic = 0.0;
        sss = 0.0;
    } else if (skin_type > 0.0 && (nw_bits & 252) != 252) {
        rough = skp.rough;
    }
    // Preserve eyes (type 13), hair (type 11), and glossy nails on skin draws (skin_type + smoothness 252).
    // Never clear outfit marks at smoothness 252: many glossy satin/silk/latex/gem outfit _Spm maps peak at
    // 252..255 alongside high metallic bits, and clearing mark turns those highlights into dark grey chrome.
    int mark = int(round(texelFetch(fp_t_class, ao_px, 0).b * 255.0));
    if (hair > 0.0 || abs(type_f - 13.0) < 0.3 || (skin_type > 0.0 && (nw_bits & 252) == 252)) mark = 0;
    int kind = material_kind(mark);
    // A type of item without a material of its own: where the painted smoothness was replaced above, the type's gloss
    // starts from that satin; elsewhere the smoothness itself was changed as it was drawn (vk_itemtype.c gloss_spirv).
    if (material_item_mark(mark) && skin_type == 0.0 && m_val == 0.0 && is_sss == 0.0 && (nw_bits & 252) != 252)
        rough = material_item_rough(rough, material_item_gloss(fp_t_matl_lut, mark));
    MatProfile mp = material_profile_lut(fp_t_matl_lut, mark, rough, metallic);
    if (mark != 0) rough = mp.rough;
    if (kind != 0) {
        metallic = mp.metallic;
        sss = (kind == 6 || kind == 7) ? sss : 0.0;
    }
#endif
    float one_minus_m = 1.0 - metallic;
    float a = clamp(rough * rough + 0.01, 0.0, 1.0);
    float a2 = a * a;
    float k = rough * 0.5 + 0.5;
    k = k * k * 0.5;
    float d_denom = fma(NdotH2, a2, -NdotH2) + 1.0;
    float g_v = fma(NdotV, d_denom * (1.0 - k), d_denom * k);
    float g_l = fma(NdotL, d_denom * (1.0 - k), d_denom * k);

    // Smooth 3D hemisphere ambient lighting (preserves cave/shadow exposure with smooth form shading)
    float hemi = dot(N, world_up) * 0.5 + 0.5;
    // Hair keeps more light in its own occlusion: layered strands read as deep creases to the occlusion pass, and
    // without the cel look's threshold to hide that, shaded hair went nearly black.
    float amb_ao = mix(mix(0.65, 0.80, hair), 1.0, char_ao) * mix(0.75, 1.0, clamp(pre28.x, 0.0, 1.0));
    vec3 amb_diff = amb * mix(0.68, 1.32, hemi) * amb_ao;

    // Skin: the game marks no character skin as subsurface (a frame dump of Zelda: skin albedo.a is 4 or 5), so skin is
    // found by colour among the unmarked pixels: linear albedo with green/red below about 0.6 and blue/red below about
    // 0.55 (skin measures 0.47 and 0.24; blonde hair 0.75, eyebrows 0.83 stay out). Full smoothness (eyes) stays out.
    float plain = (m_val == 0.0 && is_sss == 0.0 && (nw_bits & 252) != 252) ? 1.0 : 0.0;
    float g_r = galb.g / max(galb.r, 1e-4);
    float b_r = galb.b / max(galb.r, 1e-4);
    float skin = plain * (1.0 - smoothstep(0.56, 0.66, g_r)) * (1.0 - smoothstep(0.50, 0.60, b_r)) *
                 smoothstep(0.02, 0.05, galb.r);
    // With the draw's type known, the type decides: skin of any colour counts, cloth of a skin colour does not.
    skin = mix(skin, skin_type * plain, typed);
#ifdef MATERIAL_LAYER
    if (kind != 0) skin = (kind == 6 || kind == 7) ? 1.0 : 0.0;
    // Unmapped character skin (no skin map, or NPC skin) also picks up the live Skin row from the Materials menu.
    if (skin > 0.0 && kind == 0 && (nw_bits & 252) != 252) mp = skp;
#endif

    // Colour of the light that skin scatters: the skin's own hue, scaled so its strongest channel is 1. Light that
    // travels under the surface is filtered by the same pigments that colour it, so pale human skin scatters red
    // (its hue is about 1, 0.47, 0.24), dark skin a deep brown, grey-green or blue-grey skin its own cool hue. The hue
    // comes from the pixel and four neighbours 4 pixels away, skipping a neighbour much darker or brighter than the
    // pixel (an edge, hair, cloth), so a painted mark or a tattoo does not colour the light. Near black there is no
    // reliable hue and it goes neutral.
    vec3 sk_hue = vec3(1.0);
    float sk_lum = 0.0;
    if (skin > 0.0 || hair > 0.0) {
        vec2 px4 = 4.0 / vec2(textureSize(fp_t_tcb_8, 0));
        float l0 = dot(galb.rgb, vec3(0.2126, 0.7152, 0.0722));
        vec3 sum = galb.rgb * 2.0;
        float wsum = 2.0;
        vec2 offs[4] = vec2[4](vec2(px4.x, 0.0), vec2(-px4.x, 0.0), vec2(0.0, px4.y), vec2(0.0, -px4.y));
        for (int i = 0; i < 4; i++) {
            vec3 a = texture(fp_t_tcb_8, uv_full + offs[i]).rgb;
            float la = dot(a, vec3(0.2126, 0.7152, 0.0722));
            float w = (la > l0 * 0.5 && la < l0 * 2.0) ? 1.0 : 0.0;
            sum += a * w;
            wsum += w;
        }
        vec3 avg = sum / wsum;
        sk_lum = dot(avg, vec3(0.2126, 0.7152, 0.0722));
        float mx = max(max(avg.r, avg.g), avg.b);
        sk_hue = mix(vec3(1.0), clamp(avg / max(mx, 1e-5), 0.0, 1.0), smoothstep(0.003, 0.015, mx));
    }

    // Smooth direct Lambertian diffuse (with subtle sunlit subsurface wrap on skin/cloth). On skin the sun wraps
    // past the terminator (light scattered under the surface, wrap 0.4) and the wrapped part takes the skin's
    // scatter colour.
    float sss_wrap = sss * 0.18;
    const float SKIN_WRAP = 0.4;
    float wrap_l = clamp((NdotL_raw + SKIN_WRAP) / (1.0 + SKIN_WRAP), 0.0, 1.0);
    // Hair is a volume of strands, not a shell: light scattered between strands reaches well past the terminator
    // (wrap 0.5), and that part takes the hair's colour (below).
    const float HAIR_WRAP = 0.5;
    float wrap_h = clamp((NdotL_raw + HAIR_WRAP) / (1.0 + HAIR_WRAP), 0.0, 1.0);
    float n_l = mix(mix(NdotL, wrap_l, skin), wrap_h, hair);
    // Light that has passed through other strands before it leaves is filtered by them: the wrapped part of hair, past
    // the terminator, keeps the hair's colour deep (dark gold, dark violet) instead of going grey.
    float band_h = hair * max(wrap_h - NdotL, 0.0);
    float ao_d = mix(mix(0.40, 0.70, hair), 1.0, char_ao);
    float diff_term = sun_vis * n_l * ao_d;
    float diff_sun = diff_term + (1.0 - diff_term) * sss_wrap * sun_vis;
    // the scattered band, wrap minus plain Lambert, in the scatter colour: the channels the skin absorbs lose part
    // of it. Dark skin shows less of it: melanin above the scattering layer absorbs much of what comes back out.
    float band = skin * sun_vis * ao_d * max(wrap_l - NdotL, 0.0);
    band *= mix(0.65, 1.0, smoothstep(0.03, 0.20, sk_lum));
#ifdef MATERIAL_LAYER
    band *= mp.sss_boost;
#endif
    vec3 diff_sun_rgb = vec3(diff_sun) - band * (vec3(1.0) - sk_hue);
    diff_sun_rgb -= (sun_vis * ao_d * band_h) * (vec3(1.0) - sk_hue);

    // Smooth GGX direct specular with Schlick Fresnel
    float one_m_lh = 1.0 - LdotH;
    float f5 = one_m_lh * one_m_lh;
    f5 = f5 * f5 * one_m_lh;
    float sun_s4 = sun_scale * sun_scale;
    sun_s4 = sun_s4 * sun_s4;
    float spec_vis = sun_vis * c13.m[1].x * (1.0 - sss);
    float ggx = (NdotL * spec_vis * sun_s4) * a2 / max(g_v * g_l, 1e-6);

#ifdef MATERIAL_LAYER
    vec3 F0 = mix(vec3((kind != 0 || skin > 0.0) ? mp.f0 : 0.04), galb.rgb, metallic);
#else
    vec3 F0 = mix(vec3(0.04), galb.rgb, metallic);
    F0 = mix(F0, vec3(0.028), skin);
#endif
    vec3 F = mix(F0, vec3(1.0), f5);
    vec3 sun_col = c9.m[5].rgb * c13.m[0].rgb;

    // Smooth hemisphere environment specular (gives metallic trim, armor & weapons smooth IBL in caves/shadows)
    vec3 R = reflect(V, N);
    float refl_hemi = dot(R, world_up) * 0.5 + 0.5;
    float one_m_nv = 1.0 - NdotV;
    float fv5 = one_m_nv * one_m_nv;
    fv5 = fv5 * fv5 * one_m_nv;
    vec3 F_env = F0 + (max(vec3(1.0 - rough), F0) - F0) * fv5;
    vec3 env_spec = F_env * amb * mix(0.55, 1.50, refl_hemi) * (1.0 - rough * 0.50) * amb_ao;

    // Skin: where the model's baked occlusion darkens the ambient light (nostrils, under the chin, between fingers),
    // the light that is left has bounced off skin and takes a little of its colour (pale skin: about 1, 0.80, 0.65).
    float skin_occ = skin * (1.0 - char_ao);
    amb_diff *= mix(vec3(1.0), pow(sk_hue, vec3(0.3)), skin_occ);
    // Hair: under the top layer (where the baked occlusion is dark) the light has crossed many strands and carries
    // their colour.
    amb_diff *= mix(vec3(1.0), pow(sk_hue, vec3(0.6)), hair * (1.0 - char_ao));

    // Hair: strand highlights (Kajiya-Kay, two lobes after Scheuermann). A strand reflects light into a cone around
    // its own direction, so the highlight is a band across the strands, not a spot. The G-buffer has no tangent, so the
    // strand direction is read from the hair's texture: its painted strands are lines, and across a 5x5 patch (2-pixel
    // steps) the brightness changes most across them. The structure tensor of that patch gives the line direction on
    // screen and how clearly the patch has one (coherence); dp_dx/dp_dy turn it into a direction on the surface. Where
    // the texture shows no direction (plain hair), the strands are taken to hang down the head (world down projected
    // onto the surface), which holds for the sides and back. On the crown with a plain texture neither exists and the
    // broad plain lobe stays. Lobe 1 is the light's colour and narrow, shifted toward the tip; lobe 2 is wider, takes
    // the hair's colour and is shifted toward the root. Both are kept low: hair is a matte mass of strands, and a
    // strong white band over it reads as plastic.
    vec3 hair_spec = vec3(0.0);
    float aniso = 0.0;
    if (hair > 0.0) {
        vec3 t0 = N * dot(N, world_up) - world_up;
        float tl = length(t0);
        vec3 T_down = t0 / max(tl, 1e-4);
        float a_down = smoothstep(0.20, 0.60, tl);

        vec2 px2 = 2.0 / vec2(textureSize(fp_t_tcb_8, 0));
        float lu[25];
        for (int j = 0; j < 5; j++)
            for (int i = 0; i < 5; i++)
                lu[j * 5 + i] = dot(texture(fp_t_tcb_8, uv_full + vec2(i - 2, j - 2) * px2).rgb, vec3(0.2126, 0.7152, 0.0722));
        float jxx = 0.0, jxy = 0.0, jyy = 0.0;
        for (int j = 1; j < 4; j++)
            for (int i = 1; i < 4; i++) {
                float gx = lu[j * 5 + i + 1] - lu[j * 5 + i - 1];
                float gy = lu[(j + 1) * 5 + i] - lu[(j - 1) * 5 + i];
                jxx += gx * gx; jxy += gx * gy; jyy += gy * gy;
            }
        float tr = jxx + jyy;
        float dif = sqrt((jxx - jyy) * (jxx - jyy) + 4.0 * jxy * jxy);
        float coh = dif / max(tr, 1e-8);
        // relative to the hair's brightness, so dark hair with faint strands counts as well as blonde
        float l0 = max(lu[12], 0.02);
        float strength = sqrt(tr) / l0;
        float a_tex = smoothstep(0.35, 0.70, coh) * smoothstep(0.15, 0.45, strength);
        // the strands run across the gradient: the eigenvector of the smaller eigenvalue
        float th = 0.5 * atan(2.0 * jxy, jxx - jyy);
        vec2 sd = vec2(-sin(th), cos(th));
        vec3 T_tex = sd.x * dp_dx + sd.y * dp_dy;
        T_tex -= N * dot(N, T_tex);
        float ttl = length(T_tex);
        a_tex *= ttl > 1e-7 ? 1.0 : 0.0;
        T_tex /= max(ttl, 1e-12);
        // A line has no sign: point the texture's direction down the head like the fallback, so the shifts toward
        // tip and root agree.
        if (dot(T_tex, T_down) < 0.0 || (a_down < 0.01 && dot(T_tex, world_up) > 0.0)) T_tex = -T_tex;
        vec3 T = normalize(mix(T_down * a_down + 1e-4 * T_tex, T_tex, a_tex));
        aniso = max(a_down, a_tex);

        vec3 Hn = -H_raw * inversesqrt(max(dot(H_raw, H_raw), 1e-12));
        vec3 T1 = normalize(T - N * 0.10);
        vec3 T2 = normalize(T + N * 0.14);
        float th1 = dot(T1, Hn), th2 = dot(T2, Hn);
        float k1 = smoothstep(-1.0, 0.0, th1) * pow(sqrt(max(1.0 - th1 * th1, 0.0)), 100.0);
        float k2 = smoothstep(-1.0, 0.0, th2) * pow(sqrt(max(1.0 - th2 * th2, 0.0)), 16.0);
        vec3 tint = sqrt(clamp(galb.rgb, 0.0, 1.0));
        float lit_side = smoothstep(-0.15, 0.35, NdotL_raw) * sun_vis * mix(0.5, 1.0, char_ao) * clamp(sun_scale, 0.0, 1.0);
#ifdef MATERIAL_LAYER
        float h_k1 = hp.coat_rough;
        float h_k2 = hp.coat;
        float h_ka = hp.coat * 0.67;
        float h_back = hp.sss_boost;
        float h_sheen = hp.sheen;
        float h_ggx = hp.sheen * 1.25;
#else
        float h_k1 = 0.015;
        float h_k2 = 0.12;
        float h_ka = 0.08;
        float h_back = 0.55;
        float h_sheen = 0.08;
        float h_ggx = 0.10;
#endif
        hair_spec = (h_k1 * k1 + h_k2 * k2 * tint) * sun_col * lit_side;
        // The same band from the sky's light, which comes from above: it keeps hair from going flat in shade.
        vec3 Ha_raw = world_up - V;
        vec3 Ha = Ha_raw * inversesqrt(max(dot(Ha_raw, Ha_raw), 1e-12));
        float tha = dot(T2, Ha);
        float ka = pow(sqrt(max(1.0 - tha * tha, 0.0)), 8.0);
        hair_spec += h_ka * ka * tint * amb * amb_ao * clamp(hemi * 1.4, 0.0, 1.0);
        hair_spec *= aniso;
        // Light from behind passes through the hair and leaves in its colour, strongest at the thin edge and still
        // a little across the whole mass. It is scattering, not a reflection, so it needs no strand direction.
        float back = clamp(dot(L_scaled, -V), 0.0, 1.0);
        back *= back;
        float edge = mix(0.25, 1.0, one_m_nv * one_m_nv);
        hair_spec += h_back * back * edge * (tint * tint) * sun_col * sun_vis * clamp(sun_scale, 0.0, 1.0);
        // The grazing sheen takes the hair's colour and stays very low: a bright film over the colour reads as
        // plastic. The plain sun lobe stays faint only where the strands have no direction.
        env_spec *= h_sheen * tint;
        ggx *= h_ggx * (1.0 - aniso);
    }

    // Skin reflects in two layers: most of the light in a broad, soft lobe (the surface as a whole), a little in a tight
    // one (the thin film of oil and moisture on top). One lobe at the skin's roughness gives either a plastic hot spot or
    // no shine at all. The tight lobe is weighted by how oily the spot is, read from its roughness (the material
    // layer's skin map makes nose, forehead and lips less rough), so the T-zone and lips get the small sharp shine and
    // cheeks, arms and legs almost none. Total energy stays close to the single lobe's.
    if (skin > 0.0 && hair == 0.0) {
        float rs = max(rough * 0.65, 0.30);
        float as2 = rs * rs + 0.01;
        as2 *= as2;
        float ks = rs * 0.5 + 0.5;
        ks = ks * ks * 0.5;
        float dds = fma(NdotH2, as2, -NdotH2) + 1.0;
        float gvs = fma(NdotV, dds * (1.0 - ks), dds * ks), gls = fma(NdotL, dds * (1.0 - ks), dds * ks);
        float ggx_s = (NdotL * spec_vis * sun_s4) * as2 / max(gvs * gls, 1e-6);
        float oil = clamp((0.70 - rough) * 5.0, 0.15, 1.0);
        ggx = mix(ggx, 0.85 * ggx + 0.05 * oil * ggx_s, skin);
    }
    vec3 diff_light = (amb_diff + diff_sun_rgb * sun_col + pre_diff) * one_minus_m;
    vec3 spec_light = (0.25 * ggx) * F * sun_col + env_spec + hair_spec;
#ifdef MATERIAL_LAYER
    // Thin skin (ears, the wings of the nose, fingers): with the sun behind it, light passes through and leaves on the
    // camera's side in the colour of the skin it crossed (red through pale human skin). The view is compared with the way to the sun bent a little
    // toward the surface normal, so the glow sits on the rims and fades as the sun leaves the line of sight (after
    // Barre-Brisebois and Bouchard, "Approximating translucency for a fast, cheap and convincing subsurface scattering
    // look", GDC 2011). Whether the sun reaches the part at all comes from thin_sun: every term at the pixel itself is
    // dark on a side that faces away from the sun.
    if (kind == 7) {
        vec3 Lt = normalize(-L_raw + N * 0.35);
        float through = clamp(dot(V, Lt), 0.0, 1.0);
        through *= through * through;
        through *= through;
        float shade = thin_sun(uv_half, z_lin);
        float rim = mix(0.45, 1.0, one_m_nv);
        diff_light += (0.24 * mp.sss_boost * through * rim * shade * ao_d) * pow(sk_hue, vec3(1.1)) * sun_col;
    }
    // Subtle organic subsurface wrap for ivory/bone and other non-skin materials with sss_boost > 0.
    if (skin == 0.0 && mp.sss_boost > 0.0) {
        float bwrap = clamp((NdotL + 0.35) / 1.35, 0.0, 1.0) - clamp(NdotL, 0.0, 1.0);
        diff_light += (mp.sss_boost * max(bwrap, 0.0) * spec_vis * sun_s4) * vec3(1.0, 0.90, 0.78) * sun_col;
    }
    // Dual-lobe GGX clearcoat (wet surfaces, latex, scales, gems, glass, polished leather/plastic).
    if (mp.coat > 0.0) {
        float cr = mp.coat_rough;
        float ca = clamp(cr * cr + 0.004, 0.0, 1.0);
        float ca2 = ca * ca;
        float ck = cr * 0.5 + 0.5;
        ck = ck * ck * 0.5;
        float cd = fma(NdotH2, ca2, -NdotH2) + 1.0;
        float cgv = fma(NdotV, cd * (1.0 - ck), cd * ck);
        float cgl = fma(NdotL, cd * (1.0 - ck), cd * ck);
        float cggx = (NdotL * spec_vis * sun_s4) * ca2 / max(cgv * cgl, 1e-6);
        float cF = mix(0.04, 1.0, f5);
        float cF_env = 0.04 + (max(1.0 - cr, 0.04) - 0.04) * fv5;
        vec3 c_env = vec3(cF_env) * amb * mix(0.55, 1.50, refl_hemi) * (1.0 - cr * 0.50) * amb_ao;
        spec_light = spec_light * (1.0 - 0.25 * mp.coat * cF) + mp.coat * ((0.25 * cggx) * cF * sun_col + 0.65 * c_env);
    }
    // Unified grazing sheen (silk, fur/velvet, cloth micro-fuzz, scales, latex/glass/gem/wet rim).
    if (mp.sheen > 0.0) {
        float g_edge = pow(max(one_m_nv, 0.0), mp.sheen_pow);
        vec3 s_col = mix(vec3(1.0), sqrt(max(galb.rgb, vec3(0.0))), mp.sheen_tint);
        vec3 s_light = mp.sheen_tint > 0.5 ? (sun_col * diff_term + amb_diff) : (sun_col + amb_diff);
        spec_light += (mp.sheen * g_edge) * s_col * s_light;
    }
    // Wet darkening / diffuse brightness (including Hair row).
    diff_light *= hair > 0.0 ? hp.diff_mul : mp.diff_mul;
#endif
    vec3 lit = (galb.rgb * diff_light + spec_light) * fog_t + fog_in;
#ifdef MATERIAL_LAYER
    float em = hair > 0.0 ? hp.emissive : mp.emissive;
    if (em > 0.0) lit += galb.rgb * em * fog_t;
#endif

    // Height/exposure fade & shadow saturation curve (exact match to var_0 / var_15)
    float world_y = dot(vpos, c4.m[12].xyz) + c4.m[12].w;
    float h_fade = clamp(fma(world_y, c9.m[47].x, c9.m[47].y), 0.0, 1.0);
    // The same for the game's screen-space occlusion on hair, which the curve below applies twice (brightness and
    // saturation): a floor of 0.6 keeps hair in shade from being crushed to a quarter of its light.
    ssao = mix(ssao, max(ssao, 0.6), hair);
    float ssao_b = fma(ssao, 0.5, 0.5);
    float exp_mul = fma(fma(h_fade, c9.m[47].z, -h_fade), ssao_b, ssao_b);
    float sat = fma(ssao, 0.8, 0.2);
    float cmax = max(lit.z, max(lit.x, lit.y));
    float cmax2 = cmax * cmax;
    vec3 final_rgb = exp_mul * fma(lit - cmax2, vec3(sat), vec3(cmax2));

    float alpha = float(aw_bits & 1) * fog_t * fog_t;
#ifdef MATERIAL_DEBUG
    if (mark != 0) {
        vec3 dbg = vec3(0.5);
        if (kind == 1) dbg = vec3(0.08, 0.25, 0.90);       // cloth: blue
        else if (kind == 2) dbg = vec3(0.75, 0.28, 0.02);  // leather: orange
        else if (kind == 3) dbg = vec3(0.88, 0.12, 0.45);  // silk: pink
        else if (kind == 4) dbg = vec3(0.95, 0.70, 0.03);  // metal: yellow
        else if (kind == 5) dbg = vec3(0.08, 0.65, 0.20);  // fur: green
        else if (kind == 6) dbg = vec3(0.90, 0.50, 0.35);  // skin: peach
        else if (kind == 7) dbg = vec3(0.90, 0.10, 0.10);  // thin skin: red
        else if (kind == 8) dbg = vec3(0.28, 0.32, 0.40);  // rubber: slate
        else if (kind == 9) dbg = vec3(0.60, 0.10, 0.90);  // latex: purple
        else if (kind == 10) dbg = vec3(0.15, 0.75, 0.85); // plastic: sky cyan
        else if (kind == 11) dbg = vec3(0.95, 0.20, 0.80); // gem: magenta-violet
        else if (kind == 12) dbg = vec3(0.60, 0.95, 1.00); // glass: ice white-cyan
        else if (kind == 13) dbg = vec3(0.05, 0.58, 0.48); // scales: emerald teal
        else if (kind == 14) dbg = vec3(0.10, 0.45, 0.95); // wet: glossy azure
        else if (kind == 15) dbg = vec3(0.55, 0.53, 0.50); // stone: cool grey
        else if (kind == 16) dbg = vec3(0.88, 0.84, 0.72); // bone: warm ivory
        else if (kind == 17) dbg = vec3(1.00, 0.98, 0.55); // emissive: bright cream
        float sh = 0.35 + 0.65 * clamp(NdotL * 0.75 + 0.25, 0.0, 1.0);
        final_rgb = dbg * sh;
    }
#endif
    out_color = vec4(final_rgb, alpha);
}
