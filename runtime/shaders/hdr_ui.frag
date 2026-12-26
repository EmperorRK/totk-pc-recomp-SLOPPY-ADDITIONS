#version 450
// The menu over the picture on an HDR10 display (runtime/vk_hdr_pass.c vk_hdr_ui_compose). It was drawn into an image of its own:
// sRGB codes times their cover, over nothing. Here each pixel's own colour comes back as PQ codes, which the pipeline blends by the
// cover, in codes as on any other display.
#extension GL_GOOGLE_include_directive : enable
#include "hdr_pq.glsl"
layout(binding = 0) uniform sampler2D menu;
layout(push_constant) uniform Params { float white; };         // nits of the menu's white
layout(location = 0) in vec2 at;
layout(location = 0) out vec4 code;

void main() {
    vec4 drawn = texture(menu, at);
    if (!(drawn.a > 0.0)) discard;                             // most of the screen
    vec3 own = clamp(drawn.rgb / drawn.a, 0.0, 1.0);
    code = vec4(pq_of_light(light_of_srgb(own), white, 10000.0), drawn.a);
}
