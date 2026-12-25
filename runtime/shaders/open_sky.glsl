// Is the sky open above a point? For the rain's effects (wet_cover.comp, water.comp), whose uniform block u holds the
// cascades' rows m, their splits and sun_view, with the maps in u_shadow.
//
// The game draws no picture of the world from above, but its shadow cascades hold every surface the sun (at night the
// moon) sees, and a roof is one of them. A point climbs straight up and compares each step with the maps: below a roof
// the step is behind the map's surface, above it in front, and where it passes from one to the other close to that
// surface it went through something solid. Leaving a shadow that some far wall throws looks different: the surface in
// the map is far from both steps. The answer follows the sun's height only little, unlike the shadow itself.
// A climb that never comes out into the light stays covered (caves).

// How far (m, along the light) the point lies in front of the surface the maps hold there; ok false outside the maps
float front(vec3 P, out bool ok) {
    float z = -P.z;
    int c = int(z > u.splits.x) + int(z > u.splits.y) + int(z > u.splits.z);
    for (; c < 4; c++) {
        vec4 v = vec4(P, 1.0);
        float w = dot(u.m[c * 4 + 3], v);
        if (abs(w) < 1e-6) continue;
        vec3 s = vec3(dot(u.m[c * 4], v), dot(u.m[c * 4 + 1], v), dot(u.m[c * 4 + 2], v)) / w;
        if (any(lessThan(s.xy, vec2(0.001))) || any(greaterThan(s.xy, vec2(0.999))) || s.z >= 1.0 || s.z <= 0.0) continue;
        ok = true;
        float per_m = max(length(u.m[c * 4 + 2].xyz / w), 1e-7);
        return (textureLod(u_shadow, vec3(s.xy, float(c)), 0.0).r - s.z) / per_m;
    }
    ok = false;
    return 0.0;
}

// 1 with an open sky above the view-space point O, 0 below something; up: the world's up in view space, j: 0..1 shifts
// the n steps
float climb(vec3 O, vec3 up, float j, int n) {
    float slope = 1.0 / max(abs(dot(up, u.sun_view.xyz)), 0.2), t0 = 0.0, f0 = 0.0;
    bool had = false, dark = false;
    for (int i = 0; i < n; i++) {
        float a = (float(i) + j) / float(n), t = 0.25 + 45.0 * a * a;
        bool ok;
        float f = front(O + up * t, ok);
        if (!ok) break;
        if (had && f0 < 0.0 && f >= 0.0) {
            float near = (t - t0) * slope * 1.25 + 0.35;
            if (-f0 < near && f < near) return 0.0;
        }
        dark = f < 0.0;
        t0 = t, f0 = f, had = true;
    }
    return dark ? 0.0 : 1.0;
}
