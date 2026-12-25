// The world light probes of the ray-traced bounce light (vk_rt_probes.c): the frame's block, where a probe sits and
// where its texels are, and how a surface point reads the light the probes hold. Included by hwrt_probe_trace.comp,
// hwrt_probe_blend.comp, hwrt_skylight.frag and hwrt_char_ambient.comp.
//
// A probe is a point in the world that keeps, for every direction, the light arriving from the hemisphere around that
// direction, in the game's own units: a surface whose normal is n shows albedo * probe(n) of bounced light. The probes
// form PROBE_CASCADES nested grids around the camera, PROBE_NX x PROBE_NY x PROBE_NZ each, the first PROBE spacing
// apart and each next one coarser. The grids are fixed to the world: a probe sits at a whole multiple of its grid's
// spacing, and when the camera walks one spacing on, one sheet of probes leaves at the back and one enters at the
// front. A probe keeps its place in the images for as long as it exists (its world cell modulo the grid size), so
// nothing is copied when that happens; the sheet that entered starts from nothing.
//
// The images (all cascades in one, cascade c's tiles PROBE_NZ * c tiles down):
//   irradiance  rgba16f, PROBE_IRR x PROBE_IRR texels a probe: the light by direction (octahedral map, one texel of
//               border all round so a bilinear read never leaves the tile), a: how many frames it has gathered.
//               The left half of the image holds the bounced light (the sun's and the lamps', off a surface), the
//               right half the sky's light, straight or off a surface, which is gathered only while the probes stand
//               in for the game's ambient light (rt_ambient, pf.env.y)
//   distance    rg16f, PROBE_DIST x PROBE_DIST texels a probe: the mean distance to what a ray met in a direction and
//               the mean of its square, which is what tells a point behind a wall from one in front of it
//   state       r16f, one texel a probe: the share of its rays that met the back of a triangle (a probe inside rock)
//
// Beside the probes lies the colour cache: a grid of voxels over the same volume, PROBE_VOX to a probe spacing each
// way, that remembers the surface colour the picture showed at each place (hwrt_probe_albedo.comp writes it from the
// G-buffer, the probes' rays read it where they land). It is what gives a hit its colour whether or not the camera
// looks at it now. One rgba8 3D image, cascade c's voxels PROBE_NZ * PROBE_VOX * c slices in: rgb the colour, a the
// voxel's mark (vox_slot), 0 for a voxel that holds nothing. A second image of the same shape (rgba16f) remembers the
// light the game's own lamps and fires put there, from the game's lamp light image; a place out of the picture keeps it
// and slowly loses it, since a torch may have been carried off (hwrt_probe_albedo.comp).
//
// The including shader defines PROBE_UBO_SET and PROBE_UBO_BINDING before the #include and, to read the probes
// (probe_light), declares sampler2D u_pirr, u_pdist and u_pstate with a linear, a linear and a nearest sampler and
// defines PROBE_SAMPLE. To read the colour cache (cached_albedo) it declares sampler3D u_vox (nearest) and defines
// PROBE_VOX_SAMPLE; with sampler3D u_lvox (nearest) and PROBE_LAMP_SAMPLE also the lamps' light there (cached_lamps).

#define PROBE_CASCADES 2
#define PROBE_NX 24
#define PROBE_NY 12
#define PROBE_NZ 24
#define PROBE_COUNT (PROBE_NX * PROBE_NY * PROBE_NZ)
#define PROBE_RAYS 32
#define PROBE_IRR 8
#define PROBE_DIST 16
#define PROBE_VOX 4
#define PROBE_LIGHTS 4
// A probe more than this share of whose rays meet a back face sits inside something and gives no light
#define PROBE_INSIDE 0.3
// How much of the game's ambient light the probes replace where its mask marks a cave (1: as much as in the open)
#define PROBE_CAVE 1.0

