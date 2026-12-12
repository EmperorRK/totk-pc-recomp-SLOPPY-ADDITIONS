# Custom graphics suite (SLOPPY ADDITIONS fork)

This fork of TotK Recomp (base 0.5.2, game **1.2.1** or **1.4.3**) adds a custom rendering suite on top of the stock
port: scene-stage colour grading, a free camera with photo tools, screen-space AO/GI/reflections, hardware ray tracing,
hardware MSAA, a GPU/CPU pipeline profiler, and a packaging tool for a self-contained custom setup.

It is **not merged upstream** and it is **experimental**: visual bugs and crashes are expected, and ray tracing has not
been re-measured on the 0.5.2 base. The costs below were measured on the earlier 0.5.1 base with game 1.2.1.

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

### Free camera and photo mode

Free-fly camera with orbit, Dutch roll (±180°), live FOV, and exponential smoothing/inertia; **Hide HUD**; **safe
slow-mo** at 15-200 % time scale; and **photo-mode bokeh DoF** with f-stop, focus distance/auto-focus, max blur and
bokeh gain.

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
- **10-bit SDR output** with ordered (Bayer 4×4) or triangular-PDF dither, **`.cube` 3D LUTs** (33³ or 65³,
  tetrahedral or trilinear), **clarity**, and HDR output graded the same way.
