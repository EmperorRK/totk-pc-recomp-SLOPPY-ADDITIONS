# The frame, pass by pass

What Tears of the Kingdom draws in one frame as our Vulkan replay sees it, what each target and uniform block holds,
and where the effects we add plug in. Read this before adding or changing a graphics effect. The Maxwell behaviour the
replay must match is in [maxwell.md](maxwell.md); the effects themselves are described for players in
[graphics-suite.md](graphics-suite.md).

Everything here was measured on game 1.2.1 at a 1600x900 scene unless a line says otherwise. A fact that is missing is
unknown, not absent: add it here when you measure it, with how.

## Character skin in the G-buffer

On game 1.2.1 with the ZGW swimsuit, a 2133×1199 frame dump at the right shoulder
showed slot 0 RG values of (12, 253) on the torso and (12, 160) on the separate
arm. The change followed the mesh cut while the albedo and normal stayed continuous.
The red channel identifies skin in both draws. `character.glsl` therefore counts class
160 as a character where the material is skin, and leaves weapons and shields out. The
ray tracing passes, the placed lights, the screen-space reflections and the wet surfaces
all ask it, so the arm is lit like the shoulder.

The rings on that arm are class 160 too, with types 8 and 9 like a weapon's metal (a dump
with `tools/zgw_arm.py --rings`: about 3,000 type 8 and 600 type 9 pixels). Their textures,
`Link_RaulSkin_Ring_*` and `Link_RaulSkin_Ornaments_Time_*`, belong to that arm alone, so
`zgw_arm.py` lists them in `material-maps/zgw-rings.marks` with the kind `character`. The
material layer writes mark 147 (`vk_matlayer.h` `VK_MATL_CHARACTER`) in slot 0's blue on
their pixels, and `character.glsl` counts class 160 with that mark as a character. Mark 147
shades like no mark: it falls among the item marks, and its column of the table's row 3
holds 0. A surface the player picks with the gloss key takes a pick mark instead, and a
picked ring then counts as a held item again.

## The passes of a frame

In replay order. The recogniser is the function in `runtime/vk_pass.c` that tells the pass from its targets alone; the
profiler row is the name under *Base game* in the pipeline profiler (`perf_overlay = pipeline`).

| # | Pass | Targets | Recogniser | Profiler row |
|---|---|---|---|---|
| 0 | Sky lookup | one draw into a 256x256 RGBA16F target of one level, from a 256x32x16 table of scattered light. Its uniforms (vertex and fragment slot 1, 0x80 bytes) are the scattering colour, the sun's direction and the sun's intensity. The sky dome, the sky haze of the lighting shader, the fog on forward-drawn things and the probe below all read it later in the frame | `vk_pass_is_sky_lookup` | Pre-Pass / Cubemaps |
| 1 | Environment cube | two faces a frame of a 64x64x6 B10G11R11 cube whose mip chain ends at 4x4 (5 levels). The game's other small cubes are not it: the probe it is filtered from (4 levels), the filter's scratch cubes (1 level), the inventory's cube (7 levels) | `vk_pass_is_sky_cube` (level 0), `vk_pass_is_env_cube_level` (any level) | Pre-Pass / Cubemaps |
| 2 | Enclosure cube | a 16x16 R16F face of a six-layer image | `vk_pass_is_enclosure` | Pre-Pass / Cubemaps |
| 3 | G-buffer | six or eight colour targets at the scene's size and a D32F depth | `vk_pass_gbuffer` | G-Buffer Opaque |
| 4 | Linear depth | a full-size R32F target without depth (after a six-slot G-buffer) | `vk_pass_is_linear_depth` | Depth Linearize / Downsample |
| 5 | Shadow cascades | four passes, each a layer of one square D16 array | `vk_pass_is_shadow_cascade` | Shadow Cascades |
| 6 | Lighting | eight targets at half the scene's size, the first RGBA8 | `vk_pass_is_lighting` | Half-Res Lighting & Fog |
| 7 | Lighting composite | the scene colour with a D16 depth of its size | `vk_pass_is_composite` | Lighting Composite |
| 6b | Water | the G-buffer of row 3 again (its scene colour, classes, albedo, normal and linear depth), only with water in view, then row 6 a second time; see "Water" | `vk_water.c` `vk_water_plan` | G-Buffer Opaque |
| 8 | Sky, particles, transparents | the scene colour and the G-buffer's depth | none | Forward 3D / Water / VFX |
| 9 | Bloom chain | starts at a quarter of the scene's width or less, into a scene colour target | `vk_pass_is_bloom_start` | Bloom & Post Chain |
| 10 | Tonemap | one draw whose fragment shader is the tonemap (`gfx_shader_is_tonemap`) | the *tonemap mark* draw hook | Tonemap Pass |
| 11 | HUD and menus | the tonemapped picture | `vk_scene_after_tonemap` | HUD & UI |

