# Custom graphics suite (SLOPPY ADDITIONS fork)

This fork of TotK Recomp 0.5.1 (game **1.2.1**) adds a full custom rendering suite on top of the stock port: scene-stage
colour grading, a free camera with photo tools, screen-space AO/GI/reflections, hardware ray tracing, hardware MSAA, a
hardware GPU/CPU pipeline profiler, and a packaging tool for a self-contained custom setup.

It is **not merged upstream** and it is **experimental**: the port's own rules apply, visual bugs and crashes are
expected. Everything below is off by default unless stated otherwise, so a stock install behaves exactly as before.

Branch: `custom/graphics-suite`. Baseline: `08c362b` (custom 1.2.1 baseline) on top of upstream `889da4e`.

| # | Commit | What |
|---|---|---|
| 0 | `08c362b` | Custom 1.2.1 baseline: live cel-shading toggle, 1.2.1 free camera, ZGW plugin support |
| 1 | `da68ac9` | M0+1: shared scene foundation, 11-tab menu, scene-stage colour grading |
| 2 | `abcad71` | M2: UltraCam free camera, Camera tab, hide HUD, safe slow-mo, photo-mode bokeh DoF |
| 3 | `787b1e7` | M3: full-resolution XeGTAO + bilateral denoise + Screen tab controls |
| 4 | `443e234` | M4: pre-HUD SMAA 1x + Lanczos-3 SSAA downscaler |
| 5 | `c8ecebb` | M5: Hi-Z SSR + multi-bounce SSGI + A-Trous denoise |
| 6 | `4cc6bd6` | M6: Tier 2 experimental hardware RT (XFB capture + BLAS/TLAS + `VK_KHR_ray_query`) |
| 7 | `dcf7097` | M7: hardware Vulkan MSAA 2x/4x/8x + sample shading |
| 8 | `205d532` | `tools/make_custom_setup.py` — standalone custom setup packaging |
| 9 | `84e5d81` | Phase 9: `vk_prof` hardware GPU/CPU pipeline profiler overlay |
| 10 | `aa9d71a` | Phase 10A (WIP): full G-buffer capture, world camera/sky hook, static BLAS cell cache, multi-instance TLAS |
| 11 | Phase 10B | UV0 in the G-buffer vertex stream, a 4096-slot bindless material heap, a per-draw material table, and alpha-tested geometry that casts cut-out shadows |

## Features

### Cel-shading toggle

`cel_shading = 1`, live from the Screen tab. Swaps TotK's cel-look fragment stage for `cel_off.frag` (`runtime/vk_cel.c`),
so the game's own shading can be compared against a non-cel version without touching the game files.

### Free camera and photo mode (M2)

- Free-fly camera with orbit, Dutch roll (±180°), live FOV, and exponential smoothing/inertia.
- **Hide HUD** on the free camera, or always (the F1 menu stays visible).
- **Safe slow-mo**: 15–200 % time scale, clamped to ≥ 1/240 s so Havok cannot be destabilised.
- **Photo-mode bokeh DoF**: pre-tonemap HDR blur with f-stop, focus distance/auto-focus, max blur and bokeh gain.

### Scene-stage colour grading (M1)

Runs **before the HUD**, so the interface keeps its own colours while the 3D scene is graded.

- Tonemap fragment shader swap (`sdr_tonemap.frag`) with **Game**, **Filmic** and **AgX** curves.
- **16F scene alias + scratch** at full resolution, so grading happens in linear light before encoding.
- Pre-HUD compute grade (`scene_grade.comp`): exposure, contrast, saturation, vibrance, hue, temp/tint, gains,
  black/white points, pivot, S-curve, shadows/highlights, mono, scene-linear white balance.
- **10-bit SDR output** (`A2B10G10R10_UNORM` + `SRGB_NONLINEAR`) with ordered (Bayer 4×4) or triangular-PDF dither,
  applied at the correct quantisation step (`1/1023` at 10-bit).
- **`.cube` 3D LUT** (33³ or 65³, tetrahedral or trilinear) from `color-luts/`, with strength.
- **Clarity**: multi-tap local-contrast with radius and threshold.
- HDR parity in `hdr_tonemap.frag` so HDR10 output grades the same way.
- Presets, and a `color_bypass` switch that restores stock output exactly.

### Ambient occlusion (M3)

Full-resolution **XeGTAO** horizon-based AO with a depth-aware bilateral denoise. `gtao_quality` off/low/medium/high/ultra,
plus `gtao_strength`, `gtao_radius` (metres) and `gtao_debug`.

### Anti-aliasing and downscaling (M4)

- **SMAA 1x** run pre-HUD at full resolution (`smaa_edge/weight/blend.comp`), off/low/medium/high/ultra.
- **Sharp SSAA downscaler** for when the game resolution exceeds the window: bilinear, Catmull-Rom or **Lanczos-3**
  (`downscale_lanczos.comp`).

### Screen-space ray tracing (M5)

- **Hi-Z SSR** (reflections) and **multi-bounce SSGI** (diffuse GI), both at half resolution against a shared 5-level
  Hi-Z depth pyramid.
- Ray budgets scale with quality: SSGI 2/4/6 rays at 10/14/18 steps, SSR 24/40/64 steps.
- **A-Trous wavelet denoise** (3×3, step 1/2/4) with depth weighting, and a bilateral apply.
- `ssrt_debug` shows SSR only, SSGI only or both.

### Hardware ray tracing (M6, experimental)

