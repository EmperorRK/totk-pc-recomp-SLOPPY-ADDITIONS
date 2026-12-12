# The in-game menu

`F1` opens the port's own settings menu. It is an overlay drawn over the game, not part of TotK, so it works on the
loading screen as well as in play.

The layout is always the same: the tab rail down the left (`L`/`R` or `Q`/`E` change tab), the tab's rows in the
middle, and a paragraph explaining the focused row in the right-hand pane. **The right pane is the documentation** —
most rows have three or four sentences there, so focusing a row is usually faster than looking it up.

On a **selector** with more than two choices, press `A` or `Enter` or click the row to open the list. Move with the
D-pad or arrow keys, then press `A` or `Enter` to choose. Press `Esc` to close the list and stay in the menu. You can
also step through the choices with left and right on the row itself.

To set a **slider** precisely, focus the row and start typing, or click the value. Press `Enter` to apply the number
or `Esc` to keep the old value. The Screen tab also accepts a custom window size, game resolution and 3D render scale.

Rows carry a note under the title when it matters:

| Note | Meaning |
|---|---|
| `after restart` | Read once at start. Changing it does nothing until the game restarts. |
| `default` | The row has not been changed from its default. |
| `set by environment variable` | A `TOTK_*` environment variable is overriding `totk.ini`, so the row is greyed out and cannot be changed here. This also happens under scripted runs, which set many of them. |

`Continue`, `Restart now` and `Quit game` sit at the bottom of every tab. `Restart now` closes the game and starts it
again with the same command line, for the rows marked `after restart`; like `Quit game` it asks first, and progress
since the last save is lost. The game keeps running behind the menu.

## The tabs

Sixteen tabs, in this order, grouped Graphics, Camera, System and Extras. They are a rail down the left edge, stacked
one per line, so every tab is visible at any window width — with that many of them across the top the bar either
scrolled or pushed the last few out of sight. The window is therefore three columns: the rail, the rows of the current
tab, and the description of the focused row, left to right. The port and game version is not on the title line; it is a
row in General.

| # | Tab | Rows | Holds |
|---|---|---|---|
| 1 | **Screen** | ~28 | window, resolution, scaling, upscaling and the profiler rows |
| 2 | **Lighting** | 17 | shadows, ambient occlusion, SSR, SSGI, hardware ray tracing, cel shading |
| 3 | **Anti-aliasing** | 6 | FXAA, SMAA, MSAA, the supersampling filter, and what MSAA costs |
| 4 | **Color** | ~45 | the colour grading, LUT and HDR output (see below) |
| 5 | **Camera** | 3 | the game's own camera: field of view and the 16:9 width |
| 6 | **Free camera** | ~19 | the free camera and the film tools: lens, flight, slow motion, spline path, depth of field |
| 7 | **Controls** | ~21 | pad, motion, rumble, mouse, gameplay, analog sticks |
| 8 | **Keybinds** | page | port hotkeys (screenshots, free camera, color bypass, quick save, cursor, walk), fixed shortcuts, Switch button remapping |
| 9 | **Sound** | 6 | volumes, speakers, output device |
| 10 | **General** | 11 | frame rate limit, frame generation, queue, console mode, play time, both languages, Discord |
| 11 | **Advanced** | 35 | scheduling, shaders, textures, render fixes, Vulkan, diagnostics |
| 12 | **Amiibo** | page | the amiibo browser and scanning |
| 13 | **Mods** | list | the installed mod list and the rebuild |
| 14 | **Texture packs** | list | the HD texture packs in the mods folder, the 4K pack's download page and its import |
| 15 | **Cheats** | list | the port's own switches, then the cheats from enabled mods |
| 16 | **Quality of life** | 1 | gameplay patches: the Ultrahand part limit (see below) |

## Screen

What the picture is and how it is scaled. **Display:** Fullscreen, Window size, Presentation (mailbox / FIFO /
immediate), Graphics card. **Performance:** the overlay (cycles `off → fps → full → pipeline` on `F10`) and the
profiler view, with *Pin profiler baseline* and *Export pipeline CSV* when the overlay is on `pipeline`.

**Picture:** Game resolution, HUD width, 3D render scale, Dynamic resolution, Scaling to the window (FSR 1 / bilinear),
FSR sharpness, Picture shape, Movie shape, Texture filtering, Grass range, Steady detail under load. **Upscaling:**
the scene upscaler, DLSS model, character trails, fixed exposure, particles after DLAA, Low Latency.

## Lighting

Everything that decides how light, shadow and reflection are worked out. Sections: **Shadows** (shadow map size,
shadow resolution, shadow cascade range, soft shadows, contact shadows), **Ambient occlusion** (XeGTAO with strength and
world radius), **Screen-space reflections**, **Screen-space GI**, **Hardware ray tracing** (mode, strength, shadow
softness, RT world static cache) and **Style** (cel shading).

