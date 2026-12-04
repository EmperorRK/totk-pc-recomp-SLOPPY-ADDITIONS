# TotK Recomp — SLOPPY ADDITIONS

**TotK Recomp** statically recompiles *The Legend of Zelda: Tears of the Kingdom* (Nintendo Switch, 2023) into a native
x86-64 application for Windows and Linux ([docs/architecture.md](docs/architecture.md)). This fork, **SLOPPY ADDITIONS**,
puts a custom graphics suite on top of the stock port: colour grading, a free camera, ambient occlusion, screen-space and
hardware ray tracing, hardware MSAA and a GPU/CPU pipeline profiler. Every addition is off by default.

Base: TotK Recomp 0.5.1, game **1.2.1**, branch `custom/graphics-suite`. Not merged upstream.

**Version 1.0** — the fork's own numbering, built on upstream 0.5.1. The ready-to-install Windows build is
[v1.0 on the releases page](../../releases/tag/v1.0): `SLOPPY-ADDITIONS-v1.0-windows-x86_64.zip`.

> [!IMPORTANT]
> **No game files are included.** You need your own legally obtained copy of *Tears of the Kingdom*, dumped from your own console: the base game and the 1.1.0, 1.2.1 or 1.4.3 update. Instructions for obtaining those files will not be provided.
>
> The game is built from your files on your machine, so the result contains the game. It is for your own use. Do not share it.

## Status

The port is playable. This fork's graphics suite is **experimental** and rides on top of it: expect visual bugs and
crashes, and read the [known issues](docs/graphics-suite.md#known-issues) before turning anything on.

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
- **Pipeline profiler** — 44 GPU/CPU scopes across 11 groups, as a fourth `F10` overlay mode with per-option and
  per-pass timings, baseline pinning and CSV export.
- **Custom setup packaging** — `tools/make_custom_setup.py` assembles a self-contained install stamped
  `0.5.1-custom+<sha>`.

## ZGW

**[ZGW](tools/zgw)** — the large ZGW mod runs on the port through a converter in this repo: it merges TKMM's export,
drops the Switch-only plugins, and patches the port's two build files so ZGW's own code plugin is accepted.
Tested on game **1.2.1** (103 hooks) and **1.4.3** (142 hooks): on the 0.5.1 line (up to SLOPPY ADDITIONS 1.2) with the
patch, and on **SLOPPY ADDITIONS 1.3** the 1.2.1 side works out of the box, which 1.3 confirmed. Stock upstream 0.5.2 and
newer are not supported. Details: [docs/zgw.md](docs/zgw.md#which-builds-work).

- Tools and instructions: **[tools/zgw/README.md](tools/zgw/README.md)**
- What the port change does: **[docs/zgw.md](docs/zgw.md)**

## Performance

RTX 4090, native 3840×2160, cave test scene: 4× MSAA 52.3 fps, 8× MSAA + supersample 33.6 fps, 4× MSAA with the full
stack 25.3 fps, hardware RT alone 174 fps. The profiler puts 56 % of the custom cost in MSAA and 10 % in ray tracing —
the breakdown and method are in [docs/graphics-suite.md](docs/graphics-suite.md#measured-performance).

## Settings

The in-game menu (**F1**) is written out in **[docs/settings-menu.md](docs/settings-menu.md)**: every tab, every row in
order, and the ini key each row writes — generated from the source that builds it, so there are no screenshots of the
game's interface in this repository. Every key, including the ones the menu does not show, is in
[docs/settings.md](docs/settings.md) and `totk.ini.example`.

`F1` opens the in-game menu; this fork's options live on the **Screen** and **Camera** tabs. Every key is listed in
[`totk.ini.example`](totk.ini.example) and documented in [docs/settings.md](docs/settings.md); what each tab holds,
row by row, is in [docs/menu.md](docs/menu.md).

## From upstream

Everything the base port does is unchanged: custom resolutions and FSR 1 / DLSS / DLAA / FSR 3.1 / FSR 4 upscaling,
HDR10, ultrawide and odd screen shapes, anisotropic filtering, keyboard/mouse/gamepad with rumble and gyro, surround
sound, a 12-language setup and menu, shaders prepared at install, RomFS/TKMM/ExeFS mods and HD texture packs, and
Atmosphère cheats ([docs/mods.md](docs/mods.md), [docs/cheats.md](docs/cheats.md)). The
[upstream project](https://github.com/valentderah/totk-pc-recomp) has the detail.

## Installing

### Windows

Requirements: Windows 10 or later, an x86-64 CPU with SSE4.2 (AVX2/FMA machines get a faster build), a GPU with Vulkan 1.3 (`VK_EXT_external_memory_host` recommended: without it the game copies its memory pools and runs slower), about 36 GiB free during setup (20 GiB after).

1. Download `TotK-Setup-<version>-windows.zip` from [Releases](../../releases/latest) and unpack it.
2. Start `TotK-Setup.exe`. If SmartScreen warns about an unsigned app, choose *More info*, then *Run anyway*.
3. Pick your game files, the language and an install folder, and press *Start*. The setup builds the game once. With
   an NVIDIA RTX GPU it also downloads NVIDIA DLSS, unless you untick *Download NVIDIA DLSS*; turn DLSS on in the
   menu (F1). With *Download AMD FSR 4* ticked (the default with an AMD GPU) it downloads AMD's FSR SDK libraries;
   in the menu, pick *AMD FSR 4* as the *3D scene upscaler*.
4. Play `totk.exe` from the install folder.

### Linux

Requirements: as on Windows, plus Linux 6.7 or later and glibc 2.34 or later (Ubuntu 22.04, Debian 12, Fedora 35, SteamOS 3).

1. Download `TotK-Setup-x86_64.AppImage` from [Releases](../../releases/latest), or build it ([docs/installer.md](docs/installer.md), "Linux release").
2. Make it executable (`chmod +x TotK-Setup-x86_64.AppImage`) and start it. On a Steam Deck, do this in Desktop Mode.
3. Pick your game files, the language and an install folder, and press *Start*.
4. Play `totk` from the install folder.

To update, run a newer setup on the same folder; saves and settings are kept. Settings are in the in-game menu and in `totk.ini` ([totk.ini.example](totk.ini.example) lists every key). Controls: [docs/controls.md](docs/controls.md).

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