Tier 2 experimental path built on `VK_KHR_ray_query` + `VK_KHR_acceleration_structure`:

- Captures triangles through a **disjoint `VK_EXT_transform_feedback` pass** during the G-buffer pass, compacts them to
  view-space BLAS vertices, and builds a per-frame **BLAS + TLAS**.
- **RTAO** and **RT sun shadows** with a joint-bilateral, sun-mask-aware denoise and HDR composite.
- `hwrt = rtao | shadows | both`, with `hwrt_strength`, `hwrt_softness` and `hwrt_debug` (including a `DEBUG=8` BLAS
  heatmap).
- **Phase 10A (WIP)**: world-space **64 m static spatial-cell BLAS cache** (16 cells, 65 536 tris/cell, 106 MiB) with a
  per-draw static/character/alpha classification, a wrapping-ring bake shader (`rt_cell_bake.comp`), a world-space camera
  and sun snapshot (`VkSceneCam`), live sky-cubemap capture, and a multi-instance world TLAS. This is what will let RT
  keep geometry that TotK's frustum culling drops behind the camera.

### Temporal accumulation (Phase 10C, running)

The trace pass fires a handful of rays per pixel, so the sun-visibility and AO signals it produces are camera-locked noise.
A spatial filter can only smear that. `shaders/hwrt_temporal.comp` removes it by blending with the previous frame's
already-filtered result, reprojected to where that surface was, and `hwrt_denoise.comp` then composites the accumulated
signal instead of the raw one. `hwrt_temporal = 0` switches back to the raw per-frame signal, which is what makes an A/B
possible at all.

**Reprojection is two halves, and they come from different places.** The camera half is computed in the shader from this
frame's depth and the *previous* frame's view rows. It cannot come from the motion-vector buffer: that buffer was measured
to carry object motion only — a camera pan leaves it black and an animated object lights it up. The object half is added
from the buffer on top.

**The convention is pinned by how the trace pass already unprojects** — `view.x = clip.x / px`, `view.y = clip.y / py`,
`view.z = -clip.w` — and it has a consequence worth recording: that projection has no usable z row, so *it cannot be
inverted*. The obvious approach (build view-projection, invert, unproject) is singular. What works instead uses the fact
that a view matrix is rigid: its inverse is the transposed basis plus the camera position. `runtime/rt_matrix.h` implements
that, and a standalone numerical test round-trips three world points and a rotated camera with errors at 1e-8 or zero, plus
the `clip.w = +5` check that decides the sign of every reprojection.

**The blend weight follows measured variance**, not a frame count: the 3x3 neighbourhood of the raw signal gives a mean and
a variance, the history carries its own variance so the estimate accumulates, and `alpha = 1 / (1 + variance * scale)`.
The result is clamped to mean +/- 1.5 sigma.

Measured per pixel — both values written into one pixel (R raw, G accumulated, B four times their difference), so the
comparison is the same surface at the same instant:

| region | raw | accumulated | ratio |
|---|---|---|---|
| pavement, low detail | 84.57 | 1.84 | 0.017 |
| pavement, mid | 645.6 | 412.2 | 0.639 |
| sky | 78.2 | 78.5 | 1.003 |
| ground, wide | 271.3 | 112.3 | 0.414 |

The sky row is the control: it carries no ray-traced signal, so the pass must not change it, and it does not.

**Debug views** (`hwrt_debug`, 0..20; the number in `totk.ini` is the number the passes see, and the first frame logs it):
`1` sun visibility, `2` RTAO, `3` both, `8` BLAS/cell heatmap, `9` the alpha cutout against solid, `10` motion vectors,
`12` reprojection offset, `13` history validity (white accepted / red rejected / black none), `14` accumulated frame count,
`15` the per-pixel A/B (R raw, G accumulated, B 4x their difference), `16` the same under deliberately broken reprojection
(the C side feeds identity rows), `17` the GI probe, `18` flat grey, `19` the indirect term alone, `20` the checkerboard A/B.
Views 1-5 pass the signal through the denoise pass untouched and are stored raw — a tone curve or the composite silently turns a
diagnostic into a picture of the scene, which invalidated three earlier readings before it was understood.

**The sky and the HUD are drawn after the RT pass, so every debug view has them on top.** A flat-grey frame is grey on the
ground and still shows sky, clouds and HUD. That nearly cost this session a false alarm: the ground of `hwrt_debug = 18` read
sd 0.31 over 2 million pixels, 99.9 % within one level of the mode, while the sky above the horizon carried a 15-level structure
from the pass that draws it. Read a diagnostic in the region the RT pass owns, and keep the sky as the negative control.

**Views 1-3 were unreachable for most of 10B's life.** The denoise pass has a pass-through branch for diagnostics that the
temporal pass writes itself; when those diagnostics moved from 1..5 to 12..17, the branch kept its old range and swallowed
views 1, 2 and 3, so "sun visibility", "RTAO" and "both" silently rendered the raw signal instead - red sun, green AO, which
looks like a plausible picture of something. It is now `dbg >= 4 && dbg <= 5`, and the three greyscale views work. This is the
same class of fault as the old `dbg > 10` clamp: a range that stopped matching the numbering, with a result that renders data
rather than nothing.

**Correction, and it matters:** the noise ratios above were attributed to temporal accumulation, and they are not. For the
whole life of this pass the history could never be primed - acceptance required `hist.a > 0` while the store wrote `0` on every
rejected pixel, so the first frame rejected everything and every later frame rejected for the same reason. The measured
reduction is the **spatial** part: the 3x3 neighbourhood mean and the sigma clamp. The temporal half had never run.

