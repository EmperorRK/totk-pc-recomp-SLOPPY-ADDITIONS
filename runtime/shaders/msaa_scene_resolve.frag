#version 450
// Hardware MSAA Layer B — Karis Luminance-Weighted HDR Resolve for Forward 3D Passes (runtime/vk_msaa.c).
// Resolves N-sample S.scene_ms back into TotK's 1x B10G11R11 scene target without bright-highlight aliasing.
layout(binding = 0) uniform sampler2DMS u_scene_ms;
layout(location = 0) out vec4 out_color;

layout(push_constant) uniform MsaaScenePC {
    int samples;
    int pad0, pad1, pad2;
} pc;

void main() {
    ivec2 px = ivec2(gl_FragCoord.xy);
    int N = clamp(pc.samples, 2, 8);
    vec3 sum = vec3(0.0);
    float wsum = 0.0;
    for (int s = 0; s < N; s++) {
        vec3 c = max(texelFetch(u_scene_ms, px, s).rgb, vec3(0.0));
        float l = dot(c, vec3(0.2126, 0.7152, 0.0722));
        float w = 1.0 / (1.0 + l);
        sum  += c * w;
        wsum += w;
    }
    out_color = vec4(sum / max(wsum, 1e-5), 1.0);
}
