#version 450
// Ray-traced sky visibility inside the game's own ambient light (runtime/vk_hwrt.c skylight_apply).
//
// The game's half-size lighting pass writes the diffuse light that is not the sun's into layer 0 of its third target
// (R11G11B10F): its ambient light plus the diffuse light of its own lamps, torches and glowing things, both times a
// factor of the surface's baked occlusion. The lighting composite multiplies that sum by the surface colour and adds
// the sunlight, the reflections and the fog. Read from the game's shaders in a frame dump (2026-12-17):
//
//   target 2 = k * (ambient + lamps)
//   ambient  = the environment cube's diffuse light near the camera, a sky-to-ground blend by the normal far away,
//              tinted where the game marks an interior
//   lamps    = the quarter-size image the game renders its own lights into, picked by depth
// After that pass the game blends the light of lanterns and fires near the camera straight into the target. This pass
// gives back the share v would take of it, from hwrt_added.comp's image of what those volumes added.
//   k        = 0.1 + 0.9 * the baked occlusion in the G-buffer normal target's blue bits, through the game's curve
//
// This pass draws over that target with the blend new = old * v + k * lamps * (1 - v), v being the share of the sky
// the rays found (hwrt_trace.comp sky_visibility) over the camera's own share, taken to the strength of hwrt_sky.
// That is k * (ambient * v + lamps):
// a place the sky does not reach loses ambient light and keeps its lamp light, the sunlight (hwrt_sunlight.frag has
// that term), the reflections and the fog. The lamps and k are rebuilt here from the same inputs and differ a little
// from the game's own at depth edges, which shows only where a lamp lights a place with no sky.
//
// Interiors keep their ambient light too. Inside a house the game does not draw the roof over and behind the camera,
// so the trace does not hold it: the camera's own rays find sky while the walls and the floor in the picture find
// little, and the room would count as darker than its surroundings (measured in a Hateno house, 2026-12-18: the
// picture about a fifth darker at a strength of 60). The game marks the places it lights as an interior in a small
// mask its lighting pass reads (vk_pass.c vk_pass_is_interior_mask), green 1 inside with soft edges and 0 at the
// view out of a window; v goes to 1 with it, which leaves those pixels to the game's own interior light.
//
// Characters keep their ambient light here: the game lights them through another path (their ambient light comes with
// their own draws in the composite; hwrt_char_ambient.comp replaces it), and this target holds only lamp light at their
// pixels.
//
// The same pass adds the ray-traced bounce light (rtgi): what the world light probes hold for the pixel's position
// and normal (hwrt_probe.glsl probe_light), times k and the setting's strength, so the composite multiplies it by the
// surface colour like the ambient light. With it the blend is new = old * v + k * (lamps * (1 - v) + bounce).
//
// With rt_ambient the probes' sky light takes the game's ambient light's place instead of a share of it being taken
// away: v shrinks by w, the setting's strength where the probes reach, and k * sky * w is added. The game keeps its own
// ambient light past the grids, on characters, and where its mask marks a house's interior: a room is drawn without the
// roof over the camera, so the sky would come in there. A cave takes part (PROBE_CAVE): in one the game's environment
// cube shows the cave, so a ray that leaves through rock the game did not draw brings back the cave's light, not the
// sky's. The bounced light of the sun and the lamps is added in all these places.
layout(binding = 0) uniform sampler2D u_rt;       // half-size signal: b = sky visibility (accumulated when the temporal pass ran)
layout(binding = 1) uniform sampler2D u_depth;    // full-size R32F linear depth, 0 at the near plane and 1 at the far plane
layout(binding = 2) uniform sampler2D u_lamps;    // quarter-size: the diffuse light of the game's own lights (pc.r.x)
layout(binding = 3) uniform sampler2D u_normal;   // full-size G-buffer normal target: b holds the baked occlusion (pc.r.y)
layout(binding = 4) uniform sampler2D u_class;    // full-size G-buffer object classes (pc.r.z)
// The world light probes (vk_rt_probes.c); a stand-in block and images when pc.g.x is 0
#define PROBE_UBO_SET 0
#define PROBE_UBO_BINDING 5
#define PROBE_SAMPLE
#define PROBE_VOX_SAMPLE
layout(binding = 6) uniform sampler2D u_pirr;
layout(binding = 7) uniform sampler2D u_pdist;
layout(binding = 8) uniform sampler2D u_pstate;
layout(binding = 9) uniform sampler3D u_vox;      // the probes' colour cache, for test view 28
layout(binding = 10) uniform sampler2D u_interior; // an eighth of the size: g = 1 where the game lights an interior (pc.g.y)
layout(binding = 11) uniform sampler2D u_added;   // half-size: the light volumes' own light (pc.g.w)
#include "hwrt_probe.glsl"