That is fixed (alpha is stored as the frame count, minimum 1), and the pass now reports where pixels are lost, in the log:

    vk_hwrt: 10C temporal: reprojectable 72.4 %, had history 72.4 %, passed depth 3.3 %

Every pixel that can reproject has a history entry, so history persistence is not the problem - the depth-disagreement test
is, and three further measurements localised it: with the tolerance raised to 1000 acceptance equals "reprojectable"; with
identity matrices it is 7 %; sampling the same pixel instead of reprojecting gives 43.6 %. Two faults displace the sample,
and they are additive.

The motion term was one of them: the buffer is in full-resolution render pixels while this pass works in half-resolution
coordinates, so it displaced the sample by twice the motion. Halving it raised acceptance from 3.9 % to 18.2 % static and
11.9 % to 22.1 % panning.

The larger one was the **tolerance formula itself**. The test was relative only - `|dz| / max(depth, 1e-3) > 0.10` - which
where depth is small is an absolute 1e-4 test. A reprojection accurate to **0.05 px** (measured, see below) therefore still
"disagreed" on most of the frame. Rejecting only when the difference is both relatively and absolutely large is what a
disocclusion actually looks like:

    before:   passed depth 10.8 % static, 11.1 % panning
    after:    passed depth 65.0 % static, 66.2 % panning

So the pass now keeps history on about two thirds of the pixels it could reproject, and the temporal half runs for the first
time since it was written. The measurements that got there, in order, are worth recording because each one redirected the
next: reprojectable 78 %, had history 78 % (persistence was never the problem), mean displacement **0.05 px** (the
reconstruction was never the problem), so the comparison had to be.

**Not verified:** ghosting under motion. Three metrics were tried — two runs (72 % of pixels differ for reasons of weather
and time of day), halves of one frame (different parts of the scene), and the raw-vs-filtered difference (which measures how
much smoothing is happening, not how badly history is aligned). None of them settles it. The remaining test is a person
watching a pan, which is a legitimate instrument when it is the only one that answers the question.

**Verified: temporal noise reduction, and the five faults it took to get there.** Measured by comparing neighbour-to-neighbour
variation of the accumulated image against the raw image, on the same pixels in the same frame, over accepted pixels whose
neighbour also has a live history entry:

    roughness history/raw = 0.337 - 0.417   (58-66 % less high-frequency variation)

Five faults stood between the pass and that number, and none of them showed up in a picture:

1. the history could never be primed - acceptance required `hist.a > 0` while the store wrote 0 on rejection;
2. `hwrt_temporal` was documented but never read, so the pass ran unconditionally;
3. the motion term was in full-resolution pixels inside a half-resolution pass, displacing the sample 2x;
4. the depth test was relative only, which at small depth is an impossible absolute test (10.8 % -> 65 % acceptance);
5. the history was transitioned from `UNDEFINED` every frame, discarding the accumulation before it was read;
6. and finally `u_raw` was bound to the history image, so the pass blended the previous output with itself - which is why the
   roughness ratio was exactly 1.000 and why every earlier attempt to see an effect failed.

The last one is the most instructive: the pass ran, accepted history, logged clean, and did nothing, because it was reading its
own output as input.

**Ghosting, checked by eye at last.** A frame captured mid-pan with the pass on shows no trails, no double edges and no
smearing: the character, the shield's rim, the fence uprights and the shadow boundaries are all single and sharp, and the
validity view from the same pan shows rejection concentrated at the horizon and at geometry edges rather than spread across the
frame.

So the position on ghosting is: not observed in a mid-pan frame, with the rejection path verified to fire where it should, and
one number still unexplained (the filter smooths more during a pan than at rest, recorded separately above). A single frame
cannot prove the absence of ghosting in general - a slow pan across high-contrast edges at very low frame rates is the case most
likely to show it - but the claim "it does not visibly ghost in normal play" now rests on a picture rather than on an inference.

**Open question: the filter smooths MORE during a camera pan than when still.** Roughness history/raw reads 0.52 while
static and 0.14 during a pan, which is the opposite of what a temporal filter should do - motion should cost smoothing, not add
it. Either the pan happens to be over flat ground where the raw signal is far noisier, or the history is being blended across
motion, which is what ghosting looks like before it becomes visible as a trail.

The validity view says the rejection path is working during the same pan (white where history is kept, red clustered at the
horizon and at geometry edges, black where there is none), so this is not obviously a broken test. It is unexplained, and it is
recorded here rather than averaged away.

**Ghosting, measured as far as counters can take it.** A filter that keeps blending when its history is misaligned is a
filter that ghosts. Run a camera pan with correct reprojection, then the same pan with reprojection deliberately broken, and
watch whether the pass notices:

    pan, correct reprojection   accepted 75.8 %   roughness 0.553
    pan, broken reprojection    accepted 64.7 %   roughness 0.753
    static, correct             accepted 60.4 %   roughness 0.653

With the history wrong the pass rejects more of it and smooths less - a 36 % loss of smoothing - so it degrades toward the raw
signal instead of smearing a stale one. That bounds ghosting; it does not prove its absence, since 0.753 is not 1.0 and no
counter can see a trail the way an eye can.

**Open fault, found and the history is now preserved.** Both per-frame barriers that put the history
images into GENERAL transition *from* VK_IMAGE_LAYOUT_UNDEFINED, which declares the previous contents irrelevant. A
temporal filter cannot work if its accumulation is invalidated before it is read, and this is consistent with everything
measured: 65 % of pixels "accept" their history, the reprojection is accurate to 0.05 px, and the pass still behaves like a
spatial filter.