- **On:** the **Color** tab; the keys start `color_`, with `color_sdr_*` and `color_hdr_*` for the two grades.
- **Cost:** SMAA, colour and present share 0.56 ms, 4 % of the custom cost.
- **Caveats:** the LUT and clarity rows are SDR only; `color_bypass` restores stock output exactly; captures are
  8-bit (see [Known issues](#known-issues)).

### Ambient occlusion

Full-resolution **XeGTAO** horizon-based AO with a depth-aware bilateral denoise.

- **On:** `gtao_quality` off/low/medium/high/ultra, plus `gtao_strength`, `gtao_radius` in metres and `gtao_debug`,
  on the **Lighting** tab (Ambient occlusion).
- **Cost:** 0.97 ms, 6 % of the custom cost.
- **Caveat:** it is full resolution, unlike the half-resolution SSR/SSGI.

### Anti-aliasing and downscaling

- **SMAA 1x** run pre-HUD at full resolution, off/low/medium/high/ultra.
- **Sharp SSAA downscaler** for when the game resolution exceeds the window: bilinear, Catmull-Rom or **Lanczos-3**.
- **On:** the **Anti-aliasing** tab (Anti-aliasing and Supersampling); keys `smaa`, `downscaler` and `sharpness`.
- **Cost:** SMAA shares the 0.56 ms with colour and present; the downscaler only runs when the game resolution
  exceeds the window.
- **Caveat:** hardware MSAA is a separate option, below.

### Screen-space ray tracing

**Hi-Z SSR** for reflections and **multi-bounce SSGI** for diffuse GI, both at half resolution against a shared 5-level
Hi-Z depth pyramid, with an **A-Trous wavelet denoise** and a bilateral apply.

- Ray budgets scale with quality: SSGI 2/4/6 rays at 10/14/18 steps, SSR 24/40/64 steps.
- **On:** the **Lighting** tab (Screen-space reflections, Screen-space GI); keys `ssr_quality`, `ssr_strength`,
  `ssgi_quality`, `ssgi_bounce` and `ssrt_debug`.
- **Cost:** 3.68 ms, 24 % of the custom cost.
- **Caveats:** the contribution is unproven in dim scenes, and the denoise is spatial only (see
  [Known issues](#known-issues)).

### Hardware ray tracing (experimental)

Tier 2 path on `VK_KHR_ray_query` and `VK_KHR_acceleration_structure`: **RTAO** and **RT sun shadows** from a
per-frame **BLAS + TLAS**, a world-space **64 m static spatial-cell BLAS cache** for geometry behind the camera,
alpha-tested cutouts, and temporal accumulation.

- `hwrt = rtao | shadows | both`; the mode needs a restart. The strength, softness and shadow reach are live.
- **Sun shadows in the game's sunlight term:** the ray-traced sun visibility is traced before the game's lighting
  composite and written into the sun visibility the game keeps from its shadow maps, as the smaller of the two. It
  takes away direct sunlight only: ambient light, fog and glowing surfaces keep their look, and where the rays have no
  answer (the sky, past the shadow reach) the game's own shadow stays. `hwrt_sunlight = 0` goes back to darkening the
  finished colour.
- **Casters:** the ray-traced scene also takes the geometry the sun's shadow-map passes draw (`hwrt_casters`, with
  `hwrt_cascades` choosing the cascades), so objects outside the camera's view still cast shadows into it.
- **On:** the **Lighting** tab (Hardware ray tracing); keys `hwrt`, `hwrt_strength`, `hwrt_softness`, `hwrt_debug`,
  `rt_static_cache`, `rt_alpha_test`, `rt_alpha_cut`, `rt_mv`, plus the ini-only `hwrt_shadow_dist` (20..150 m,
  default **60**), `hwrt_casters`, `hwrt_cascades`, `hwrt_sunlight` and `hwrt_temporal` / `hwrt_gi`. `hwrt_debug = 21`
  turns direct sunlight off everywhere, to check the sunlight term.
- **Grass:** alpha-tested grass blades shadow each other in the ray-traced sun term, so grass fields look darker than
  with the shadow map alone, which leaves grass out.
- **Cost:** 1.59 ms, 10 % of the custom cost: the cheapest custom module per frame.
- **Caveats:** experimental, and partly broken in the 1.3 line, so leave it off unless you are testing. The RT
  geometry is a coarse proxy: as of `aa9d71a` the static classification yields **zero** static triangles. Debug
  views draw the sky and HUD on top.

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
**9922560 KiB** of growth: a 4096 shadow map and a 400 % grass range at 3840x2160 plus a texture heap extra of 4096 MiB
all fit, and the game's heap grows with them (11670 MiB at that size). The texture heap extra counts twice, as the
memory pool grows by twice its size. The memory the heap takes is committed on the PC, about 1 GB per GB of heap. The
older, smaller limits stay where a plugin other than a ZGW build the port knows is built in: the heap is then held at
3008 MiB and the budget is 990208 KiB, enough for a 2048 shadow map at 4K, because past about 3000 MiB of heap ZGW
switches the game to a larger heap layout that does not fit beside the port's growth. On 1.4.3 the budget is 916480 KiB
(not measured past that yet). The shadow map is fitted first and
the grass range takes what is left beside it, so a pair that does not fit keeps the sharper shadow and shortens the grass rather than
failing. Either cut is logged at start with the size that was asked for. The grass heap `草` declares no parent heap in
the HeapDef, so the range itself is the only lever there is.

| Group | Keys |

| Group | Keys |
|---|---|
| Cel shading | `cel_shading` |
| Colour, SDR | `color_sdr_exposure` `_contrast` `_saturation` `_vibrance` `_chroma` `_hue` `_temp` `_tint` `_scene_temp` `_scene_tint` `_gain_r/g/b` `_brightness` `_black` `_white` `_pivot` `_gamma` `_scurve` `_shadows` `_highlights` `_mono` |
| Colour, HDR | `color_hdr_exposure` `_contrast` `_saturation` `_hue` `_temp` `_tint` `_gain_r/g/b` `_pivot` `_gamma` `_vibrance` `_chroma` `_mono` |
| Colour, shared | `color_curve` `color_preset` `color_bypass` `color_game_grade` `color_output_depth` `color_dither` `color_lut` `color_lut_interp` `color_lut_strength` `color_clarity` `color_clarity_radius` `color_clarity_thresh` |
| Free camera | `freecam_patch` `freecam_pad` `freecam_key` `freecam_move_speed` `freecam_turn_speed` `freecam_roll` `freecam_orbit` `freecam_invert_y` `freecam_smooth` `freecam_time_scale` `freecam_time_scope` `freecam_hide_hud` `freecam_fov` `freecam_path_duration` `freecam_path_ease` `freecam_path_loop` |
| Photo DoF | `dof_enable` `dof_focus_dist` `dof_focus_mode` `dof_aperture` `dof_max_blur` `dof_bokeh_gain` `dof_near_blur` |
| AO | `gtao_quality` `gtao_strength` `gtao_radius` `gtao_debug` |
| AA / downscale | `smaa` `downscaler` `sharpness` |
| Screen-space RT | `ssr_quality` `ssr_strength` `ssgi_quality` `ssgi_bounce` `ssrt_debug` |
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
3. Enable one feature at a time from the F1 menu's **Screen** tab and the **Lighting**, **Anti-aliasing**, **Color**,
   **Camera** and **Free camera** tabs, checking the log for `0 validation errors` on each step.
   `TOTK_VK_VALIDATION=1` turns Vulkan validation on during testing.
4. Use the profiler (`perf_overlay = pipeline`) to see what each option actually costs on your GPU before leaving it on.

## Credits

Built by an AI coding agent (Gemini in Antigravity) under the maintainer's direction, in the same spirit as the rest of
the project ([AGENTS.md](../AGENTS.md)). The Vulkan/ImGui integration follows LAS Recomp and SavageWindRecomp; the
colour pipeline follows the usual SDR/HDR grading conventions. Nothing here changes the licence terms above.
