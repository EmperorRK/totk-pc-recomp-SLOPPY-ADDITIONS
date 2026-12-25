#version 450
// The motion of things that move on their own (vk_exec_draw.c, "per-object motion"): how far each pixel's surface moved
// since last frame, in render pixels and without the jitter, as scene_motion.comp writes it for the camera's motion.
// The vertex shader is the game's own, run a second time with last frame's data, so the location of its output differs
// per shader: 31 here is a stand-in that vk_mvobj_fs.h finds and mo_fs() replaces.
layout(location = 31) in vec4 prev;             // last frame's clip position
layout(location = 0) out vec4 motion;
layout(binding = 1, std140) uniform P {
    vec2 size;     // the render size in pixels
    vec2 jitter;   // this frame's, in pixels
} u;

void main() {
    motion = vec4(0.0);
    if (prev.w <= 1e-6) return;                 // it was behind the camera: no motion to tell
    vec2 ndc = prev.xy / prev.w;
    vec2 was = vec2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5) * u.size;
    motion.xy = was - (gl_FragCoord.xy - u.jitter);
}