Transitioning from GENERAL after the first frame is the obvious fix, and it was written and built - and it produces ten
validation errors naming a layout mismatch on those exact images, so some other path disagrees about their layout. It was
reverted rather than shipped. The next step is to make the layout uniform (create, transition and sample all in GENERAL) and
re-apply, then re-measure the roughness ratio the counters were added for.

**Still to build for 10C:** albedo demodulation, normal/class rejection, and roughness-aware GGX reflections with a
screen-space hit path and a sky-cubemap miss. Then 10D (SHARC radiance cache, light extractor, RT GI, ReSTIR local
shadows) and 10E (path-traced mode and its validation matrix).

**10D v1: the GI escape probe, traced and visible.** hwrt_trace.comp now shoots four cosine-weighted hemisphere rays per
half-resolution pixel through the BLAS and writes the fraction that reach open sky into the raw signal's second channel; the
temporal pass colours it through the history and hwrt_debug = 17 displays it.

What the view shows is the scene's occlusion structure and nothing else: bright where the hemisphere is open, dark bands along
the road edges, under the character and behind the fence - plus the speckle that four rays per pixel produces. That is the
inbound light a one-bounce diffuse term would gather, computed from real geometry rather than from screen space.

So 10D has its first primitive that can be seen and argued about. It is a measurement, not yet lighting: nothing consumes the
probe, and turning it into an indirect term means adding the hit shading (sun N.L at the hit point and the surface albedo), which
is the next step rather than this one.

Being able to see it at all is new, and it is the instrument fix from two rounds ago that made it possible - the same shader code
was written twice before and rendered nothing either time.

**10D's indirect term, measured rather than eyeballed.** DEBUG=20 renders a checkerboard A/B: half the pixels receive the
indirect term and half do not, so adjacent pixels of the same surface differ only by that term and the difference between them
measures it directly, with no two-run comparison to be misled by weather.

Measured on a flat ground band:

    even-pixel mean 114.55    odd-pixel mean 114.46    contribution ~0.1 % of surface luminance

So the term is real, correctly gated (zero unless hwrt_gi is on) and spatially sensible in its own view - and at its current
strength it is not visible in the picture. That is the honest status: implemented, isolated, measured, and too weak to matter.
**Hit shading, added and measured the same way.** Each bounce ray now carries real light back: the hit surface's own sun lighting
at the intersection, reconstructed from the triangle's packed octahedral normal (the compactor's encoding, inverted exactly), with
a sky hit returning full ambient. The isolated view changes accordingly - bright where bounces reach the sky, dark bands where
they land on surfaces facing away from the sun.

The checkerboard A/B barely moves: **+0.05 grey levels**, against +0.09 before. So the shading made the term more correct without
making it more visible, and that is the honest result. **Weighting it by shadow fixes what scaling broke.** Bounce light fills what the sun misses, so the term is now multiplied by
(1 - sun_vis) instead of being added everywhere. Measured with the same-frame checkerboard:

    shaded ground   +6.11 grey levels  (+5.45 %)
    lit ground      +2.71 grey levels  (+2.14 %)

2.5x stronger in shadow than in light, contrast preserved - where the global-scale version washed the whole frame out for the same
measured contribution. That is the difference between "the effect is bigger" and "the effect is in the right place", and only the
second one is a claim worth making.

**10D's two missing terms, added: hit albedo and shadowing at the hit.** A bounce ray now returns the colour of what it landed
on and no sun at all when that surface is itself in shadow:

- the trace pass binds the G-buffer albedo (set 0, binding 5) and projects the hit point back to screen through the inverse of
  the pass's own `view_pos()`, so a hit on white stone returns more than a hit on dark rock. A hit outside the frame falls back
  to the primary pixel's albedo rather than dropping the sample, since the G-buffer holds no colour for what the camera cannot
  see. The flag travels in `alpha.z` bit 1, because every push-constant slot was already used and the probe's own switch is bit 0.
- one hard shadow ray per geometry hit (`sun_ray` from the hit point along the sun) replaces the old "faces the sun, therefore
  lit" assumption; the primary term keeps its four sun-disc samples.
- `hwrt_gi` is read per frame and the mode is logged: `10D GI probe on, hit albedo bound (G-buffer)`.

**The scale is calibrated against a reference in the frame, not against a grey level.** Same-frame checkerboard, one capture:

    shaded grass    base 10.24   +6.83 levels   (+66.7 %)   = 15.0 % of that material's own sun contribution
    lit grass       base 55.79   +0.95 levels   (+1.7 %)
    road in shade   base 33.26  +18.84 levels  (+56.6 %)
    sky (control)  base 154.99   +0.00 levels   ( 0.0 %)    the term must not touch it, and does not

The reference is the same material lit and shaded in that frame: lit grass 55.79 minus shaded grass 10.24 leaves 45.54 levels of
sun, and a single sky bounce was chosen to put back 15 % of it. The scale follows from the measurement - 1.5 x (0.15 x 32.20) / 8.05
= 0.90 in the calibration frame - rather than from a guess, and it is exposure-invariant in a way a grey-level target is not: both
sides of the ratio move together with time of day. The shade/lit split is what makes the term land where the sun misses; raising a
global scale instead is the wash-out recorded above.

