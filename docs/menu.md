# The in-game menu

`F1` opens the port's own settings menu. It is an overlay drawn over the game, not part of TotK, so it works on the
loading screen as well as in play.

The layout is always the same: a tab bar across the top (`L`/`R` or `Q`/`E` change tab), the tab's rows down the
left, and a paragraph explaining the focused row in the right-hand pane. **The right pane is the documentation** —
most rows have three or four sentences there, so focusing a row is usually faster than looking it up.

Rows carry a note under the title when it matters:

| Note | Meaning |
|---|---|
| `after restart` | Read once at start. Changing it does nothing until the game restarts. |
| `default` | The row has not been changed from its default. |
| `set by environment variable` | A `TOTK_*` environment variable is overriding `totk.ini`, so the row is greyed out and cannot be changed here. This also happens under scripted runs, which set many of them. |

`Continue` and `Quit game` sit at the bottom of the tab the menu opens on. The game keeps running behind the menu.

There are eleven tabs and about 190 rows between them. Section headers inside a tab are made with `opt_group()`.

## Screen

Everything about the picture that is not colour and not camera. **50 rows**, one section header (`Picture`).

- **Display:** Fullscreen, Window size, Presentation (mailbox / FIFO / immediate), Graphics card.
- **Performance overlay** and **Profiler view**, with *Pin profiler baseline* and *Export pipeline CSV*. The overlay
  cycles `off → fps → full → pipeline` on `F10`; see [graphics-suite.md](graphics-suite.md#pipeline-profiler-phase-9).
- **Picture:** Game resolution, Window size and HUD width, 3D render scale, Dynamic resolution, Scaling to the window
  (FSR 1 / bilinear), Downscale filter (SSAA), FSR sharpness, Picture shape, Movie shape, Field of view, Keep the 16:9
  width, Texture filtering, Steady detail under load.
- **Shadow maps:** Shadow map size, Shadow resolution, Shadow cascade range, Grass range, Soft shadows (PCSS), Contact
  shadows. These five share one heap budget — see [graphics-suite.md](graphics-suite.md#settings).
- **Screen-space lighting:** Ambient occlusion (XeGTAO) with strength and world radius, Screen-space reflections (SSR)
  with strength, Screen-space GI (SSGI) with bounce intensity.
- **Hardware ray tracing (Experimental):** mode (off / rtao / shadows / both), strength, shadow softness, and
  **RT world static cache**, which keeps baked static geometry behind the camera for rays to hit.
- **Upscaling:** Upscaling mode, FSR sharpness, DLSS model, DLSS character trails, Fixed DLSS exposure, Particles after
  DLAA, Low Latency.
- **Anti-aliasing:** Game anti-aliasing (FXAA), Anti-aliasing (SMAA), Hardware MSAA, MSAA shading mode, Cel shading.
- **Jump:** *Colour grading & HDR…* goes to the **Colour** tab.

## Colour

The scene-stage colour grading and the output stage. **51 rows, no section headers**: the SDR block and the HDR block
repeat the same controls, so several labels ("Contrast", "Gamma", "Saturation") appear twice and only their position in
the list says which output path they act on.

- **Profile:** Bypass grade (A/B), Reset profile to game default, Colour profile, Save user preset, Copy SDR grading
  to HDR.
- **Curve:** Tonemap curve (game / filmic / AgX), Use game's built-in colour grade.
- **SDR grade:** Exposure, Temperature (scene), Tint (scene), Black point, White point, Contrast, Contrast pivot,
  Shadows, Highlights, S-curve, Gamma, Brightness, Saturation, Vibrance, Hue shift, Temperature and Tint (trim), Red,
  Green and Blue gain, Monochrome.
- **HDR grade:** the same list again for HDR output.
- **LUT:** 3D LUT (`.cube`), LUT strength, LUT interpolation, Reload LUT & folder (re-reads `color-luts/`).
- **Clarity:** Clarity, radius, threshold.
- **Output:** SDR output depth (8 / 10-bit), Output dither (off / ordered / triangular).
- **HDR output:** HDR output, Peak brightness, Game brightness, HUD and menu brightness, Highlight hue correction.

## Camera

The camera tools: a free camera, a spline path recorder, slow motion and photo-mode depth of field. **20 rows, no
section headers.** The key bindings and how the free camera patches the game camera are in
[controls.md](controls.md#free-camera); this tab tunes the behaviour.

- **Mode:** Cycle camera mode steps Off → **Free Fly** → **Lock View**. Free Fly takes the game's input so Link stands
  still while the camera flies; Lock View leaves the camera where it was and gives the input back.
- **Pose:** Reset camera pose, Roll / Dutch angle (−180° to +180°, live on `Q`/`E` or D-pad left/right), Reset roll,
  Live FOV override (15° to 120°, live on the mouse wheel or D-pad up/down), Hide game HUD (dropped after tonemapping,
  so the menu stays visible).
- **Motion:** Orbit mode (orbit the anchor instead of flying), Smoothing / inertia (0–95 %), Move speed scale, Turn
  speed scale, Invert pitch.
- **Slow motion:** Slow-motion speed (15 %–200 %) and Slow-motion scope (free camera only, or always). The display rate
  is capped automatically so Havok physics stay stable at low time scales.
- **Spline path:** Add spline keyframe (position, yaw, pitch, roll and FOV, up to 64), Remove last keyframe, Clear
  spline path, Play / Stop spline path (Catmull-Rom, at least two keys), Spline duration, Loop spline path, Ease in /
  out, Save path to file (`freecam-paths/`).
- **Photo-mode Depth of Field:** enable, Focus mode, Focus distance, Aperture (f-stop), Max blur radius, Near-field
  blur, Bokeh highlight gain.

## Game

Behaviour rather than picture. **6 rows:** Frame generation, Frame queue, Console mode (docked / handheld), Keep running
out of focus, Frame rate limit, Play time.

## Sound

**6 rows:** Volume, Music volume, SFX volume, Voice volume, Speakers (stereo / surround), output device.

## Controls

Input, devices and the gameplay conveniences. **20 rows**, one section header (`Analog sticks`). Per-action rebinding
lives on its own page (`runtime/ui/binds_page.cpp`).

- **Pad:** Button layout, Button prompts, Restart now.
- **Motion:** Motion controls, Gyro bias calibration, Calibrate gyro, Gyro drift learning at rest.
- **Vibration:** Vibration strength, Vibration curve, Trigger vibration (Xbox).
- **Mouse:** Mouse camera, Mouse camera sensitivity, Mouse in the game's menus, Left click on the map, Clicks in
  dialogue, Game pointer.
- **Gameplay:** Quick save and load, Walk scale.
- **Sticks:** Left stick dead zone, Right stick dead zone, Stick camera speed.
- **Jump:** *Free camera…* goes to the **Camera** tab.

## Amiibo

Not a settings tab: a page of its own (`runtime/ui/amiibo_page.cpp`) for the amiibo browser and scanning. Files live
in `amiibo/`.

## Menu

**2 rows:** Menu language and Discord Rich Presence.

## Advanced

Testing and troubleshooting. Opens with the warning *"These settings are for testing and troubleshooting."* **35 rows
in six sections** — the best-organised tab in the menu:

- **Scheduling:** Virtual core preemption, Quick core hand-over, One frame ahead of the GPU, GPU frame prep on its own
  thread, 1 ms Windows timer.
- **Shaders and pipelines:** Waiting draw handling, Draws skipped while a pipeline builds, Stage library prebuild,
  Pipeline prebuild, Graphics pipeline library.
- **Textures and memory:** ASTC texture decoding, GPU memory mode, Texture aliasing, Texture memory limit, Compress
  ASTC to BC3.
- **Render fixes:** LOD guard, Constant buffer fix, Zero new GPU memory, Skip repeated binds, Shader memo, Pipeline
  memo, Texture binding memo, Descriptor templates, Skip repeated push constants, Early GPU submission.
- **Vulkan:** Validation layer, Dynamic vertex state, Dynamic alpha to coverage, Pin subgroup size.
- **Diagnostics:** Flight recorder and freeze threshold, GPU pass marks, Open log folder, Copy system info, Reset all
  settings to defaults.

## Mods

The installed mod list, a note when a mod brings code the port cannot run, *Rebuild the game now* and *Open mods
folder*. See [mods.md](mods.md).

## Cheats

The cheats found in enabled mods, with code cheats, hold-the-button cheats, data cheats and headings, and a rebuild
prompt when a code cheat needs the game re-lifted. See [cheats.md](cheats.md).

## How the rows could be grouped better

Not planned — recorded because the numbers are stark. There are **13 section headers in the whole menu**, six of them
in Advanced, while Colour has 51 rows with none and Screen has 50 behind a single one. Three tabs carry about 71 % of
all rows; Menu and Mods carry a handful between them.

Tab names and section headers are translated strings in `runtime/ui_text.c`, which ships twelve languages. Moving a row
costs nothing (its label already exists); naming a new tab or header costs twelve new strings. That shapes what is
worth doing:

1. **Section headers inside Screen and Colour.** No row moves. Splitting Colour into `Profile`, `Tonemap`, `SDR grade`,
   `HDR grade`, `LUT`, `Clarity` and `Output` alone removes the duplicate-label problem.
2. **One new tab, `Quality`,** for shadows, XeGTAO, SSR, SSGI, hardware ray tracing and the anti-aliasing rows, leaving
   Screen as display, resolution and scaling. This is the only structural misfile worth paying for.
3. **Merge Game and Menu** into `General` — ten rows across two tabs today.
4. **Split Camera into `Camera` and `Cinematic`** if the spline and depth-of-field tools are used often: setup tools do
   not belong in the tab you adjust while flying.

A filter box (`Ctrl+F`, matching a row's label and its right-pane text) would beat all four, for the price of one
string.
