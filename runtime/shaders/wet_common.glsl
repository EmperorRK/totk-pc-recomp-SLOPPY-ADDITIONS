// Wet surfaces (runtime/vk_wet.c): what its three passes share: the bindings, the uniform block, the way from a pixel to
// a place in the world and the puddles' shape.
layout(local_size_x = 8, local_size_y = 8) in;

layout(binding = 0) uniform sampler2D u_depth;        // the game's linear depth, full size: 0 at the near plane, 1 at the far plane (lin_z)
layout(binding = 1) uniform sampler2D u_normal;       // G-buffer slot 3: the packed shading normal, smoothness in alpha
layout(binding = 2) uniform sampler2D u_class;        // G-buffer slot 0: the object classes
layout(binding = 3) uniform sampler2D u_albedo;       // G-buffer slot 1
layout(binding = 4) uniform sampler2DArray u_shadow;  // the game's four shadow cascades
layout(binding = 5) uniform samplerCube u_env;        // the game's environment cube
layout(binding = 6) uniform sampler2D u_light;        // the half-size lighting target, alpha the sun's visibility
layout(binding = 7) uniform sampler2D u_inside;       // the game's mask of its interiors, green 1 inside
layout(binding = 8) uniform sampler2D u_in;           // the pass before: the open sky (r) with its depth (g), or the reflection
layout(binding = 9) uniform sampler2D u_scene;        // the lit scene, read by the reflections' rays
layout(binding = 10, rgba16f) uniform writeonly image2D u_out;
layout(binding = 11, r11f_g11f_b10f) uniform image2D u_scene_rw;
layout(binding = 12, std140) uniform WetUBO {
    vec4 size;      // full width, height and their inverses
    vec4 part;      // xy: half size, zw: quarter size
    vec4 proj;      // px, py, zfar, znear
    vec4 wet;       // x: the film on surfaces, y: how full the puddles are, z: the rain falling now (each 0..1), w: time (s)
    vec4 cfg;       // x: debug view, y: 1 with u_inside, z: 1 with the cascades, w: 1 with the environment cube
    vec4 cam;       // xyz: the camera's world position, w: the frame's number, 0..63
    vec4 sun_view;  // xyz: the view-space direction toward the sun, w: 1 with u_light
    vec4 sun_color; // rgb
    vec4 splits;    // xyz: the view depths where cascades 1, 2 and 3 begin, w: 1 with a history of the open sky
    vec4 view[3];   // world to view rows
    vec4 m[16];     // four rows for each cascade: view space to the shadow map
    vec4 fog[6];    // VkFrame.fog
    vec4 reproj[4]; // this frame's view space to the previous scene's clip space
} u;

float lin_z(float d) { return d * (u.proj.z - u.proj.w) + u.proj.w; }

vec3 view_pos(vec2 uv, float z) {
    vec2 n = uv * 2.0 - 1.0;
    return vec3(n.x * z / u.proj.x, -n.y * z / u.proj.y, -z);
}
vec2 to_uv(vec3 p) {
    float z = max(-p.z, 1e-4);
    return vec2(0.5 + 0.5 * p.x * u.proj.x / z, 0.5 - 0.5 * p.y * u.proj.y / z);
}
vec3 to_world(vec3 v) { return vec3(dot(vec3(u.view[0].x, u.view[1].x, u.view[2].x), v),
                                    dot(vec3(u.view[0].y, u.view[1].y, u.view[2].y), v),
                                    dot(vec3(u.view[0].z, u.view[1].z, u.view[2].z), v)); }
vec3 to_view(vec3 w) { return vec3(dot(u.view[0].xyz, w), dot(u.view[1].xyz, w), dot(u.view[2].xyz, w)); }

float ign(vec2 p) { return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715)))); }

vec3 env_at(vec3 view_dir, float lod) {
    if (u.cfg.w < 0.5) return vec3(0.0);
    vec3 w = to_world(view_dir);
    return max(textureLod(u_env, vec3(w.xy, -w.z), lod).rgb, vec3(0.0));
}

// The G-buffer's shading normal in view space (slot 3, as cel_off.frag decodes it)
vec3 gbuf_normal(vec4 g) {
    int bits = int(g.z * 255.0 + 0.5);
    float q = dot(g.xy, g.xy), root = sqrt(max(0.0, 1.0 - q));
    return normalize(vec3(g.x * root * ((bits & 2) != 0 ? 2.0 : -2.0), g.y * root * ((bits & 1) != 0 ? 2.0 : -2.0),
                          1.0 - 2.0 * q));
}