**Still unnormalised, and that is the next structural fault.** The probe treats every sky hit as radiance 1.0, so the added light is
a fixed absolute value while the game's own sky and sun dim towards evening. That is why the same scale measured +5.45 % on shaded
ground in a daylight frame and +56.6 % on a shaded road here at dusk. The constant is calibrated, not correct: normalising the sky
part of the probe by the sky's own radiance is the fix, and until then the scale is a choice recorded with its frame.


### Shadow reach is a setting now (2026-12-04)

The primary shadow ray was allowed a fixed 120 m along the sun direction. At a low sun that lets anything thin and far -
masts, fences, banner poles, ruins the game's own shadow map never shades - rule long parallel bars across the whole field,
which reads as an artefact next to the rest of the art even though every bar is geometrically correct. `hwrt_shadow_dist`
(20..150 m, default **60**, live) sets the reach: 60 m keeps every nearby caster and drops the distant ones. The GI hit
shadow uses the same figure.

The trade is explicit: a tall ruin 80 m away stops shading the field. Set it back to 120-150 for physically-correct shadow
reach at a low sun, or lower it (30-40) for a look closer to the game's own shadow map.

### RTAO read open ground as fully occluded (found and fixed 2026-12-04)

Reported from play as "ray tracing is buggy": with `hwrt = both`, the near field went black at dusk while the distance stayed
lit, and the character became a silhouette. The same frame measured, in the raw signal, `sun_vis` 0.77-0.84 on the near ground
and `rtao_vis` **0.26** - the sun was reaching the surface and the AO said it was nearly enclosed.

The cause is in Phase 10B's rewrite of the AO loop. Before it, each ray added `att * att` where `att` was the hit's distance
falloff, i.e. occlusion. `5ef6df3` replaced that with `ao_ray()`, which returns 0 for "no intersection" and 1 for a hit, while
the caller kept accumulating `(1 - h) * (1 - h)`: every **open** ray counted as full occlusion, and the distance falloff was
dropped. So open pavement read as ~0.95 occluded and `multi_bounce_ao()` multiplied it towards black. The far field looked
correct only because `dist_fade` mixes the term back to 1 beyond 110 m, which is exactly what made the fault look like a
shadow problem.

`ao_ray()` now returns the occlusion contribution - 0 when the ray reaches nothing, `1 - smoothstep(0, max_t, hit_t)` when it
hits - and the loop accumulates `h * h`, restating the pre-10B convention with 10B's alpha-aware confirmation kept.

Verified at 6:35 PM on the same save: `hwrt_debug = 2` shows open ground at 1.0 and occluders dark (it was rendering the raw
signal until the same session fixed the view range), the `0` composite matches the `hwrt = off` reference instead of going
black, and the run reports 0 validation errors. The 10C/10D checkerboard measurements are unaffected: they compare even and odd
pixels of one frame, and the AO term is the same on both.

### Alpha-tested materials (Phase 10B)

Foliage, grass, fences and hair are alpha-tested cards; before 10B the RT pass treated every triangle as opaque, so they
cast solid blobs. 10B gives the tracer the two things a cutout needs — a UV and an alpha texture — without changing how
the game draws:

- **UV0 in the vertex stream.** For each graphics pipeline, the fragment stage's SPIR-V is read (`vk_rt_shader.c`):
  every plain (non-shadow) texture sample's coordinate is traced back through loads, component extracts, shuffles,
  selects and arithmetic to the Input Location it came from, and the location a majority of the material texture's
  samples use is that stage's UV. The vertex stream then carries `clip_pos` **and** that varying: the transform-feedback
  patch adds `XfbBuffer 0 / XfbStride 32 / Offset 16` on the Output variable at that Location, per draw (a draw with no
  such UV keeps the old 16-byte position-only record, and each slice records its own stride in the `DrawSlice` SSBO).
  Graphics-pipeline-library builds include the UV location in the pre-rasterization key, so the fast-linked pipeline
  and the full pipeline stream the same layout.
- **Bindless material heap** (`vk_rt_mat.c`): 4096 `COMBINED_IMAGE_SAMPLER` slots with `UPDATE_AFTER_BIND` and
  `PARTIALLY_BOUND`, one immutable linear sampler, every slot started on a 1x1 white dummy so a missing texture samples
  alpha 1.0 and keeps the hit (a missing material must never punch a hole in a shadow). A destroyed image's views are
  pointed back at the dummy from `vk_exec_image_gone`. The same module holds a per-draw `RtDrawMeta` table
  (texture slot, alpha-tested flag, cutoff) in a 4-frame ring.
- **Cutout rays.** The live-frame BLAS is built without `VK_GEOMETRY_OPAQUE_BIT_KHR` and the live TLAS instance without
  `VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR`, so the trace shader sees candidates: an opaque triangle is confirmed at
  once, an alpha-tested one samples the heap at the barycentric UV0 and is either confirmed (alpha at or above the
  cutoff) or ignored, letting the ray continue. The persistent static cells keep both opaque bits.
- `rt_alpha_test` (default 1) turns the cutout off for a same-run A/B; `rt_alpha_cut` (default 50, percent) is the
  cutoff. `hwrt_debug = 9` draws both terms in one frame: red = sun visibility with the cutout, green = the same rays
  with every candidate confirmed, blue = 4x the difference. One capture, one light, one frame, so the comparison needs
  no two runs.

