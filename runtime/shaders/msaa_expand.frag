#version 450
// Hardware MSAA Layer B — Expand 1x Lit HDR Scene into N-sample MSAA Scene Target (runtime/vk_msaa.c).
// Runs as a single fullscreen triangle draw into S.scene_ms (VK_SAMPLE_COUNT_N_BIT) before forward 3D draws.
layout(binding = 0) uniform sampler2D u_scene;
layout(location = 0) out vec4 out_color;

void main() {
    out_color = texelFetch(u_scene, ivec2(gl_FragCoord.xy), 0);
}