vec3 pos_at(ivec2 q) {
    q = clamp(q, ivec2(0), ivec2(u.size.xy) - 1);
    return view_pos((vec2(q) + 0.5) * u.size.zw, max(lin_z(texelFetch(u_depth, q, 0).x), 0.05));
}
// The surface's own direction from the depth, two pixels out, on the nearer side at an edge
vec3 depth_normal(ivec2 p, vec3 P) {
    vec3 l = pos_at(p - ivec2(2, 0)), r = pos_at(p + ivec2(2, 0)), d = pos_at(p - ivec2(0, 2)), t = pos_at(p + ivec2(0, 2));
    vec3 dx = abs(r.z - P.z) < abs(P.z - l.z) ? r - P : P - l, dy = abs(t.z - P.z) < abs(P.z - d.z) ? t - P : P - d;
    vec3 n = cross(dx, dy);
    float len = length(n);
    if (len < 1e-7) return vec3(0.0, 0.0, 1.0);
    n /= len;
    return dot(n, P) > 0.0 ? -n : n;
}

// A character, a water surface or the sky takes no water from here: 1 where the rain wets. Green 32 is still pools, but
// also palms, bushes, planks and benches, which are rougher than water
bool takes_rain(ivec2 p, float d) {
    if (d <= 0.0 || d >= 0.999) return false;
    ivec2 c = ivec2(texelFetch(u_class, p, 0).rg * 255.0 + 0.5);
    return c.g != 125 && c.g != 253 && c.r != 51 && (c.g != 32 || texelFetch(u_normal, p, 0).a < 0.925);
}

#include "drops.glsl"
// How level the ground around a place is (1 = level): the slope of the plane that fits twelve places up to a metre away
// best. The plane need not pass through the place itself: the game lays thin blended layers over the ground (sand over
// planks), and their edges are steps of a few centimetres. The depth's own direction is one for a whole triangle, and a puddle cut along the triangles' edges looks like
// broken glass, so it has no part in this. A step or an object near by, steeper than ground, counts less.
float level_around(vec3 P) {
    vec3 a = vec3(u.view[0].x, u.view[1].x, u.view[2].x), b = vec3(u.view[0].z, u.view[1].z, u.view[2].z);
    float xx = 0.0, zz = 0.0, xz = 0.0, xh = 0.0, zh = 0.0, sum = 1e-3, seen = 1e-3;
    vec3 mid = vec3(0.0);
    for (int i = 0; i < 12; i++) {
        float t = 2.4 * float(i), r = 0.4 + 0.06 * float(i);
        vec2 uv = to_uv(P + (a * cos(t) + b * sin(t)) * r);
        if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) continue;
        seen += 1.0;
        vec3 d = to_world(view_pos(uv, lin_z(textureLod(u_depth, uv, 0.0).x)) - P);
        float l = length(d.xz) + 0.05;
        float w = (1.0 - smoothstep(0.35, 0.8, abs(d.y) / l)) * (1.0 - smoothstep(1.5, 3.0, l));
        xx += w * d.x * d.x, zz += w * d.z * d.z, xz += w * d.x * d.z, xh += w * d.x * d.y, zh += w * d.z * d.y;
        mid += w * d, sum += w;
    }
    mid /= sum;
    xx += 0.02 - sum * mid.x * mid.x, zz += 0.02 - sum * mid.z * mid.z, xz -= sum * mid.x * mid.z;
    xh -= sum * mid.x * mid.y, zh -= sum * mid.z * mid.y;
    vec2 g = vec2(xh * zz - zh * xz, zh * xx - xh * xz) / max(xx * zz - xz * xz, 1e-6);
    return inversesqrt(1.0 + dot(g, g)) * smoothstep(0.25, 0.5, sum / seen);   // a leaf or a post has no ground around it
}
// Where the ground holds a puddle, 0..1: level places of the ground (P its view-space place, G its direction, z its depth), in
// patches of a few metres fixed to the world that widen as the puddles fill. A slope shrinks the patch, so its outline
// stays the pattern's own.
float puddle(vec3 P, vec3 world, vec3 G, vec3 up, float z) {
    if (u.wet.y <= 0.0 || z > 110.0 || dot(G, up) < 0.6) return 0.0;
    float n = 0.62 * vnoise(world.xz * 0.27) + 0.28 * vnoise(world.xz * 0.93 + 17.3) + 0.10 * vnoise(world.xz * 3.1 + 5.1);
    float edge = mix(0.86, 0.38, u.wet.y);
    if (n <= edge) return 0.0;
    float level = smoothstep(0.935, 0.985, level_around(P));
    return smoothstep(edge, edge + 0.09, n - 0.3 * (1.0 - level)) * smoothstep(0.0, 0.3, level) *
           smoothstep(0.6, 0.75, dot(G, up)) * (1.0 - smoothstep(60.0, 110.0, z));
}
