# TotK Recomp — SLOPPY ADDITIONS

Play *Tears of the Kingdom* as a native x86-64 program with Vulkan. This fork of
[valentderah's TotK Recomp](https://github.com/valentderah/totk-pc-recomp) adds a free camera, photo mode,
graphics controls, mod merging and gameplay options. [How it works](docs/architecture.md)

[![Latest release](https://img.shields.io/github/v/release/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS?label=latest%20release)][latest-release]
[![Release date](https://img.shields.io/github/release-date/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS?label=released)][latest-release]
[![Downloads](https://img.shields.io/github/downloads/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/total)][latest-release]
[![Discord](https://img.shields.io/badge/Discord-join%20the%20server-5865F2?logo=discord&logoColor=white)](https://discord.gg/SwQAXwrNHd)

**[Download for Windows][latest-release]** · [Linux (experimental)](#linux-experimental) · [Install](#installing) · [Update](#updating)

> [!IMPORTANT]
> **No game files are included.** Use your own legally obtained base game and update dumped from your console.
> **1.2.1** is the most tested. **1.4.3** also works. Setup accepts **1.1.0**, which is untested here.
> **1.5.0** is unsupported ([request #52](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/issues/52)).
> The program built on your machine contains game data. Keep it private. We don't provide dumping instructions.

Windows is the supported platform. Each release also has an experimental, untested Linux AppImage: see
[Linux (experimental)](#linux-experimental) for what does not work there.

<a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

## What's in 1.4.2

**New in 1.4 to 1.4.2** · [Full changelog](CHANGELOG.md) · [Compatibility requests](ROADMAP.md#compatibility-requests)

- **Beat Colgera at 60 fps on game 1.2.1.** The boss now turns at the right rate and starts its second phase; shrine
  floors, Hyrule Castle's floor and the monks' glow draw correctly; saves and audio are safer; volume goes to 200%.
- **Try the experimental Linux AppImage.** Untested on real Linux so far; see [Linux (experimental)](#linux-experimental).
- **Enter exact values.** Click a slider, type a number and press Enter. The Screen tab accepts custom game
  resolutions from 1280×720 to 7680×4320 and render scales from 25% to 400%.
- **Fine-tune colour.** Adjust SDR and HDR Chroma separately while keeping hue and brightness steady.
  Save colour presets and pick them from a list.
- **Shoot smoother camera moves.** Record and save keyframe paths. Photo mode now keeps blur steady on still
  shots and eases autofocus past objects that briefly cross the centre.
- **Spend less time waiting.** In recorded tests the controller prompt step fell from about 150 to 30 seconds.
  With unchanged ZGW mods the game code started in 4.8 seconds, down from 7.9.
- **Fit larger texture packs on game 1.2.1.** More memory is available for textures, distant grass and shadows,
  with or without ZGW.

> [!WARNING]
> Leave **hardware ray tracing off**. The geometry fix in 1.4 addresses missing objects.
> [Shadow flickering](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/issues/37) remains an open report.

| [Display and scaling](docs/settings-gallery.md#screen) | [Colour and presets](docs/settings-gallery.md#color) | [Photo mode](docs/settings-gallery.md#free-camera) |
|---|---|---|
| [![Custom game resolution](docs/images/tabs/screen.png)](docs/settings-gallery.md#screen) | [![SDR Chroma](docs/images/tabs/color.png)](docs/settings-gallery.md#color) | [![Depth of field](docs/images/focus/depth.png)](docs/settings-gallery.md#free-camera) |

**[All 15 tabs in pictures](docs/settings-gallery.md)** · [Features at a glance](#features-at-a-glance) ·
[Controls](#controls-and-hotkeys) · [Mods and ZGW](#zgw-mod-support) · [Limitations](#known-limitations) ·
[Docs](docs/README.md) · [Roadmap](ROADMAP.md) · [Suggest a feature](#suggesting-a-feature) · [Report a problem](#reporting-a-problem) · [Discord](https://discord.gg/SwQAXwrNHd)

## Installing

**Requirements:** Windows 10 or later, an x86-64 CPU with SSE4.2 (AVX2/FMA machines get a faster build), a GPU with
Vulkan 1.3 (`VK_EXT_external_memory_host` recommended: without it the game copies its memory pools and runs slower), and
about 36 GiB free during setup (20 GiB after). For Linux see [Linux (experimental)](#linux-experimental).

1. Download `SLOPPY-ADDITIONS-<version>-windows.zip` from the [latest release][latest-release] and unpack it.
2. Start `TotK-Setup.exe`. If SmartScreen warns about an unsigned app, choose *More info*, then *Run anyway*. If an
   antivirus program reports a trojan, see [Antivirus warnings](#antivirus-warnings).
3. Pick your game files (**1.2.1** or **1.4.3** recommended, **1.1.0** untested), the language and an install folder, and
   press *Start*. The setup builds the game once. With an NVIDIA RTX GPU it also downloads NVIDIA DLSS, unless you untick
   *Download NVIDIA DLSS*; turn DLSS on in the menu (F1). With *Download AMD FSR 4* ticked (the default with an AMD GPU)
   it downloads AMD's FSR SDK libraries; in the menu, pick *AMD FSR 4* as the *3D scene upscaler*.
4. Play `totk.exe` from the install folder. `F1` opens the settings menu; the controls are in
   [docs/controls.md](docs/controls.md).

### Linux (experimental)

> [!WARNING]
> **The Linux download is untested.** It is built from the same code as the Windows release, but nobody on this fork
> has played it yet. Report what breaks in [issue #17](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/issues/17)
> with `logs/totk.log` from the install folder.

**Requirements:** x86-64 Linux 6.7 or later (SteamOS 3.8 qualifies), glibc 2.34 or later, a Vulkan 1.3 driver (Mesa
RADV or NVIDIA) and the same disk space as on Windows.

1. Download `SLOPPY-ADDITIONS-<version>-linux-x86_64.AppImage` from the [latest release][latest-release].
2. Make it executable (`chmod +x`, or *Properties › Allow executing*) and start it from a desktop session. On a Steam
   Deck, use Desktop Mode.
3. Pick the game files and an install folder as on Windows. The setup builds the game there; start `totk` in that folder.

**What does not work on Linux:**

- **In-game updates.** *F1 › General › Updates* says updates are not supported. To update, download the new AppImage
  and run it on your existing install folder. Saves, settings and mods are kept.
- **FSR 4.** AMD ships its FSR 4 library for Windows only, so the upscaler turns itself off. FSR 3 is unaffected.
- **DLSS download.** The setup does not fetch NVIDIA DLSS on Linux. DLSS works only if you place
  `libnvidia-ngx-dlss.so.<version>` beside `totk` yourself.
- **AMD GPU readings** (temperature, clocks) in the performance overlay. NVIDIA readings and frame times work.
- **The loading window** the game shows while it starts is Windows only; on Linux the game window opens when it is ready.
- **Unverified:** the Steam Deck itself, HDR, long play sessions, and the fork's newer features (graphics suite, free
  camera, frame generation) on Linux drivers.

Building from source instead: [docs/building.md](docs/building.md#linux-in-progress).

### Updating

Every release has one download, `SLOPPY-ADDITIONS-<version>-windows.zip`, for installing and updating. Saves,
settings and mods stay in the install folder (the one with `totk.exe`) and are kept either way. Back up
`profile\save` in the install folder first anyway.

**From the game (recommended):** in the settings menu (`F1`), *General*, *Updates*, press *Check for updates*, then
*Download update* and, when it is ready, *Install now*. The game fetches only the files of the new release that differ
from your install's own copy of the setup tools (`build-kit`): usually a few tens of MB, not the whole download. The
game closes, the setup window installs the update and starts the game again. Turn on *Automatic updates* to have every
start check and download in the background; the start after a download installs it. *What's new* under *Updates*
lists the changes of every release since yours, newest first, and the first start after an update points to it.

<img src="docs/images/tabs/general.png" width="560" alt="The General tab's Updates group: Automatic updates focused, with its description">

**With the download:** unpack `SLOPPY-ADDITIONS-<version>-windows.zip` into a new folder, start its
`TotK-Setup.exe` and pick your existing install folder. Unpacking it over the folder of an earlier download works too.

On 1.3.7 or earlier, the in-game update knew only the small `-update-windows.zip` that releases up to 1.3.7 carried,
so it asks for the full setup once: use the download. After that the game updates itself.

The setup window asks GitHub once at start whether a newer release exists and, if so, links to its release page (no
account and no data sent; offline it stays quiet). The setup is described in [docs/installer.md](docs/installer.md).

[latest-release]: https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/releases/latest

### Antivirus warnings

<details>
<summary>Why some antivirus programs flag the game or the setup, and how to check a download</summary>

Some antivirus programs report `totk.exe`, `TotK-Setup.exe` or a file in `bin\` as a trojan or a hacking tool. These
reports are false positives. They happen for these reasons:

- **`totk.exe` is compiled on your PC** during setup, from your own game files. Every player's copy is a new, unsigned
  file that no antivirus has seen before, and machine-learning detections (names ending in `!ml` or `-gen`, or
  *Wacatac*) treat such files as suspicious.
- **The game does things malware also does:** it reads the keyboard, restarts itself to get a fresh memory layout, and
  pauses its own threads to interrupt them.
- **`bin\hactool.exe` decrypts Switch game files**, so some antivirus programs list it as a hacking tool or an unwanted
  program.
- **The setup downloads two libraries** when their boxes are ticked: NVIDIA DLSS from NVIDIA's GitHub and AMD FSR from
  AMD's GitHub. It checks each file against a fixed SHA-256 and uses nothing else from the internet.

To check a download, compare `Get-FileHash <zip>` in PowerShell with the SHA-256 the release page shows next to the
zip. Everything in the zip is built from this repository or copied from pinned official downloads
([tools/make_release.py](tools/make_release.py) lists each one with its SHA-256).

If your antivirus flags a file, [open an issue](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/issues)
with the detection name and the file's path, so it can be reported to the antivirus vendor as a false positive. Keep
your antivirus on.

</details>

## Status

| | |
|---|---|
| **Current release** | [What's in 1.4.2](#whats-in-142) · [Download][latest-release] · [Release history](CHANGELOG.md) |
| **Stable** | The port itself and everything listed under [From upstream](#from-upstream). |
| **Experimental** | The graphics suite: expect visual bugs, and read the [known issues](docs/graphics-suite.md#known-issues) before turning anything on. Leave hardware ray tracing off. |
| **On by default** | The port's fixes, Descend and the higher Ultrahand part limit. Durability numbers, ray tracing and cheats start off. |

## What this fork adds

### Features at a glance

Press **F1** to open settings. “Both” means game updates **1.2.1** and **1.4.3**. Defaults apply to a fresh install.

| Feature | Where | Game update | Default |
|---|---|---|---|
| [Custom resolution and exact render scale](docs/settings-gallery.md#screen) | Screen | both | 1920×1080, game scale |
| [SDR and HDR Chroma](docs/settings-gallery.md#color) | Color | both | 100% |
| [Camera paths and depth of field](docs/settings-gallery.md#free-camera) | Free camera | both | blur off |
| [Descend](#quality-of-life-and-the-ports-fixes): Ascend downward through roofs, floors and ground (built in) | Quality of life | both | on |
| [Update from inside the game](#updating), automatic updates | General › Updates | both | manual |
| [Changed-files-only updates](#updating), *What's new* list, seconds-long relink | General › Updates | both | — |
| [Mod archives (`.tkcl`) merged by the setup](docs/mods.md#tkmm-archives-tkcl) | `mods\` folder | both | on |
| [Keybinds tab](#controls-and-hotkeys): remapping, screenshot key, colour bypass key, Capture button | Keybinds | both | — |
| [Hide / show the HUD](#controls-and-hotkeys), hides with the free camera | Keybinds, Free camera | both | on (F12) |
| Frame rate limit: the usual rates, the monitor's rate or an exact typed rate (30–240 fps) | General | both | 60 |
| [Coordinates feed](#zgw-mod-support) for the companion map | General | both | off |
| [Cursor key](#controls-and-hotkeys) (F9) and *Restart now* | Keybinds, bottom row | both | on |
| [Unlimited amiibo, rare-drop selector](#amiibo) | Amiibo, Cheats | both | off |
| [Durability numbers](#quality-of-life-and-the-ports-fixes) | Quality of life | both | off |
| [Sound mutes](#quality-of-life-and-the-ports-fixes): pickup chime, talk cue, A-button cues, pouch full, dialogue clicks | Sound | both | off |
| [Hide item sparkle](#quality-of-life-and-the-ports-fixes) | Quality of life | both | off |
| [DLSS models M and L](#graphics-suite) | Screen | both | — |
| [Colour grading](#graphics-suite): curves, 10-bit SDR, `.cube` LUTs | Color | both | off |
| [Ambient occlusion, reflections and GI](#graphics-suite) | Lighting | both | off |
| [SMAA, SSAA, MSAA 2x/4x/8x](#graphics-suite) | Anti-aliasing | both | off |
| [Cel shading toggle](#graphics-suite) | Lighting | both | on (the game's look) |
| [Resolution, shadow and grass range options](#graphics-suite), memory-guarded | Screen, Lighting | both | the game's own |
| [Free camera and photo mode](#free-camera-and-photo-mode) | Free camera; Capture button | both | off |
| [Pipeline profiler](#pipeline-profiler) | `F10` (4th mode) | both | off |
| [14 native cheats](#native-cheats) | Cheats | both | off |
| [Ultrahand part limit 128](#quality-of-life-and-the-ports-fixes) | Quality of life | both | on |
| [High-frame-rate fixes](#quality-of-life-and-the-ports-fixes) | `totk.ini` | both | on |
| [ZGW mod support](#zgw-mod-support), converter and Compendium Patcher | Mods | both | — |
| Ray tracing (experimental, partly broken) | Lighting | both | off, leave off |

[Browse every tab with screenshots](docs/settings-gallery.md) · [Look up a setting by name](docs/settings-menu.md)

### Graphics suite

<details>
<summary>Graphics options and costs</summary>

The fork's passes sit at the scene stage, before the HUD is drawn, so the interface keeps its own colour and only the
game's picture changes. All of it is off by default; the [Performance](#performance) section lists what it costs.

- **Colour grading:** Game / Filmic / AgX curves, 10-bit SDR output with dither, `.cube` 3D LUTs and clarity.
- **Ambient occlusion:** full-resolution XeGTAO with a depth-aware denoise.
- **Screen-space reflections and GI:** Hi-Z reflections and multi-bounce GI at half resolution with an A-Trous denoiser.
- **Anti-aliasing and upscaling:** SMAA 1x before the HUD, a Catmull-Rom / Lanczos-3 SSAA downscaler, true Vulkan MSAA 2x/4x/8x, and DLSS models M and L in the DLSS preset selector.
  The upstream DLSS / FSR / DLAA upscalers still run the display path.
- **Cel shading toggle:** live switch on the Lighting tab to swap cel-shaded character/gear shaders for smooth PBR shading.
- **Resolution and shadows:** output resolution, render scale, dynamic resolution, shadow map size and reach, grass
  range, each guarded so a combination that would exhaust the game's memory is clamped instead of crashing.
- **HDR and 10-bit output,** with the menu and HUD kept at their own brightness.
- **Experimental ray tracing** can cause flickering shadows. Leave it off. [Roadmap](ROADMAP.md#ray-tracing)

Every option, its cost and its caveats: [docs/graphics-suite.md](docs/graphics-suite.md).

<p>
<img src="docs/images/tabs/lighting.png" width="420" alt="The Lighting tab: shadow map size, shadow resolution and range, soft and contact shadows, XeGTAO and SSR rows">
<img src="docs/images/tabs/anti-aliasing.png" width="420" alt="The Anti-aliasing tab: FXAA, SMAA, hardware MSAA and the SSAA downscale filter, with MSAA's measured cost">
</p>

</details>

### Free camera and photo mode

Orbit, Dutch roll, live field of view, hide-HUD, slow motion that keeps the game's physics sane, a keyframe path
recorder and bokeh depth of field. The game keeps running while you use it. Controls:
[docs/controls.md](docs/controls.md#free-camera).

<img src="docs/images/tabs/free-camera.png" width="640" alt="The Free camera tab: camera state, the Capture button hotkey, roll, live field of view and the HUD rows">

### Pipeline profiler

44 GPU/CPU timers across 11 groups as the fourth `F10` overlay mode, with per-option and per-pass timings, a pinned
baseline and CSV export, so you can measure the options on your own card.

### The settings menu

<details>
<summary>Menu navigation and row labels</summary>

`F1` opens the menu over the game or the loading screen; the game keeps running behind it. Click a slider value, type a number and press Enter to keep it. The window has three columns:

1. **The tab rail** (left): **15 tabs** in four groups. *Graphics* (Screen, Lighting, Anti-aliasing, Color), *Camera*
   (Camera, Free camera), *System* (Controls, Keybinds, Sound, General, Advanced) and *Extras* (Amiibo, Mods, Cheats,
   Quality of life). `L`/`R` or `Q`/`E` change tab; a click works too.
2. **The rows** (middle): the tab's settings under yellow section headers. The focused row has the gold frame. The
   arrows and the stick move between rows; left and right step the value, and holding them speeds up.
3. **The description** (right): what the focused row does, what it costs and when it takes effect.

Small notes under a row's name and value:

| Note | Meaning |
|---|---|
| `default` | the row still has its default value |
| `after restart` | read once at start; the change applies the next time the game starts |
| `set by environment variable` | a `TOTK_*` variable overrides `totk.ini`, so the row is greyed out |
| `not in this build` | the switch has no site on this game update (for example, native cheats on 1.1.0) |

A row with more than two values is a **selector**: `A`/Enter or a click opens the full list in the right-hand pane, the
D-pad or arrow keys move, `A` picks. `Continue` (or `Esc`/`F1`) closes the menu, and changes are saved to `totk.ini`
when it closes.

More: what each tab is for in [docs/menu.md](docs/menu.md); every row with the ini key it writes, one page per tab,
in [docs/settings-menu.md](docs/settings-menu.md), generated from the source. The menu pictures in this repository show
the port's overlay alone, with no game picture behind it.

</details>

### Native cheats

<details>
<summary>Cheat effects and game compatibility</summary>

Fourteen switches built into the port rather than read from a cheat file. Each one replaces one game instruction while
it is on, takes effect at once, and is undone by switching it off or restarting.

All of them on game 1.2.1 and 1.4.3: infinite health, stamina, durability, arrows, Zonai devices, food, free shopping
and battery, time stop, no fall damage, stealth, and the **damage multiplier** (2/4/10/30x), **glider speed**
(1.5/2/3x) and **item pickup multiplier** (2/4/8x) selectors.

All are off by default. A mod cheat that does the same thing as a live native switch is hidden on the Cheats tab, so one
effect has one row. Details: [docs/cheats-native.md](docs/cheats-native.md); mod cheat files: [docs/cheats.md](docs/cheats.md).

![Native cheats on game 1.2.1](docs/images/tabs/cheats.png)

</details>

### Controls and hotkeys

The **Keybinds** tab (*System*) holds every port hotkey and the Switch button remapping,
warns about conflicts, resets to defaults and lists the fixed shortcuts.

- **Screenshot key:** saves the next frame as a PNG in `screenshots` next to `totk.exe`.
- **Hide / show HUD key (F12):** hides or shows hearts, the minimap, icons and text for a clean screenshot, with or
  without the free camera; a gamepad button or combo can do the same, Home included. The HUD also hides on its own
  while the free camera is on (on by default).
- **Colour grade bypass key:** switches the colour grade off and on while playing, to compare.
- **Capture button:** the Pro Controller's Capture button (Share on an Xbox Series pad, mute on a DualSense) toggles
  the free camera by default.
- **Cursor key (F9):** frees the mouse cursor without opening the menu, so the mouse can go to another window.
- **Restart now:** a button on every tab's bottom row, for settings marked *after restart*.
- **Frame rate limit:** a list on the General tab with the usual rates and the monitor's rate, and an *Exact frame
  rate* box under it that takes any rate from 30 to 240 fps.

Every binding: [docs/controls.md](docs/controls.md).

<img src="docs/images/tabs/keybinds.png" width="640" alt="The Keybinds tab: screenshot button and key, free camera combo, the F12 hide / show HUD key, bypass grade and quick save keys">

### Amiibo

Both are off by default and need no mod cheat or data mod, so they work beside ZGW, on 1.2.1 and 1.4.3.

- **Unlimited amiibo:** scan the same amiibo again the same day.
- **Rare drops:** *Normal* keeps the game's roll, *Guaranteed* gives the rare drop every time, *Fabrics only* gives the
  amiibo's paraglider fabric until you own it.

<img src="docs/images/tabs/amiibo.png" width="640" alt="The Amiibo tab: the amiibo folder, the NFC reader with Tap and Lift, auto-lift time and Unlimited amiibo">

### Quality of life and the port's fixes

- **Descend,** built in and on by default (game 1.2.1 and 1.4.3): while aiming Ascend, press [Left stick click](docs/controls.md#descend-with-remapped-controls) to aim
  down. A green marker shows where Link comes out under the roof, floor or ground he stands on, and A takes him there
  through Ascend's own preview, or down to the Depths where a route leads there. The Quality of life tab switches it.
  Based on [Ultimate Ascend](https://gamebanana.com/mods/734679) (MIT).
- **Quality-of-life tab:** the Ultrahand part limit raised from 21 to 128 (on by default), and **Durability numbers** (off by default and hidden with infinite durability enabled: shows the hovered weapon's, bow's or shield's remaining uses above the D-pad quick-select frame, hidden while sliding).
- **Sound mutes** (Sound tab, five switches, each off by default and applied at the next start): the item pickup
  chime; the cue when you press A to talk; the cue of the other A-button actions (open, examine, take, sit, ...); the
  refusal when a pouch is full, weapons, bows and shields included; and the dialogue clicks (the next line, choosing a
  reply). Only the named cue goes: Link putting an item away and a door's own sound stay.
- **Hide item sparkle** (Quality of life tab, off by default, applied at the next start): the glint on items lying on
  the ground goes; the items stay and can be picked up.
- **The port's high-frame-rate fixes,** on by default and each one switchable: climbing, the two Shrine launchers'
  timing, lightning chances per frame, the audio drain, the physics bounce, the real-time clock and the cloth clock,
  plus stutter-free frame pacing.

<p>
<img src="docs/images/tabs/quality-of-life.png" width="420" alt="The Quality of life tab: Ultrahand part unlimited, Durability numbers, Descend (focused, with its description) and Hide item sparkle">
<img src="docs/images/tabs/sound.png" width="420" alt="The Sound tab: the volume sliders and the five mutes, Mute pickup chime focused with its description">
</p>

### ZGW mod support

Put `ZGW-1.0.8.tkcl` in `mods\` and start the game. Use a merge for your game update.
[Install ZGW, convert a TKMM export or set up the live map](docs/zgw.md#player-guide).

### From upstream

Everything the base port does is unchanged: custom resolutions and FSR 1 / DLSS / DLAA / FSR 3.1 / FSR 4 upscaling,
HDR10, ultrawide and odd screen shapes, anisotropic filtering, keyboard/mouse/gamepad with rumble and gyro, surround
sound, a 12-language setup and menu, shaders prepared at install, RomFS/TKMM/ExeFS mods and HD texture packs
([docs/mods.md](docs/mods.md)), and Atmosphère cheats. The fork does not change the recompiled game's logic, the
emulation, the audio and input behaviour or the mod formats. The
[upstream project](https://github.com/valentderah/totk-pc-recomp) has the detail.

## Performance

<details>
<summary>Measurements and test conditions</summary>

GPU time of one frame of the cave test scene on an RTX 4090 at native 3840×2160, from the in-game profiler:

| Scenario | GPU ms at 4K | What it adds |
|---|---:|---|
| **The port alone**, every fork option off | **5.30** | — |
| **+ SSR/SSGI, XeGTAO, SMAA and colour grading** | **10.51** | +5.21 ms |

MSAA is left out on purpose: 4x costs 8.52 ms, more than the screen-space techniques combined. These are GPU times only;
the profiled frame was 20.7 ms of GPU work inside a 39.5 ms frame.

`python tools/perf_estimate.py --table` prints estimates for 14 cards at any resolution (1440p costs about 0.44× the 4K
figure, 1080p 0.25×). How the numbers were measured and how to replace them with your own:
[docs/frame-times.md](docs/frame-times.md).

</details>

## Known limitations

- **Hardware ray tracing** can produce unstable shadows and light leaks. Leave it off. [Roadmap](ROADMAP.md#ray-tracing)
- **The graphics suite costs frame time.** Turn on what you use, one option at a time.
- **The game's memory is a hard limit.** A high `output_res` with high `shadow_res`/`shadow_scale` and a large
  `grass_range` can exhaust the memory the game boots with. The fork clamps those combinations so they degrade instead
  of crashing, but the limit is real.
- **Native cheats** work on 1.2.1 and 1.4.3. Game 1.1.0 lacks the required patches.
- **ZGW is per game update.** A merge made for one update will not load on another; `tools/zgw` detects and warns.
- **ZGW's mimics work on game 1.4.3 since v1.3.5.6** (the ambush crash, and before that the closed chests, are fixed;
  1.2.1 unchanged).

## Suggesting a feature

Have an idea for a graphics option, native cheat, quality-of-life tweak, camera tool or mod workflow?
[Open a feature request](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/issues/new?template=5-feature.yml)
on the issue tracker — suggestions are welcome. Check the [Roadmap](ROADMAP.md) first to see what is already planned
or in progress, and search [existing feature requests](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/issues?q=is%3Aissue+label%3Aenhancement)
so you can add to or upvote an existing thread.

You can also post ideas in the `#feature-suggestions` forum on the [Discord server](https://discord.gg/SwQAXwrNHd), where every release and
commit is announced too.

## Reporting a problem

Open an [issue](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/issues) with:

- the port version and game update (General tab of the menu);
- your GPU and driver (*Copy system info* on the Advanced tab);
- the log, `logs\totk.log` next to `totk.exe` (after a crash, copy it before starting the game again);
- the steps to reproduce, and which of the fork's options were on.

Most visual bugs come from one of the fork's options, so turn them off one at a time first. A problem that also happens
on the [upstream port](https://github.com/valentderah/totk-pc-recomp) with every fork option off belongs there.
For setup questions, ask in `#recomp-help` on the [Discord server](https://discord.gg/SwQAXwrNHd).
Testers: [docs/tester-guide.md](docs/tester-guide.md). Contributors: [CONTRIBUTING.md](CONTRIBUTING.md).

## What is where

| Path | What it holds |
|---|---|
| [`docs/`](docs/README.md) | every document, indexed by reader in [docs/README.md](docs/README.md) |
| [`runtime/`](runtime) | the port's runtime in C and C++: the Vulkan renderer, the in-game menu, this fork's passes and switches |
| [`recomp/`](recomp) | the static recompiler (Python) and one patch set per game update |
| [`installer/`](installer) | the setup application |
| [`tools/`](tools) | build and packaging scripts, the [ZGW converter](tools/zgw/README.md), the [Compendium Patcher](tools/compendium-patcher/README.md) |
| [`tests/`](tests) | the checks a change has to pass |
| [`totk.ini.example`](totk.ini.example) | every player setting with its default; copy lines into `totk.ini` next to `totk.exe` |
| [`CHANGELOG.md`](CHANGELOG.md) | the fork's releases |
| [`ROADMAP.md`](ROADMAP.md) | what the fork plans to add next, by area and status |
| [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md) | the code taken from other projects, with its licence |
| [`CONTRIBUTING.md`](CONTRIBUTING.md) | how to report bugs and prepare pull requests |
| `config.example.toml` | for building from source: copy to `config.local.toml` and set your game and key paths ([docs/building.md](docs/building.md)) |
| `recomplauncher.json` | the manifest [RecompLauncher](https://recomplauncher.com) reads from a release; named for this fork (`name` and `repo`) ([docs/installer.md](docs/installer.md)) |
| `VERSION` | the fork's version, stamped into the setup |
| `AGENTS.md`, `CLAUDE.md` | instructions for AI coding agents working on the repo |

## Credits

The code is under the [MIT License](LICENSE). TotK Recomp builds on the projects below; what was taken from each, with
its licence, is listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

- [LAS Recomp](https://github.com/peiikai/LASRecomp)
- [MacNativeGames](https://github.com/ly05010419/MacNativeGames)
- [d2r-mobile](https://github.com/jhaizhou-ops/d2r-mobile) and [nxnative](https://github.com/seedds/nxnative)
- [SavageWindRecomp](https://github.com/Revivedx/SavageWindRecomp)
- [Ryujinx](https://github.com/Ryujinx/Ryujinx)
- [deko3d](https://github.com/devkitPro/deko3d)
- [hactool](https://github.com/SciresM/hactool)