layout(std140, set = PROBE_UBO_SET, binding = PROBE_UBO_BINDING) uniform ProbeFrame {
    vec4 origin[PROBE_CASCADES];   // xyz: the probe of cell `base`, relative to the camera (m); w: the spacing (m)
    ivec4 base[PROBE_CASCADES];    // xyz: the world cell of the grid's low corner; w: 1 when prev holds last frame's
    ivec4 prev[PROBE_CASCADES];    // xyz: the low corner the grid had when the images were last written
    vec4 rot[3];                   // the rows of this frame's rotation of the ray set
    vec4 sun_dir;                  // xyz: toward the sun, world; w: how far a probe's ray goes (m)
    vec4 sun_col;                  // rgb: the sun's light (the game's c9[5]); w: the share a frame adds to a probe
    vec4 vrow[3];                  // the camera block's view rows (world to view)
    vec4 proj;                     // x: px, y: py, z: the far plane, w: the near plane (m)
    vec4 misc;                     // x: where the frame's per-draw records start, y: ground cover casts, z: the TLAS
                                   // holds static cells, w: the alpha cutout is on
    vec4 alb;                      // rgb: the colour of a surface the colour cache does not know; w: 1 when the
                                   // G-buffer's object classes are bound (hwrt_probe_albedo.comp)
    vec4 opt;                      // x: 1 when the shadow cascades are bound, y: the cascades' depth bias, z: frame
    vec4 splits;                   // xyz: the view depths where shadow cascade 1, 2 and 3 begin
    vec4 sm[16];                   // four rows (x, y, depth, w) a cascade: view space to the shadow map
    vec4 env;                      // the probes stand in for the ambient light (rt_ambient): x: the game's factor on its
                                   // environment cube, y: 1 while on (the sky's half of the probes is kept and the
                                   // lamps bounce), z: 1 when the cube is bound this frame, w: how many placed lights
    vec4 lpos[PROBE_LIGHTS];       // the player's placed lights: xyz relative to the camera, w: the reach (m)
    vec4 lcol[PROBE_LIGHTS];       // rgb: the light, w: 1 when it casts shadows
} pf;

ivec3 probe_dims() { return ivec3(PROBE_NX, PROBE_NY, PROBE_NZ); }

// a modulo n for a that may be negative
ivec3 pmod(ivec3 a, ivec3 n) { return ((a % n) + n) % n; }

// Where the probe of world cell `cell` of cascade c is kept: its tile in the images
ivec2 probe_tile(int c, ivec3 cell) {
    ivec3 s = pmod(cell, probe_dims());
    return ivec2(s.x + PROBE_NX * s.y, s.z + PROBE_NZ * c);
}

// The world cell of the probe a tile holds this frame (the inverse of probe_tile within the frame's grid)
ivec3 tile_cell(ivec2 tile, out int c) {
    c = tile.y / PROBE_NZ;
    ivec3 s = ivec3(tile.x % PROBE_NX, tile.x / PROBE_NX, tile.y % PROBE_NZ);
    return pf.base[c].xyz + pmod(s - pf.base[c].xyz, probe_dims());
}

// A probe's position, relative to the camera
vec3 probe_pos(int c, ivec3 cell) { return pf.origin[c].xyz + vec3(cell - pf.base[c].xyz) * pf.origin[c].w; }

// Did the probe of this cell exist when the images were last written? If not its texels hold another probe's light.
bool probe_kept(int c, ivec3 cell) {
    ivec3 d = cell - pf.prev[c].xyz;
    return pf.base[c].w != 0 && all(greaterThanEqual(d, ivec3(0))) && all(lessThan(d, probe_dims()));
}

// A unit direction to 0..1 in two components and back: the octahedral map of a probe's tile
vec2 dir_to_oct(vec3 d) {
    d /= abs(d.x) + abs(d.y) + abs(d.z);
    vec2 e = d.z >= 0.0 ? d.xy : (1.0 - abs(d.yx)) * vec2(d.x >= 0.0 ? 1.0 : -1.0, d.y >= 0.0 ? 1.0 : -1.0);
    return e * 0.5 + 0.5;
}