The game's menus tonemap pictures of their own in frames that draw no world; `vk_scene_world_tonemap` tells the
world's tonemap from those.

## What the targets hold

| Target | Format | Content |
|---|---|---|
| G-buffer slot 0 | RGBA8 | object classes: green 125 or 253 a character, green 32 still pools but also placed objects like palms, bushes, planks and benches (the smoothness tells them apart: 0.94 and more on water, at most 0.71 on the objects in a dry view of Lurelin), red 51 the sea's surface. Green 253 is Link with what he wears and holds, 125 every other character. Alpha is 0 on scenery and 1 on classed objects; with outlines on, `vk_itemtype.c` writes 65 (enemy) or 66 (item, weapon) there. On a character red is the material type, which the lighting composite draws once per value with a depth test against a D16 copy of it (measured on the ZGW player model: 8 cloth and wood, 9 and 10 metals, 11 hair, 12 skin, 13 the eyes; a villager's eyes are 13 too). Each of those draws lies at depth (8 * type + 127.5) / 255, so its fragment shader can read the type from the fragment depth (`cel_off.frag`) |
| G-buffer slot 1 | RGBA8 sRGB | albedo; alpha (not sRGB-encoded) holds material bits: `& 248` the metallic or SSS amount, `& 2` the SSS (skin) flag |
| G-buffer slot 3 | RGBA8 | the packed shading normal and the smoothness, alpha `& 252` (missing in some eight-slot passes). On characters the smoothness carries strokes painted into the texture (ZGW's skin, some of the game's own skins and cloth): read raw they draw white hatching in a specular or reflection term; see "Adding an effect" |
| Scene colour | B10G11R11 float | linear HDR light; the lighting composites into it and everything up to the bloom draws on it |
| Linear depth | R32F | (view depth − near plane) / (far plane − near plane): 0 at the near plane (1 m in the open world), 1.0 at the far plane (25000 m) and for the sky. The view depth is `d * (zfar - znear) + znear` |
| Hardware depth | D32F | the G-buffer's depth |
| Shadow cascades | D16, a square array of four layers | the sun's (at night the moon's) depth, one layer a cascade |
| Lighting target 0 | RGBA8, half size, rounded down (1066x599 for a 2133x1199 scene) | alpha is the sun's visibility; blue: the game's own screen-space occlusion (1 open, lower occluded), copied from the quarter-size SSAO. The composite reads it as texture 0x28 and scales the ambient light of surfaces with material flag `& 1` by about 0.1 + 0.9 x it; `game_ao` (`vk_game_ao.c`) pulls it toward 1 only for environment draws (frame dump of 1.2.1 at Hateno, 2026-12-25) |
| Lighting target 1 | B10G11R11, half size | the light the fog adds (texture 0x2a of the composite). The composite writes surface light x target 4's alpha + this, so the scene colour after it already holds the fog (frame dump, 2026-12-25) |
| Lighting target 2 | B10G11R11, half size, layer 0 of a two-layer array | the diffuse light that is not the sun's: (ambient + the game's own lamps) times 0.1 + 0.9 x the surface's baked occlusion. The composite multiplies it by the albedo. Ambient is the environment cube's level 3 times row 37 of the environment block (c13) near the camera and a sky-to-ground blend by the normal far away. Characters have only the lamps here: their ambient light is one colour blended down the screen between rows 40 and 41 of the same block, made by the vertex shader of their composite draws (output 5) and tinted by row 81 of the light block where the environment mask marks a cave. The environment block is 0x3a0 bytes on 1.2.1 and 0x370 on 1.4.3, which lacks three rows between 42 and 49: the curve for the baked occlusion is row 49 on 1.2.1 and row 46 on 1.4.3. The ambient light's saturation is multiplied by 2 - min(clamp(o x `[30].w`), clamp(baked occlusion x `[31].w`)), o being the game's screen-space occlusion: up to twice as strong in an occluded corner, which is yellow in a shrine |
| Lighting target 3 | B10G11R11, half size, layer 1 of the same array | the game's screen-space reflections (below) times the surface's reflectivity, divided by lighting target 0's red |
| Lighting target 4 | RGBA8, half size | alpha: the share of the surface's light the fog lets through, 1 near the camera (texture 0x2c of the composite); blue: a term the lighting pass takes from the game's 500x400 world map (light-block rows 44 to 46), 1.0 everywhere in the Hateno dump; not the screen-space occlusion (frame dump, 2026-12-25) |
| Lighting target 7 | R32F, half size | the linear depth at half size, same encoding as the full-size one (texture 0x12 of the composite) |
| Game's SSAO | RGBA8, quarter size (533x299 for a 2133x1199 scene) | blue: the game's screen-space occlusion, dithered, the first target of the one-draw quarter-size pass after the quarter-size downsample of normals and depth. The lighting pass copies it into lighting target 0's blue; later passes before the composite write target 0 again |
| Lamp light | B10G11R11, quarter size, layer 0 of a two-layer array | the diffuse light of the game's own lamps, torches and glowing things, the second target of the quarter-size passes before the lighting pass; the lighting pass adds it to the ambient light. It was black in the night frames read at Hateno and in a cave, where the lamps came with the draws in "The game's lamps, one draw each" below |
| Game's reflections | B10G11R11, quarter size, layer 1 of the lamp light's array | the fifth output of the quarter-size SSAO pass: a mirror ray marched a few steps through the depth, its colour from a small copy of the last picture. The SSAO target's alpha is 1 - how sure the hit is, and becomes lighting target 0's red, by which the composite fades the environment cube's reflection out for it. Not light: `game_ao` leaves both alone (shader and frame dump of 1.4.3 in Zanmik Shrine, 2026-12-31) |
| Light volumes | the two layers of lighting target 2, and an RGBA8 target | the light of lanterns and fires near the camera, blended straight into the target after the lighting pass (`vk_pass_is_light_volumes`: three targets and a depth; 28 and 69 draws in two passes at Lookout Landing by night). The lamp light image does not hold it. |
| Lighting target 5 | B10G11R11, half size | the lit scene: the first lighting pass's is the picture of the bed the water's shader reads |
| Lighting target 7 | R32F, half size | the linear depth, with the water's surface only after the second lighting pass |
| Environment cube | B10G11R11, 64x64x6 | the surroundings as the game's probe sees them (terrain and walls too), centred on Link; levels 0 to 3 are filled, level 4 is not (it reads red); level 3 (8x8) is a good ambient colour |

