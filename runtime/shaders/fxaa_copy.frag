#version 450
// Stands in for the game's FXAA where it runs at the scene size before the picture is scaled to the output
// (runtime/game_fxaa.c vk_dlaa_skip_draw): copies the tonemapped scene the FXAA would read, pixel for pixel, into the
// light target it would write. Binding 1 is combined handle 0x8, the game's fragment texture slot 0 (gfx_shader.c
// handle_slot), so it samples the texture the game bound for its FXAA; the vertex shader stays the game's.
layout(binding = 1) uniform sampler2D u_src;
layout(location = 0) out vec4 out_color;

void main() {
    out_color = texelFetch(u_src, ivec2(gl_FragCoord.xy), 0);
}