**What the cutout does not cover.** Only UVs that come from a vertex attribute are captured. Where a material computes
its sample coordinates in the fragment stage (projected, scrolling wind offsets, triplanar blends, atlas remaps), there
is no vertex output to stream; that draw keeps its old solid behaviour rather than being cut with a wrong UV. The
material texture is taken to be the lowest binding the stage samples as a float image, which is TotK's base-colour slot;
a shader whose base colour is computed some other way is not cut out either. The static-cell cache stays opaque, so
foliage baked into a cell behind the camera still casts a solid shadow until it is re-captured in the live frame.
`hwrt_debug = 8` is unchanged (its rays use the opaque flag, which commits every candidate whatever the geometry flags).

**Measured (grass field, 3840x2160, `hwrt=shadows`, `hwrt_strength=100`, `--seconds 20`, 0 validation errors, 3315
frames).** Heap and buffers: 4096 heap slots and 16384 `RtDrawMeta` records x 4 frames; live BLAS 54.3 MiB; transform
feedback 96.0 MiB (1 048 576 triangle slots, 32 bytes a vertex with UV0); UV0 + packed normal 48.0 MiB. Signals over the
run: 472 unique fragment stages scanned, 131 carry a discard instruction, **114 resolve a cutout texture and UV**;
622 249 draws seen, 366 300 with a registered material slot; **20 858 alpha triangles** reached the BLAS. In one
`hwrt_debug = 9` window: **204 114 ray candidates, 67 443 alpha-tested, 41 055 cut** (61 % of tested hits are transparent).
The in-frame cutout-vs-solid image differs in **189 439 pixels (2.28 % of the frame), 170 297 of them brighter with the
cutout** (sunlight through transparent texels that the solid term blocks).

### Shared motion vectors (Phase 10C, started)

The upscalers' motion-vector pass only runs when DLSS, FSR or DLAA is armed. SVGF and RT reflections need the same
vectors in every configuration, so k_rt_mv.c runs its own full-resolution RG16F camera pass whenever hardware RT
does: shaders/rt_mv.comp reconstructs each pixel's world position from the G-buffer's linear depth through this
frame's camera view-projection and projects it through last frame's (VkSceneCam.vp/prev_vp), writing last frame's
window position minus this frame's in render pixels, with no jitter — the same convention as dlaa_mv.comp but with no
upscaler dependency. 
t_mv = 0 turns it off; hwrt_debug = 10 draws the vectors (red/green scaled, blue = length).

Measured in one fixed pose with a rotating camera (@18500 RSTICK 18000 0 5000 in the input script) against the same
pose without input: static R mean 191.5 / sd 20.7 (uniform, zero vectors), rotating R mean 111.5 / sd 98.0 (a structured
flow field; sky pixels stay zero because depth >= 0.999 is excluded), 4896 frames, **0 validation errors**. SVGF and RT
reflections are the consumers still to be built on this image.

**Two signals, and which one is authoritative.** NVN's colour state carries an alpha-test function and the Ryujinx
support buffer has an `alpha_test` byte at offset 0, so both were expected to say which draws alpha-test. In this build
they do not: `support_fill()` never writes the support buffer's `alpha_test`, and `color.alpha_func` is
`NVN_ALPHA_FUNC_ALWAYS` on every draw. TotK implements its cutout in the shaders (`OpKill` is present in the stage
SPIR-V), so the SPIR-V scan is the primary signal; the colour state is still read and merged, and the
`vk_hwrt: alpha signals:` log line prints scanned/kill/cuttable stages, draws seen, alpha-state draws, scan-kill draws,
registered material slots, captured alpha triangles and the trace's candidates/tested/cut, so a future port that does
use the NVN state shows it instead of silently relying on the shader scan.

### Rules for instrumenting the RT passes

Learned the expensive way; follow them before adding a feature, not after.

- **Build a flat-grey view first.** hwrt_debug = 18 writes 0.5 at the top of the denoise pass and returns. If the screen is not
  uniform grey, the debug path is broken and every other measurement is meaningless. A dozen rounds were spent reading a view that
  was not the one being written.
- **A new view must be registered everywhere that dispatches on dbg** - trace, temporal and denoise - and its number must be
  inside the declared range *and* under the hard clamp in k_hwrt.c. That clamp once turned every diagnostic above 10 into view
  10, which renders a real picture of a different thing: a plausible wrong answer is worse than no answer.
- **Two runs are never comparable.** The same configuration twice differs on ~50 % of pixels, because time of day, weather and
  NPCs move. Compare only within one frame: both values in different channels of one pixel, or a checkerboard that alternates the
  effect (hwrt_debug = 20), so adjacent pixels cancel the scene.
- **Counters beat pictures** for anything countable - acceptance rate, displacement in pixels, roughness ratio. A screenshot
  answers "does it look wrong", never "how much".
- **Prove the instrument before trusting the reading.** Five false alarms in this work came from measuring the wrong thing.
- **The version line does not prove which code is running.** The boot banner reports the installed packages VERSION file, which is
  baked when the package is assembled. Copying a freshly built 	otk.exe into an installed tree leaves the old banner in place, so
  check the exes own timestamp (or add a log line that changes with the code) before believing that a change is being tested.

### Hardware MSAA (M7)

True Vulkan MSAA 2x/4x/8x through a 3-layer hybrid design:

- The G-buffer is multisampled; the resolve is **depth-cluster aware** and the reversed-Z depth resolves with **max**
  mode, so it never averages depth (which would halo silhouettes in shadows, fog and GTAO).
- Forward-pass MSAA with a separate expand/resolve, plus a lit-edge pass.
- `msaa_shading = standard | supersample` (per-sample SSAA shading).
- `msaa_debug` draws the true subpixel silhouette coverage map.