The composite shares texture 0x28 between scenery and characters. In the prepared shaders for 1.2.1 and 1.4.3,
six environment variants use blue for ambient occlusion and six character variants multiply a shading term by it.
The latter also bind the environment mask at 0x1e (see `vk_pass.c` `vk_pass_composite_textures`). Changing blue in
place washed out self-shadows on faces and clothes at Hateno (#499). The draw hook gives only scenery the adjusted
view and keeps the original sampler. The same blue also strengthens the ambient light's colour in the lighting pass
(lighting target 2 above): with the darkness gone, a yellow shade stayed in shrine corners until `vk_skycolor.c`
changed that row of the environment block as well. At 100% the hook schedules no work. XeGTAO runs separately.
At high quality and 2133x1199 it takes 0.31 ms (trace 0.22, denoise 0.10); with `TOTK_GTAO_HALF_RES=1` 0.18 ms (trace 0.06,
denoise with the upsample 0.12), measured on 1.2.1 with nothing else running. In the same scene, with the output at
2560x1440: the distance fade (`vk_distfade.c`) 0.07 ms, debanding at high 1.2 ms (12 scattered samples a pixel; it runs
first after the tonemap, so its timer may also hold the wait for the draws before it) and the CRT filter 0.06 ms. RTX 4090.

Water is in the G-buffer as a flat mirror and the game shades it again in pass 8: keep an effect of the scene stage off
the water classes.

Every image the game renders stays in `VK_IMAGE_LAYOUT_GENERAL`, so an effect samples or writes a target without a
layout change, between barriers.

**Targets share memory.** The game lays targets it does not need at the same time over each other in one pool, and the
replay's images lie there too. The normals (slot 3) are the case that matters: the half-size RGBA16F target of the
particles, and the half-size scene colour after it, start at the same address, and at a 1600x900 scene they cover the
normals' first 512 rows (frame dump at Lurelin in heavy rain, 1.2.1, 2026-12-23). The scene stage runs where the pass
after the composite begins, and in rain that pass is those particles: there the upper part of the normals read as zero,
with a hard horizontal edge at row 512. The last sure moment to read them is the composite's start (`vk_wet_plan` keeps a
copy from there).

## Water

The sea, lakes and rivers are part of the deferred scene, not transparents (frame dumps at Lurelin, 1600x900, heavy rain
and clear, 1.2.1, 2026-12-23). In order:

1. The G-buffer and the first half-size lighting pass, without the water.
2. The water into the same G-buffer: a pass of 32 draws and one of 10, all with the fragment shader `bfa23547c3a731c4`
   (vertex shaders `61abd2549cff3cdc`, `b7d0cd299f416738`, `f1b21d0211aa632c`, tessellated patches for the sea). It writes
   the class red 51, its own colour with foam into the albedo, its normal into slot 3 (smoothness in the alpha), its
   linear depth, and into the scene colour the lit bed below times what the water lets through. The bed is lighting
   target 5 of step 1; what gets through falls with the distance the eye looks through water, from the bed's linear depth.
3. The second half-size lighting pass (3 draws), which lights the water from that normal and albedo.
4. The composite, which lights the water at full size like any surface: sun glint, reflections, fog.