vec3 oct_to_dir(vec2 e) {
    vec2 f = e * 2.0 - 1.0;
    vec3 n = vec3(f, 1.0 - abs(f.x) - abs(f.y));
    if (n.z < 0.0) n.xy = (1.0 - abs(n.yx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    return normalize(n);
}

// The direction a texel of a tile of `size` texels stands for. A border texel stands for the direction of the inner
// texel a bilinear read across the map's edge would reach: the one mirrored along the edge (both ways in a corner).
vec3 texel_dir(ivec2 t, int size) {
    int n = size - 2;
    ivec2 q = t - 1;
    bool bx = q.x < 0 || q.x >= n, by = q.y < 0 || q.y >= n;
    if (bx && by) q = ivec2(q.x < 0 ? n - 1 : 0, q.y < 0 ? n - 1 : 0);
    else if (bx) q = ivec2(q.x < 0 ? 0 : n - 1, n - 1 - q.y);
    else if (by) q = ivec2(n - 1 - q.x, q.y < 0 ? 0 : n - 1);
    return oct_to_dir((vec2(q) + 0.5) / float(n));
}

// Ray i of the set of PROBE_RAYS, evenly over the sphere (a Fibonacci spiral), turned by the frame's rotation
vec3 probe_ray_dir(int i) {
    float z = 1.0 - (2.0 * float(i) + 1.0) / float(PROBE_RAYS);
    float r = sqrt(max(1.0 - z * z, 0.0));
    float a = 2.39996323 * float(i);
    vec3 d = vec3(r * cos(a), r * sin(a), z);
    return normalize(vec3(dot(pf.rot[0].xyz, d), dot(pf.rot[1].xyz, d), dot(pf.rot[2].xyz, d)));
}

ivec3 vox_dims() { return probe_dims() * PROBE_VOX; }

// The world voxel of cascade c a camera-relative point lies in; false outside the grid. The grid reaches half a
// probe spacing beyond the outermost probes.
bool vox_of(int c, vec3 P, out ivec3 w) {
    ivec3 l = ivec3(floor(((P - pf.origin[c].xyz) / pf.origin[c].w + 0.5) * float(PROBE_VOX)));
    if (any(lessThan(l, ivec3(0))) || any(greaterThanEqual(l, vox_dims()))) return false;
    w = pf.base[c].xyz * PROBE_VOX + l;
    return true;
}

// Where a world voxel is kept (its place modulo the grid, as a probe's) and its mark: a number from how many grid
// lengths the voxel lies from the world's origin, which differs between the voxels that share a place, as an 8-bit
// alpha. A voxel whose stored mark is another's holds the colour of a place the camera has left.
ivec3 vox_slot(int c, ivec3 w, out float mark) {
    ivec3 d = vox_dims();
    ivec3 s = pmod(w, d);
    ivec3 turn = ((w - s) / d) & 3;
    mark = float(1 + turn.x + turn.y * 4 + turn.z * 16) / 255.0;
    return ivec3(s.xy, s.z + d.z * c);
}

#ifdef PROBE_VOX_SAMPLE
// The colour the cache holds for the surface at the camera-relative point P with normal n, and the voxel it was found
// in. A surface that lies on the border between two voxels may have been written to either, so the voxel a little in
// front of it and the one a little behind are asked too, in the finest cascade that knows any of the three.
bool cached_albedo(vec3 P, vec3 n, out vec3 a, out ivec4 slot) {
    for (int c = 0; c < PROBE_CASCADES; c++) {
        float step = pf.origin[c].w / float(PROBE_VOX) * 0.3;
        for (int k = 0; k < 3; k++) {
            ivec3 w;
            if (!vox_of(c, P + n * (step * float(k == 2 ? -1 : k)), w)) continue;
            float mark;
            ivec3 s = vox_slot(c, w, mark);
            vec4 v = texelFetch(u_vox, s, 0);
            if (abs(v.a - mark) < 0.002) {
                a = v.rgb;
                slot = ivec4(s, int(mark * 255.0 + 0.5));
                return true;
            }
        }
    }
    slot = ivec4(0);
    return false;
}
#endif

#ifdef PROBE_LAMP_SAMPLE
// The light the game's lamps put on the surface in this voxel (cached_albedo's slot) when it was last in the picture
vec3 cached_lamps(ivec4 slot) {
    vec4 v = texelFetch(u_lvox, slot.xyz, 0);
    return int(v.a + 0.5) == slot.w ? v.rgb : vec3(0.0);
}
#endif

#ifdef PROBE_SAMPLE
// A view-space vector in the world (the camera block's rotation)
vec3 probe_to_world(vec3 v) {
    return vec3(dot(vec3(pf.vrow[0].x, pf.vrow[1].x, pf.vrow[2].x), v),
                dot(vec3(pf.vrow[0].y, pf.vrow[1].y, pf.vrow[2].y), v),
                dot(vec3(pf.vrow[0].z, pf.vrow[1].z, pf.vrow[2].z), v));
}

// The G-buffer's normal in the world. The target holds the view-space normal as x and y of an equal-area map and the
// two signs in the low bits of blue, b as 0..255 (read from the game's lighting composite): with e = (r, g) and
// f = sqrt(1 - e.e), n = (2 e.x f, 2 e.y f, 1 - 2 e.e), x negative unless bit 1 is set and y negative unless bit 0 is.
vec3 probe_gbuffer_normal(vec2 e, int b) {
    float ee = min(dot(e, e), 1.0);
    float f = 2.0 * sqrt(1.0 - ee);
    return normalize(probe_to_world(vec3(e.x * f * ((b & 2) != 0 ? 1.0 : -1.0), e.y * f * ((b & 1) != 0 ? 1.0 : -1.0),
                                         1.0 - 2.0 * ee)));
}

// The bounced light cascade c holds for a surface point P (camera-relative) with normal N, seen from the direction V
// (toward the viewer). wsum: 0 when no probe around P can be trusted. The eight probes around P are weighed by how
// near they are, by whether they lie in front of the surface, and by whether P is nearer to the probe than what the
// probe's rays met in P's direction (a probe on the other side of a wall sees the wall first). sky: the sky's light, 0
// while the probes do not keep it.
vec3 probe_light_at(int c, vec3 P, vec3 N, vec3 V, out vec3 sky, out float wsum) {
    float sp = pf.origin[c].w;
    ivec3 dims = probe_dims();
    // The point the distances are measured to stands off the surface, so its own surface does not hide the probes
    vec3 Pb = P + (N * 0.6 + V * 0.4) * (0.2 * sp);
    vec3 g = (Pb - pf.origin[c].xyz) / sp;
    ivec3 i0 = clamp(ivec3(floor(g)), ivec3(0), dims - 2);
    vec3 f = clamp(g - vec3(i0), 0.0, 1.0);
    vec2 irr_size = vec2(2 * PROBE_NX * PROBE_NY, PROBE_NZ * PROBE_CASCADES) * float(PROBE_IRR);
    vec2 dist_size = vec2(PROBE_NX * PROBE_NY, PROBE_NZ * PROBE_CASCADES) * float(PROBE_DIST);
    vec2 oct_n = dir_to_oct(N);
    vec3 sum = vec3(0.0), sum_sky = vec3(0.0);
    wsum = 0.0;
    for (int k = 0; k < 8; k++) {
        ivec3 o = ivec3(k & 1, (k >> 1) & 1, k >> 2);
        ivec3 cell = pf.base[c].xyz + i0 + o;
        ivec2 tile = probe_tile(c, cell);
        if (texelFetch(u_pstate, tile, 0).r > PROBE_INSIDE) continue;
        vec3 pp = pf.origin[c].xyz + vec3(i0 + o) * sp;
        vec3 tri = mix(1.0 - f, f, vec3(o));
        float w = tri.x * tri.y * tri.z + 0.001;
        // In front of the surface counts fully, behind it a little: a hard cut would leave bands
        vec3 to_probe = normalize(pp - P);
        float wrap = (dot(to_probe, N) + 1.0) * 0.5;
        w *= wrap * wrap + 0.2;
        vec3 from_probe = Pb - pp;
        float d = length(from_probe);
        vec2 mo = textureLod(u_pdist, (vec2(tile * PROBE_DIST) + 1.0 + dir_to_oct(from_probe / max(d, 1e-4)) *
                                       float(PROBE_DIST - 2)) / dist_size, 0.0).rg;
        if (d > mo.x) {
            float var = abs(mo.x * mo.x - mo.y);
            float cheb = var / (var + (d - mo.x) * (d - mo.x));
            w *= max(cheb * cheb * cheb, 0.0);
        }
        // Very small weights are made smaller still, so a hidden probe does not win by being the only one left
        if (w < 0.2) w *= w * w * 25.0;
        vec2 at = (vec2(tile * PROBE_IRR) + 1.0 + oct_n * float(PROBE_IRR - 2)) / irr_size;
        vec4 e = textureLod(u_pirr, at, 0.0);
        if (e.a < 0.5) continue;   // nothing gathered yet
        sum += e.rgb * w;
        if (pf.env.y > 0.5) sum_sky += textureLod(u_pirr, at + vec2(0.5, 0.0), 0.0).rgb * w;
        wsum += w;
    }
    sky = wsum > 0.0 ? sum_sky / wsum : vec3(0.0);
    return wsum > 0.0 ? sum / wsum : vec3(0.0);
}

// How far inside cascade c's grid a point is, in cells from the nearest face: 0 on the outermost probes and beyond
float probe_inside(int c, vec3 P) {
    vec3 g = (P - pf.origin[c].xyz) / pf.origin[c].w;
    vec3 hi = vec3(probe_dims() - 1) - g;
    return min(min(min(g.x, g.y), g.z), min(min(hi.x, hi.y), hi.z));
}

// The bounced light at a surface point: the finest cascade that holds it, blended into the next over its last cell,
// and fading to nothing over the last cell of the coarsest. sky: the sky's light the same way, and cover, the share of
// the answer the probes gave (0 outside the grids), which is what the sky's light has already been scaled by: whoever
// uses it adds (1 - cover) of what stands in where the probes end.
vec3 probe_light(vec3 P, vec3 N, vec3 V, out vec3 sky, out float cover) {
    vec3 light = vec3(0.0);
    sky = vec3(0.0);
    float need = 1.0;
    for (int c = 0; c < PROBE_CASCADES && need > 0.0; c++) {
        float t = clamp(probe_inside(c, P), 0.0, 1.0);
        if (t <= 0.0) continue;
        float ws;
        vec3 ls;
        vec3 l = probe_light_at(c, P, N, V, ls, ws);
        if (ws <= 0.0) continue;
        light += l * (need * t);
        sky += ls * (need * t);
        need *= 1.0 - t;
    }
    cover = 1.0 - need;
    return light;
}
#endif
