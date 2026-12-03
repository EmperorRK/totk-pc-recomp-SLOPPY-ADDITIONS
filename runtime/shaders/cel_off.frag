#version 450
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

layout(binding = 10, std140) uniform fp_c4  { vec4 m[4096]; } c4;    // camera / projection
layout(binding = 11, std140) uniform fp_c13 { vec4 m[4096]; } c13;   // shading params
layout(binding = 12, std140) uniform fp_c9  { vec4 m[4096]; } c9;    // sun / environment / fog

layout(location = 0) in vec4 in_ray;   // xy = full uv, zw = view ray xy
layout(location = 2) in vec4 in_half;  // xy = half-res pixel coords
layout(location = 4) in vec4 in_uv;    // zw = full uv
layout(location = 5) in vec4 in_amb;   // character hemisphere / cave / sky ambient light
layout(location = 0) out vec4 out_color;

void main() {
    vec2 uv_full = in_uv.zw;
    vec2 uv_pix  = in_ray.xy;

    vec4 gnorm = texture(fp_t_tcb_A, uv_full);
    float d_raw = textureGather(fp_t_tcb_10, uv_pix).w;
    vec4 d_half = textureGather(fp_t_tcb_12, uv_pix);

    // Decode view-space normal and baked character AO from G-buffer normal.xyz
    int nz_bits = int(trunc(gnorm.z * 255.0));
    float nx2y2 = dot(gnorm.xy, gnorm.xy);
    float root = sqrt(max(0.0, 1.0 - nx2y2));
    float sx = (nz_bits & 2) != 0 ? 2.0 : -2.0;
    float sy = (nz_bits & 1) != 0 ? 2.0 : -2.0;
    vec3 N = normalize(vec3(gnorm.x * root * sx, gnorm.y * root * sy, fma(nx2y2, -2.0, 1.0)));
    float char_ao = clamp(float(nz_bits & 224) * (1.0 / 112.0), 0.0, 1.0);

    // Reconstruct view-space position, unit view vector (camera -> surface), and world-up axis
    float z_lin = fma(d_raw, c4.m[16].x, c4.m[14].x);
    vec3 vpos = vec3(in_ray.z * (-z_lin), in_ray.w * (-z_lin), -z_lin);
    vec3 V = vpos * inversesqrt(max(dot(vpos, vpos), 1e-12));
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

    // Smooth sun visibility (without TotK's hard `(x - 0.35) * 8.0` cel shadow step)
    float sun_vis = clamp(min(pre28.z, pre28.x * c13.m[33].z), 0.0, 1.0) * pre2C.x;

    // Direct sun vectors
    float sun_scale = c13.m[2].w;
    vec3 L_raw = c9.m[4].xyz;
    vec3 L_scaled = L_raw * sun_scale;
    float NdotL = clamp(dot(N, -L_scaled), 0.0, 1.0);
    float NdotV = clamp(dot(N, -V), 0.0, 1.0);

    vec3 H_raw = V + L_raw;
    vec3 H = H_raw * inversesqrt(max(dot(H_raw, H_raw), 1e-12)) * sun_scale;
    float NdotH = clamp(dot(N, -H), 0.0, 1.0);
    float NdotH2 = NdotH * NdotH;
    float LdotH = clamp(dot(L_scaled, H), 0.0, 1.0);

    // Roughness from G-buffer normal.w (bits 2..7 = smoothness)
    int nw_bits = int(trunc(gnorm.w * 255.0));
    float rough = clamp(fma(float(nw_bits & 252), -0.004, 1.0), 0.08, 1.0);
    float a = clamp(rough * rough + 0.01, 0.0, 1.0);
    float a2 = a * a;
    float k = rough * 0.5 + 0.5;
    k = k * k * 0.5;
    float d_denom = fma(NdotH2, a2, -NdotH2) + 1.0;
    float g_v = fma(NdotV, d_denom * (1.0 - k), d_denom * k);
    float g_l = fma(NdotL, d_denom * (1.0 - k), d_denom * k);

    // Metallic & subsurface from G-buffer albedo.w
    int aw_bits = int(trunc(galb.w * 255.0));
    float m_val = float(aw_bits & 248) * (1.0 / 248.0);
    float is_sss = float(aw_bits & 2) * 0.5;
    float sss = m_val * is_sss;
    float metallic = m_val * (1.0 - is_sss);
    float one_minus_m = 1.0 - metallic;

    // Smooth 3D hemisphere ambient lighting (preserves cave/shadow exposure with smooth form shading)
    float hemi = dot(N, world_up) * 0.5 + 0.5;
    float amb_ao = mix(0.65, 1.0, char_ao) * mix(0.75, 1.0, clamp(pre28.x, 0.0, 1.0));
    vec3 amb_diff = amb * mix(0.68, 1.32, hemi) * amb_ao;

    // Smooth direct Lambertian diffuse (with subtle sunlit subsurface wrap on skin/cloth)
    float sss_wrap = sss * 0.18;
    float diff_term = sun_vis * NdotL * mix(0.40, 1.0, char_ao);
    float diff_sun = diff_term + (1.0 - diff_term) * sss_wrap * sun_vis;

    // Smooth GGX direct specular with Schlick Fresnel
    float one_m_lh = 1.0 - LdotH;
    float f5 = one_m_lh * one_m_lh;
    f5 = f5 * f5 * one_m_lh;
    float sun_s4 = sun_scale * sun_scale;
    sun_s4 = sun_s4 * sun_s4;
    float spec_vis = sun_vis * c13.m[1].x * (1.0 - sss);
    float ggx = (NdotL * spec_vis * sun_s4) * a2 / max(g_v * g_l, 1e-6);

    vec3 F0 = mix(vec3(0.04), galb.rgb, metallic);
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

    vec3 diff_light = (amb_diff + diff_sun * sun_col + pre_diff) * one_minus_m;
    vec3 spec_light = (0.25 * ggx) * F * sun_col + env_spec;
    vec3 lit = (galb.rgb * diff_light + spec_light) * fog_t + fog_in;

    // Height/exposure fade & shadow saturation curve (exact match to var_0 / var_15)
    float world_y = dot(vpos, c4.m[12].xyz) + c4.m[12].w;
    float h_fade = clamp(fma(world_y, c9.m[47].x, c9.m[47].y), 0.0, 1.0);
    float ssao_b = fma(ssao, 0.5, 0.5);
    float exp_mul = fma(fma(h_fade, c9.m[47].z, -h_fade), ssao_b, ssao_b);
    float sat = fma(ssao, 0.8, 0.2);
    float cmax = max(lit.z, max(lit.x, lit.y));
    float cmax2 = cmax * cmax;
    vec3 final_rgb = exp_mul * fma(lit - cmax2, vec3(sat), vec3(cmax2));

    float alpha = float(aw_bits & 1) * fog_t * fog_t;
    out_color = vec4(final_rgb, alpha);
}