So the scene colour already holds the water at the scene stage, and what is changed in the G-buffer between steps 2 and
3 is lit by the game itself (`vk_water.c`). The material block of the water draws (c11, 0x290 bytes) scales its normals
(rows 14, 18, 19) and shapes the absorption (rows 29, 30); the normals come from an array texture read four times, two
phases that fade into each other along the flow. Rain rings: before the G-buffer the game draws ring-shaped quads into a
256x256 RGBA8 target and copies them to an RG8 map.

## The uniform blocks

`runtime/vk_frame.h` names the rows and `vk_frame_read` decodes them once per scene into a `VkFrame`; an effect reads
`j->fr` (`VkExecJob.fr`) and never a row number. The blocks are arrays of four-float rows.

**The camera block** (fragment uniform slot 1, 0x940 bytes; `c4` in the translated shaders):

| Rows | Content | `VkFrame` |
|---|---|---|
| 0 to 2 | world to view, 3x4 | `view`, `cam_world`, `cam_fwd` |
| 3 to 6 | world to clip | `view_proj` |
| 7 to 10 | view to clip; `[7].x` and `[8].y` are the projection's scales | `proj`, `px`, `py` |
| 14 | x near, y far | `znear`, `zfar` |
| 42 to 57 | a matrix of four rows (x, y, depth, w) for each shadow cascade: the view-space point (x, y, -depth, 1) to the cascade's map, uv = rows 0 and 1 over w, already 0 to 1 | `shadow_m` |
| 44 | the first cascade's depth row; negated, the view-space direction toward the sun | `sun_view`, `sun_world`, `sun_cube` |
| 58 | xyz: the view depths where cascades 1, 2 and 3 begin | `shadow_split` |

**The light block** (fragment slot 6, 0x11c0 bytes; `c9`):

| Rows | Content | `VkFrame` |
|---|---|---|
| 4 | the sun's world direction, pointing away from it | not kept: `sun_world` comes from the shadow cascade |
| 5 | the sun's light | `sun_color` |
| 16 to 18 | a distance fog layer: `[16]` rgb colour and w opacity; ramp `pow(clamp(d * [18].x + [17].w), [18].y)` with d the view distance | `VK_C9_FOG_FAR` |
| 19 to 21 | the other distance fog layer, same shape: `[19]` colour and opacity, ramp from `[21].x`, `[20].w`, `[21].y` | `VK_C9_FOG_NEAR` |
| 26, 27 | the sky haze, which fades the land into the sky's colour (a texture looked up by view direction): `[27].z * (1 - pow(1 - clamp(d * [26].x - [26].y), [27].x))`; `[27].y` and `[27].w` shape the texture lookup | `VK_C9_FOG_SKY` |
| 10 | rgb: the height fog's colour once more | `VK_C9_FOG_HEIGHT_COPY` |
| 28 to 30 | the height fog: `[30]` colour and opacity, `[29]` its ramp over world height, `[28]` its fade-in over distance | `VK_C9_FOG_HEIGHT` |
| 68, 69 | a second height layer: `[68]` colour and opacity, `[69]` its ramp | `VK_C9_FOG_LOW` |
| 44 to 46 | the place in a 500x400 RG16 map of the whole world (fragment texture slot 15): x / 10000 + 0.5, z / 8000 + 0.5. Not cloud shadows | not named yet |
| 48, 50, 52, 56, 57 | shadow fade and bias parameters of the game's lighting shader (`[50].y` is its compare bias) | not named yet |

The environment block (fragment slot 10, `VK_C13_BYTES`), read on 1.2.1. On 1.4.3 it is 0x370 bytes
(`VK_C13_BYTES_143`): the lighting shaders read rows 1 to 39 alike, and what is at rows 49 and 57 here is at 46 and 54:

| Rows | Content | Name |
|---|---|---|
| 1 | `[1].z` is added to the cloud shadow map (fragment texture slot 13, a 1024x1024 BC4 that repeats every 700 m or so, laid along the sun's direction by camera rows 35 to 37, whose w carries the drift) and the sum, held in 0..1, multiplies the sun's visibility. 0 in clear weather, so the clouds' shadows drift over the land; 1 under a closed sky, so they are gone. `[1].y` does the same for the cascades' shadow | `VK_C13_CLOUDS` |
| 28 | `[28].z` strength and `[28].w` offset of a second map (slot 14) that also shades the sun | not named yet |
| 30 | `[30].w`: how soon the scenery's ambient light keeps its own colour as the game's screen-space occlusion opens (lighting target 2 above). Only the lighting shaders of scenery read it. `game_ao` divides it by the share of the occlusion that is kept, from the first lighting pass to the bloom chain | `VK_C13_AO_COLOR` |
| 37 | `[37].x` scales the environment cube's level 3 as the ambient light near the camera | not named yet |
| 38, 39 | rgb: the ambient light far from the camera, blended by the surface normal | `VK_C13_FAR_AMBIENT` |
| 36 to 57 | written by the GPU in the middle of the frame, measured from the environment cube | |
| 49 | the curve of the baked occlusion | `VK_C13_OCC_CURVE` |

A fragment uniform slot N of the composite's draws is the translated shaders' `c(N + 3)`. The fog rows also carry the
cave fog and the murk under water: scaling them changes all three. The game binds the light block at slot 6 of every
stage and at other slots of a few passes, always at one address per view; forward-drawn things take their fog from
rows 16 to 18 in the vertex shader.

The game changes its fog with the weather it picks when a save loads: on the same save the opacities `[16].w` and
`[30].w` were 0.04 to 0.20 and 0.06 to 0.28 from one start to the next, and cloud shadows come and go. Two starts are
not comparable for anything that touches fog or light. Compare inside one run: `TOTK_AB=<seconds>` with the setting
switched by `rt_ab()`, and a picture series (`TOTK_SHOTS=w<lo>-<hi>:1`).

Directions and the environment cube: the cube takes a world direction with z negated (`VkFrame.sun_cube` is the sun's
direction ready for it).

**The environment block** (fragment uniform slot 10, 0x3a0 bytes on 1.2.1, 0x370 on 1.4.3; `c13`), read by `vk_frame_read_env`:

| Row | Content | `VkFrame` |
|---|---|---|
| 1, w | the rain falling now: 0.8 in heavy rain, 0.725 in rain and in a sunshower, 0 in snow, cloudy and clear weather; changes at once with the weather | `rain`, scaled to 1 in heavy rain |
| 14, w | the wetness the game keeps for its own surfaces: 1 in heavy rain, then falling by about 0.015 a second, in lighter rain too | `wet` |
| 49 (46 on 1.4.3) | the curve a surface's baked occlusion goes through | `occ_curve` |

Measured at Lurelin on both versions by switching `world_weather` in one run (2026-12-24).

To find a row: dump a frame (`TOTK_DUMP=w<ms>`, [agents/running.md](agents/running.md)), take the pass's fragment
shader from the shader cache, and read it with `spirv-cross --hlsl --shader-model 50` (the GLSL back end refuses the
game's shadow sampling).

## The game's lamps, one draw each

After the half-size lighting pass the game adds its lamps to lighting target 2: a pass with three targets at half the
scene's size (layers 0 and 1 of that image, B10G11R11, diffuse and reflected light; an RGBA8) and the D32F depth, one
sphere for each light in view. Hateno's campfire at night has 17, the first cave with a torch 3. The pass before it, with
the same targets and as many draws or fewer, was not looked at further.

What each draw binds in uniform slot 1 (`c4` in the shaders) is `cGamePointLight` of the game's `AglLightShader` file, which
is byte-identical in 1.2.1 and 1.4.3:

| Row | Holds |
|---|---|
| 0 | x: the sphere's radius, 1.05 x the reach; y: 1 / reach²; z: metres that a wall cube value of 1 stands for (20, less indoors); w: how dark the place behind a wall is, 0 without a wall cube |
| 1, 2 | two corners of a box in the world around a light with a wall cube |
| 3 | rgb: colour times strength; w: the light's size (m), nearer than which it grows no further |
| 4 | xyz: the world position |
| 5 | xyz: the position in view space; w: how far past a wall the light goes on (4 m) |
| 6 | w: the width of the soft edge there (2 m) |

The light at distance d is `rgb * min(size / d, 1)² * (1 - (d / reach)⁴)²`; `rgb * size²` is the light one metre off: 7 for
a wall lamp, 32 for a street lamp, 27 for a campfire, 100 for a torch (red channel). The nearer lamps have a wall cube, an
R8 cube of 3x3 a side: for a direction in the world, divided by its longest axis, how far it is to a wall; 1 is no wall.
Slot 0 of the draw has the camera (rows 0 to 3 view-projection, 7 to 9 view to world with the camera's position in w).

`vk_gamelights.c` reads these blocks at the draws and hands out the nearest lights with a fade; the volumetric fog uses
them, and so do the ray-traced lamp shadows (`hwrt_game_lights`).

The file has 18 kinds of light. What the others hold was read from their shaders. Where they occur comes from the kind an
actor names in its `LightObjectParam`, and from the shaders that test and play folders have met so far:

| Program | Where | Block |
|---|---|---|
| `head_light` | `LightType: SpotLight`: the Zonai light (`SpObj_FlashLight_A_01` and `_02`, 75 degrees, 50 m) and the head of a golem and of Mineru's (90 degrees, 25 m). Seen with the Zonai light; the golem's is concluded from the same kind in its parameters | `cGameHeadLight`, slot 1, below |
| `spot` | met in folders with longer play; in which place is not known. No reflected light | `cLppSpotLight_UBO`, slot 2 (slot 1 has the camera): 8 rgb colour, w 1 / reach; 10 xyz view position, w fall-off along the beam; 11 xyz direction, w fall-off to the edge; 13 y, z the cone |
| `search` | met in none. By its name the searchlights `FldObj_CannonSpotlight_A_01` and `_B_01`, unproven | `cGameSearchLight`, slot 1: the rows of `spot` less four; one variant also checks a height map seen from above. No reflected light |
| `line` | met in many folders; what has one is not known | `cGameLineLight`, slot 1: 0 xyz one end in view space, 1 xyz from there to the other end, w that length squared; rows 2 to 7 not identified |
| `circle` | met where `head_light` was; what has one is not known | `cGameCircleLight`, slot 1: 1 w the circle's radius, 3 xyz its centre in view space, 4 xyz its axis; the rest not identified |
| `ring`, `mirror`, `cook_set`, `check_point`, `light_ball`, `dgn_entrance`, `dgn_goal`, `flood_light`, `depth_shadow_point`, `dark_reveal_box`, `dark_reveal_sphere` | `light_ball`: brightbloom seeds and zonaite charges, `check_point`: lightroots, `dark_reveal_*`: dungeons and the castle's depths | not read through |

`spot` and `search` light a place by `rgb * clamp(1 - d / reach)^a * clamp(cos * y - z)^b * max(dot(N, L), 0)`, with cos
the angle to the beam. `cGameHeadLight`, all in view space:

| Row | Holds |
|---|---|
| 4 | y: 1 / reach²; z: the light's size (m); w: fall-off along the beam |
| 5 | rgb: colour times strength |
| 6, 7 | xyz: the tip of the cone, which the distance d and the angle are measured from; the beam's unit direction |
| 8 | x: fall-off toward the cone's edge; y, z: the cone |
| 9 | xyz: the light itself, 1.3 m before the tip for the Zonai light: the reflected light comes from there and row 12 counts from there |
| 10 | y: reach / size |
| 11 | x, y, z: how much less smooth surfaces get, as in row 7 of a point light |
| 12 | 1000 and 1 for the Zonai light in the open. x: metres from row 9 up to which the light is full; y: metres more until it has ended |

Its light is `rgb / cos * max(dot(N, L), 0) * (1 - (d / reach)⁴)² * ((row10.y - max(d / size, 1)) / (row10.y - 1))^row4.w *
clamp(cos * y - z)^row8.x * (1 - clamp((dist(row 9) - row12.x) / row12.y))²`. The lamp shadows (`hwrt_game_lights`) cover
this kind as well. The other kinds keep the game's light as it is.

With `lamp_tint` above zero or `lamp_strength` away from 100%, the serial draw or the chunk scan checks the position
against slot 0's view-to-world rows. It mixes row 3 RGB towards the chosen hue at the original luminance (using
`vk_frame_tint`'s gain limit), then scales the result. `vk_usnap_lamp` writes those three floats once per address in
the submission copy and flushes them. A head light gets the same in its row 5, once its block has proved itself (`is_spot`). Without a usable copy the lamp keeps its own colour. Fog and shadow weights
use the same RGB as the sphere, and light picked up from the lit scene already includes the edit. The block has
no reliable source type to distinguish a fire from a coloured lamp. The change is made on the CPU: on 1.2.1 at
4K with 11 to 36 lamps in view the GPU time moved by -0.23 to +0.03 ms, inside the 0.35 ms spread of the readings.

## Changing what the game itself computes

An effect adds a pass; a control changes the numbers the game's own shaders read. The replay binds uniform blocks from
a copy taken when a submission starts (`vk_usnap.c` `vk_usnap_begin`), and `vk_frame_edit` (`runtime/vk_frame.c`)
edits the light block (`edit_light`) in that copy. Guest memory stays the game's, every pass that binds the block sees
the change (the lighting passes and the forward passes alike), there is no GPU cost, and the setting is live. *Fog*
(`fog`) works this way, and so do the sunlight and the fog's colours of the sky and environment colour settings.

A picture the game makes and reads again can be changed as soon as it is made: a draw hook that recognises the pass
returns `VK_FX_DRAW_PASS_END` and works in `pass_end`. `vk_skycolor.c` recolours the sky lookup so, and every reader
agrees.

The environment block does not work this way. After the G-buffer the game measures the environment cube on the GPU (a
compute shader and a quarter-size pass that write a storage buffer) and copies rows 36 to 57 from there into the
block, which drops the uniform copy of it; the lighting then reads guest memory. And the next frame's probe, which the
cube is filtered from, is lit by those rows, so a cube that stays changed feeds back into itself. `vk_envcolor_plan`
therefore changes the block and the cube as the first lighting pass starts and puts both back where the bloom chain
starts.

The gloss of a surface is changed as the game draws it into the G-buffer, by type of item (`vk_itemtype.c`, the Materials
page, `type_<name>.gloss` in `materials.ini`). A draw's type comes from the file names of its textures: `romfs_open` notes each
`TexToGo` file whose name tells a type (`vk_itemtype_name.c`), a worker works out the content id its texture will have
in memory, and the draw hook looks up the ids of the bound textures. The terrain has no names; it is the draw whose texture
arrays have 64 layers or more. A type whose value is not 0 draws with a copy of the game's fragment shader that moves the
smoothness in slot 3's alpha. So the game's own light, the reflections and the wet surfaces all read one changed value, and no
pass is added. A value of 0 for every type leaves every shader as it was. Left alone: hair, skin and eyes, the sea,
draws that blend into slot 0 or 3 (decals), and surfaces whose textures only carry a number (`CmnTex_<hash>`).

On characters the composite replaces the painted smoothness ("Adding an effect", 6), so there the copy also writes a mark,
248 + type, into slot 0's blue where no material mark is; `material.glsl` `material_item_gloss` finds the type's value in row
3 of the material table. A pixel with a material mark belongs to an outfit and takes the armor value. World surfaces
get no mark: the game's lighting reads slot 0's blue there.

A single surface can have a level of its own, picked with the gloss key (`vk_itempick.c`, `glossy-surfaces.txt`). It is named by
the content id of its colour texture, wins over its type and takes the same way: the copy samples the level's value
instead of the type's, and on characters the mark is 144 + level - 1, or, where a material mark is, that mark with the level's
gloss bits. The key finds the surface with occlusion queries: for one frame `op_draw` and its siblings record each G-buffer
draw once more in front of itself with the scissor at the middle pixel (`pick_open`), and the last draw in submission order
that left a sample is the visible one. The G-buffer keeps its content, because the extra draw writes the values the real one
writes there.

A new control of this kind is a line in `edit_light` once the row of the block is known. What to check: the block is
found by the address bound at slot 6, so a pass that binds another block with its own copy of the numbers is not
reached; every term the shaders add is in the table (a 0 % that leaves something behind means a term is missing: the
sky haze was found that way); and the rows hold on both game versions (the fog rows read the same on 1.2.1 and 1.4.3).

## Where our effects run

All of them are rows of `vk_fx_hooks` in `runtime/vk_pass.c`, taken in the same order by the sequential replay, the
chunked replay's scan and the job runner. A row with a `draw` hook says with `.at` (`VK_FX_AT_*` in `runtime/vk_pass.h`)
which draws it is asked at, by the shape of the pass; a row that says nothing is asked at each of a frame's thousands.

| Point | When | Scene colour holds | What runs there |
|---|---|---|---|
| Contact shadows | right after the composite, before the scene stage | opaque geometry, lit | `vk_contact.c` |
| Water (`VK_JOB_WATER`) | between the water's G-buffer pass and the second lighting pass; without water in view, right before the composite | the bed seen through the water | `vk_water.c` |
| Game's occlusion (`VK_JOB_GAME_AO`) | right before the composite, with `game_ao` below 100 | the bed seen through the water | `vk_game_ao.c`: environment draws read a view with blue fixed at 1 at 0%, or a half-size copy with blue blended toward 1 at 1–99% |
| Normals kept (`VK_JOB_WET_KEEP`) | right before the composite, while surfaces are wet | the bed seen through the water | the copy of the normals `vk_wet.c` reads at the scene stage |
| Scene stage (`VK_JOB_SCENE_FX`) | right after the composite | opaque geometry, lit | the rows of `stages[]` in `vk_scene.c`: MSAA edge resolve, hardware ray tracing, ambient occlusion (full- or half-res XeGTAO), placed lights, screen-space reflections and GI, wet surfaces, smooth distance fade-in (`vk_distfade.c`), outlines (`vk_outline.c`), depth of field |
| Late stage (`VK_JOB_SCENE_LATE`) | at the first pass of the bloom chain | the finished scene: sky, water, transparents | the rows of `late[]` in `vk_scene.c`: volumetric fog, particles, adaptive exposure, light beams, sun rays, motion blur (with moving objects it asks `vk_dlaa.c` for the frame's motion vectors, which are then made here) |
| Scaling | where the game scales the scene | | DLSS, FSR and TAA (`upscaler.c`, at the point `vk_dlaa.c` finds) |
| Tonemap | the game's tonemap draw | | HDR tonemap swap, the colour grade's stand-in |
| Before the HUD | when the tonemap's pass ends | the tonemapped picture | colour grade stage 2 with the film look (SDR only), then the rows of `rows[]` in `vk_post.c`: depth effects, watercolor, debanding, sharpening, the mirrored world, retro screen filters (after the mirror, so that the red and cyan eyes and the color stripes stay on their own sides) (SDR and HDR; the full-res passes wait for the upscaler's picture when it comes after the tonemap) |
| Over the picture | when the tonemap's pass ends, after the grade and `vk_post.c`; over the upscaler's output where that runs later | the graded picture | rain on the lens (`vk_rain_lens.c`) |
| Purah Pad map | the end of the pass that draws the map's tiles, up to 17 draws into an RGB10A2 target of 2250 x 1080 layout units (1500x720 at 720p) that the next pass lays under the icons. A tile's vertex uniforms at slot 0 hold its size and middle in floats 16 to 23, rows (s 0 0 x) and (0 s 0 y), 1000 m at 300 units: the map screen's own fields run up to 360 m ahead of them while the map glides | the tiles without icons | fog of war (`vk_map_fog.c`) |
| Behind Link in the inventory | when the tonemap's pass ends in a frame of the inventory, wherever the depth of its character scene is still the cleared one | the graded picture and that depth (`vk_scene_figure_depth`) | the theme's color or the player's picture (`vk_inv_bg.c`) |
| Purah Pad photo | the shutter's copy of the picture into a 1280x720 RGB10A2 target | the finished picture without the HUD | the filter of `vk_pad_photo.c` in place of the game's one-sample copy |
| HUD | each HUD draw | | HUD hide |

The scene colour at the scene stage already holds the fog of the composite. An effect that darkens a surface there
multiplies the fog too and draws dark marks in front of it: take the fog's light out first and put it back, as
`gtao_denoise.comp` does with `VkExecJob.fog_in`, `.fog_t` and `.half_depth` (lighting targets 1, 4 and 7).

The game makes its bloom from the scene colour at the late stage's point, so light added at the scene stage blooms and
light added at the late stage does not.

Below native (a scene smaller than the output: a DLSS or FSR mode, or the game's own 5/6) the tonemap and the FXAA run
at the scene size before the scaling pass, on 1.2.1 and 1.4.3 alike (frame dumps at DLSS Quality, 2560x1440, Hateno
hill, issue 317): the tonemap (fragment shader `38c57aecdb73d1b8`) writes a scratch target of the scene's size and the
FXAA (`74315e0de33fa4ec`) draws it back into the light target without depth, which the upscaler then reads. While an
upscaler scales, or with `fxaa = 0`, that FXAA draw gets a plain copy in its place (`game_fxaa.c` `vk_dlaa_skip_draw`).

A job carries what its stage may read (`VkExecJob` in `runtime/vk_exec.h`): the scene colour, the linear and hardware
depth, albedo, normal, object classes, the lighting target, the environment cube when it is fresh, the shadow cascades
(late stage, and the stage before the composite when the game drew them this frame), the reprojection into the previous scene, and the `VkFrame`.

## Adding an effect

1. Pick the stage by what the scene colour must hold (table above) and add a row to `stages[]` or `late[]` in
   `vk_scene.c`: a `wanted` function (the setting is on) and an `exec` that returns at once when it is not.
2. Read inputs from the job and `j->fr`. An input the job lacks is captured in `vk_scene_plan` from the pass that
   renders it and added to `VkExecJob`; a target the chunked replay resolves late also needs a line in `vk_fx_revive`.
3. A uniform row that is not named: add it to `vk_frame.h` and the tables above.
4. Give it a profiler scope (`runtime/vk_prof.h`, `SCOPE_META` in `vk_prof.c`) and measure it with
   `perf_overlay = pipeline`: the `vk_prof: at exit` lines give its average and peak.
5. The setting: one row in `runtime/cfg_table.c`, `runtime/ui/menu.cpp`,
   `runtime/ui_text.c` and `.h`, `totk.ini.example`, a cost note in `runtime/ui/gfx_costs.h` (only for a setting on a
   Graphics tab), then `python tools/menu_map.py --write docs/settings-menu.md`.
6. An effect that reads the smoothness (slot 3 alpha) treats painted character surfaces as rough: where slot 0 marks a
   character (green 125 or 253) and slot 1's alpha has neither metallic bits (`& 248`) nor the SSS flag (`& 2`), take
   smoothness 0.22 (roughness 0.78). `ssrt_apply.comp` `main` does this for the reflections, keeping glossy floors and
   ice; `cel_off.frag` `main` uses the same value for every such pixel, and the menu's character view gets its own
   clamp from `vk_cel.c` `soften_cel_spirv`.
7. Check with replay workers 0 and 4, once with `TOTK_VK_VALIDATION=1`, and give it a debug view that shows the
   effect alone: cloud cover differs from one start to the next, so two screenshots of the whole picture prove little.

## Not known yet

- Row 10 of the light block, a copy of row 30 that no shader of the frames read so far uses.
- What the game's compute dispatches that sample the shadow array do (possibly its own volume fog).
- The remaining rows of both blocks, and the blocks of the passes after the composite.
- Whether the shadow rows and the light block hold on game 1.4.3 (the view, projection and sun rows do: the
  effects that read them run there).