A fixed shadow map and the grass range share one heap budget — see
[graphics-suite.md](graphics-suite.md#settings) for the ceiling and what happens when a pair does not fit.

## Anti-aliasing

A short tab on purpose, and it opens with what MSAA costs, because that is the one setting here that can halve a frame
rate: at 3840x2160 it was measured at **8.5 ms of a 20.7 ms frame**, 56 % of everything the custom stack adds, and 8x
with supersampled shading took the same scene from 52.3 to 33.6 fps. Sections: **Anti-aliasing** (game FXAA, SMAA,
hardware MSAA and its shading mode) and **Supersampling** (the downscale filter).

## Color

The scene-stage colour grading and the output stage, in eight sections. The grade rows follow the output: with HDR
off the tab shows the SDR grade, with HDR on (`hdr = 1`) the HDR grade, so a label such as "Contrast" or "Gamma"
appears once and acts on the output in use. The SDR and HDR values are separate ini keys (`color_sdr_*`,
`color_hdr_*`), kept while the other output is shown.

**Status:** Scene grade (whether the grade pass runs) and Active profile / output, Bypass grade (A/B), Reset profile to
game default. **Presets:** Color profile, a User preset row when `color-presets/` holds any, Save user preset, Copy SDR
grading to HDR. **Tonemap:** in SDR, Tonemap curve (game / filmic / AgX) and Use game's built-in colour grade; in both,
Exposure, Temperature and Tint. **Tone:** in SDR, Black point, White point, Contrast, Contrast pivot, Shadows,
Highlights, S-curve, Gamma, Brightness; in HDR, Contrast, Contrast pivot and Gamma. **Color:** Saturation, Vibrance,
Chroma, Hue shift, Temperature and Tint trim, Red / Green / Blue gain, Monochrome. **3D LUT (.cube):** the `.cube` file,
strength, interpolation, LUT info, reload (re-reads `color-luts/`); SDR only. **Clarity:** clarity, radius, threshold;
SDR only. **Output & HDR:** SDR output depth (8 / 10-bit), dither, HDR output, peak brightness, game brightness, HUD and
menu brightness, highlight hue correction.

## Camera

The game's own camera, and nothing else: **Field of view** and **Keep the 16:9 width**. The last row says where the free
camera went and opens that tab.

## Free camera

The camera that leaves Link behind. Its switches only mean something once it is on, which is why they have their own
tab. The bindings and how the camera patch works are in [controls.md](controls.md#free-camera).

**Status and mode.** A live telemetry row (state, position, yaw/pitch/roll, FOV, speed) and *Cycle camera mode*, which
steps **Off → Free Fly → Lock View**. Free Fly takes the game's input so Link stands still while the camera flies; Lock
View leaves the camera where it was and gives the input back. Then *Reset camera pose*, which also clears the roll and
FOV overrides.

**Lens and framing.** Roll / Dutch angle (−180° to +180°, D-pad left/right or `1`/`3` by default), reset roll, Live FOV
override (15° to 120°, live on the mouse wheel or D-pad up/down), and Hide game HUD — dropped after tonemapping, so the
menu stays visible.

**Flight and feel.** Orbit mode (orbit the anchor instead of flying), smoothing / inertia (0–95 %), move speed scale,
turn speed scale, invert pitch.

**Time scale.** Slow-motion speed (15 %–200 %) and its scope (free camera only, or always). The display rate is capped
automatically so Havok physics stay stable at low time scales.

**Keyframe spline paths.** Add keyframe (position, yaw, pitch, roll and FOV, up to 64), remove last, clear, play / stop
(Catmull-Rom, at least two keys), duration, loop, ease in / out, save to `freecam-paths/`, and load a saved `.path`.

**Photo-mode depth of field.** Enable, focus mode, focus distance, aperture (f-stop), max blur radius, near-field blur,
bokeh highlight gain.

## Controls

Input, devices and gameplay conveniences, plus jumps to **Keybinds** and **Free camera**.

**Pad:** Button layout, Button prompts, Restart now. **Motion:** motion controls, gyro bias calibration, calibrate gyro,
gyro drift learning at rest. **Vibration:** strength, curve, trigger vibration (Xbox). **Mouse:** mouse camera,
sensitivity, mouse in the game's menus, left click on the map, clicks in dialogue, game pointer. **Gameplay:** quick
save and load, walk scale, gameplay tweaks. **Sticks:** left and right dead zone, stick camera speed.

## Keybinds

All remappable bindings and port hotkeys in one place (`runtime/ui/binds_page.cpp`, `tab_keybinds` in `runtime/ui/menu.cpp`):

- **Port hotkeys:** Screenshot button & key, Free camera button & key, Bypass grade (A/B) button & key, Quick save &
  quick load keys, Cursor release key, Walk key, plus *Reset hotkeys to defaults*. Cross-hotkey and Switch-binding
  conflicts are flagged under the row.
- **Fixed shortcuts:** Read-only reference for Settings menu (`F1`/`Esc`, `Minus+Plus`), Performance overlay (`F10`,
  `L3+R3`), Fullscreen (`F11`), and Flight recorder (`F8`).
- **Switch bindings:** Per-action remapping for all Switch buttons, stick directions and shake (two key cells and one
  controller cell per row), plus *Reset all buttons*.

## Sound

**6 rows:** Volume, Music, SFX, Voice, Speakers (stereo / surround), output device.

## General

How the game runs and which language it runs in. **Running:** Frame rate limit, Frame generation, Frame queue, Console
mode (docked / handheld), Keep running out of focus, Play time, Link coordinates (live player position overlay, made
for live view support in the updated ZGW companion app map editions) and Coordinates feed (the same position written
to a file for the companion app, with nothing drawn). **Language:** Game language, Menu language.
**Presence:** Discord Rich Presence. **Build:** the port version and the game update — what a bug report asks for first,
and where it moved when the title line became the tab strip.

## Advanced

Testing and troubleshooting. Opens with the warning *"These settings are for testing and troubleshooting."* **35 rows
in six sections**, the best-organised tab in the menu:

- **Scheduling:** Virtual core preemption, Quick core hand-over, One frame ahead of the GPU, GPU frame prep on its own
  thread, 1 ms Windows timer.
- **Shaders and pipelines:** Waiting draw handling, Draws skipped while a pipeline builds, Stage library prebuild,
  Pipeline prebuild, Graphics pipeline library.
- **Textures and memory:** ASTC texture decoding, GPU memory mode, Texture aliasing, Texture memory limit, Compress
  ASTC to BC3.
- **Render fixes:** LOD bias, Anisotropic filtering guard, Constant buffer fix, Zero new GPU memory, Skip repeated binds, Shader memo, Pipeline
  memo, Texture binding memo, Descriptor templates, Skip repeated push constants, Early GPU submission.
- **Vulkan:** Validation layer, Dynamic vertex state, Dynamic alpha to coverage, Pin subgroup size.
- **Diagnostics:** Flight recorder and freeze threshold, GPU pass marks, Open log folder, Copy system info, Reset all
  settings to defaults.

## Amiibo, Mods, Texture packs, Cheats

**Amiibo** is a page rather than a settings tab (`runtime/ui/amiibo_page.cpp`); its files live in `amiibo/`. **Mods** is
the installed list with *Rebuild the game now* and *Open mods folder* ([mods.md](mods.md)). **Texture packs** shows
whether the HDPacks 4K texture pack is installed, opens its Nexus Mods download page, imports the downloaded archive
into the mods folder, lists every texture pack with its switch and memory cost, and repeats the texture compression
choice ([mods.md](mods.md#hd-texture-packs)). **Cheats** opens with the
port's own switches — one code patch set each, greyed out when this game version's build has no sites for it
([cheats-native.md](cheats-native.md)) — then lists the cheats in enabled mods with a rebuild prompt when a code cheat
needs the game re-lifted ([cheats.md](cheats.md)).

## What is left to improve

The split above was made because three tabs carried most of the rows and two carried almost none. What remains:

- **Section headers in Screen, Lighting, Anti-aliasing, Color, Free camera and General are English only.** They use
  `opt_group_text` with a literal, the way the Camera tab always has. Every translated string in the menu now lives in
  `runtime/ui_text.c` across twelve language tables (`pt` and `zh-Hant` are keyboard-string overrides of those), and a
  new one costs twelve entries.

## Quality of life

Tweaks that change how the game plays rather than how it looks. Each is a code patch set from the version's patch table,
so a switch costs one byte load at its site and takes effect at once - no restart, no memory write of ours, and the game's
own instruction runs again the moment the switch goes off.

| row | what it does |
|---|---|
| Ultrahand part limit | raises Ultrahand's cap from 21 parts to 128. The cap is enforced by five separate gates in the game (attach gate, bond-list cap, safety valve, bind-point reject, overflow walk), all patched together; measured sites are in `recomp/patches-v121.txt`. Off is vanilla. A build past roughly 40 parts is untested |
| Durability numbers | while the weapon (right), bow (right while aiming) or shield (left) quick-select is open, draws the hovered item's remaining uses above the selection frame, hidden while the strip slides and shown again once the cursor locks on the next item. The equipped item's count comes live from the durability read hook, and any other hovered item's from GameData by its offset from the equipped slot. Game versions 1.2.1 and 1.4.3; nothing is drawn while infinite durability is on. Off (the default) is the stock strip |

Shield surfing and Descend will live here too, as they are built.
