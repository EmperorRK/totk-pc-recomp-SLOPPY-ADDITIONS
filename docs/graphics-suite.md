# Custom graphics suite (SLOPPY ADDITIONS fork)

This fork of TotK Recomp (game **1.2.1** or **1.4.3**) adds a custom rendering suite on top of the stock
port: scene-stage colour grading, a free camera with photo tools, screen-space AO/GI/reflections, hardware ray tracing,
hardware MSAA, a GPU/CPU pipeline profiler, and a packaging tool for a self-contained custom setup.

The graphics suite is experimental. Enable one option at a time and check frame times after each change.
Unless a section specifies a newer test, timings were recorded on the earlier 0.5.1 base with game 1.2.1.

How each feature was built: [graphics-suite-devlog.md](graphics-suite-devlog.md).

## Features

Everything here is off by default, so a stock install behaves exactly as before. Turn a feature on from the F1 menu, or
by setting its key in `totk.ini` (the menu writes the same key). Each section says what it does, where it is, what it
costs and what to watch out for; the measured costs are the cave test scene at 3840x2160 on an RTX 4090 from
[Measured performance](#measured-performance).

### Cel-shading toggle

Swaps TotK's cel-look fragment stage for `cel_off.frag`, so the game's own shading can be compared against a non-cel
version without touching the game files.

- **On:** `cel_shading = 1`, live from the **Lighting** tab (Style).
- **Cost:** no separate figure is measured.
- **Caveat:** it changes the game's intended look; switch it off to get the cel shading back.
- **Hair and skin:** the game draws its character lighting once per material type, so `cel_off.frag` knows hair,
  skin and eyes apart. Hair gets strand highlights (a band across the strands from the sun and from the sky, and
  light through its edge from behind) instead of a mirror; skin gets a broad, soft sheen and a warm tint where the
  model's baked occlusion darkens it. The model has no strand direction to give, so the strands are taken to hang
  down the head.
- **Smooth occlusion and shadow edges:** a model's baked occlusion has four levels of darkening, which the cel look
  turns into lines; shaded smoothly they would be bands with hard edges. `cel_off.frag` rebuilds the gradient between
  the levels from the contours around each pixel (`smooth_char_ao`, up to 4 cm of surface). The shadows the game and
  ray tracing hand it are on or off at half size, so the edge of a shadow on a character gets averaged over a few
  texels (`soft_sun`). Both cost only where there is something to smooth: in creases and at shadow edges.

### Eye highlights

Gives the eyes of characters a catchlight and keeps the iris readable in shade. In the world an eye shows no
highlight of its own: the eye is a nearly flat disc, so the lighting's specular term lights all of it or none, and
the only light it could reflect is the sun. With cel shading off the eye also darkens with the socket around it.

- **On:** *Eye highlights* on the **Lighting** tab (Style), key `eye_light` 0 to 200 (percent, 0 = off, the
  default), live.
- **What it draws:** a round highlight up and to the left of each eye's centre and a small one down and to the
  right, as the game's own eye textures place their two dots. Their brightness is the light on the face around the
  eye times a fixed gain, so they are bright by day and faint at night, and they shrink as the lids close. An eye
  less than about three pixels high gets no highlight, since one smaller than a pixel would flicker.
- **The floor** (`eye_light_floor`, percent, default 125): the eye is at least its own colour under the face's
  light times this, so the socket's occlusion and the lashes do not dim it below the skin beside it.
- **The sky** (`eye_light_sky`, percent, default 0): a soft reflection toward the top of the eye. At 100 it washes
  the iris out, which is why it is off.
- **How an eye is found:** by the material type the game writes into G-buffer slot 0 (red 13 on a character; see
  [pipeline.md](pipeline.md)). Hair and nails share the eyes' full smoothness, so the smoothness cannot tell them
  apart. Checked on the ZGW player model and on a Hateno villager; `eye_light_debug = 1` paints the pixels it
  takes for eyes in magenta.
- **Where it runs:** a row of the scene stage after the placed lights (`vk_eyelight.c`, `eye_light.comp` and
  `eye_light_apply.comp`), so the light it reads already holds the ambient occlusion, the ray tracing and the placed
  lights. It measures the face's light from diffuse non-metallic skin or cloth around the eye, falling back to the
  eye's own bright sclera and iris on outfits with glossy or non-skin faces (such as slime or metallic helmets).
- **Cost:** 0.04 ms on an RTX 4090 at a 1600x900 scene (the pipeline profiler's *Eye light* row).
- **Caveats:** nothing with hardware MSAA (the scene colour must be single-sample). The character view of the
  inventory is not part of the scene stage and is unchanged. Enemies and animals were not checked.

### Free camera and photo mode

Free-fly camera with orbit, Dutch roll (±180°), live FOV, and exponential smoothing/inertia; **Hide HUD**; **safe
slow-mo** at 15-200 % time scale; and **photo-mode bokeh DoF** with f-stop, focus distance/auto-focus, max blur and
bokeh gain. *Measure focus distance* locks the manual focus onto what is in the centre of the frame; *Reset focus
distance* returns it to 8 m, and *Link* as the focus mode keeps the focus on him while the free camera is on.

The camera can also travel with Link (`freecam_follow`), keep aiming at him (`freecam_look_at`), have the player look back at it with the eyes or the head and eyes (`freecam_player_look`), circle him by itself
(`freecam_orbit_speed`), keep its height (`freecam_level_flight`), sway as if held by hand (`freecam_sway`) and keep his
size while zooming (`freecam_dolly_zoom`). What a photo is, from the self-timer to its shape, is in
[controls.md](controls.md#screenshots).

- **On:** the **Free camera** tab; the keys are `freecam_*` and `dof_*`.
- **Cost:** no separate figure is measured.
- **Caveats:** slow motion is clamped to ≥ 1/240 s so Havok cannot be destabilised; Hide HUD leaves the F1 menu
  visible.

### Scene-stage colour grading

Runs **before the HUD**, so the interface keeps its own colours while the 3D scene is graded.

- Tonemap shader swap with **Game**, **Filmic** and **AgX** curves, in linear light through a **16F scene alias and
  scratch** at full resolution.
- Pre-HUD compute grade: exposure, contrast, saturation, vibrance, chroma, hue, temp/tint, gains, black/white points,
  pivot, S-curve, shadows/highlights, mono and scene-linear white balance.
- **Chroma** scales every colour's OkLab chroma by the same factor at the same hue and lightness, so blue stays blue
  and saturated colours keep their brightness, unlike Saturation, which blends towards grey in RGB. Raised chroma is
  eased into what the screen can show instead of being clipped there, which would move the hue.
- **Colour ranges** (`color_red_hue`, `color_red_sat` and the same for yellow, green, cyan, blue and magenta) turn the
  hue and scale the chroma of one colour in OkLab at the same lightness. Neighbouring ranges blend into each other and
  greys stay. **Split toning** (`color_split_*`) adds a tint without brightness to the shadows and another to the
  highlights; `color_fade` lifts black to grey. They run in the grade's pass, in SDR only, and are skipped while neutral.
- **10-bit SDR output** with ordered (Bayer 4×4) or triangular-PDF dither, **`.cube` 3D LUTs** (33³ or 65³,
  tetrahedral or trilinear), **clarity**, and HDR output graded the same way.
- **Film look:** `color_vignette` darkens the picture toward its corners with a lens's falloff, applied to the light
  itself (at 100 % the corners keep a quarter of it); `color_grain` adds grey grain that changes every frame and is
  strongest in the midtones; `color_chromatic` reads red and blue a little further out and further in than green, the
  shift growing with the square of the distance from the centre. All three run in the grade's pass before the HUD.
- **Automatic colour correction:** `color_auto_black`, `color_auto_white` and `color_auto_mid` measure each frame on
  the GPU (the darkest and brightest colour per channel and the average colour of the midtones) and pull the darkest
  colour to black, make the brightest neutral at the same brightness, and remove the cast left in the midtones. The
  measurement eases over `color_auto_time` seconds, so the correction follows the scene without pumping.
- **Bloom:** `color_bloom` adds a glow around what is brighter than `color_bloom_threshold`, blurred over
  `color_bloom_width` pixels (at 1080p) at a quarter of the size and laid over the picture with a screen blend, before
  the HUD. It is on top of the game's own bloom, which `scenery_bloom` scales. `color_clarity_limit` caps how much
  clarity changes a pixel, so strong edges keep no halo.
- **On:** the **Color** tab; the keys start `color_`, with `color_sdr_*` and `color_hdr_*` for the two grades.
- **Cost:** SMAA, colour and present share 0.56 ms, 4 % of the custom cost.
- **Caveats:** the LUT, clarity, automatic colour, bloom and film look rows are SDR only; `color_bypass` restores stock output exactly; captures are
  8-bit (see [Known issues](#known-issues)).

### Ambient occlusion

Full-resolution **XeGTAO** horizon-based AO with a depth-aware bilateral denoise.

- The horizons are measured around the game's own shading normal (G-buffer slot 3) where the frame has one, which is
  smooth across the edges of large polygons: the hard dark lines the depth's normal drew along them are gone, and a
  normal map's relief gets a light shading. Half of the lean between the shading normal and the triangle it is drawn
  on is taken out again, or every triangle of a smooth low-polygon wall would show as a gradient. Without a shading
  normal the normal is rebuilt from depth as before.
- **On:** `gtao_quality` off/low/medium/high/ultra, plus `gtao_strength`, `gtao_radius` in metres and `gtao_debug`,
  on the **Lighting** tab (Ambient occlusion).
- **Cost:** 0.97 ms, 6 % of the custom cost.
- **Caveat:** it is full resolution, unlike the half-resolution SSR/SSGI.
- **The game's own occlusion** (`game_ao`, percent kept, 100 by default; Lighting tab, Ambient occlusion): the game
  works out an occlusion of its own at quarter size, copies it into the blue of lighting target 0, and its composite
  scales the ambient light of most surfaces with it. Players report dark edges and flicker on far buildings at high
  resolutions from it (issue #435). Below 100 a half-size pass right before the composite pulls it toward none
  (`vk_game_ao.c`), so XeGTAO or the ray-traced occlusion can take its place.

### Anti-aliasing and downscaling

- **SMAA 1x** run pre-HUD at full resolution, off/low/medium/high/ultra. Low and medium treat every flat or steep run of
  an edge by itself. High and ultra also follow a staircase of one- and two-pixel steps (`smaa_diagonal` in
  `smaa_weight.comp`), lay one line from its first to its last step and give each pixel the area that line cuts off.
  Against 16x16 supersampled edges at all angles (RMS error of 255, high): 35 without SMAA, 9 with it; 3 to 15 between
  38 and 52 degrees, where the runs alone reach 17 to 21.
- **Sharp SSAA downscaler** for when the game resolution exceeds the window: bilinear, Catmull-Rom or **Lanczos-3**.
- **On:** the **Anti-aliasing** tab (Anti-aliasing and Supersampling); keys `smaa`, `downscaler` and `sharpness`.
- **Cost:** SMAA shares the 0.56 ms with colour and present; the downscaler only runs when the game resolution
  exceeds the window.
- **Caveat:** hardware MSAA is a separate option, below.

### Screen-space ray tracing

**Hi-Z SSR** for reflections and **multi-bounce SSGI** for diffuse GI, both at half resolution against a shared 5-level
Hi-Z depth pyramid, with an **A-Trous wavelet denoise** and a bilateral apply.

- SSGI casts its rays around the game's shading normal and changes its ray directions every frame; a **temporal
  accumulation** pass then blends each frame into a history that follows the camera (about ten frames), and drops the
  history wherever the surface it showed is no longer the one on screen. The blotches and dots of a single frame
  average out.

- SSR keeps a history too: each frame is blended into the frames before it (about eight), read where the reflected
  picture stood in the previous frame (behind the surface, at the reflected thing's distance) and held within the
  range of the current frame's neighbourhood, so a moving reflection leaves no trail. On the Lightning Temple's
  polished floor the frame-to-frame flicker of the reflection fell from about 6 % of its brightness to about 1 %.
- A reflection ray that finds nothing on screen ends in the **game's environment cube**: a 64×64 probe of the
  surroundings (terrain, walls, sky) that the game renders around Link and filters every frame. The screen hit fades
  into it toward the picture's border, so reflections no longer stop where the reflected thing leaves the screen.
  Water takes no cube, because the game draws its own reflections over it; `ssrt_debug = 4` shows the cube alone,
  laid over the scene.
- SSR reads material smoothness from the full-resolution G-buffer after upsampling. This keeps reflections off matte
  pixels even when they share a depth with glossy neighbours. If the matching normal and smoothness texture is
  unavailable, the renderer skips the extra reflections for that pass. SSGI can still run.
- Ray budgets scale with quality: SSGI 2/4/6 rays at 10/14/18 steps, SSR 24/40/64 steps.
- **On:** the **Lighting** tab (Screen-space reflections, Screen-space GI); keys `ssr_quality`, `ssr_strength`,
  `ssgi_quality`, `ssgi_bounce` and `ssrt_debug`.
- **Cost:** 3.68 ms, 24 % of the custom cost (build `aa9d71a`). SSR alone at High, with its history and the cube,
  measured 0.1 ms a frame on an RTX 4090 at a 1600×900 scene (Lightning Temple).
- **Caveats:** the contribution is unproven in dim scenes (see [Known issues](#known-issues)). The environment cube
  is coarse and centred on Link, so what it shows in a reflection is blurred and a little out of place next to a
  screen hit. Reflections reach surfaces the game marks as smooth; outdoors on dry ground that is very little.

### Sun rays

Beams of light and shade in the air where trees, cliffs and clouds stand in front of the sun
(`runtime/vk_shafts.c`).

- The light is the game's own finished sky, taken where its bloom chain starts. At a quarter of the scene's size, the
  sky that shines (well above the sky's mean brightness, and near the sun's direction) is added up along each pixel's
  line toward the sun's place on the screen, and the sum is added to the scene in proportion to the air in front of
  each pixel. The beams therefore have the colour of the hour, keep their weight whatever the game's exposure is, fade
  under an even overcast and are absent indoors and underground.
- The sun's place comes from the direction of the game's first shadow cascade. The shafts fade out as the sun leaves
  the picture and stop when it is behind the camera. Checked from mid-afternoon into the night on the Lurelin beach:
  the shafts take the sunset's colours and are gone once the sky is even after dusk. At night the direction is the
  moon's; with the moon behind a cliff nothing is added, and a moon in open sky has not been looked at.
- **On:** *Sun rays* on the **Lighting** tab (Atmosphere), key `sun_shafts` 0 to 100; `shafts_debug` shows the shafts alone (1) or the
  sky light they are made from (2).
- **Cost:** three compute passes, two of them at a quarter of the scene's size: 0.05 ms a frame on an RTX 4090 at a
  1600x900 scene (the pipeline profiler's *Sun rays* row).
- **Caveats:** a screen-space effect: only what is on screen can cast a shaft. The game's own bloom is made before the
  shafts, so they do not bloom.

### Light beams

Sunlit air between the shadows of trees, roofs and cliffs, read from the game's own shadow maps
(`runtime/vk_beams.c`). Unlike the sun rays above, the sun does not have to be in the picture.

- At a quarter of the scene's size each pixel walks its view ray (24 steps, up to 160 m, finer near the camera) and
  asks the game's four shadow cascades whether the sun reaches each point, the way the game's lighting shader reads
  them. The lit share of the air is added to the scene at full size with a blur that respects depth edges.
- Air further off counts for less, so an open plain gains a light veil and the beams stand where lit air and shaded
  air alternate. The light is strongest looking toward the sun and falls to a fifth looking across it; its colour is
  the game's environment cube toward the sun, so the beams follow the hour.
- **On:** *Light beams* on the **Lighting** tab (Atmosphere), key `light_beams` 0 to 100. `light_beams_debug` shows
  the beams alone (1) or the shadow maps' answer at the surface (2), which matches the scene's shadows.
- **Cost:** two compute passes, one at a quarter of the scene's size: 0.03 ms a frame on an RTX 4090 at a 1600x900
  scene (the pipeline profiler's *Light beams* row).
- **Caveats:** beyond the shadow maps' reach the air counts as lit. Clouds do not cast into the maps, so cloud shadows
  make no beams. The game's own bloom is made before the beams, so they do not bloom. Looked at by day on the Lurelin
  beach, in Lurelin, Hateno and at a river; dusk, night and caves are not checked.

### Wet surfaces

In the rain, ground, stone and grass turn darker and glossier, puddles spread on level ground and mirror what stands
around them, and drops draw rings on them (`runtime/vk_wet.c`, `runtime/shaders/wet_*.comp`).

- The wetness and the rain come from the game's own frame data. A film on the surfaces builds up within half a minute of
  rain and dries with the game's own wetness, in about a minute; the puddles take about a minute to fill and a few
  minutes to dry.
- **Under roofs and in caves it stays dry.** Each pixel climbs straight up through the game's shadow cascades and stops
  where something solid is in the way; the game's own mask of interiors closes rooms.
- What the water reflects is traced through the scene on screen at half size, with the game's environment cube where
  the ray finds nothing. Characters, water and the sky are left as the game draws them.
- **On:** *Wet surfaces* on the **Sky and weather** page, key `wet_surfaces` 0 to 100. `wet_puddles` sets how much of
  the level ground turns into puddles, `wet_always` keeps the world at least that wet in any weather, for photos.
  `wet_debug` shows film, puddles and open sky (1) or the reflections alone (2).
- **Cost:** 0.23 ms on an RTX 4090 at 2560x1440 output (a 2133x1199 scene) with puddles at 100, nothing while the world
  is dry.
- **Caveats:** a roof the shadow maps do not hold (far away, or with the sun's side of it out of their reach) lets the
  rain through. So can a spot the sun reaches at the mouth of a cave under a thick hill. Puddles lie where the ground is
  level, not where the terrain has a hollow.

### Realistic water

The sea, lakes and rivers, each part with a strength of its own (`runtime/vk_water.c`, `runtime/shaders/water.comp`).
The change is made in the G-buffer after the game drew its water and before it lights it, so the game's own reflections,
sun glint and fog follow.

- **Finer waves** (`water_waves`): fourteen sizes of waves from 6 m to 30 cm on top of the game's, each at the speed waves
  of that length have; they also bend the view of the bed. Where they are too fine for a pixel, the surface turns a
  little rougher instead, so far water sparkles less.
- **Clear water** (`water_clarity`): the same water lets more light of the bed through.
- **Water tint** (`water_tint`, `water_tint_color`): turquoise, blue, green, brown, violet or red, deeper with the depth.
- **Light on the bed** (`water_caustics`): sunlight gathered by the waves, computed from their curvature, where the sun
  reaches the water.
- **Shore foam** (`water_foam`): a ragged rim where the water ends and lines that run in to it, also around rocks, posts
  and legs standing in the water. It follows the depth of the water, up to 120 m from the camera. Still pools have none.
- **Light through waves** (`water_glow`): the sun behind a wave shines through the side turned to the camera, the more
  the lower it stands.
- **Raindrops on water** (`water_rain`): rings around drops within 40 m while it rains, under an open sky.
- **On:** the *Water* group on the **Sky and weather** page, each 0 to 100, all 0 by default. `water_debug` shows the
  light through the water before (red) and now (green) with the depth (blue), the caustics alone (2), or the foam (red), the light through waves (green) and the roughness (blue) (3).
- **Cost:** 0.09 ms on an RTX 4090 at 2560x1440 output (a 2133x1199 scene) with every part at 100.
- **Caveats:** the shape of the surface stays the game's: the waves change how it is lit, not its outline.
### Volumetric fog

Fog that lies over the ground and that light shines into (`runtime/vk_vfog.c`, shaders `vfog_march.comp` and
`vfog_apply.comp`). The game's own fog is a colour laid over things by their distance and has its own *Fog* setting;
both can be on.

- At a quarter of the scene's size each pixel walks its view ray: 32 steps through the first 160 m, finer near the
  camera, then 8 long ones up to 4 km. Each step adds the light the fog there scatters and takes away what it hides.
  The result is laid over the finished scene at full size, water and transparent things included, with a blur that
  respects depth edges.
- The fog is thickest at the ground and thins with height. The ground is the height the character stands at, followed
  slowly, so a valley and a sky island each have theirs.
- Its light: the game's environment cube from around, the sun or moon through the game's four shadow cascades
  (stronger looking toward it), the [placed lights](#placed-lights) and the game's own torches, lanterns and fires. In a cave or a house the cascades keep the sun
  out, so light stands in the opening only.
- The lamps come from the game's own light draws (`runtime/vk_gamelights.c`; what they hold is in
  [pipeline.md](pipeline.md)): position, reach, colour and, for the nearer ones, a coarse cube of the distances to the
  walls around them, which keeps the glow on its side of a wall. The 12 nearest the camera light the fog. A lamp fades
  toward the distance of the first one left out and over a quarter of a second, so none pops in or out. A lamp's glow grows with less
  than its strength, or a cave torch, fourteen times a wall lamp, would drown the cave.
- **On:** *Volumetric fog* on **Graphics → Sky and weather**: strength (`vfog`), height (`vfog_height`), clear distance
  (`vfog_start`), sunlight in the fog (`vfog_sun`), lamps in the fog (`vfog_lamps`) and a tint (`vfog_tint`, `vfog_hue`). `vfog_debug = 1` shows the
  fog's light alone, `2` writes the lamps to the log once a second. All live.
- **Cost:** 0.10 ms at 2560x1440 (a 2133x1199 scene) on an RTX 4090, 0.18 ms with 12 of the game's lamps in it.
- **Caveats:** lamps far from the camera carry no wall distances and can glow through a wall. Beyond the shadow maps'
  reach the fog counts as sunlit.

### Cloud shadows

The game lets the shadows of drifting clouds pass over the land, but only in clear weather. *Cloud shadows*
(`cloud_shadows`, percent) sets the number it does that with while the land is lit (`runtime/vk_skycolor.c`). 0 leaves
the game alone. Up to 100 the shadows also show under a cloudy sky; from 100 to 150 they get darker and wider in every
weather. It never makes them weaker than the game has them. Live. **Graphics → Sky and weather**, Clouds.

### Sky color and environment color

Brightness, saturation and a tint with its hue, for the sky and for the light on the land (`runtime/vk_skycolor.c`).
All live.

- **Sky color** (`sky_brightness`, `sky_saturation`, `sky_tint`, `sky_hue`) recolours the picture the game looks its sky
  up in, right after it is drawn, and the colours of the game's fog layers. The sky, the haze over far land and the
  reflections of the sky therefore agree. The shade on the land follows a little, because the sky lights it.
- **Environment color** (`env_brightness`, `env_saturation`, `env_tint`, `env_hue`) changes the sunlight or moonlight and
  the light in the shade. Lamps, fires and glowing things keep their colours. The light in the shade is changed as the
  lighting starts and put back once the scene is drawn, because the game measures it for its exposure: left in, the
  change was measured each frame and grew.
- **Cost:** 0.04 ms on an RTX 4090 with the sky, the environment and the cloud shadows all changed; nothing at the defaults.
- **Caveats:** the fog layers' colours are also those of cave fog and of the murk under water, so the sky's settings
  reach those too.

### Particles

Small things in the air round the camera, and water in the rain (`runtime/vk_particles.c`, `runtime/vk_rain_lens.c`).
Each has its own amount, 0 (off, the default) to 200 %, on the **Particles** page.

- **Kinds:** fireflies (`particles_fireflies`), butterflies (`particles_butterflies`), falling leaves
  (`particles_leaves`), ash and embers (`particles_ash`), snowflakes on top of the game's own (`particles_snow`), drops
  on the lens (`rain_lens`) and water dripping from edges (`rain_drips`).
- **When:** `particles_when = auto` follows the game (`runtime/world_state.c`): fireflies on dry nights, butterflies on
  dry days, leaves where trees grow, ash round Death Mountain, snow while it snows, water while it rains and for a
  while after. In caves and in the Depths they fade out by the game's own cave weather and the height; in houses each
  one is hidden by the game's interior mask. `always` shows every kind that has an amount, at any time and place.
- **How they move:** nothing is simulated or stored. A particle's place, turn and light follow from its number and a
  clock, on a lattice that wraps round the camera, so they move the same at every frame rate, hold still in a pause and
  slow down with slow motion. Drips are the exception: a compute pass looks for lower edges in the depth on screen and
  keeps up to 1024 places water hangs from.
- **Light and depth:** they take the sun or moon through the game's shadow maps and the sky from its environment cube,
  and fade against the scene's depth. They are drawn before the bloom, so fireflies and embers glow.
- **DLSS and FSR:** each particle writes its own motion into the motion vectors, from its exact place a frame before.
  Drops on the lens are drawn after the upscaler, since they stand still on the screen.
- **Placed particles** (`emitters = 1`, off by default): up to 32 spots that give off fireflies, butterflies, leaves,
  embers, snow or sparkles (`emitter_kind`), set down with the *Place particles key* (`emitter_key`), a gamepad combo
  (`emitter_pad`) or the menu's row, at Link's feet or at the free camera. A press at a spot takes it away. Amount
  (`emitter_amount`, 10 to 300 %) and reach (`emitter_radius`, 1 to 20 m) are those of the settings when it is placed.
  The list is in `world-emitters.txt` beside `totk.exe`. They show at any time, in any weather, indoors too.
- **Cost:** at 100 % with every kind on, 0.04 ms a frame for the particles and drips and 0.17 ms for the drops on the
  lens, measured on the development PC at 1920x1080 with DLSS Quality (the pipeline profiler's *Particles* and *Rain on
  the lens* rows). Nothing runs while every amount is 0 and no spot is placed.

### Placed lights

[See the Lighting controls](settings-gallery.md#placed-lights) · [Keyboard and controller shortcuts](controls.md)

To hide the lights temporarily, turn off **Graphics → Placed lights → Placed lights**. This also disables the placement
shortcut. Turn it back on to restore the saved lights.

Up to 32 lamps and spotlights the player sets down in the world (`runtime/vk_wlight.c`, `runtime/shaders/wlight.comp`).
They are anchored to the world: a light keeps its position while the player and the camera move, and the list is
written to `world-lights.txt` beside `totk.exe`, so the lights are there again after a restart.

- **Placing:** the *Place light key* (`world_light_key`, F3 by default) or its gamepad combo (`world_light_pad`,
  `none` by default) sets a light 2.5 m above the character's feet. A press within 2.5 m of a light's foot point
  takes that one away instead; with all 32 placed, a new one replaces the oldest. While the free camera is on, the
  camera stands in for the character: the light goes where the camera is, and a press with the camera within 2.5 m
  of a light takes that one away. The menu's *Place a light here* row always sets one down, also close to
  another, and *Remove all placed lights* empties the list.
- **Changing a light:** a light just placed is selected, and *Light to change* selects any other; the chosen one blinks.
  The settings then hold that light's look and every change goes to it at once. *Next light* selects none: the settings
  are then the next one's.
- **Each light keeps its own** colour (`world_light_color`, `#RRGGBB` or the colour field), brightness
  (`world_light_brightness`, 5 to 1000 %), reach (`world_light_radius`, 1 to 100 m), shadows (`world_light_shadows`) and
  whether the light itself shows as a glowing ball (`world_light_glow`).
- **Spotlights** (`world_light_shape = spot`) shine in a beam of 5 to 170 degrees (`world_light_cone`) with a sharp or
  soft edge (`world_light_softness`). A new one points where `world_light_aim` says: the way the camera looks (the
  default), straight down, at the character, or as set. *Point where the camera looks* and *Point at the character*
  turn the selected one, *Compass direction* (`world_light_heading`) and *Light tilt* (`world_light_tilt`) set it by
  hand, and *Follow the character* (`world_light_follow`) keeps the beam on the character. In the
  [volumetric fog](#volumetric-fog) the beam itself shows, fading out within 4 m of the camera so a light placed at the
  free camera does not fill the picture.
- **Position:** the selected light moves sideways, up and down, and closer or away in steps of 10 cm, or comes to the
  character or the free camera with *Bring the light here*. *Copy the light* sets an equal one a metre beside it.
- **Shading:** one compute pass in the scene stage, after the ambient occlusion and before the reflections. Each
  pixel's light falls off with the square of the distance and reaches zero at the light's reach. The surface comes
  from the G-buffer: albedo, the shading normal, and the material bits the game's own lighting reads. A light shows
  as a small glowing orb where nothing stands in front of it.
- **Characters get the material they are made of**, by the rule the cel-shading-off composite uses
  (`cel_off.frag` `main`): metal reflects the light in its own colour, and a painted surface without a metal or
  subsurface amount (skin, cloth, hair) counts as rough (0.78), because its smoothness channel carries brush strokes
  and not a material; eyes and nails, at full smoothness, keep their gloss. A surface the game flags as subsurface
  takes wrapped light with a red edge and a dimmed highlight; on the ZGW player model that is the lashes only, not
  the skin. Skin carries no flag, so with cel shading off it is told by its colour among the painted surfaces: the
  light wraps past the terminator on it and the wrapped part comes out red. The baked character occlusion darkens
  creases. With cel shading on, a character's light is cut into two bands like the game's own and only metal keeps a
  highlight.
- **Shadows:** with `world_light_shadows` on, each lit pixel walks 24 steps (up to 2.5 m) toward the light through
  the depth on screen. What is in the picture casts a short shadow; what is outside it casts none.
- **Ray-traced shadows:** with [hardware ray tracing](#hardware-ray-tracing-experimental) on (`hwrt`, any mode) and
  `hwrt_lights = 1` (the default, live), a light that casts shadows gets real ones too. The trace sends one ray
  from each surface point within the light's reach to the light, through the same scene the sun's rays use, and
  leaves the answer in a half-size image, a channel a light (`hwrt_trace.comp` `u_lvis`). It has four channels, so
  the four lights nearest to the camera get them and the others keep the short shadows above. The pass filters it over
  5x5 of those pixels with a depth weight and takes the darker of it and the march above. These shadows reach as
  far as the light does, and a character or a pillar casts one whether or not the caster is in the picture, as
  long as the rays hold it (see the limits of the captured scene there). The edge is hard, softened by the filter
  over a few pixels. A light placed in the same frame as the trace gets its ray-traced shadows a frame later.
- **On:** the **Graphics → Placed lights** page, key `world_lights` (on by default; nothing runs until a light is
  placed). `world_lights_debug = 1` shows the lights alone.
- **Cost:** one compute pass at the scene's size (the pipeline profiler's *Placed lights* row). With 32 lights set out in
  a grid 4 to 5 m apart, each reaching 12 m, on an RTX 4090: 0.17 ms a frame at a 1600x900 scene and 0.58 ms at 3200x1800.
  In the volumetric fog the glow of the nearest eight adds up to 0.2 ms at 3200x1800. It grows with the lights that overlap in a
  pixel: a light out of reach costs a distance test. Nothing runs while no light is placed.
- **Caveats:** the pass runs before the game draws its water surface, particles and other transparents, so those
  are not lit. A light is not stopped by a wall the depth on screen does not show: its reach is the only limit
  there. The game's own bloom is made from the scene with the lights in it, so a bright light blooms. On sunlit
  sand or snow a light only tints the ground, which is near white already. Looked at on the Lurelin beach by day
  and at night on game 1.2.1 and by day on 1.4.3; caves, interiors, rain and the Depths are not checked.

### Compare without effects

One switch takes every picture effect of the port off and brings all of them back (`runtime/fx_bypass.c`).

- **On:** *Compare without effects* on **F1 › Graphics › Effects**, or `effects_bypass_key` / `effects_bypass_pad` in
  play and in the free camera (both `none` by default, on the **Keybinds** page).
- While it is on, `cfg_value` (`runtime/cfg.c`, table `BYPASS`) gives each effect the value that turns it off. The
  stored settings are not written, the menu keeps showing them, and the state ends with the run.
- **Covers** colour grading and film looks, SMAA, MSAA, the no-cel look and eye light, ambient occlusion, reflections,
  bounce light, hardware ray tracing, contact and soft shadows, sun rays, light beams, placed lights, live fog, motion
  blur, depth of field and the hidden lens flare. Resolution, the upscaler, HDR output, the shadow maps' size and reach,
  and the scenery options read at start stay as they are.
- A new effect needs one row in `BYPASSED`.

### Sharpening

Sharpens the finished 3D picture before the HUD (`runtime/vk_post.c`, `sharpen.comp`), whatever makes that picture.

- **On:** *Sharpening* on **Graphics › Image quality**, key `scene_sharpen` 0 to 100, live. `fsr_sharpness` (the scene
  upscaler's own) and `sharpness` (the window's FSR 1) stay separate and add to it.
- AMD's RCAS, one compute pass at the output's size: a pixel is sharpened only as far as its neighbours leave room, so
  edges at full contrast get no halo. Colours are folded into 0..1 first, so HDR highlights are treated like the rest.
- Runs at the end of the tonemap pass, after the colour grade and SMAA. Where an upscaler works after the tonemap it
  waits for the upscaled picture. The game's FXAA comes after it.
- **Cost:** 0.07 ms at 3840x2160 on an RTX 4090 (the pipeline profiler's *Sharpening* row).

### Watercolor

Paints the finished 3D picture (`runtime/vk_post.c`, `watercolor.comp`): detail runs together, outlines stay.

- **On:** *Watercolor* on **Graphics › Effects**, key `watercolor` 0 to 16: the brush's radius in pixels of a 1080-line
  picture, scaled to the real size. *Edge sharpness* (`watercolor_edges`, 0 to 100) is how strongly the calmest side of an
  edge wins. Both live.
- A generalized Kuwahara filter with eight overlapping sectors, 81 taps at any radius. Colours are compared as the eye
  sees them, in SDR and HDR.
- Same place in the frame as the sharpening, and before it, so sharpening on top gives crisper strokes.
- **Cost:** 4.3 ms at 3840x2160 on an RTX 4090 (the pipeline profiler's *Watercolor* row).

### Depth effects

One compute pass on the finished 3D picture before the HUD (`runtime/vk_post.c`, `depth_fx.comp`), after the tonemap and
the colour grade, so a colour set here reaches the screen as set, in SDR and HDR.

- **Color only in focus** (`depth_color` 0 to 100): full colour within `depth_color_range` metres of the focus, greyed
  out past it over `depth_color_blend` metres (0 = a hard edge) and darkened by `depth_color_darken`.
- **Distance fog** (`depth_fog` 0 to 100, `depth_fog_color` "#RRGGBB"): from `depth_fog_start` to `depth_fog_end`
  metres. `depth_fog_cutoff = 1` covers everything past the start at once: a green screen. `depth_fog_focus = 1` counts
  from the focus, so the cutoff stays behind what is in focus. *Set up a green screen* sets all of it.
- **The focus** is the depth of field's (`dof_focus_mode`, `dof_focus_dist`, the Camera page): the middle of the
  picture, a set distance, or Link while the free camera flies. It works while the depth of field is off.
- **Depth view** (`depth_view`): `distance` shows near as white and far as black (logarithmic, 1 m to 10 km); `ranges`
  tints the kept range green and what the fog reaches red.
- **With an upscaler** that has already run, the picture is steady while the depth carries the frame's jitter: the
  shares are worked out at the four depth pixels around the right place and blended, so edges do not shake.
- **Cost:** 0.11 ms at 3840x2160 on an RTX 4090 (the pipeline profiler's *Depth Effects* row).
- **Caveats:** water, glass and particles write no depth, so they take the share of what lies behind them.

### Adaptive exposure

The picture adapts to the scene's light over a second or two (`runtime/vk_exposure.c`, `exposure.comp`).

- **On:** *Adaptive exposure* on **Graphics › Effects**, key `auto_exposure` 0 to 100: the share of the way to an even
  brightness. `auto_exposure_time` is the seconds a change takes (95 % of it), `auto_exposure_darken` and
  `auto_exposure_brighten` the limits in stops. All live.
- The brightness is a mean of log luminance over 96 x 96 points, the middle counting more, measured and applied on the
  GPU in the same frame. It works on linear light at the start of the game's bloom chain, so SDR and HDR get the same change
  and highlights come back out of white when it darkens. After a gap of over half a second (a load, a pause) the new
  exposure holds at once.
- The automatic colour correction (`color_auto_*`) works on the finished SDR picture and is separate.
- **Cost:** 0.14 ms at 3840x2160 on an RTX 4090 (the pipeline profiler's *Adaptive Exposure* row). The log names the exposure every 30 s.

### Motion blur of moving objects

*Blur moving objects* under *Motion blur* (`motion_blur_objects = 1`): every pixel is blurred along its own way, camera
and object together (`runtime/vk_mblur.c`, `mblur_tiles.comp`, `mblur_objects.comp`).

- The motion is the upscalers' (`vk_dlaa_scene_motion` in `runtime/vk_dlaa.c`): the camera's from the depth, with every
  object that moved drawn over it, skinned characters included. An upscaler that runs later in the frame takes the same
  vectors; without one they are made for the blur alone.
- A pass finds the fastest motion in each tile and around it, so a still pixel beside a moving thing knows the smear
  reaches it; the blur then weighs 14 taps by who is in front (after McGuire and others, 2012, written from the paper).
  Link stands still on the screen while the camera follows him, so he stays sharp in front of a blurred ground.
- `motion_blur` sets the strength for both, at most 4 % of the picture's width.
- **Cost:** about 0.6 ms at 3840x2160 on an RTX 4090, most of it the motion vectors, which an upscaler would make anyway.
- **Caveats:** water, particles and other transparents have no motion of their own and take that of what is behind.

### TAA

The port's own temporal anti-aliasing, for any GPU and without NVIDIA's or AMD's libraries (`runtime/vk_taa.c`,
`taa.comp`).

- **On:** *Upscaler* › *TAA (built in)* on **Graphics › Image quality**, `scene_upscaler = taa`, after a restart; off
  again at once. It takes the place of DLSS and FSR, so one of them runs at a time.
- It shares their inputs (`runtime/vk_dlaa.c`): the scene drawn a fraction of a pixel off each frame, the motion of the
  camera and of every moving object, and the same place in the frame. Each output pixel mixes about a tenth of the new
  frame into its history, which is read where the surface was last frame and held to the range of the colours seen now,
  against trails.
- With `dlss = quality` and the smaller modes the scene is scaled up on the way, softer than DLSS or FSR 4 do it.
- *Sharpening* suits it: 30 to 60 %.
- The effects bypass leaves it on, like the other upscalers.
- **Cost:** 0.65 ms with its motion vectors at 3840x2160 on an RTX 4090 (the pipeline profiler's *Upscaler* rows).

### Camera motion blur

The picture smears along the way the camera moved it between two scenes, as film exposed for part of a frame does
(`runtime/vk_mblur.c`).

- Runs where the sun rays run, at the start of the game's bloom chain, on the finished scene colour: sky, water and
  transparents blur too. Each pixel's place in view space is carried into the previous scene's picture, and the pixel
  is averaged along that line (11 taps, at most 4 % of the picture's width).
- Only the camera's own movement is known, so characters are left sharp by their object class in the G-buffer:
  Link stays crisp while the ground under a run or a turn blurs. Other things that move by themselves are blurred as
  if they stood still in the world.
- A scene whose camera jumped (a cut, a warp: more than 4 m, or the view's centre off by a quarter of the picture) is
  left alone.
- **On:** *Motion blur* on the **Lighting** tab (Atmosphere), key `motion_blur` 0 to 100: the share of the way between two scenes
  the blur covers (50 is a film camera's half-open shutter). `motion_blur_debug = 1` shows the blur's direction and
  length as colours, characters white.
- **Cost:** two compute passes at the scene's size: 0.07 ms a frame on an RTX 4090 at a 1600x900 scene (the pipeline
  profiler's *Motion blur* row).
- **Caveats:** made before DLSS or FSR takes the scene. A frame without the object classes blurs characters too.
### Sun lens flare

- The game drops its sun lens flare while bit 43 of the environment manager's request word is set; cutscenes set and
  clear it (the ExecuteWmSet/ResetDisableLensFlare event actions). The `hide_lens_flare` patch set ORs that bit in
  right after the manager copies its request block each update (recomp/patches-v121.txt, patches-v143.txt).
- **On:** *Hide lens flare* on the **Lighting** tab (Atmosphere), key `hide_lens_flare` 0|1, live.
- **Cost:** none; nothing is drawn.
- **Caveats:** only the flare goes; the haze around the sun is bloom. 1.4.3 is checked against the binary, not yet in play.
- **Strength:** *Lens flare strength*, key `lens_flare` in percent (0 to 300, default 100), live. The `lens_flare`
  patch set (1.2.1 main+0x12FA694, 1.4.3 main+0x13BDF0) replaces the 1.0 each flare element's brightness starts from.
  No measurable GPU cost at any strength.

### Fog, light, bloom and clouds

The game's own environment tables with their numbers scaled, the way palette mods change them, but worked out at
start from the files the player has (`runtime/scenery.c`). A palette mod's tables (ZGW's, or a TKMM merge) are the base,
so its look stays and the settings apply on top.

The set of options follows [Hyrule Rebeautified](https://gamebanana.com/mods/605379) by WarioSnap, a TKMM palette mod
(CC BY-NC-ND 4.0). None of its files or values are used: the port computes its own changes from the game's tables.

- **What changes:** the open-world palettes (`Pack/EnvPalette.pack.zs`: bloom, and the sun, sky and moon
  light of the palettes named by time of day), the cave palettes (`Pack/CavePalette.pack.zs`: fog, light, bloom), the
  cloud layers, the fog seen from the sky islands and the indoor palettes (`Pack/Bootup.Nin_NX_NVN.pack.zs`), and the
  Radiant set's light (`Pack/Actor/Player.pack.zs`). Values are written in place: a key a palette inherits from its
  parent palette is changed in the parent.
- **Fog is live:** *Fog* (`fog`, 0 to 400 %) does not go through the tables. It scales the fog rows of the game's own
  light block as each frame's uniforms are taken (`runtime/vk_frame.c`, [pipeline.md](pipeline.md)): the opacity of
  the game's five fog terms (two distance layers, two height layers and the haze that fades the land into the sky's
  colour) and the reach of the three that grow with distance. 0 removes the fog, and the change shows at once. It
  covers the haze over the land, cave fog and the murk under water together. The game's own fog changes with its
  weather, so the same percentage is thicker under cloud than under a clear sky; 400 % under cloud is a white-out.
- **On:** the **Lighting** tab, groups *Fog, light and bloom* and *Clouds*; keys `fog` and `scenery_*` (percent of the
  game's own value, 100 = unchanged). The `scenery_*` keys are read at start: restart to apply.
- **Cost:** none at run time; a few milliseconds at start to rebuild the packs that a setting touches.
- **Sky biomes** (`scenery_sky_biomes`, off by default): most sky islands share one climate, the Zonai sky's, so
  they get the same weather and light wherever they float. With the switch on, each of those sky areas takes the
  climate of the land under most of it (the climate decides the weather and the palettes the game picks). The land
  under a sky area is found by laying the game's two area maps over each other (`Ecosystem/FieldMapArea/Sky.beco` and
  `Ground.beco`; the sky's area numbers are close to the land's but not the same). Great Sky Island and the skies that
  already follow their region (Hebra, Gerudo, the frost sky) keep their climates. On 1.2.1, 82 of the 107 sky areas
  change. The sky's table in Bootup (`Ecosystem/Sky.ecocat.byml`) gets a new string table for the land's climate
  names and grows by about 4 KB, so the resource size table is raised for it and for Bootup (`runtime/rom_sizes.c`,
  `Overlay.sized`).
- **Caveats:** night light and cave light below 100 also darken the fog, so that it does not glow grey against a dark
  landscape. Raised clouds multiply the cloud layers' height; how it looks at every hour is not checked yet. Sky
  biomes changes weather, not only looks: a sky island over Faron can rain like Faron does.

### Hardware ray tracing (experimental)

Tier 2 path on `VK_KHR_ray_query` and `VK_KHR_acceleration_structure`: **RTAO** and **RT sun shadows** from a
per-frame **BLAS + TLAS** of what the camera's own passes draw, alpha-tested cutouts, and temporal accumulation. Two
further sources of geometry are off by default: the sun's shadow-map passes (`hwrt_casters`), which add the casters
outside the view, and the **static cell cache** (`rt_static_cache`), which remembers the solid scenery the camera
has looked at. The game's own shadow map shades what the camera cannot see; the rays add the contact detail that map
is too coarse for.

- **Levels:** the **Hardware ray tracing** row on the **Lighting** tab picks one of three combinations of the
  settings below. The group is left out of the menu on a graphics card without ray queries (the Steam Deck among
  them).

  | Level | Settings | What it adds | GPU cost over Off |
  | --- | --- | --- | --- |
  | Low | `hwrt = shadows`, `hwrt_sky = 0`, `rtgi = 0` | sun shadows with contact detail, shadows for placed lights | 1.2 ms |
  | Medium | `hwrt = both`, `hwrt_sky = 60`, `rtgi = 0` | ambient occlusion, sky visibility in the ambient light | 2.1 to 2.5 ms |
  | High | `hwrt = both`, `hwrt_sky = 60`, `rtgi = 100` | bounce light from the world light probes | 2.2 to 2.5 ms |

  Measured 2026-12-17 on an RTX 4090 at a 1600x900 scene, village and palm grove, one run each; the frame without
  ray tracing took 2.2 ms there. Underground there is less to trace: beside a lightroot in the Depths the levels
  cost 0.6, 0.7 and 1.0 ms over a frame of 2.4 ms (2026-12-18, same card and size, the level against Off in
  alternating blocks of one run). The rows under the level change the parts one by one, and a combination that is none
  of the three shows as **Custom**. `rt_preset` in `totk.ini` is the menu's record of the level: the game reads the
  settings themselves (`vk_hwrt_preset_apply` and `vk_hwrt_preset_current` in `runtime/vk_hwrt.c`).
- `hwrt = rtao | shadows | both`. Ray tracing is set up when the game starts, so turning it on from off needs a
  restart; started with it on, the four values of `hwrt` and every level switch at once. The strength, softness and
  shadow reach are live.
- **Memory:** ray tracing takes about 480 MiB of graphics memory at its first use, whatever the level. `off` gives it
  back after 90 frames, and turning it on again in the same run sets it up anew (`free_when_off` in
  `runtime/vk_hwrt.c`). When the system gives the game less than 6 GiB of graphics memory, or the full size would leave
  less than 512 MiB of it, the buffers are smaller, about 290 MiB: room for 786,432 instead of 1,572,864 captured
  triangles, and nine static cells instead of twelve. In the largest views the ground farthest away then casts nothing.
  The log says which size a run has. `TOTK_VRAM_LIMIT_MIB` tries it on a large card.
- **On:** the **Lighting** tab (Hardware ray tracing); keys `rt_preset`, `hwrt`, `hwrt_strength`, `hwrt_softness`,
  `hwrt_sky` (0..100, default **60**, live), `rtgi` (0..300, default **0**, live), `hwrt_chars` (default **0**, live), `hwrt_lights` (default **1**,
  live), `rt_static_cache`, plus the ini-only `hwrt_debug`, `rt_alpha_test`, `rt_alpha_cut`, `rt_mv`,
  `hwrt_shadow_dist` (20..150 m, default **60**), `hwrt_temporal` (default **1**, live), `hwrt_sunlight` (default
  **1**, live) and `hwrt_gi`.
- **Cost:** 1.1 to 2.0 ms of GPU time a frame with both effects (RTX 4090, 1600x900 scene, five scenes, measured
  2026-12-16): 0.7 to 1.2 ms is the per-frame BLAS build of 670,000 to 1,110,000 captured triangles, then the trace
  (0.14 to 0.36 ms) and the compaction. `hwrt_casters = 1` adds 520,000 to 860,000 triangles and 0.7 to 1.1 ms, and
  the capture buffer (1,572,864 triangles) overflowed in one of the five scenes with it. The "vk_hwrt: casters" log
  line gives a frame's counts: what each pass asked for and what was captured. The replay's recorder thread (`vk_rec.c`)
  stays on with ray tracing: the capture's transform feedback calls are recorder packets (`rec_xfb_begin`,
  `rec_xfb_end`), and only the acceleration structure builds, a few a frame, wait for the recorder. Before that
  change ray tracing switched the recorder off, which cost 6 to 10 % of the frame rate in those scenes.
- **Static cell cache** (`rt_static_cache`, live; `runtime/vk_rt_scene.c`, `rt_cell_bake.comp`). The game draws
  only what the camera sees, so a wall behind the camera casts no ray-traced shadow. With the cache on, twelve world
  cells of 64 m (the nine columns around the camera and three it just left) each keep up to 131,072 triangles of
  what the camera's passes drew there, with a BLAS of their own in the TLAS. Two rules keep a cell from
  contradicting the picture: a bake replaces the part of a cell that is in view with what the game draws now and
  keeps the rest, and rays use a cell only outside the picture (a sun ray asks the cells about the stretch of the
  ray that has left the view; occlusion rays do not ask them at all). What a cell cannot hold: leaf cards and other
  cutouts (it stores positions, not textures, so a triangle of an alpha-tested draw goes in only when its texture is
  opaque where the bake samples it), skinned characters, and anything the camera never looked at. An unskinned
  object that moves while out of sight keeps its old place in the cell until the camera sees it again. A cell that
  would overflow leaves out its smallest triangles first. **Cost:** the trace costs the same with the cache on
  (0.19 to 0.32 ms in the village and temple scenes); a bake costs 0.3 to 0.6 ms of GPU time and runs at most every
  fourth frame while the camera moves, about every tenth at rest, so 0.03 to 0.16 ms a frame on average; 140 MiB
  of VRAM. The "vk_hwrt: static cells" log line gives the cells' fill. **Measured at the High level** (RTX 4090,
  1600x900, five scenes, the cache switched on and off inside one run): the bounce light's probes meet scenery with
  33 to 56 % of their rays instead of 17 to 45 %, but the picture changes by less than 1 % of its brightness and
  the bounce light alone by about 1 %, which is inside what clouds and wind change. The whole frame costs 0.1 to
  0.5 ms more GPU time at rest and up to 0.9 ms while walking. That is why it stays off at every level; where it
  should matter is a room or a cave mouth lit from behind the camera, which is not measured yet.
- **Sun shadows inside the game's sunlight** (`hwrt_sunlight`, on by default, live; `hwrt_sunlight.frag`,
  `vk_hwrt_sunlight` in `runtime/vk_hwrt.c`). The game's half-size lighting pass leaves the sun's visibility in the
  alpha of its first target, and its lighting composite multiplies only direct sunlight by it. Ray tracing therefore
  runs when that composite pass begins (job `VK_JOB_SCENE_SUN`, planned in `runtime/vk_scene.c`), and one
  full-screen pass writes the ray-traced visibility, filtered over 5x5 half-size pixels with a depth weight, into
  that alpha with a minimum blend: the result is the darker of the game's shadow map and the rays, and a ray-traced
  shadow takes away direct sunlight only. Sky light, the game's lamps and glowing surfaces keep their
  brightness. The pass after the composite then adds only the ambient occlusion. `hwrt_sunlight = 0` gives the
  older behaviour, which multiplied the lit colour by as little as 0.42 (at the default strength) and so dimmed those
  too; a frame whose composite pass is not recognised falls back to it. The "vk_hwrt: sunlight" log line counts
  both kinds of frame, and `hwrt_debug = 22` writes 0 into the alpha everywhere: the picture without direct
  sunlight shows that the pass reaches the game's sunlight. **Cost:** the same trace at an earlier point in the
  frame plus one half-size full-screen pass.
- **Sky visibility inside the game's ambient light** (`hwrt_sky`, 0 to 100, default 60, live; `hwrt_skylight.frag`,
  `skylight_apply` in `runtime/vk_hwrt.c`). The game's ambient light near the camera is what its probe of the
  surroundings measured around Link, applied to every surface alike: the wall under an eave and a cave seen from
  outside get the light of the open ground. The trace shoots four rays a pixel over the hemisphere of the surface, up
  to 40 m. A ray that leaves upwards counts as sky when it meets nothing; a ray that leaves downwards counts when the
  ground it lands on sees the sky (one more ray from there), so the underside of a boulder in a field keeps its
  light and a cave's ceiling does not. The share that counts is divided by the camera's own share of the sky
  (64 rays a frame from the camera, smoothed over a quarter of a second): indoors and in a cave the game's probe is
  dim already, and a surface that sees as little sky as the camera does keeps its light. Nothing gets brighter.
  Under a camera share of 15 % the term fades out, and at 0 it is off: deep in a cave whose walls the trace holds
  (`rt_static_cache`) the camera and every surface see no sky at all, and nothing there is darker than the
  camera's own place (measured at High in an ice cave east of Hateno: with the cache on the picture was 15 % darker
  than with ray tracing off before the fade and 8 % with it, and with the fade it is as bright with the cache on as
  with it off). The result goes into the game's own lighting, in the same job as the sun shadows: the half-size
  lighting pass writes
  ambient light plus the diffuse light of the game's own lamps, times the surface's baked occlusion, into layer 0 of
  its third target, and one full-screen pass blends over it as `old * v + lamps * (1 - v)`. The lamp light is
  rebuilt from the quarter-size image the game renders its lights into (`vk_pass_is_lamp_light`) and the baked
  occlusion from the G-buffer. The game then blends the light of lanterns and fires near the camera straight into the
  target (`vk_pass_is_light_volumes`); a copy made before the first of those volumes tells their light apart
  (`hwrt_added.comp`) and gives it back in full. So lamps, the sun, reflections and fog keep their light. Characters are left out: the
  game lights them through another path. Interiors are left out as well: inside a house the game does not draw the
  roof over and behind the camera, so the camera's rays find sky where the walls and the floor in the picture find
  little, and a closed room in Hateno came out about a fifth darker than the game lights it. The game marks the places
  it lights as an interior in a small mask its lighting pass reads (`vk_pass_is_interior_mask`: one RGBA8 pass at an
  eighth of the size, green 1 inside and 0 at the view out of a window), and the pass leaves the ambient light of
  those pixels as the game has it. The mask's green is 0 in the open, in a cave and in the Depths, where nothing
  changes. Caves have their own mark in the same mask, blue (1 inside, 0 at the view out of the mouth with a soft
  edge), and it is not used on purpose: a cave keeps the darker look ray tracing gives it (the user's decision,
  2026-12-18). In an ice cave east of Hateno the picture is 2 to 5 % darker at Low, 13 to 18 % at Medium and 15 to
  22 % at High than with ray tracing off, the most looking out of the mouth (cache off; runs differ by 3 to 5 %);
  with `hwrt_sky = 0` Medium is still 12 % darker looking in, so most of it is the ray-traced ambient occlusion,
  and holding the sky light back by the blue mark changed nothing measurable there.
  It is looked for at an eighth of the size, as the open world draws it; the Lightning Temple's lighting reads one
  of a sixteenth, all 0 in the hall checked, which is not looked for. The mask and the lamp image are drawn once a
  frame and are kept when the game draws more of its G-buffer after the lighting pass and lights a second time
  (`vk_scene_plan`), as it does with the free camera inside a house.
  `hwrt_debug = 23` shows the sky visibility alone and 24 the picture
  without ambient light. Limits: the rays only meet what the game has drawn in view, so a ceiling never looked at
  blocks nothing (the camera's own share has the same gap, which cancels most of it); the signal shares its
  channel with the `hwrt_gi` probe and is off while that is on. **Cost:** about 0.5 ms of GPU time
  a frame at any strength above 0 (RTX 4090, village and palm grove by day: the trace goes from 0.37 to 0.86 ms and
  from 0.30 to 0.79 ms, the pass itself is about 0.01 ms); nothing at 0.
- **Bounce light from world light probes** (`rtgi`, 0 to 300, default 0 = off, live; `runtime/vk_rt_probes.c`,
  `hwrt_probe.glsl`, `hwrt_probe_trace.comp`, `hwrt_probe_blend.comp`, `hwrt_probe_albedo.comp`). Sunlight that
  lands on a surface lights what stands next to it; the game has no such light. Two grids of 24 x 12 x 24 probes
  move with the camera, 2 m apart (24 m each way, 12 m up and down) and 8 m apart (96 m and 48 m), anchored to the
  world so a probe keeps its place while the camera moves and only the row that enters the grid starts empty. Every
  frame each probe shoots 32 rays into the scene the trace built, up to 200 m, in directions that turn at random
  from frame to frame. A ray that meets a surface brings back that surface's colour times the light on it: the
  sun's (the light block's colour, the game's shadow cascades and one ray toward the sun deciding whether it gets
  there) plus what the probes around it held the frame before, which is the second and later bounces. A ray that
  meets nothing brings back nothing: the sky's light is the game's ambient light already. A ray that meets the back
  of a solid surface says the probe is inside something (under the terrain, in a rock); a probe with three in ten
  such rays is left out. Leaf cards and ground cover count from both sides; a draw that can discard without a
  cutout texture, as the terrain's does, is solid. The rays' results are blended into each probe over about 0.6 s
  as an 8 x 8 octahedral map of light by direction and a 16 x 16 one of distance and distance squared, which is what
  tells a point behind a wall from one in front of it when a pixel reads the eight probes around it.
  The surface colour comes from a colour cache: voxels over the same volume, a quarter of a probe spacing wide,
  that take the G-buffer's albedo of every pixel as the camera sees it (one pixel in sixteen a frame) and keep it
  while the place is inside the grid. Nine in ten of the hits the camera can see have a colour there; a hit on a
  surface the picture has never shown (the far side of a rock, the ground behind a hill) takes the mean of the
  known colours. The result goes into the same pass as the sky visibility: the pixel's position and its G-buffer
  normal read the probes, and the light times the baked occlusion and the setting's strength is added to the
  ambient target, so the composite multiplies it by the surface colour like the ambient light. 100 is the amount
  the rays measured. It is subtle in the open (a wall beside sunlit sand gets about a fourteenth of the sun's
  light, next to the game's strong ambient light) and shows most in shade beside a sunlit surface; up to 300
  exaggerates it. `hwrt_debug = 25` puts the bounce light in the ambient light's place, 26 does the same without
  direct sunlight, 27 shows the world normals the probes are read with and 28 the colour cache (grey where a
  colour is held, magenta where none is). Limits: the rays only meet what the game has drawn in view, so after a
  turn the newly seen side takes about half a second to gather its light; the game's own lamps and placed lights
  do not bounce; characters are lit through another path and take up only a little of it (it reaches them where
  the game adds its lamps' light to them). Uses 46 MiB of GPU memory. **Cost:** about
  0.3 ms of GPU time a frame at any strength above 0 (RTX 4090, village and palm grove by day: the probes' rays
  and blends take 0.29 and 0.33 ms; the frame's GPU time went from 4.61 to 4.70 ms and from 4.20 to 4.62 ms);
  nothing at 0.
- **Placed lights** (`hwrt_lights`, on by default, live): the trace also answers, for the four nearest
  [placed lights](#placed-lights) that cast shadows, whether each light reaches a surface point: one ray a light for
  the pixels within its reach and turned toward it. The lights' own pass reads the answer.
- **Ray-traced ambient light** (`rt_ambient`, 0 to 100, default 0 = off, live; the shaders and grids of the bounce light
  above). It is off by default and in no `rt_preset` level, because cards with 8 GB can already run short of memory with
  ray tracing on. The game lights every surface near Link with one small environment cube, picked by the direction the surface
  faces, wherever it stands. With this on the world light probes take that light's place: a ray that meets nothing
  brings back what the cube shows in its direction, a ray that meets a surface brings back the light on it, and each
  place gets the light that reaches it. The value is the share of the game's ambient light that is replaced. The sky's
  light and the bounced light are kept apart (the irradiance image is twice as wide), so `rtgi` still scales the bounce
  alone; with `rtgi` at 0 the bounce takes this setting's value. **Lamps and fires bounce too:** a second voxel cache
  remembers how much of their light falls on each place (the lamp image plus the light volumes), and the player's placed
  lights are traced directly, up to four. What has left the picture fades over about half a minute. It turns on
  `rt_static_cache`, because the probes need what is behind the camera. The game keeps its own ambient light past 96 m
  and where its mask marks a house. Caves and the Depths take part: there the environment cube shows the cave, so a ray
  that slips through rock the game did not draw brings back the cave's light (`PROBE_CAVE` in `hwrt_probe.glsl`). Checked
  by day, by night, at dawn and dusk, in rain and a storm, in a cave and in the Depths. Lamps and fires bounce 2.5 times the light they throw (`LAMP_BOUNCE` in
  `hwrt_probe_trace.comp`), a choice for the look: the plain amount is hard to see.
  **Characters:** the game gives them one ambient colour for the whole picture, a blend from the top of the screen to
  the bottom, wherever they stand. `hwrt_char_ambient.comp` writes the light of each character pixel from the probes
  instead, at the scene's size, and the composite's character draws read it through a changed copy of their shader
  (`vk_cel_with_ambient`, own texture id `VK_MATL_AMB_ID`), with cel shading on or off. Their bounce light comes with
  it, and they keep at least 85 % of the game's own brightness (`KEEP`), which holds them readable at night. The log line "characters' ambient
  light from the probes" counts the frames and draws and shows the game's own two colours. `hwrt_debug = 30` shows the probes' sky light alone and
  `hwrt_ab = noambient` switches the setting in the B blocks of an A/B run.
  **Cost:** nothing measurable on top of the bounce light (Lookout Landing by night, 2560x1440, High, RTX 4090: five
  views, GPU time within 0.3 ms either way; from -0.2 to +0.5 ms in caves, the Depths and bad weather); with `rtgi` at 0 it costs what the bounce light does. The probes hold
  44 MiB.
- **Detailed character shadows** (`hwrt_chars`, off by default, live; `hwrt_char_trace.comp`, `hwrt_char_filter.comp`,
  `char_frame` in `runtime/vk_hwrt.c`). The main trace works at half size and starts its rays 5 to 10 cm off a surface,
  its occlusion rays 30 cm off a character, so the shape of a body itself casts little. With this on, every full-size
  pixel of a character within 28 m (fading from 18 m) gets its own rays from about a centimetre out: six toward the
  sun and, where the mode has occlusion, eight for that. Near the terminator the first hit counts from farther out, up
  to 30 cm, or the model's flat triangles would print themselves on its smooth shading; an occluder nearer than 30 cm
  counts in part, down to 30 %, so that stacked layers of cloth, skin and hair darken without going black. Hair takes
  no ray-traced occlusion.
  The result **replaces** the game's shadow map on characters. The map holds the body itself in coarse texels, so it is
  asked at a point moved toward the sun until it has left the body: what shades that point is the world, also where
  the camera does not see it. The composite's character draws then read a full-size copy of the lighting target
  (`vk_hwrt_char_draw`, own texture id `VK_MATL_SUN_ID`), with cel shading on or off. `hwrt_debug = 29` shows the two
  terms on characters (red sun, green occlusion) and `hwrt_ab = nochars` switches the setting in the B blocks of an
  A/B run. The "vk_hwrt: detailed character shadows" log line counts the frames and the draws that read the copy.
  **Limits:** a roof less than about 2 m above a head that is out of the picture casts no shadow on it, and a creature
  much larger than a person still gets the map's shadow of itself. **Cost:** three RGBA8 images of the scene's size
  (66 MiB at 3200x1800, 95 MiB at 3840x2160); GPU time at 3840x2160 with DLAA on an RTX 4090 is
  about 1.4 ms (1.2 to 1.6 over four runs) with a character filling the picture and 0.2 to 0.6 ms at the usual distance.
- **Grass and flowers cast nothing.** Blades shading each other streaked the grass dark, and because they sway the
  streaks flickered whenever the camera moved. The capture knows which draws are the ground or grow on it (their
  position reads no object's own blocks), and of those the compactor marks the small narrow triangles (under
  0.15 m2 and under 0.2 m across) as ground cover: the rays pass through them and the static cells leave them out.
  Grass still receives shadows, and the game's own shadow map still shades it; the result is the darker of the two.
- **Temporal pass** (`hwrt_temporal`, on by default, live; `hwrt_temporal.comp`). The trace gives a few rays a
  pixel, so its sun visibility, occlusion and GI probe change from frame to frame. The pass blends each pixel with
  what the same surface point had one frame earlier. It rebuilds the point from the linear depth as the trace does,
  carries it into the previous frame with one camera transform between the two frames (worked out in double in
  `vk_hwrt.c`), and reads the history there with four taps. A tap counts only when the view distance stored with
  it (the history's alpha) is within 10 % of the distance the point had from the previous camera, which rejects
  what was hidden a frame ago. The history is then kept inside the range of this frame's 3x3 neighbourhood (mean
  plus or minus 1.5 standard deviations) and blended, 15 % new sample. Nothing tells the pass how an animated
  object moved: its pixels rely on the distance test and the range. The "vk_hwrt: temporal" log line gives the
  share of pixels whose history was accepted (100 % at rest, 98 % in a fast turn in the village) and the mean
  movement in pixels. Views 12 to 14 of `hwrt_debug` show the offset, the accepted pixels and the tap weight; the
  pass is skipped for every other test view. **Cost:** about 0.025 ms of GPU time a frame (RTX 4090, village and
  palm grove; the profiler counts it in the "Denoise & Composite" row, 0.04 ms without it and 0.065 ms with it).
- **Test views** (`hwrt_debug`, live): 1 the sun's visibility, 2 the occlusion, 7 the scene as the rays see it (one ray
  a pixel from the camera: green is this frame's geometry, yellow the part of it marked as ground cover, blue the
  static cells, brighter is nearer), 11 the traced
  scene against the depth buffer (green or blue where the first hit lies on the visible surface within 3 %, red where
  something is in front of it, black where no geometry is). View 11 is the check that the capture is complete and in
  the right place: cutout cards read red, everything else should be green. Views 7 and 11 show a cell's raw
  content, in view too, where the rays ignore it; 21 is view 7 turned to look behind the camera and traced the way
  the effects trace: what the rays find where the game draws nothing. `hwrt_ab = off | nocache | nocasters |
  noalpha | grass` with `ab = <seconds>` switches that part off in the B blocks of one run (`grass`: ground cover
  casts again) ([settings.md](settings.md)).
- **Flicker, measured.** Release 1.4 fixed missing objects, but shadows still flickered, most of all on grass
  while the camera moved. The ground cover rule and the temporal pass are the two answers. In a slow turn
  (2.4 pixels a frame, 25 consecutive frames, three runs each on an RTX 4090), the share of pixels that step back
  and forth from one frame to the next was 18 % (village) and 25 % (palm grove) higher with ray tracing on and the
  temporal pass off than with ray tracing off, and 9 % and 8 % lower with the pass on. Single runs of the same
  setting differ by about 10 % with the weather, so the result with the pass reads as "no more flicker than without
  ray tracing". No trail shows behind a walking character.
- **Captured scene, checked.** Characters are captured as moving characters: in the village 83 draws with about
  114,000 triangles a frame are skinned, and their pose is the frame's own because the capture takes the positions
  after skinning. The game draws its terrain a second time in a later pass, and that copy is captured too: 2 to 3 %
  of the triangles the rays use (13,800 of 407,000 in the village), worth 0.06 ms at most, left as it is.
- **Cost.** About 1.4 ms of GPU time a frame with `hwrt = both` at 1080p on an RTX 4090 (1.46 ms village, 1.31 ms
  palm grove; building the acceleration structure is 0.78 ms of it, the trace 0.29 to 0.36 ms).
- **Still open.** The measurements cover two scenes on one graphics card. Animated objects have no motion
  input for the temporal pass. Reflections remain screen-space. [Hardware ray tracing](settings-gallery.md#hardware-ray-tracing)
  is experimental and off by default.

### Hardware MSAA

True Vulkan MSAA 2x/4x/8x through a 3-layer hybrid design:

- The G-buffer is multisampled; the resolve is **depth-cluster aware** and the reversed-Z depth resolves with **max**
  mode, so it never averages depth.
- Forward-pass MSAA with a separate expand/resolve, plus a lit-edge pass.
- `msaa_shading = standard | supersample`, and `msaa_debug` draws the true subpixel silhouette coverage map.
- **On:** the **Anti-aliasing** tab (Anti-aliasing); keys `msaa`, `msaa_shading` and `msaa_debug`.
- **Cost:** 8.52 ms of a 20.7 ms frame, 56 % of the custom cost; 4× ran at 52.3 fps mean, 8× with supersample
  shading at 33.6 fps.
- **Caveats:** 8× with supersample shading stipples hair and other alpha-tested surfaces; MSAA yields when a
  DLSS/FSR temporal upscaler is active.

### Pipeline profiler

`vk_prof` instruments **44 scopes across 11 groups** with 64-bit GPU timestamps and CPU record timings.

- `perf_overlay = pipeline` is the fourth mode on the F1/F10 overlay cycle; `profiler_view = options | calls | both`
  chooses the tables.
- Hotkeys: `F10` cycles the overlay, `Shift+F10` switches the view, `Ctrl+F10` pins/clears the baseline, `Alt+F10`
  exports a CSV to `logs/`. The pin and export actions are also on the **Screen** tab.
- A scripted run reads the same figures from the log: with `perf_overlay = pipeline` the `vk_prof: at exit` lines
  list every active scope's average GPU time when the game closes.
- **Cost:** no separate figure is measured.

### Custom setup packaging

`tools/make_custom_setup.py` builds a self-contained `TotK-Setup` clone of the suite: read-only stock base, both
runtime libs (v2 ISA-checked and v3), `totk_xlate` bundled, zero Nintendo assets, and a stamped
`VERSION = 0.5.1-custom+<sha>`.

- **Cost:** none in game; it is a packaging tool.
- **Caveat:** the distributable ZIP is not produced yet: the `--zip` step and the final v2/v3 proofs are
  outstanding.

## Settings

Every key is documented in [`totk.ini.example`](../totk.ini.example) and [settings.md](settings.md); the F1 menu exposes
them on the **Screen** tab and the **Lighting**, **Anti-aliasing**, **Color**, **Camera** and **Free camera** tabs, and
[menu.md](menu.md) lists what every tab holds, row by row. Grouped summary of what this fork adds:

A fixed `shadow_res`, `grass_range` and texture heap extra are paid for out of one heap budget. On game 1.2.1 it is
**37185536 KiB** of growth: a 4096 shadow map and a 400 % grass range at 3840x2160 plus a texture heap extra of 16384 MiB
fit within the budget, including up to 1024 MiB for mod patches. The texture heap extra counts twice in the
budget, as it grows two heaps of the game's table, one inside the other. The game's memory pool grows by the extra once,
plus the 13 % ZGW adds to it. That memory is committed on the PC, about 1 GB per GB of heap. The
older, smaller limits stay where a plugin other than a ZGW build the port knows is built in: the heap is then held at
3008 MiB and the budget is 990208 KiB, enough for a 2048 shadow map at 4K, because past about 3000 MiB of heap ZGW
switches the game to a larger heap layout that does not fit beside the port's growth. On 1.4.3 the same texture budget applies to known layouts. Shadows and grass retain their 916480 KiB budget. The shadow map is fitted first and
the grass range takes what is left beside it, so a pair that does not fit keeps the sharper shadow and shortens the grass rather than
failing. Either cut is logged at start with the size that was asked for. The grass heap `草` declares no parent heap in
the HeapDef, so the range itself is the only lever there is.

| Group | Keys |

| Group | Keys |
|---|---|
| Cel shading | `cel_shading` |
| Eye highlights | `eye_light` `eye_light_floor` `eye_light_sky` `eye_light_debug` |
| Colour, SDR | `color_sdr_exposure` `_contrast` `_saturation` `_vibrance` `_chroma` `_hue` `_temp` `_tint` `_scene_temp` `_scene_tint` `_gain_r/g/b` `_brightness` `_black` `_white` `_pivot` `_gamma` `_scurve` `_shadows` `_highlights` `_mono` |
| Colour ranges, split toning (SDR) | `color_red_hue` `color_red_sat` (also `yellow`, `green`, `cyan`, `blue`, `magenta`) `color_split_shadows` `color_split_shadow_hue` `color_split_highlights` `color_split_highlight_hue` `color_split_balance` `color_fade` |
| Colour, HDR | `color_hdr_exposure` `_contrast` `_saturation` `_hue` `_temp` `_tint` `_gain_r/g/b` `_pivot` `_gamma` `_vibrance` `_chroma` `_mono` |
| Colour, shared | `color_curve` `color_preset` `color_bypass` `color_game_grade` `color_output_depth` `color_dither` `color_lut` `color_lut_interp` `color_lut_strength` `color_clarity` `color_clarity_radius` `color_clarity_thresh` `color_clarity_limit` `color_auto_black` `color_auto_white` `color_auto_mid` `color_auto_time` `color_bloom` `color_bloom_threshold` `color_bloom_width` `color_vignette` `color_grain` `color_chromatic` |
| Free camera | `freecam_patch` `freecam_pad` `freecam_key` `freecam_move_speed` `freecam_turn_speed` `freecam_roll` `freecam_orbit` `freecam_invert_y` `freecam_smooth` `freecam_time_scale` `freecam_time_scope` `freecam_hide_hud` `freecam_fov` `freecam_path_duration` `freecam_path_ease` `freecam_path_even` `freecam_path_loop` `freecam_follow` `freecam_look_at` `freecam_player_look` `freecam_orbit_speed` `freecam_level_flight` `freecam_dolly_zoom` `freecam_sway` `freecam_guides` `freecam_photo_buttons` `freecam_aim_height` `freecam_walls` `freecam_readout` `freecam_flight_smooth` |
| Screenshots | `screenshot_key` `screenshot_pad` `screenshot_size` `screenshot_crop` `screenshot_timer` `screenshot_clean` `screenshot_hide_hud` `pad_photo_full` |
| Photo DoF | `dof_enable` `dof_style` `dof_focus_dist` `dof_focus_mode` `dof_aperture` `dof_max_blur` `dof_bokeh_gain` `dof_near_blur` |
| AO | `gtao_quality` `gtao_strength` `gtao_radius` `gtao_debug` `game_ao` |
| AA / downscale | `smaa` `downscaler` `sharpness` |
| Screen-space RT | `ssr_quality` `ssr_strength` `ssgi_quality` `ssgi_bounce` `ssrt_debug` |
| Sun rays | `sun_shafts` `shafts_debug` |
| Light beams | `light_beams` `light_beams_debug` |
| Wet surfaces | `wet_surfaces` `wet_puddles` `wet_always` `wet_debug` |
| Realistic water | `water_waves` `water_clarity` `water_tint` `water_tint_color` `water_caustics` `water_foam` `water_glow` `water_rain` `water_debug` |
| Volumetric fog | `vfog` `vfog_height` `vfog_start` `vfog_sun` `vfog_lamps` `vfog_tint` `vfog_hue` `vfog_debug` |
| Cloud shadows | `cloud_shadows` |
| Sky and environment colour | `sky_brightness` `sky_saturation` `sky_tint` `sky_hue` `env_brightness` `env_saturation` `env_tint` `env_hue` |
| Placed lights | `world_lights` `world_light_color` `world_light_brightness` `world_light_radius` `world_light_shadows` `world_light_glow` `world_light_shape` `world_light_cone` `world_light_softness` `world_light_follow` `world_light_heading` `world_light_tilt` `world_light_aim` `world_light_key` `world_light_pad` `world_lights_debug` |
| Particles | `particles_when` `particles_fireflies` `particles_butterflies` `particles_leaves` `particles_ash` `particles_snow` `rain_lens` `rain_drips` |
| Placed particles | `emitters` `emitter_kind` `emitter_amount` `emitter_radius` `emitter_key` `emitter_pad` |
| Camera motion blur | `motion_blur` `motion_blur_debug` |
| Motion blur of moving objects | `motion_blur_objects` |
| Adaptive exposure | `auto_exposure` `auto_exposure_time` `auto_exposure_darken` `auto_exposure_brighten` |
| Depth effects | `depth_color` `depth_color_range` `depth_color_blend` `depth_color_darken` `depth_fog` `depth_fog_start` `depth_fog_end` `depth_fog_cutoff` `depth_fog_focus` `depth_fog_color` `depth_view` |
| Watercolor | `watercolor` `watercolor_edges` |
| Sharpening | `scene_sharpen` |
| Compare without effects | `effects_bypass_key` `effects_bypass_pad` |
| Scenery | `fog` `scenery_sky_fog` `_cave_fog` `_indoor_fog` `_bloom` `_day_light` `_night_light` `_cave_light` `_glow` `_cloud_density` `_cloud_opacity` `_cloud_size` `_cloud_speed` `_cloud_high` `_sky_biomes` |
| Hardware RT | `hwrt` `hwrt_strength` `hwrt_softness` `hwrt_debug` `rt_static_cache` `rt_alpha_test` `rt_alpha_cut` `rt_mv` |
| Hardware MSAA | `msaa` `msaa_shading` `msaa_debug` |
| Profiler | `perf_overlay` `profiler_view` |

The measurements behind the heap guard and the ray-tracing limits are in the [development log](graphics-suite-devlog.md#measured-limits).

## Measured performance

RTX 4090, Windows, **native 3840×2160**, cave test scene. These are scene-specific numbers, not a general benchmark, and
each row is its own capture in its own scene state — they do not compose (RT alone is faster than MSAA alone, which an
additive reading would not allow).
[**frame-times.md**](frame-times.md) turns them into frame times, explains why the 4K full-stack frame is not GPU-bound
here, and estimates the cost on other cards from the same per-option profile.

| Configuration | Result |
|---|---|
| No AA | baseline |
| 4× hardware MSAA | 52.3 fps mean, 1 % low 12.2 |
| 8× MSAA + supersample shading | 33.6 fps mean, 1 % low 3.9 |
| 4× MSAA + full feature stack | 25.3 fps mean, 1 % low 8.3 |
| Hardware RT alone | 174 fps mean, 1 % low 58.8 |
| Full stack minus the screen-space stages | 125.8 fps mean, 1 % low 78.4 |

The profiler's own breakdown of a full-stack frame (20.7 ms GPU total, base game 5.3 ms):

| Option | GPU ms | Share of custom cost |
|---|---:|---:|
| Hardware MSAA | 8.52 | 56 % |
| SSR + SSGI | 3.68 | 24 % |
| Hardware RT | 1.59 | 10 % |
| XeGTAO | 0.97 | 6 % |
| SMAA / colour / present | 0.56 | 4 % |

MSAA and the half-resolution GI denoise accounted for most of the additional GPU time in this test.

## Known issues

- **Hardware ray tracing** is experimental and off by default. Its flicker is fixed (see
  [Hardware ray tracing](#hardware-ray-tracing-experimental), "Flicker, measured" and "Still open").
- **Shadow maps and grass range** share a memory budget with textures. The old recommendation to stay at or
  below 1536 came from a boot crash on an earlier build. Check the [current limits](#settings) for your game
  update. Leave **Extra texture heap** at **0** for [HDPacks](mods.md#hd-texture-packs).

### Earlier test results

These observations come from build `aa9d71a` and have not all been retested on the latest release.

- **8× MSAA + supersample shading stipples** hair and other alpha-tested surfaces; 4× standard is clean.
- **SSR/SSGI contribution is unproven in dim scenes** — both debug buffers are nearly black in the cave test scene; needs
  a daylight water/metal A/B.
- **SSR adds nothing to water.** The game shades water after the stage SSR runs in and draws its own reflections
  there.
- **Screen-space effects are half resolution** (SSR/SSGI) while XeGTAO and SMAA are full resolution.
- **Captures are 8-bit.** `save_capture()` re-quantises a 10-bit dithered frame to 8-bit PNG, so screenshots show more
  banding than the display does.

## Trying it

1. [Install the latest release](../README.md#installing) or [build from source](building.md).
2. Start with the default graphics settings and take a frame time reading for comparison.
3. Enable one feature at a time from the F1 menu's **Screen** tab and the **Lighting**, **Anti-aliasing**, **Color**,
   **Camera** and **Free camera** tabs, checking the log for `0 validation errors` on each step.
   `TOTK_VK_VALIDATION=1` turns Vulkan validation on during testing.
4. Use the profiler (`perf_overlay = pipeline`) to see what each option actually costs on your GPU before leaving it on.

## Credits

Built by an AI coding agent (Gemini in Antigravity) under the maintainer's direction, in the same spirit as the rest of
the project ([AGENTS.md](../AGENTS.md)). The Vulkan/ImGui integration follows LAS Recomp and SavageWindRecomp; the
colour pipeline follows the usual SDR/HDR grading conventions. Nothing here changes the licence terms above.
