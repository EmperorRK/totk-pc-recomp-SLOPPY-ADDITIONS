# TotK Recomp — SLOPPY ADDITIONS

**TotK Recomp** statically recompiles *The Legend of Zelda: Tears of the Kingdom* (Nintendo Switch, 2023) into a native
x86-64 application for Windows and Linux ([docs/architecture.md](docs/architecture.md)). This fork, **SLOPPY ADDITIONS**,
puts a custom graphics suite on top of the stock port — colour grading, a free camera, ambient occlusion, screen-space and
hardware ray tracing, hardware MSAA, a GPU/CPU pipeline profiler — plus native cheats, a Quality-of-life tab and ZGW
support.

**The graphics additions are off by default.** The Quality-of-life switches are the exception: they start on, because
they only change the game in ways players ask for.

**This is a fork, not the upstream project.** It builds on [valentderah's TotK Recomp](https://github.com/valentderah/totk-pc-recomp)
and is not merged into it; the upstream project is unaffected.

> [!IMPORTANT]
> **No game files are included.** You need your own legally obtained copy of *Tears of the Kingdom*, dumped from your own console: the base game and the 1.1.0, 1.2.1 or 1.4.3 update. Instructions for obtaining those files will not be provided.
>
> The game is built from your files on your machine, so the result contains the game. It is for your own use. Do not share it.

## Which build to use

**To play now, take the newest tagged release, [v1.2](/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/releases/tag/v1.2).** It
is the **1.2 line**: base TotK Recomp 0.5.1, on branch **`main`** (the repository's default branch), and runs game
**1.2.1** or **1.4.3**.

There is a second line, **1.3**, on branch **`0.5.2`**: the same features rebuilt on upstream 0.5.2. It has **no tagged
release yet**, so it is for building from the branch or installing with a setup you built yourself.

| Line | Base | Branch | Tagged release |
|---|---|---|---|
| **1.2** | TotK Recomp 0.5.1 | `main` | yes — [v1.2](/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/releases/tag/v1.2) (also v1.1, v1.0) |
| **1.3** | TotK Recomp 0.5.2 | `0.5.2` | not yet |

Both carry the same features and both are playable. This README describes them together and says where they differ.

**The branches on this repository are exactly these three**, so a link to any other is out of date:

| Branch | What it is |
|---|---|
| `main` | the 1.2 line, and the default branch |
| `0.5.2` | the 1.3 line |
| `rt-1.2` | a work branch: `main` plus an in-progress hardware-ray-tracing fix. Not a release; expect it to change or disappear. |

## Status

**Stable:** the port and the base features in *From upstream* below. **Playable but experimental:** this fork's graphics
suite and hardware ray tracing — expect visual bugs and crashes, and read the
[known issues](docs/graphics-suite.md#known-issues) before turning anything on. **On by default:** the Quality-of-life
switches and nothing else.

The game updates **1.1.0**, **1.2.1** and **1.4.3** are supported; 1.2.1 is the most played and the most tested.

**ZGW, per line and game update:**

| | Game 1.2.1 | Game 1.4.3 |
|---|---|---|
| **1.2 line** (`main`) | **works** — 103 hooks, played | **works** — 142 hooks, booted and mounted its 37,191 files in a test install; a long play session is still to do |
| **1.3 line** (`0.5.2`) | **works** — 103 hooks, played | **expected to work** — that branch carries the 1.4.3 checker, verified on a recorded plugin run (142 hooks); an install test is still to do |

ZGW also needs the patch this repo ships for the port's two build files; `tools/zgw` applies it. Details in
[ZGW](#zgw) and [docs/zgw.md](docs/zgw.md#which-builds-work).

## What is where

| Path | What it holds |
|---|---|
| [`docs/`](docs) | every document: the graphics suite, the settings reference, the menu as text, mods, cheats, ZGW, building, the installer |
| [`runtime/`](runtime) | the port's runtime in C and C++: the Vulkan renderer, the in-game menu, this fork's passes and switches |
| [`recomp/`](recomp) | the static recompiler (Python) and one patch set per game update |
| [`tools/`](tools) | build and packaging scripts, the ZGW converter, `menu_map.py` |
| [`installer/`](installer) | the setup application |
| [`tests/`](tests) | the checks a change has to pass |
## What this fork adds

Full detail, every setting and the caveats: **[docs/graphics-suite.md](docs/graphics-suite.md)**.

- **Scene-stage colour grading** — Game / Filmic / AgX curves, 16F scene alias, 10-bit SDR output with dither, `.cube`
  3D LUTs and clarity. Runs before the HUD, so the interface keeps its own colour.
- **Free camera and photo mode** — orbit, Dutch roll, live FOV, hide-HUD, safe slow-mo and pre-tonemap bokeh depth of
  field.
- **Ambient occlusion** — full-resolution XeGTAO with a depth-aware bilateral denoise.
- **Anti-aliasing** — SMAA 1x before the HUD, and a Catmull-Rom / Lanczos-3 SSAA downscaler for supersampling.
- **Screen-space ray tracing** — Hi-Z reflections and multi-bounce GI at half resolution with an A-Trous denoiser.
- **Hardware ray tracing** *(experimental)* — transform-feedback triangle capture, per-frame BLAS/TLAS and
  `VK_KHR_ray_query` sun shadows and RTAO; a world-space static cell cache is in progress.
- **Hardware MSAA** — true Vulkan 2x/4x/8x with a depth-cluster resolve that never averages reversed-Z depth, plus
  per-sample supersample shading.
- **Native cheats** — eight switches built into the build rather than a cheat file: infinite health, stamina, durability,
  arrows, Zonai devices, food, free shopping and battery, each verified in game ([docs/cheats-native.md](docs/cheats-native.md)).
- **Quality of life** — a tab of its own, starting with the Ultrahand part limit raised from 21 to 128.
- **Pipeline profiler** — 44 GPU/CPU scopes across 11 groups, as a fourth `F10` overlay mode with per-option and
  per-pass timings, baseline pinning and CSV export.
- **Custom setup packaging** — `tools/make_custom_setup.py` assembles a self-contained install stamped
  `<base>-custom+<sha>`.

## ZGW

**[ZGW](tools/zgw)** — the large ZGW mod runs on the port through a converter in this repo: it merges TKMM's export, drops
the Switch-only plugins, and patches the port's two build files so ZGW's own code plugin is accepted. Tested on game
**1.2.1** (103 hooks) and **1.4.3** (142 hooks).

- Tools and instructions: **[tools/zgw/README.md](tools/zgw/README.md)**
- Which port builds it works on, and what the port change does: **[docs/zgw.md](docs/zgw.md)**
- **ZGW is made per game update**: a merge exported for 1.2.1 will not load on 1.4.3. The converter reads the merge,
  tells you which update it is for, and warns when it disagrees with the install.
- **Installing is one action.** `tools/zgw/1-Build-ZGW-Mod.ps1 -Source "<TKMM merge>" -Game "<install>"` builds the mod,
  patches or upgrades the build files and clears the rebuild gate only when the code the build reads actually changed;
  `-Check "<install>"` then says whether that install can run ZGW, and what is left to do.
- It works on this fork's own builds on either line. Stock upstream 0.5.2 and newer are not supported.

**It does not take over your other mods.** ZGW installs as an ordinary `mods\ZGW` folder and the port loads it beside
everything else: content-only mods (RomFS/TKMM merges, ExeFS patches, HD texture packs, Atmosphère cheats) are untouched
by it, and each code plugin is judged on its own — one that is refused, crashes or hangs stays off with its reason while
the other plugins are built in ([docs/mods.md](docs/mods.md#code-plugins-exefs-subsdk)). Keep your other TKMM mods ticked
when you merge: the converter only leaves out the Switch-only plugins from ZGW's own export (UltraCam, WiiXLaunch),
because the port cannot run those and has its own resolution, frame-rate and upscaling options instead.

## Performance

Frame rates, three ways: **the original recomp** with every fork option off, **hardware ray tracing** on top of it, and
**the other techniques** (SSR/SSGI, XeGTAO, SMAA, colour grading) with ray tracing off. Measured on an RTX 4090 at native
3840×2160 from the in-game profiler's cost of one frame of the cave test scene, whose parts add up to that frame's measured
20.70 ms of GPU work:

| Scenario | fps at 4K | What it adds |
|---|---:|---|
| **The original recomp**, every fork option off | **189 fps** | — |
| **Ray tracing** | **145 fps** | +1.59 ms, a third of the screen-space set |
| **The other techniques** — SSR/SSGI, XeGTAO, SMAA, colour | **95 fps** | +5.21 ms, twice the base draw |

**Ray tracing is the cheapest option in the fork**; the screen-space techniques together cost three times as much.
**MSAA is deliberately left out**: at 8.52 ms for 4× it is 56 % of the custom GPU cost and would swamp these figures, and
its cost is not linear in samples across cards.

These are the frame rates the GPU allows. A frame also carries CPU, uploads, present and fence waits, and the port does not
overlap them with GPU work, so the rate you see is lower when those are the limit — the measured captures reach **174 fps
with ray tracing alone** and **25.3 fps with the full feature stack**.

`python tools/perf_estimate.py --table` prints these three columns for 14 cards at any resolution (1440p is 0.44× the 4K GPU
cost, 1080p 0.25×). **[docs/performance.md](docs/performance.md)** has the full card table, the resolution figures and how
to replace its estimates with your own profiler numbers.
## Settings

`F1` opens the in-game menu. Every row of it — tab by tab, in order, with the ini key it writes — is written out in
**[docs/settings-menu.md](docs/settings-menu.md)**, generated from the source so there are no screenshots of the game's
interface in this repository. Every key, including the ones the menu does not show, is in
[`totk.ini.example`](totk.ini.example) and [docs/settings.md](docs/settings.md); what each tab holds is in
[docs/menu.md](docs/menu.md).

## Known limitations

- **Ray tracing is experimental.** Sun shadows and RTAO work and are measured, but alpha-tested geometry and several
  passes are approximated; expect artefacts and read [docs/graphics-suite.md](docs/graphics-suite.md#known-issues).
- **The graphics suite costs frame time.** It is off by default for a reason; turn on what you use, one thing at a time.
- **The guest heap is a hard wall.** High `output_res` together with high `shadow_res`/`shadow_scale` and a large
  `grass_range` can exhaust the memory the game boots with. The fork clamps those pairs so they degrade instead of
  crashing, but the wall is real.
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
free during setup (20 GiB after). Linux needs 6.7 or later and glibc 2.34 or later (Ubuntu 22.04, Debian 12, Fedora 35,
SteamOS 3).

1. Download the setup for the line you want from [Releases](/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/releases/latest) and unpack it.
   `TotK-Setup-<version>-windows.zip` on Windows, `TotK-Setup-x86_64.AppImage` on Linux.
2. Start it. If SmartScreen warns about an unsigned app, choose *More info*, then *Run anyway*. On a Steam Deck, run the
   AppImage in Desktop Mode.
3. Pick your game files, the language and an install folder, and press *Start*. The setup builds the game once. With an
   NVIDIA RTX GPU it also downloads NVIDIA DLSS, unless you untick *Download NVIDIA DLSS*; turn DLSS on in the menu (F1).
   With *Download AMD FSR 4* ticked (the default with an AMD GPU) it downloads AMD's FSR SDK libraries; in the menu, pick
   *AMD FSR 4* as the *3D scene upscaler*.
4. Play `totk.exe` (Linux: `totk`) from the install folder.

To update, run a newer setup on the same folder; saves and settings are kept. An update that changes the base rebuilds
`totk.exe` and the shaders, which takes a few minutes. Controls: [docs/controls.md](docs/controls.md).

## Credits

TotK Recomp builds on the projects below. What was taken from each, with its license, is listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

- [LAS Recomp](https://github.com/peiikai/LASRecomp)
- [MacNativeGames](https://github.com/ly05010419/MacNativeGames)
- [d2r-mobile](https://github.com/jhaizhou-ops/d2r-mobile) and [nxnative](https://github.com/seedds/nxnative)
- [SavageWindRecomp](https://github.com/Revivedx/SavageWindRecomp)
- [Ryujinx](https://github.com/Ryujinx/Ryujinx)
- [deko3d](https://github.com/devkitPro/deko3d)
- [hactool](https://github.com/SciresM/hactool)
- [SDL 3](https://libsdl.org), [Dear ImGui](https://github.com/ocornut/imgui), [AMD FSR 1](https://github.com/GPUOpen-Effects/FidelityFX-FSR), [Vulkan Memory Allocator](https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator), [libopus](https://opus-codec.org), [libvpx](https://chromium.googlesource.com/webm/libvpx), [Zstandard](https://github.com/facebook/zstd)
- [Switchbrew](https://switchbrew.org) and the Switch homebrew community

## License

The project's own code is under the [MIT License](LICENSE); third-party code keeps its own license ([THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)). The license grants nothing for Nintendo's game.

TotK Recomp is an independent, non-commercial fan project, not affiliated with or endorsed by Nintendo. *The Legend of Zelda*, *Tears of the Kingdom* and *Nintendo Switch* are trademarks of Nintendo.

## Building from source

[docs/building.md](docs/building.md) lists the toolchain and the steps. Everything the build writes stays under `build\` and `generated\`, which git ignores; run `tools/check_content.py` before a commit. Testers: [docs/tester-guide.md](docs/tester-guide.md).

Most of the code and documentation is written by AI coding agents (Claude Code) under the maintainer's direction; the maintainer plays every build and decides what is merged. [AGENTS.md](AGENTS.md) holds the rules they work under.