layout(push_constant) uniform HwrtSkylightPC {
    vec4 p;   // x: the sky visibility's strength (0..1; 0 also when the signal holds none), y: test view,
              // z: signal width - 1, w: signal height - 1
    vec4 q;   // x: far plane, y: depth width - 1, z: depth height - 1, w: near plane (metres)
    vec4 r;   // x: 1 with the lamp image bound, y: 1 with the normal target bound, z: 1 with the object classes bound (2: characters
              // take their bounce light with their ambient light),
              // w: the share of the sky the camera itself sees (0..1)
    vec4 c;   // the game's curve for the baked occlusion (vk_frame.h VK_C13_OCC_CURVE): x blend, y scale, z power, w offset
    vec4 g;   // x: the bounce light's strength (0: none, the probes are not bound), y: 1 with the interior mask bound,
              // z: how much of the ambient light the probes replace (rt_ambient, 0..1), w: 1 with u_added bound
} pc;

layout(location = 0) out vec4 o_col;

// The view distance of a linear depth value (hwrt_trace.comp lin_z)
float lin_z(float d) { return d * (pc.q.x - pc.q.w) + pc.q.w; }

// The lamp light at this pixel from the quarter-size image: its four nearest texels, each weighted by how close its
// depth is to the pixel's, so a lit wall does not spill onto what stands in front of it. The game picks its sample by
// depth too; plain bilinear when no texel is near in depth.
vec3 lamps_at(vec2 uv, float z0, ivec2 flim) {
    ivec2 qsize = textureSize(u_lamps, 0);
    vec2 t = uv * vec2(qsize) - 0.5;
    ivec2 base = ivec2(floor(t));
    vec2 f = t - vec2(base);
    float inv_dz = 1.0 / (z0 * 0.03 + 0.05);
    vec3 acc = vec3(0.0);
    float wsum = 0.0;
    for (int i = 0; i < 4; i++) {
        ivec2 o = ivec2(i & 1, i >> 1);
        ivec2 q = clamp(base + o, ivec2(0), qsize - 1);
        // The depth at the middle of the quarter-size texel
        vec2 quv = (vec2(q) + 0.5) / vec2(qsize);
        float dq = texelFetch(u_depth, min(ivec2(quv * vec2(flim + 1)), flim), 0).x;
        float dz = (dq > 0.0 && dq < 0.999) ? abs(lin_z(dq) - z0) * inv_dz : 12.0;
        float w = (o.x == 1 ? f.x : 1.0 - f.x) * (o.y == 1 ? f.y : 1.0 - f.y) * exp(-dz * dz);
        acc += texelFetch(u_lamps, q, 0).rgb * w;
        wsum += w;
    }
    return wsum > 1e-3 ? acc / wsum : textureLod(u_lamps, uv, 0.0).rgb;
}

// The game's factor on this target: the baked occlusion in the blue bits of the normal target through the curve its
// block c13 gives (0.05, 1.75, 2, 0 in a village by day and 0.86, 1.75, 2, 0 in the Lightning Temple); the 0.9 and 0.1
// are the lighting shader's own. b: the normal target's blue channel as 0..255.
float occlusion_factor(int b) {
    float s = float(b & 252) / 252.0;
    s *= s;
    return 0.1 + 0.9 * mix(pow(s, pc.c.z), clamp(s * pc.c.y + pc.c.w, 0.0, 1.0), pc.c.x);
}

