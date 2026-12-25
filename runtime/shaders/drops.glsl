// Value noise and the rings raindrops draw on water, for the puddles (wet_apply.comp) and the game's water (water.comp)
float hash21(vec2 p) {
    vec3 q = fract(vec3(p.xyx) * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}
// A value for a corner of the noise's grid. In whole numbers: hash21 magnifies the last bit of its input, the compiler
// may round the same corner differently for the cells that share it, and the noise then breaks along the grid's lines.
float corner(ivec2 i) {
    uvec2 q = uvec2(i) * uvec2(1597334677u, 3812015801u);
    uint n = (q.x ^ q.y) * 1597334677u;
    return float((n ^ (n >> 15)) >> 8) * (1.0 / 16777216.0);
}
float vnoise(vec2 p) {
    vec2 fl = floor(p), f = p - fl;
    ivec2 i = ivec2(fl);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(corner(i), corner(i + ivec2(1, 0)), f.x), mix(corner(i + ivec2(0, 1)), corner(i + ivec2(1, 1)), f.x), f.y);
}
// The slope of the rings around drops falling on a level surface at p (m), rain 0..1: four layers of cells, a drop
// in each at its own moment, its ring running out to about a quarter of a metre. z: the view depth, the rings fade out
// where a pixel cannot show them.
vec2 rings(vec2 p, float z, float rain, float time) {
    float k = rain * (1.0 - smoothstep(12.0, 40.0, z));
    if (k <= 0.01) return vec2(0.0);
    vec2 sum = vec2(0.0);
    for (int i = 0; i < 4; i++) {
        vec2 q = p * (1.25 + 0.45 * float(i)) + vec2(3.7, 9.2) * float(i), c = floor(q);
        float t = time * (1.1 + 0.17 * float(i)) + hash21(c + 7.7 * float(i)), n = floor(t), life = fract(t);
        if (hash21(c + n * 1.31 + 40.0) > 0.35 + 0.65 * rain) continue;
        vec2 o = q - c - (0.3 + 0.4 * vec2(hash21(c + n * 0.73), hash21(c + n * 1.17 + 11.0)));
        float r = length(o), d = r - life * 0.36;
        sum += o / max(r, 1e-3) * sin(d * 34.0) * exp(-d * d * 260.0) * (1.0 - life) * (1.0 - life);
    }
    return sum * k;
}
