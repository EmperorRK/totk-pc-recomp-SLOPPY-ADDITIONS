#version 450
// Hardware RT sun shadows applied inside the game's own sunlight term (runtime/vk_hwrt.c sunlight_apply).
//
// The half-resolution lighting pass writes the sun's visibility from the shadow maps into its first target's alpha (1 in
// the sun, 0 in shadow and underground), and the lighting composite multiplies only the direct sunlight by it
// (shaders/cel_off.frag, our copy of that composite, reads it as fp_t_tcb_28.w). This pass draws over that target with
// only alpha written and a MIN blend, so the result is min(shadow map, ray-traced visibility): the rays add shadows the
// shadow maps miss and never lift one the game drew. Where the trace has nothing to say (sky, beyond its range, faces
// turned from the sun) it returns 1 and the game's value stands, so the ambient light, textures and fog keep the game's
// look. Both images are half the scene's size on the same grid (the trace reads the full-res pixel at twice its own).
//
// The signal is filtered first with the 5x5 depth-aware Gaussian of hwrt_denoise.comp: four rays per pixel are too few
// to hand the composite raw, and the temporal pass is off by default (hwrt_temporal).
layout(binding = 0) uniform sampler2D u_rt;      // half-res RT signal: r = sun visibility (accumulated when temporal runs)
layout(binding = 1) uniform sampler2D u_depth;   // full-res R32F linear depth (z / zfar)

layout(push_constant) uniform HwrtSunlightPC {
    vec4 p;   // x: strength (0..1), y: debug, z: RT image width - 1, w: RT image height - 1
    vec4 q;   // x: zfar, y: full-res width - 1, z: full-res height - 1, w: 0
} pc;

layout(location = 0) out vec4 o_col;

void main() {
    ivec2 hlim = ivec2(pc.p.zw);
    ivec2 flim = ivec2(pc.q.yz);
    ivec2 hc = min(ivec2(gl_FragCoord.xy), hlim);
    float d0 = texelFetch(u_depth, min(hc * 2, flim), 0).x;
    float vis = 1.0;
    if (d0 > 0.0 && d0 < 0.999) {
        float z0 = d0 * pc.q.x;
        float inv_dz = 1.0 / (z0 * 0.022 + 0.035);
        const float gw[3] = float[3](1.0, 0.6065, 0.1353);
        float acc = 0.0, wsum = 0.0;
        for (int dy = -2; dy <= 2; dy++) {
            for (int dx = -2; dx <= 2; dx++) {
                ivec2 q = clamp(hc + ivec2(dx, dy), ivec2(0), hlim);
                float dq = texelFetch(u_depth, min(q * 2, flim), 0).x;
                float dz = (dq > 0.0 && dq < 0.999) ? abs(dq * pc.q.x - z0) * inv_dz : 12.0;
                float w = gw[abs(dx)] * gw[abs(dy)] * exp(-dz * dz * 2.5);
                acc += texelFetch(u_rt, q, 0).r * w;
                wsum += w;
            }
        }
        vis = wsum > 1e-4 ? clamp(acc / wsum, 0.0, 1.0) : 1.0;
    }
    vis = mix(1.0, vis, clamp(pc.p.x, 0.0, 1.0));
    // hwrt_debug = 21 removes the sun everywhere, the check that this alpha is the term the lighting uses: the picture keeps
    // its ambient light and loses every direct sunlit highlight.
    if (int(pc.p.y + 0.5) == 21) vis = 0.0;
    o_col = vec4(0.0, 0.0, 0.0, vis);
}
