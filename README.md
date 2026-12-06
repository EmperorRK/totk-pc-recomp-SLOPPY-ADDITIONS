# TotK Recomp — SLOPPY ADDITIONS

**TotK Recomp** statically recompiles *The Legend of Zelda: Tears of the Kingdom* (Nintendo Switch, 2023) into a native
x86-64 application for Windows and Linux ([docs/architecture.md](docs/architecture.md)). This fork, **SLOPPY ADDITIONS**,
keeps that emulation and puts a custom graphics suite, a rebuilt menu, native cheats and a set of performance and
quality-of-life changes on top of it.

**Newest release: [v1.3.2](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/releases/tag/v1.3.2)** — the 0.5.2
line, one setup for game **1.2.1 and 1.4.3**, with the 1.4.3 native cheats, the second 1.2.1 cheat tranche, and (new
in 1.3.1) the Link coordinates overlay, a texture LOD bias row and the selector list in the right pane.

**The graphics additions and all cheats are off by default.** The port's fixes and the Quality-of-life switches are the
exception: they start on, because they only change the game in ways players ask for.

**This is a fork, not the upstream project.** It builds on
[valentderah's TotK Recomp](https://github.com/valentderah/totk-pc-recomp) and is not merged into it; the upstream project
is unaffected. The fork's additions are described in [What this fork adds](#what-this-fork-adds) and
[The original port vs this fork](#the-original-port-vs-this-fork).

> [!IMPORTANT]
> **No game files are included.** You need your own legally obtained copy of *Tears of the Kingdom*, dumped from your own console: the base game and the 1.1.0, 1.2.1 or 1.4.3 update. Instructions for obtaining those files will not be provided.
>
> The game is built from your files on your machine, so the result contains the game. It is for your own use. Do not share it.

**Jump to:** [Build](#which-build-to-use) · [Status](#status) · [Port vs fork](#the-original-port-vs-this-fork) ·
[Features](#what-this-fork-adds) · [Menu](#the-settings-menu) · [Files](#what-is-where) · [ZGW](#zgw) ·
[Performance](#performance) · [Settings](#settings) · [Ray tracing](#ray-tracing) · [Limitations](#known-limitations) ·
[Installing](#installing) · [Problems](#reporting-a-problem) · [History](#version-history) · [Credits](#credits)

## Which build to use

**Take the newest tagged release, [v1.3.2](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/releases/tag/v1.3.2).**
It is the **1.3 line**: upstream **0.5.2** plus every fork feature, on the `main` branch, with one setup that detects
the game update and installs **1.2.1 or 1.4.3**.

**Downloads:** [Latest release](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/releases/latest) ·
[ZGW converter][converter-zip] · [Compendium Patcher][patcher-zip]

The **1.3 release line lives on `main`**; releases are tags on it. The ray-tracing work
is not in a release: it is paused on an unpublished work branch (see [Ray tracing](#ray-tracing)).

## Status

**Stable:** the port and the base features in *From upstream* below. **Playable but experimental:** this fork's graphics
suite and hardware ray tracing — expect visual bugs, and read the [known issues](docs/graphics-suite.md#known-issues)
before turning anything on. **On by default:** the port's own fixes and the Quality-of-life rows; the graphics suite,
ray tracing and every cheat are off.

The fork is tested on game updates **1.2.1** and **1.4.3**: 1.2.1 is the most played and most tested, and 1.4.3
has had the full build-path and native-cheat run since the merge. **1.1.0** is not tested; it probably works because
the fork follows the upstream port, but it is not a tested configuration.

ZGW works on both supported game updates: **1.2.1** (103 hooks, played) and **1.4.3**
(142 hooks, 37,191 files mounted, booted on the v1.3 install).

ZGW also needs the patch this repo ships for the port's two build files; `tools/zgw` applies it. Details in
[ZGW](#zgw) and [docs/zgw.md](docs/zgw.md#which-builds-work).

## The original port vs this fork

The upstream project is the emulation: the static recompiler, the Vulkan renderer, the audio, input and kernel layers,
the mods, the base settings and the installer. **This fork does not replace any of that.** It adds switches and tools on
top, and the features that change a frame are opt-in.

| Area | Upstream TotK Recomp | This fork |
|---|---|---|
| **Emulation** | the recompilation, Vulkan backend, audio, input, kernel | unchanged — the fork runs the same recompiled game |
| **Renderer** | the base scene pipeline | hooks at the scene stage: colour grading, AO, SSR/SSGI, ray tracing, MSAA/SMAA/SSAA, resolution and shadow controls, HDR/10-bit |
| **Menu** | the base settings | rebuilt into 14 tabs with a description pane, a selector for multi-value rows, and the fork's rows |
| **Cheats** | mod cheat files (Atmosphère format) | **plus 14 native switches** built into the build (1.2.1; the first eight also on 1.4.3) |
| **Camera** | the game's camera | **plus** a free camera and photo mode |
| **Profiling** | none | **plus** a GPU/CPU pipeline profiler with a `F10` overlay and CSV |
| **Performance/QOL** | the base settings | **plus** the Quality-of-life tab, the high-frame-rate fixes and the fork's performance settings |
| **Setup** | the base installer | the custom setup: one archive for both game updates, stamped `<base>-custom+<sha>` |
| **Mods** | RomFS/ExeFS mods and HD textures | the same, **plus** the ZGW converter and the port patch it needs |
| **Ray tracing** | none | experimental, off by default, **partially broken in 1.3** (see [Ray tracing](#ray-tracing)) |
| **Game updates** | 1.1.0, 1.2.1, 1.4.3 | 1.2.1 and 1.4.3 tested; 1.1.0 probably works but is untested |

**What the fork changes in the upstream's behaviour**, rather than only adding to it:

- **The menu is the fork's.** The stock rows are still there, but the 14 tabs, the two-pane descriptions, the draggable
  splitter, the selector list on rows with more than two values and the generated documentation are this fork's.
- **The default patches.** The port's own patch sets (the high-frame-rate fixes, the climb/lightning/shutter/audio
  fixes, the Ultrahand part raise) start on; the graphics suite, ray tracing and the cheats start off. Nothing that
  changes the picture or gives an advantage is on without the player asking.
- **The native cheats hide their duplicates.** A mod cheat that does the same thing as a live native switch is hidden on
  the Cheats tab, so one effect has one row; the mod file is still loaded and remains in charge of the cheats the port
  does not own.
- **The setup is the fork's.** It builds the game from the player's files once, stamps the version, and upgrades an
  existing install in place while keeping settings, saves and mods.
- **The 1.4.3 native cheats.** The first eight switches now carry 1.4.3 sites; on 1.4.3 the second tranche is greyed out
  because its sites are the 1.2.1 ones.

**What the fork does not change:** the recompiled game's logic, the emulation, the audio/input behaviour, the mod
formats, and the upstream's settings — except where the player turns on one of the fork's options or one of the port's
own patches. The fork ships no game data.

## What this fork adds

Full detail, every setting and the caveats: **[docs/graphics-suite.md](docs/graphics-suite.md)**,
**[docs/settings.md](docs/settings.md)**, **[docs/menu.md](docs/menu.md)**.

### A scene-stage graphics suite

The renderer hooks sit at the scene stage, before the HUD is composited, so the interface keeps its own colour and the
game's picture is the only thing the controls change.

- **Colour grading** — Game / Filmic / AgX curves, a 16F scene alias, 10-bit SDR output with dither, `.cube` 3D LUTs
  and clarity.
- **Ambient occlusion** — full-resolution XeGTAO with a depth-aware bilateral denoise.
- **Screen-space ray tracing** — Hi-Z reflections and multi-bounce GI at half resolution with an A-Trous denoiser.
- **Ray tracing (experimental)** — transform-feedback triangle capture, per-frame BLAS/TLAS and `VK_KHR_ray_query` sun
  shadows and RTAO; a world-space static cell cache is in progress. **In 1.3 it is partially broken; leave it off.**
- **Anti-aliasing** — SMAA 1x before the HUD, a Catmull-Rom / Lanczos-3 SSAA downscaler, and true Vulkan MSAA 2x/4x/8x
  with a depth-cluster resolve that never averages reversed-Z depth and per-sample supersample shading. The upstream's
  DLSS/FSR/DLAA upscalers remain the base of the display path.
- **Resolution and scaling** — output resolution, render scale, dynamic resolution, shadow map resolution and scale,
  grass range, each guarded so a pair that would exhaust the game's heap is clamped instead of crashing.
- **HDR and 10-bit** — HDR10 and the 10-bit SDR output, with the menu and the HUD kept at their own colour.

All of it is off by default; the Screen/Lighting tabs show the costs and the [performance](#performance) table measures
them.

### Free camera and photo mode

Orbit, Dutch roll, live field of view, hide-HUD, safe slow motion that keeps the game's physics sane, a Catmull-Rom
path recorder, and pre-tonemap bokeh depth of field. It is a camera, not a debug fly: the game keeps running, and the
controls are listed in [docs/controls.md](docs/controls.md).

### The pipeline profiler

44 GPU/CPU scopes across 11 groups, as a fourth `F10` overlay mode, with per-option and per-pass timings, baseline
pinning and CSV export. The same data feeds the [performance](#performance) numbers, so a player can measure their own
card instead of trusting the table.

### The settings menu

`F1` opens the fork's menu, over the game or the loading screen; the game keeps running behind it.

![The settings menu on its Lighting tab: the tab rail on the left, the tab's rows in the middle, and the focused row's description on the right](docs/images/menu-lighting.png)

*The menu alone, shot before the game drew its first frame (Lighting tab, 1920×1080 window).*

The window has three columns:

1. **The tab rail** (left) — **14 tabs** in four groups: *Graphics* (Screen, Lighting, Anti-aliasing, Color),
   *Camera* (Camera, Free camera), *System* (Controls, Sound, General, Advanced) and *Extras* (Amiibo, Mods, Cheats,
   Quality of life). `L`/`R` or `Q`/`E` change tab; a click works too.
2. **The rows** (middle) — the tab's settings under yellow section headers. The focused row has the gold frame. The
   arrows and the stick move between rows; left and right step the value, and holding them speeds up.
3. **The description** (right) — what the focused row does, what it costs and when it takes effect. Most rows have
   three or four sentences here, so focusing a row is usually faster than looking it up.

Each row carries small notes under its name and value:

| Note | Meaning |
|---|---|
| `default` | the row still has its default value |
| `after restart` | read once at start; the change applies the next time the game starts |
| `set by environment variable` | a `TOTK_*` variable overrides `totk.ini`, so the row is greyed out |
| `not in this build` | the switch has no site on this game update (the second cheat tranche on 1.4.3) |

A row with more than two values is a **selector**: `A`/Enter or a click opens the full list in the right-hand pane, the D-pad or arrow keys move, `A` picks. Two-value rows keep the plain on/off flip.
`Continue` (or `Esc`/`F1`) closes the menu; changes are saved to `totk.ini` when it closes.

Every row, tab by tab and in order, with the ini key it writes, is in
**[docs/settings-menu.md](docs/settings-menu.md)**, generated from the source; what each tab is for is in
[docs/menu.md](docs/menu.md).

### Native cheats

Fourteen switches built into the build rather than read from a mod's cheat file. Each replaces the game's instruction at
a fixed main offset for as long as it is on, so it costs one byte load at the site, takes effect at once, and is undone
by switching it off or restarting.

- **The first eight** — infinite health, stamina, durability, arrows, Zonai devices, food, free shopping and battery —
  are live on **1.2.1 and 1.4.3**.
- **The second tranche (1.2.1)** — time stop, no fall damage and stealth as plain rows; the **damage multiplier**
  (2/4/10/30x), **glider speed** (1.5/2/3x) and **item pickup multiplier** (2/4/8x) as one selector each. On 1.4.3 those
  six rows are greyed out: their sites are the 1.2.1 ones.

All of it is off by default, each row has a plain-language description, and the mod cheats that duplicate a live native
switch are hidden ([docs/cheats-native.md](docs/cheats-native.md)).

<details>
<summary>The Cheats tab on game 1.4.3</summary>

![The Cheats tab on 1.4.3: the first eight native switches, then the second tranche greyed out as not in this build](docs/images/menu-cheats.png)

The first eight switches are live; *Time stop* and *No fall damage*, the start of the second tranche, are greyed out
with `not in this build` because their sites are the 1.2.1 ones.

</details>

### Quality of life and performance

- **The Quality-of-life tab** — starting with the Ultrahand part limit raised from 21 to 128, with more rows following
  the same pattern.
- **The port's own fixes** — the high-frame-rate fixes (climb, climb walls, the two Shrine launchers' shutter timing,
  the lightning chances per frame, the audio drain, the physics bounce, the real-time clock, the cloth clock), the
  stutter-free frame pacing and the frame-rate controls. These are the rows the fork's log calls `fps60`, `realtime`,
  `climb`, `lightning`, `shutter`, `audiodrain` and so on; they are on by default and each can be turned off.
- **The in-game performance suite** — the frame-time overlay on `F10` (`fps`, full, pipeline profiler), the CSV export,
  the profiler's baselines, and the [performance](docs/performance.md) card table.

### The setup and the fork's maintenance

`tools/make_custom_setup.py` assembles a self-contained install from a stock release, the fork's runtime and one game
version's generated code; `tools/make_release.py` builds the upstream release layout. The v1.3.2 setup is one archive
for both game updates, stamped `1.3.2-custom+<commit>`, and the installer detects the update from the player's files.

## What is where

| Path | What it holds |
|---|---|
| [`docs/`](docs) | every document: the graphics suite, the settings reference, the menu as text, mods, cheats, ZGW, building, the installer |
| [`runtime/`](runtime) | the port's runtime in C and C++: the Vulkan renderer, the in-game menu, this fork's passes and switches |
| [`recomp/`](recomp) | the static recompiler (Python) and one patch set per game update |
| [`tools/`](tools) | build and packaging scripts, the ZGW converter, the Compendium Patcher, `menu_map.py` |
| [`installer/`](installer) | the setup application |
| [`tests/`](tests) | the checks a change has to pass |

## ZGW

**[ZGW](tools/zgw)** — the large ZGW mod runs on the port through a converter in this repo: it merges TKMM's export,
drops the Switch-only plugins, and patches the port's two build files so ZGW's own code plugin is accepted. Tested on
game **1.2.1** (103 hooks) and **1.4.3** (142 hooks).

- Tools and instructions: **[tools/zgw/README.md](tools/zgw/README.md)**
- Which port builds it works on, and what the port change does: **[docs/zgw.md](docs/zgw.md)**
- **ZGW is made per game update**: a merge exported for 1.2.1 will not load on 1.4.3. The converter reads the merge,
  tells you which update it is for, and warns when it disagrees with the install.
- **Installing is one action.** Double-click `ZGW-GUI.cmd` in the [converter zip][converter-zip], pick the TKMM merge
  and the install, and press *Install ZGW* ([what the window looks like](tools/zgw/README.md#the-easy-way-the-window)).
  From the command line, `tools/zgw/1-Build-ZGW-Mod.ps1 -Source "<TKMM merge>" -Game "<install>"` does the same: it builds the
  mod, patches or upgrades the build files and clears the rebuild gate only when the code the build reads actually
  changed; `-Check "<install>"` then says whether that install can run ZGW, and what is left to do.
- It works on this fork's own builds on either line. Stock upstream 0.5.2 and newer are not supported.

The **ZGW companion app** (showcase, compendium and Complete Map) has been updated with extra map
features: its Live tab can follow the player from the port's **Link coordinates** overlay (General tab) as well as
the curved minimap ring, prefers the overlay in Auto mode, and switches the map between Sky, Surface and Depths as
the player changes layer. The app is a separate download and is not included in this repository;
[`tools/compendium-patcher`](tools/compendium-patcher/README.md) rebuilds its portable exe from an older one.

**It does not take over your other mods.** ZGW installs as an ordinary `mods\ZGW` folder and the port loads it beside
everything else: content-only mods (RomFS/TKMM merges, ExeFS patches, HD texture packs, Atmosphère cheats) are untouched
by it, and each code plugin is judged on its own — one that is refused, crashes or hangs stays off with its reason while
the other plugins are built in ([docs/mods.md](docs/mods.md#code-plugins-exefs-subsdk)). Keep your other TKMM mods ticked
when you merge: the converter only leaves out the Switch-only plugins from ZGW's own export (UltraCam, WiiXLaunch),
because the port cannot run those and has its own resolution, frame-rate and upscaling options instead.

### ZGW tools

Both helpers are also published as zips on the
[latest release](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/releases/latest):

| Tool | Source | Download |
|---|---|---|
| ZGW converter | [`tools/zgw`](tools/zgw/README.md) | [ZGW-Converter.zip][converter-zip] |
| Compendium Patcher | [`tools/compendium-patcher`](tools/compendium-patcher/README.md) | [ZGW-Compendium-Patcher.zip][patcher-zip] |

[converter-zip]: https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/releases/latest/download/ZGW-Converter.zip
[patcher-zip]: https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/releases/latest/download/ZGW-Compendium-Patcher.zip

## Performance

Three scenarios, from the in-game profiler's own cost of one frame of the cave test scene on an RTX 4090 at native
3840×2160 — the parts of that frame add up to its measured 20.70 ms of GPU work:

| Scenario | GPU ms at 4K | What it adds |
|---|---:|---|
| **The original recomp**, every fork option off | **5.30** | — |
| **Ray tracing** | **6.89** | +1.59 ms, a third of the screen-space set |
| **The other techniques** — SSR/SSGI, XeGTAO, SMAA, colour grading | **10.51** | +5.21 ms |

Ray tracing is the cheapest option in the fork; the screen-space techniques together cost more than three times as much.
**MSAA is deliberately left out**: at 8.52 ms for 4× it is 56 % of the custom GPU cost and would swamp these figures, and
its cost is not linear in samples across cards.

These are GPU times. A frame adds CPU, uploads, present and fence waits on top and the port does not overlap them, so a
frame is longer than its GPU work — the profiled frame was 20.7 ms of GPU inside a 39.5 ms frame. The table is how much each
scenario adds to the GPU side and how a card or a resolution scales it.

`python tools/perf_estimate.py --table` prints the same three scenarios for 14 cards at any resolution (1440p is 0.44× the
4K GPU cost, 1080p 0.25×). **[docs/performance.md](docs/performance.md)** has the card table, the resolution figures, and
how to replace its estimates with your own profiler numbers.

## Settings

`F1` opens the in-game menu ([how to read it](#the-settings-menu)). Every row of it — tab by tab, in order, with the
ini key it writes — is written out in **[docs/settings-menu.md](docs/settings-menu.md)**, generated from the source. The
two menu pictures in this repository show the port's overlay alone, with no game picture behind it. Every key,
including the ones the menu does not show, is in
[`totk.ini.example`](totk.ini.example) and [docs/settings.md](docs/settings.md); what each tab holds is in
[docs/menu.md](docs/menu.md).

## Ray tracing

**Ray tracing is in a partially broken state in this fork's 1.3 line.** The 0.5.2 merge rebased the tracer, the 10C work
(motion vectors and SVGF) stopped mid-way, and the 1.3 tree has not been re-baselined against the tracer. With `hwrt` on
you may see wrong or missing shadows, light leaking, artefacts, or a device loss in some scenes; the RT debug overlays
are also mid-change. It is **off by default** and should stay off unless you are testing. The RT work is paused; the next
step is a P0 re-baseline, not a feature. Details and the measured limits: [docs/graphics-suite.md](docs/graphics-suite.md).

## Known limitations

- **Ray tracing is experimental, and in 1.3 partially broken** — see [Ray tracing](#ray-tracing). Leave it off.
- **The graphics suite costs frame time.** It is off by default for a reason; turn on what you use, one thing at a time.
- **The guest heap is a hard wall.** High `output_res` together with high `shadow_res`/`shadow_scale` and a large
  `grass_range` can exhaust the memory the game boots with. The fork clamps those pairs so they degrade instead of
  crashing, but the wall is real.
- **The second cheat tranche is 1.2.1-only.** On 1.4.3 its six rows are greyed out; the first eight work on both.
- **ZGW is per game update.** The mod's files and its code patch are made for one update; a merge for another one will not
  load. `tools/zgw` detects and warns about this.
- **Saves** live in the install folder's `profile\save`. Back it up before changing an install's build.

## From upstream

Everything the base port does is unchanged: custom resolutions and FSR 1 / DLSS / DLAA / FSR 3.1 / FSR 4 upscaling,
HDR10, ultrawide and odd screen shapes, anisotropic filtering, keyboard/mouse/gamepad with rumble and gyro, surround
sound, a 12-language setup and menu, shaders prepared at install, RomFS/TKMM/ExeFS mods and HD texture packs, and
Atmosphère cheats ([docs/mods.md](docs/mods.md), [docs/cheats.md](docs/cheats.md)). The
[upstream project](https://github.com/valentderah/totk-pc-recomp) has the detail.

## Installing

Requirements: Windows 10 or later, an x86-64 CPU with SSE4.2 (AVX2/FMA machines get a faster build), a GPU with Vulkan 1.3
(`VK_EXT_external_memory_host` recommended: without it the game copies its memory pools and runs slower), about 36 GiB
free during setup (20 GiB after). The release assets are Windows; the port also builds on Linux from source
([docs/building.md](docs/building.md)).

1. Download **[SLOPPY-ADDITIONS-1.3.2-windows.zip](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/releases/download/v1.3.2/SLOPPY-ADDITIONS-1.3.2-windows.zip)**
   from the [v1.3.2 release](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/releases/tag/v1.3.2) and unpack it.
2. Start `TotK-Setup.exe`. If SmartScreen warns about an unsigned app, choose *More info*, then *Run anyway*.
3. Pick your game files (**1.2.1 or 1.4.3** — the same setup detects which), the language and an install folder, and
   press *Start*. The setup builds the game once. With an NVIDIA RTX GPU it also downloads NVIDIA DLSS, unless you untick
   *Download NVIDIA DLSS*; turn DLSS on in the menu (F1). With *Download AMD FSR 4* ticked (the default with an AMD GPU)
   it downloads AMD's FSR SDK libraries; in the menu, pick *AMD FSR 4* as the *3D scene upscaler*.
4. Play `totk.exe` from the install folder.

To update, run a newer setup on the same folder; saves and settings are kept. An update that changes the base rebuilds
`totk.exe` and the shaders, which takes a few minutes. Controls: [docs/controls.md](docs/controls.md).

## Reporting a problem

Open an [issue](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/issues) with the port version and game
update (General tab of the menu), your GPU and driver (*Copy system info* on the Advanced tab), the log
(`logs\totk.log` next to `totk.exe`; after a crash, copy it before starting the game again) and the steps to
reproduce. Say which of the fork's options were on: most visual bugs come from one of them, so turn them off one at a
time first. Problems that also happen on the [upstream port](https://github.com/valentderah/totk-pc-recomp) with every
fork option off belong there. Details: [CONTRIBUTING.md](CONTRIBUTING.md).

## Version history

- **1.3.2** (2026-12-05) — the upstream **0.5.2** merged onto the 1.3 line (its six group performance switches and the
  reworked exec/draw path), with the quick wins of 1.3.1; the RT known issue is unchanged.
- **1.3.1** (2026-12-05) — quick wins on the 1.3 base: the **Link coordinates** overlay (General tab, off by
  default), a **texture LOD bias** selector (Advanced → Render fixes, nine steps from -1 to +1, clamped to the GPU's
  limit, 0 by default), a toast when a non-16:9 output falls back to 16:9 with bars for want of its HUD layout, and
  the selector list now opens in the right-hand pane. The RT known issue is unchanged.
- **1.3** (2026-12-04) — the **0.5.2 merge**: upstream 0.5.2 (release-candidate base) plus every fork feature on one
  branch, one setup for 1.2.1/1.4.3. The **1.4.3 native cheats** (the first eight), the **second 1.2.1 cheat tranche**
  (time stop, no fall damage, stealth, and the damage/glider/pickup selectors) and the **selector list** on every
  multi-value settings row. The RT work is in the partially broken state described above.
- **1.2** (2026-12-04) — the first native cheats (the eight), the Cheats tab's translated rows, and the RT 10B
  alpha-cutout work; upstream 0.5.1.
- **1.1** (2026-12-03) — adaptive VSync, `refresh_cap`, the guarded texture heap, the present-mode enumeration fix;
  upstream 0.5.1.
- **1.0** (2026-12-03) — the first release of the fork: the graphics suite, the free camera, the profiler, the rebuilt
  menu; upstream 0.5.1.

The upstream bases are [TotK Recomp 0.5.1](https://github.com/valentderah/totk-pc-recomp) (v1.0–v1.2) and its 0.5.2
release-candidate line (v1.3, v1.3.2).

## Credits

The code is under the [MIT License](LICENSE). TotK Recomp builds on the projects below. What was taken from each, with
its license, is listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

- [LAS Recomp](https://github.com/peiikai/LASRecomp)
- [MacNativeGames](https://github.com/ly05010419/MacNativeGames)
- [d2r-mobile](https://github.com/jhaizhou-ops/d2r-mobile) and [nxnative](https://github.com/seedds/nxnative)
- [SavageWindRecomp](https://github.com/Revivedx/SavageWindRecomp)
- [Ryujinx](https://github.com/Ryujinx/Ryujinx)
- [deko3d](https://github.com/devkitPro/deko3d)
- [hactool](https://github.com/SciresM/hactool)
