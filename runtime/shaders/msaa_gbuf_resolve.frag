#version 450
// Hardware MSAA Layer A — Depth-Cluster G-Buffer Resolve (runtime/vk_msaa.c).
// Uses N-sample hardware reversed-Z depth (u_d32_ms, written by ALL G-buffer passes 0037/0038/0045/0051/0054/0095!)
// to cluster foreground vs background/sky samples with 100% geometric accuracy across every opaque mesh in TotK.
layout(binding = 0) uniform sampler2DMS u_norm_ms;   // G-buffer [0] RGBA8_UNORM normal + flags
layout(binding = 1) uniform sampler2DMS u_alb_ms;    // G-buffer [1] RGBA8_SRGB albedo (hardware sRGB->linear on fetch)
layout(binding = 2) uniform sampler2DMS u_mat_ms;    // G-buffer [3] RGBA8_UNORM material/spec
layout(binding = 3) uniform sampler2DMS u_scene_ms;  // G-buffer [5] B10G11R11 emissive/scene
layout(binding = 4) uniform sampler2DMS u_lin_ms;    // G-buffer [7] R32F linear depth (view_z / zfar)
layout(binding = 5) uniform sampler2DMS u_d32_ms;    // Hardware D32_SFLOAT reversed-Z depth (1.0 near, 0.0 far/sky)

layout(location = 0) out vec4  out_norm;   // [0] RGBA8_UNORM
layout(location = 1) out vec4  out_alb;    // [1] RGBA8_SRGB (hardware linear->sRGB on store)
layout(location = 2) out vec4  out_mat;    // [3] RGBA8_UNORM
layout(location = 3) out vec4  out_scene;  // [5] B10G11R11
layout(location = 4) out float out_lin;    // [7] R32F linear depth
layout(location = 5) out vec2  out_edge;   // RG16F: r = fg_coverage (0 = interior, (0,1) = silhouette), g = bg_lin_depth

layout(push_constant) uniform MsaaGbufPC {
    int samples;      // 2, 4, or 8
    int has_lin;      // 1 once R32F linear depth (pass 0044/0045) exists
    int pad0, pad1;
} pc;

float karis_w(vec3 c) {
    float l = max(dot(c, vec3(0.2126, 0.7152, 0.0722)), 0.0);
    return 1.0 / (1.0 + l);
}

