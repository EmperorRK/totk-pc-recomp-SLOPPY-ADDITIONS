#version 450
#extension GL_EXT_samplerless_texture_functions : require
// Frame generation's picture before the HUD (runtime/fg_pictures.c draw_encoded): the game's float picture, texel for
// texel, into an sRGB view of an RGBA8 image. The colour output's sRGB encode then rounds as the game's own last
// draw into its sRGB window texture does, so outside the HUD the copy's bytes equal the window texture's.
layout(location = 0) out vec4 color;
layout(binding = 0) uniform texture2D pic;

void main() {
    color = vec4(texelFetch(pic, ivec2(gl_FragCoord.xy), 0).rgb, 1.0);
}
