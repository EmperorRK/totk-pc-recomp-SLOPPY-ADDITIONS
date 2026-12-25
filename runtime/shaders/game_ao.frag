#version 450
// The game's own screen-space ambient occlusion, scaled before its lighting composite reads it (vk_game_ao.c). The
// occlusion is the blue channel of the half-size lighting target 0 (1 = open, lower = occluded). The pipeline writes
// blue only, blending new = this + old * (1 - this alpha): with both at 1 - k the result is 1 - k + old * k, the
// occlusion pulled toward 1 by the share 1 - k (k = 0: none left, k = 1: the game's own).
layout(push_constant) uniform PC { float keep; } pc;
layout(location = 0) out vec4 o;

void main() {
    // keep below 0: TOTK_GAME_AO_DEBUG, the occlusion forced to full (0) to show where the composite uses it
    if (pc.keep < 0.0) {
        o = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }
    float lift = 1.0 - clamp(pc.keep, 0.0, 1.0);
    o = vec4(0.0, 0.0, lift, lift);
}