### Pipeline profiler (Phase 9)

`vk_prof` (`runtime/vk_prof.c`) instruments **44 scopes across 11 groups** with 64-bit GPU timestamps and CPU record
timings: the game's own passes, MSAA, hardware RT, Hi-Z/motion-vector prep, XeGTAO, SSR/SSGI, DoF, colour grading, SMAA,
the upscaler and present.

- `perf_overlay = pipeline` is a 4th mode on the F1/F10 overlay cycle.
- `profiler_view = options | calls | both` — per-option cost with `+Δ ms` bars against a pinned baseline, and/or a
  per-call table with GPU ms, peak, CPU record, calls, draws, share and load.
- Hotkeys in game: `F10` cycles the overlay, `Shift+F10` switches the view, `Ctrl+F10` pins/clears the baseline,
  `Alt+F10` exports a CSV to `logs/`.
- The same pin/export actions are on the Display tab of the F1 menu.

### Custom setup packaging (Phase 8)

`tools/make_custom_setup.py` builds a self-contained `TotK-Setup` clone of the suite: read-only stock base, both runtime
libs (v2 ISA-checked and v3), `totk_xlate` bundled, zero Nintendo assets, and a stamped
`VERSION = 0.5.1-custom+<sha>`.

## Settings

Every key is documented in [`totk.ini.example`](../totk.ini.example) and [settings.md](settings.md); the F1 menu exposes
them on the **Screen** and **Camera** tabs, and [menu.md](menu.md) lists what every tab holds, row by row. Grouped
summary of what this fork adds:

A fixed `shadow_res` and `grass_range` are paid for out of one heap budget. About **916480 KiB** of growth is the most
game 1.2.1 boots with at 3840x2160: past it the game loads part way, an allocation comes back NULL, and it dies on a null
read before a swapchain exists, with no message of its own. The shadow map is therefore fitted first and the grass range
takes what is left beside it, so a pair that does not fit keeps the sharper shadow and shortens the grass rather than
failing. Either cut is logged at start with the size that was asked for. The grass heap `草` declares no parent heap in
the HeapDef, so the range itself is the only lever there is.

| Group | Keys |

| Group | Keys |
|---|---|
| Cel shading | `cel_shading` |
| Colour, SDR | `color_sdr_exposure` `_contrast` `_saturation` `_vibrance` `_hue` `_temp` `_tint` `_scene_temp` `_scene_tint` `_gain_r/g/b` `_brightness` `_black` `_white` `_pivot` `_gamma` `_scurve` `_shadows` `_highlights` `_mono` |
| Colour, HDR | `color_hdr_exposure` `_contrast` `_saturation` `_hue` `_temp` `_tint` `_gain_r/g/b` `_pivot` `_gamma` `_vibrance` `_mono` |
| Colour, shared | `color_curve` `color_preset` `color_bypass` `color_game_grade` `color_output_depth` `color_dither` `color_lut` `color_lut_interp` `color_lut_strength` `color_clarity` `color_clarity_radius` `color_clarity_thresh` |
| Free camera | `freecam_patch` `freecam_pad` `freecam_key` `freecam_move_speed` `freecam_turn_speed` `freecam_roll` `freecam_orbit` `freecam_invert_y` `freecam_smooth` `freecam_time_scale` `freecam_time_scope` `freecam_hide_hud` `freecam_fov` `freecam_path_duration` `freecam_path_ease` `freecam_path_loop` |
| Photo DoF | `dof_enable` `dof_focus_dist` `dof_focus_mode` `dof_aperture` `dof_max_blur` `dof_bokeh_gain` `dof_near_blur` |
| AO | `gtao_quality` `gtao_strength` `gtao_radius` `gtao_debug` |
| AA / downscale | `smaa` `downscaler` `sharpness` |
| Screen-space RT | `ssr_quality` `ssr_strength` `ssgi_quality` `ssgi_bounce` `ssrt_debug` |
| Hardware RT | `hwrt` `hwrt_strength` `hwrt_softness` `hwrt_debug` `rt_static_cache` `rt_alpha_test` `rt_alpha_cut` `rt_mv` |
| Hardware MSAA | `msaa` `msaa_shading` `msaa_debug` |
| Profiler | `perf_overlay` `profiler_view` |

## Measured limits

Numbers from the heap and ray-tracing work, so they do not have to be re-measured. All at 3840x2160, game 1.2.1, on an
RTX 4090, with `TOTK_VK_VALIDATION=1`.

**The heap budget.** The sun shadow map and the grass range are paid for out of the same heap growth, and the port holds
the pair under `HEAP_GROWTH_MAX_KIB` (916480 KiB) — see [menu.md](menu.md). Measured by lifting the guard with
`TOTK_HEAP_BUDGET=1400000` and trying sizes that are multiples of 8:

| growth reported at boot | result |
|---|---|
| 913,714 KiB (shadow 1024, grass 200) | boots |
| 916,786 KiB (shadow 1080 and 1088, grass 200) | boots |
| 917,810 KiB (shadow 1104, grass 200) | FATAL, null read at `+0x30`, later at 7.3 GB commit |
| 929,074 · 935,218 · 944,434 KiB | FATAL |

So the wall lies between **916,786 and 917,810 KiB**, and the guard's 916,480 is deliberately just under it.