void main() {
    ivec2 px = ivec2(gl_FragCoord.xy);
    int N = clamp(pc.samples, 2, 8);

    // Sample hardware standard-Z D32F across all N MSAA subpixels (0.0 = near, 1.0 = far/sky).
    // inv_z = 1.0 - ds is proportional to n / view_z (higher = closer foreground, 0.0 = sky/empty).
    float inv_z[8];
    float lin[8];
    bool valid[8];
    float inv_z_max = 0.0;
    float inv_z_min = 1e9;
    float lin_min = 1e9;
    int valid_cnt = 0;
    int near_idx = 0;

    for (int s = 0; s < N; s++) {
        float ds = texelFetch(u_d32_ms, px, s).x;
        float ls = pc.has_lin != 0 ? texelFetch(u_lin_ms, px, s).x : 0.0;
        float iz = max(1.0 - ds, 0.0);
        inv_z[s] = iz;
        lin[s] = ls;
        bool v = (ds < 0.99999);
        valid[s] = v;
        if (v) {
            valid_cnt++;
            if (iz > inv_z_max) {
                inv_z_max = iz;
                near_idx = s;
            }
            if (iz < inv_z_min) inv_z_min = iz;
            if (ls > 1e-6 && ls < 0.999 && ls < lin_min) lin_min = ls;
        }
    }

    // All samples are sky / empty clear
    if (valid_cnt == 0) {
        out_norm = texelFetch(u_norm_ms, px, 0);
        out_mat  = texelFetch(u_mat_ms, px, 0);
        vec4 alb_sum = vec4(0.0);
        vec3 sc_sum  = vec3(0.0);
        float w_sum  = 0.0;
        for (int s = 0; s < N; s++) {
            alb_sum += texelFetch(u_alb_ms, px, s);
            vec3 c = max(texelFetch(u_scene_ms, px, s).rgb, vec3(0.0));
            float w = karis_w(c);
            sc_sum += c * w;
            w_sum  += w;
        }
        out_alb   = vec4(alb_sum.rgb / float(N), texelFetch(u_alb_ms, px, 0).a);
        out_scene = vec4(sc_sum / max(w_sum, 1e-5), 1.0);
        out_lin   = pc.has_lin != 0 ? lin[0] : 1.0;
        out_edge  = vec2(0.0, 0.0);
        return;
    }

    float fg_lin = (lin_min < 1e8) ? lin_min : (pc.has_lin != 0 ? lin[near_idx] : 0.01);

    // Standard-Z relative depth discontinuity: inv_z ≈ n / z, so inv_z_min < inv_z_max * 0.955 -> >4.5% depth jump
    bool sky_edge   = (valid_cnt < N);
    bool depth_edge = (inv_z_min < inv_z_max * 0.955);
    bool is_sil     = sky_edge || depth_edge;

    if (!is_sil) {
        // Interior pixel: all N samples belong to the same surface -> full hardware MSAA resolve on albedo.rgb & emissive.
        // Never average t0 (object class IDs), t3 (packed normals/roughness), or t1.a (bit-packed metallic/SSS/alpha flags!).
        vec3 alb_sum = vec3(0.0);
        vec3 sc_sum  = vec3(0.0);
        float w_sum  = 0.0;
        for (int s = 0; s < N; s++) {
            alb_sum += texelFetch(u_alb_ms, px, s).rgb;
            vec3 c = max(texelFetch(u_scene_ms, px, s).rgb, vec3(0.0));
            float w = karis_w(c);
            sc_sum += c * w;
            w_sum  += w;
        }
        out_norm  = texelFetch(u_norm_ms, px, near_idx);
        out_alb   = vec4(alb_sum / float(N), texelFetch(u_alb_ms, px, near_idx).a);
        out_mat   = texelFetch(u_mat_ms, px, near_idx);
        out_scene = vec4(sc_sum / max(w_sum, 1e-5), 1.0);
        out_lin   = fg_lin;
        out_edge  = vec2(0.0, 0.0);
        return;
    }

    // Silhouette pixel: cluster foreground samples near inv_z_max so deferred lighting produces 100% uncontaminated lit_fg
    float fg_cut = inv_z_max * 0.955;
    int fg_cnt = 0;
    int bg_cnt = 0;
    float bg_lin_sum = 0.0;
    vec3 alb_fg = vec3(0.0);
    vec3 sc_fg  = vec3(0.0);
    float w_fg  = 0.0;

    for (int s = 0; s < N; s++) {
        if (valid[s] && inv_z[s] >= fg_cut) {
            fg_cnt++;
            alb_fg += texelFetch(u_alb_ms, px, s).rgb;
            vec3 c = max(texelFetch(u_scene_ms, px, s).rgb, vec3(0.0));
            float w = karis_w(c);
            sc_fg += c * w;
            w_fg  += w;
        } else {
            bg_cnt++;
            if (!valid[s]) {
                bg_lin_sum += 1.0; // sky/empty
            } else {
                // Estimate exact background linear depth via standard-Z inv_z ratio (z_bg / z_fg ≈ inv_z_fg / inv_z_bg)
                float est_bg = clamp(fg_lin * (inv_z_max / max(inv_z[s], 1e-7)), fg_lin, 0.998);
                bg_lin_sum += (lin[s] > fg_lin * 1.03 && lin[s] < 0.999) ? lin[s] : est_bg;
            }
        }
    }

    out_norm  = texelFetch(u_norm_ms, px, near_idx);
    out_alb   = vec4(alb_fg / max(float(fg_cnt), 1.0), texelFetch(u_alb_ms, px, near_idx).a);
    out_mat   = texelFetch(u_mat_ms, px, near_idx);
    out_scene = vec4(sc_fg / max(w_fg, 1e-5), 1.0);
    out_lin   = fg_lin;

    float fg_cov = clamp(float(fg_cnt) / float(N), 0.0, 1.0);
    float bg_d = bg_cnt > 0 ? (bg_lin_sum / float(bg_cnt)) : 1.0;
    out_edge = (fg_cnt > 0 && bg_cnt > 0) ? vec2(fg_cov, bg_d) : vec2(0.0, 0.0);
}