void main() {
    ivec2 hlim = ivec2(pc.p.zw);
    ivec2 flim = ivec2(pc.q.yz);
    ivec2 hc = min(ivec2(gl_FragCoord.xy), hlim);
    ivec2 fp = min(hc * 2, flim);
    float d0 = texelFetch(u_depth, fp, 0).x;
    // The sky: unchanged (new = old * 1 + 0)
    o_col = vec4(0.0, 0.0, 0.0, 1.0);
    if (d0 <= 0.0 || d0 >= 0.999) return;
    bool character = false;
    if (pc.r.z > 0.5) {
        int cls = int(texelFetch(u_class, fp, 0).g * 255.0 + 0.5);
        character = cls == 125 || cls == 253;
    }
    float z0 = lin_z(d0);
    int view = int(pc.p.y + 0.5);
    float vis = 1.0;
    if (!character && (pc.p.x > 0.0 || view == 24)) {
        // The 5x5 depth-aware Gaussian of hwrt_sunlight.frag: four rays a pixel are too few to hand on as they are
        float inv_dz = 1.0 / (z0 * 0.022 + 0.035);
        const float gw[3] = float[3](1.0, 0.6065, 0.1353);
        float acc = 0.0, wsum = 0.0;
        for (int dy = -2; dy <= 2; dy++) {
            for (int dx = -2; dx <= 2; dx++) {
                ivec2 q = clamp(hc + ivec2(dx, dy), ivec2(0), hlim);
                float dq = texelFetch(u_depth, min(q * 2, flim), 0).x;
                float dz = (dq > 0.0 && dq < 0.999) ? abs(lin_z(dq) - z0) * inv_dz : 12.0;
                float w = gw[abs(dx)] * gw[abs(dy)] * exp(-dz * dz * 2.5);
                acc += texelFetch(u_rt, q, 0).b * w;
                wsum += w;
            }
        }
        vis = wsum > 1e-4 ? clamp(acc / wsum, 0.0, 1.0) : 1.0;
        // Against the camera's own share of the sky: the game's ambient light near the camera is what its probe of
        // the surroundings measured around Link (far away a plain sky-to-ground blend takes over), so indoors or in
        // a cave it is dim already, and a surface that sees as little sky as the camera, a few metres from Link,
        // keeps it. What loses light is a place that sees less sky than the camera: the cave seen from outside, the
        // ground under an overhang. Nothing gains light. The floor keeps a camera in the dark from dividing by
        // nothing, and under the floor the term fades out: a camera that sees no sky at all (deep in a cave whose
        // walls the trace holds, rt_static_cache) stands where every surface sees as little, and without the fade
        // 0 over the floor would take the game's cave light away a second time (measured in an ice cave near
        // Hateno, 2026-12-18: the picture about 15 % darker).
        vis = clamp(vis / max(pc.r.w, 0.15), 0.0, 1.0);
        vis = mix(1.0, vis, clamp(pc.r.w / 0.15, 0.0, 1.0));
        vis = mix(1.0, vis, clamp(pc.p.x, 0.0, 1.0));
        // An interior keeps the game's own light (the header has the reason). Green marks a house's interior; blue
        // marks a cave's and is left out on purpose, so caves keep the darker look (docs/graphics-suite.md)
        if (pc.g.y > 0.5)
            vis = mix(vis, 1.0, clamp(textureLod(u_interior, (vec2(hc) + 0.5) / vec2(hlim + 1), 0.0).g, 0.0, 1.0));
    }
    // Test views. 24 takes the ambient light away everywhere, the check that this target is the term the composite
    // lights with and that the lamps are rebuilt right: the picture keeps the sun, the lamps, the reflections and the
    // fog. 25 puts the bounce light in the ambient light's place; 26 does the same with the sun taken away as in
    // view 22 (vk_hwrt.c sunlight_apply), which leaves the bounce light alone on the surfaces' colours, 27 lights
    // them with their world normal as a colour instead (x red, y green, z blue, 0.5 for 0), and 28 with grey where
    // the probes' colour cache holds a colour for the surface and magenta where it holds none. 30 is view 26 with the
    // probes' sky light (rt_ambient) instead of the bounce light.
    if (view >= 24) vis = 0.0;
    bool bounce = pc.r.y > 0.5 && (pc.g.x > 0.0 || pc.g.z > 0.0);
    if (vis >= 0.999 && !bounce) return;

    vec3 P = vec3(0.0), N = vec3(0.0), light = vec3(0.0), sky = vec3(0.0);
    vec4 nt = pc.r.y > 0.5 ? texelFetch(u_normal, fp, 0) : vec4(0.0);
    int nb = int(nt.b * 255.0 + 0.5);
    if (bounce) {
        // The pixel's place in the camera-relative world (hwrt_trace.comp view_pos and view_to_world_rel)
        vec2 ndc = (vec2(fp) + 0.5) / vec2(flim + 1) * 2.0 - 1.0;
        vec3 pv = vec3(ndc.x * z0 / pf.proj.x, -ndc.y * z0 / pf.proj.y, -z0);
        P = probe_to_world(pv);
        N = probe_gbuffer_normal(nt.xy, nb);
        float cover;
        light = probe_light(P, N, normalize(-P), sky, cover);
        float w = 0.0;
        if (pc.g.z > 0.0 && !character && (view < 24 || view == 30)) {
            w = pc.g.z;
            if (pc.g.y > 0.5) {
                vec2 m = textureLod(u_interior, (vec2(hc) + 0.5) / vec2(hlim + 1), 0.0).gb;
                w *= 1.0 - clamp(max(m.x, m.y * (1.0 - PROBE_CAVE)), 0.0, 1.0);
            }
        }
        // A character's bounce light comes with its ambient light (hwrt_char_ambient.comp)
        if (character && pc.r.z > 1.5 && view < 24) light = vec3(0.0);
        vis *= 1.0 - w * cover;
        sky *= w;
    }

    float k = pc.r.y > 0.5 ? occlusion_factor(nb) : 1.0;
    vec3 add = vec3(0.0);
    if (pc.r.x > 0.5 && vis < 0.999) {
        vec2 uv = (vec2(hc) + 0.5) / vec2(hlim + 1);
        add = max(lamps_at(uv, z0, flim), vec3(0.0)) * (1.0 - vis);
    }
    if (bounce) {
        add += light * pc.g.x + sky;
        if (view == 26) add = light;
        if (view == 30) add = sky;
        if (view == 27) add = N * 0.25 + 0.25;
        if (view == 28) {
            vec3 seen;
            ivec4 slot;
            add = cached_albedo(P, N, seen, slot) ? vec3(0.5) : vec3(1.0, 0.0, 1.0);
        }
    }
    add *= k;
    // Not in the views that show one light alone
    if (pc.g.w > 0.5 && vis < 0.999 && view < 25) add += texelFetch(u_added, hc, 0).rgb * (1.0 - vis);
    o_col = vec4(add, vis);
}