**The grass ceiling at 4K.** With the game's own shadow map, `grass_range = 214` survives: grass map 133.75 m, the `草`
heap grows 9,318 → 42,672 KiB, growth 916,042 KiB, 3,278 frames, 0 validation errors. Above that the boot fails; the
guard trims a larger request and logs what it gave up.

**Not covered by the guard.** `TOTK_TEX_HEAP_EXTRA_MB` is not in the growth figure. At 1536 the run reports
910,642 KiB of growth while declaring a 2.03 GiB `TextureHeap`, and dies at `totk+0x43061f9` writing `0x448`,
13.2 GB committed. That path has no guard yet.

**Hardware ray tracing at a fixed pose.** Same save, same spawn, 10:35 AM, `continue-only` input script so the camera does
not move, `--shot` at 12 s of world time (a `--shot` run needs an input script: the frame is taken when the *world* clock
passes `--seconds`, so without one the game never leaves the loading screen). Mean luminance of the same frame:

| `hwrt` | mean luma | meaning |
|---|---|---|
| off | 180.97 | — |
| rtao | 177.79 | AO darkens, as it should |
| shadows | 184.66 | RT shadows occlude **less** than the game's own |
| both | 179.90 | — |

The pose matched exactly (identical HUD and clock), so the differences are the RT terms.

**Compare within one configuration, not across runs.** Two runs of the same save and script still differ in the in-game
time and therefore the light: an early pair suggested RT shadows *brightened* the frame (184.66 against 180.97), and that
turned out to be the comparison, not the shadows. Holding the mode and varying only the strength gives the real figure:

| capture | mean luma |
|---|---|
| `hwrt=off` | 182.99 |
| `hwrt=both`, strength 0 | 181.90 |
| `hwrt=shadows`, strength 0 | 183.80 |
| `hwrt=shadows`, strength 100 | **156.76** |

So the shadow term darkens, as `out_col *= sh_k` with `sh_k <= 1` must — by **27 luma (−14.7 %)** at the default
strength. That is a very strong shadow term rather than a wrong-signed one; the tuning question is the opposite of what it
first looked like, and `TOTK_HWRT_STRENGTH` is the knob.

**Do not use per-pixel A/B comparisons at all.** A reviewer read a 38.9 % pixel difference between `hwrt=off` and
`hwrt=both` at strength 0 as the pass perturbing the image, and the control settles it: **the same configuration run
twice differs by 49.9 % of pixels** (mean |delta| 13.1/765 against 8.2/765 for the RT pair). The game moves between runs
— grass, foliage and cloth animate, and the light differs with the in-game clock — so a cross-run pixel diff measures the
game, not the effect. The RT pass at zero strength is therefore indistinguishable from noise, and the mean-luma rows above
are only meaningful because they average thousands of pixels of the same scene.

Anything finer than a mean needs a comparison *inside one run*: change one setting mid-run on a fixed pose, or read a log
counter instead of pixels.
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

MSAA and the half-resolution GI denoise dominate; hardware ray tracing is the cheapest module per frame, which is the
main argument for the RT direction in `implementation_plan.md`.

## Known issues

Honest list, current as of `aa9d71a`.

- **`shadow_res = 2048` crashes the game at boot.** `FATAL: access violation ... reading address 0x30` in a `memcpy` at
  `main+0x110c094`, before graphics initialisation. **1024 and 1536 are fine**, including `1536 × shadow_scale 2` which
  draws a 3072² map, so the limit is the page value the patch writes, not the final texture size. Use ≤ 1536.
- **8× MSAA + supersample shading stipples** hair and other alpha-tested surfaces; 4× standard is clean.
- **SSR/SSGI contribution is unproven in dim scenes** — both debug buffers are nearly black in the cave test scene; needs
  a daylight water/metal A/B.
- **The denoise is spatial only.** There is no temporal accumulation yet, so single-frame noise cannot converge:
  half-res SSGI shows blotches on smooth surfaces and occasional bright speckles (unclamped fireflies).
- **Screen-space effects are half resolution** (SSR/SSGI) while XeGTAO and SMAA are full resolution.
- **RT geometry is a coarse proxy.** M6 captures only the `SCENE_PASS_GBUF` pass, missing `pass 0037/0038` (the primary
  opaque draws: characters, terrain, cliffs). Phase 10A widens the capture and adds the world cache, but as of
  `aa9d71a` the static classification yields **zero** static triangles — the cache is allocated and empty.
- **Captures are 8-bit.** `save_capture()` re-quantises a 10-bit dithered frame to 8-bit PNG, so screenshots show more
  banding than the display does.
- **The distributable ZIP is not produced yet.** `tools/make_custom_setup.py` builds the folder; the `--zip` step and the
  final v2/v3 proofs are outstanding.

## Trying it

1. Build the runtime lib with `tools/build_game.py` as documented in [building.md](building.md), then deploy to a test
   install (do not overwrite a working install).
2. Start with everything off and confirm parity with the stock port.
3. Enable one feature at a time from the F1 menu's **Screen** and **Camera** tabs, checking the log for
   `0 validation errors` on each step. `TOTK_VK_VALIDATION=1` turns Vulkan validation on during testing.
4. Use the profiler (`perf_overlay = pipeline`) to see what each option actually costs on your GPU before leaving it on.

## Credits

Built by an AI coding agent (Gemini in Antigravity) under the maintainer's direction, in the same spirit as the rest of
the project ([AGENTS.md](../AGENTS.md)). The Vulkan/ImGui integration follows LAS Recomp and SavageWindRecomp; the
colour pipeline follows the usual SDR/HDR grading conventions. Nothing here changes the licence terms above.
