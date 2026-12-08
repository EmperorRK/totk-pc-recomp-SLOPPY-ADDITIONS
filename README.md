# TotK Recomp — SLOPPY ADDITIONS

**TotK Recomp** statically recompiles *The Legend of Zelda: Tears of the Kingdom* (Nintendo Switch, 2023) into a native
x86-64 program for Windows and Linux, with a Vulkan renderer ([how it works](docs/architecture.md)). **SLOPPY ADDITIONS**
is a fork of it that keeps that port as it is and adds a graphics suite, a rebuilt settings menu, native cheats, a free
camera, a profiler and quality-of-life fixes on top.

![The fork's settings menu on its Lighting tab: the tab rail on the left, the tab's rows in the middle, and the focused row's description on the right](docs/images/menu-lighting.png)

> [!IMPORTANT]
> **No game files are included.** You need your own legally obtained copy of *Tears of the Kingdom*, dumped from your own console: the base game and the 1.1.0, 1.2.1 or 1.4.3 update. Instructions for obtaining those files will not be provided.
>
> The game is built from your files on your machine, so the result contains the game. It is for your own use. Do not share it.

**[Download v1.3.5.5](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/releases/tag/v1.3.5.5)** ·
[Install](#installing) · [Update](#updating) · [Features](#what-this-fork-adds) · [Limitations](#known-limitations) ·
[All documentation](docs/README.md) · [Changelog](CHANGELOG.md) · [Roadmap](ROADMAP.md) ·
[Suggest a feature](#suggesting-a-feature) · [Report a problem](#reporting-a-problem)

This is a fork, not the upstream project. It builds on
[valentderah's TotK Recomp](https://github.com/valentderah/totk-pc-recomp) and is not merged into it.

## Installing

**Requirements:** Windows 10 or later, an x86-64 CPU with SSE4.2 (AVX2/FMA machines get a faster build), a GPU with
Vulkan 1.3 (`VK_EXT_external_memory_host` recommended: without it the game copies its memory pools and runs slower), and
about 36 GiB free during setup (20 GiB after). The release is for Windows; the port also builds on Linux from source
([docs/building.md](docs/building.md)).

1. Download **[SLOPPY-ADDITIONS-1.3.5.5-windows.zip](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/releases/download/v1.3.5.5/SLOPPY-ADDITIONS-1.3.5.5-windows.zip)**
   from the [v1.3.5.5 release](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/releases/tag/v1.3.5.5) and unpack it.
2. Start `TotK-Setup.exe`. If SmartScreen warns about an unsigned app, choose *More info*, then *Run anyway*. If an
   antivirus program reports a trojan, see [Antivirus warnings](#antivirus-warnings).
3. Pick your game files (**1.2.1 or 1.4.3**: the same setup detects which), the language and an install folder, and
   press *Start*. The setup builds the game once. With an NVIDIA RTX GPU it also downloads NVIDIA DLSS, unless you untick
   *Download NVIDIA DLSS*; turn DLSS on in the menu (F1). With *Download AMD FSR 4* ticked (the default with an AMD GPU)
   it downloads AMD's FSR SDK libraries; in the menu, pick *AMD FSR 4* as the *3D scene upscaler*.
4. Play `totk.exe` from the install folder. `F1` opens the settings menu; the controls are in
   [docs/controls.md](docs/controls.md).

### Updating

Two folders matter here: the **setup folder** is where you unpacked the download (it holds `TotK-Setup.exe`, `python`,
`llvm` and `bin`); the **install folder** is the one you picked in the setup (it holds `totk.exe`). Saves, settings and
mods stay in the install folder and are kept by both ways of updating. Back up `profile\save` in the install folder
first anyway.

**Quick update (small download, recommended):**

1. Download **SLOPPY-ADDITIONS-<version>-update-windows.zip** from the [latest release][latest-release].
2. Unpack it into your **setup folder**, replacing the files there. Not into the install folder.
3. Start `TotK-Setup.exe` from the setup folder, check that the install folder is the one you play from, and press
   *Start*. A release that only changes the port's code finishes in seconds.

The setup first checks that the setup folder holds the tools this release was built with. If it doesn't (your setup is
too old, or you deleted the setup folder), it says so before touching your install. Use the full update then.

**From the game (quick update, done for you):** in the settings menu (`F1`), *General*, *Updates*, press *Check for
updates*, then *Download update* and, when it is ready, *Install now*. The game closes, the setup window installs the
update from your install's own copy of the setup tools (`build-kit`) and starts the game again. Turn on *Automatic
updates* to have every start check and download in the background; the start after a download installs it. A release
that needs the full download says so and opens its page.

**Full update (always works):** download **SLOPPY-ADDITIONS-<version>-windows.zip**, unpack it into a new folder,
start its `TotK-Setup.exe` and pick your existing install folder.

The setup window asks GitHub once at start whether a newer release exists and, if so, links to its release page (no
account and no data sent; offline it stays quiet). The setup is described in [docs/installer.md](docs/installer.md).

[latest-release]: https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/releases/latest

### Antivirus warnings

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

## Status

| | |
|---|---|
| **Current release** | [v1.3.5.5](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/releases/tag/v1.3.5.5): ZGW's code runs on game 1.2.1 again (v1.3.5.3 and v1.3.5.4 refused it; the cache-sync change for the 1.4.3 mimics is taken out, so the mimics stay closed on 1.4.3), and the ZGW Converter is up to date; plus everything in v1.3.5.4: update from inside the game (an Updates group on the settings menu's General tab: check, download and install a new release, plus an *Automatic updates* toggle, off by default). Plus everything in v1.3.5.2: fixes the GPU device-lost crash when opening the inventory with DLSS and SDR 10-bit / colour grading (caches 16F scene alias and SMAA targets by resolution and defers image/view frees past in-flight recordings), and everything in v1.3.5.1 and v1.3.5: faster incremental updates (a runtime-only release relinks `totk.exe` in seconds; small `-update-windows.zip` download; newer-release check), upstream 0.5.2, native .tkcl mod merging in the setup, a Keybinds tab with screenshot and colour-bypass hotkeys, the coordinates feed for the companion map, a 30–240 fps frame rate slider, a cursor release key (F9), Restart now in the settings menu, unlimited amiibo scans and a rare-drop selector (Normal, Guaranteed, Fabrics only), hovered durability numbers (1.2.1), DLSS models M and L, the colour grade, Hide HUD, scene effects, MSAA and cel-shading toggle, and a larger heap budget on 1.2.1; one setup for game 1.2.1 and 1.4.3. Releases are tags on `main`. |
| **Game updates** | **1.2.1** is the most played and tested; **1.4.3** has had the full build and native-cheat run; **1.1.0** is untested but probably works, because the fork follows the upstream port. |
| **Stable** | The port itself and everything listed under [From upstream](#from-upstream). |
| **Experimental** | The graphics suite: expect visual bugs, and read the [known issues](docs/graphics-suite.md#known-issues) before turning anything on. Hardware ray tracing is partly broken in the 1.3 line; a working implementation is in the [plans](ROADMAP.md#ray-tracing). |
| **On by default** | The port's own fixes and the Ultrahand part limit. Durability numbers, the graphics suite, ray tracing and every cheat start **off**: nothing that changes the picture or gives an advantage is on unless you turn it on. |

## What this fork adds

### Graphics suite

The fork's passes sit at the scene stage, before the HUD is drawn, so the interface keeps its own colour and only the
game's picture changes. All of it is off by default; the [Performance](#performance) section lists what it costs.

- **Colour grading:** Game / Filmic / AgX curves, 10-bit SDR output with dither, `.cube` 3D LUTs and clarity.
- **Ambient occlusion:** full-resolution XeGTAO with a depth-aware denoise.
- **Screen-space reflections and GI:** Hi-Z reflections and multi-bounce GI at half resolution with an A-Trous denoiser.
- **Anti-aliasing and upscaling:** SMAA 1x before the HUD, a Catmull-Rom / Lanczos-3 SSAA downscaler, true Vulkan MSAA 2x/4x/8x, and DLSS models M and L in the DLSS preset selector.
  The upstream DLSS / FSR / DLAA upscalers still run the display path.
- **Cel shading toggle:** live switch on the Screen tab to swap cel-shaded character/gear shaders for smooth PBR shading.
- **Resolution and shadows:** output resolution, render scale, dynamic resolution, shadow map size and reach, grass
  range, each guarded so a combination that would exhaust the game's memory is clamped instead of crashing.
- **HDR and 10-bit output,** with the menu and HUD kept at their own brightness.
- **Ray tracing (planned):** experimental `VK_KHR_ray_query` sun shadows and RTAO exist in the build, but ray tracing is partly broken in 1.3 and implementing it properly is in the plans ([Roadmap](ROADMAP.md#ray-tracing)). **Leave it off for now.**

Every option, its cost and its caveats: [docs/graphics-suite.md](docs/graphics-suite.md).

### Free camera and photo mode

Orbit, Dutch roll, live field of view, hide-HUD, slow motion that keeps the game's physics sane, a keyframe path
recorder and bokeh depth of field. The game keeps running while you use it. Controls:
[docs/controls.md](docs/controls.md#free-camera).

### Pipeline profiler

44 GPU/CPU timers across 11 groups as the fourth `F10` overlay mode, with per-option and per-pass timings, a pinned
baseline and CSV export, so you can measure the options on your own card.

### The settings menu

`F1` opens the menu over the game or the loading screen; the game keeps running behind it. The picture at the top of
this page shows it on the Lighting tab. The window has three columns:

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
| `not in this build` | the switch has no site on this game update (the second cheat tranche on 1.4.3) |

A row with more than two values is a **selector**: `A`/Enter or a click opens the full list in the right-hand pane, the
D-pad or arrow keys move, `A` picks. `Continue` (or `Esc`/`F1`) closes the menu, and changes are saved to `totk.ini`
when it closes.

More: what each tab is for in [docs/menu.md](docs/menu.md); every row with the ini key it writes, one page per tab,
in [docs/settings-menu.md](docs/settings-menu.md), generated from the source. The menu pictures in this repository show
the port's overlay alone, with no game picture behind it.

### Native cheats

Fourteen switches built into the port rather than read from a cheat file. Each one replaces one game instruction while
it is on, takes effect at once, and is undone by switching it off or restarting.

- **On 1.2.1 and 1.4.3:** infinite health, stamina, durability, arrows, Zonai devices, food, free shopping and battery.
- **On 1.2.1 only:** time stop, no fall damage, stealth, and the **damage multiplier** (2/4/10/30x), **glider speed**
  (1.5/2/3x) and **item pickup multiplier** (2/4/8x) selectors. On 1.4.3 these rows are greyed out.

All are off by default. A mod cheat that does the same thing as a live native switch is hidden on the Cheats tab, so one
effect has one row. Details: [docs/cheats-native.md](docs/cheats-native.md); mod cheat files: [docs/cheats.md](docs/cheats.md).

<details>
<summary>The Cheats tab on game 1.4.3</summary>

![The Cheats tab on 1.4.3: the first eight native switches, then the second tranche greyed out as not in this build](docs/images/menu-cheats.png)

The first eight switches are live; *Time stop* and *No fall damage*, the start of the second tranche, are greyed out
with `not in this build` because their sites are the 1.2.1 ones.

</details>

### Quality of life and the port's fixes

- **Quality-of-life tab:** the Ultrahand part limit raised from 21 to 128 (on by default), and **Durability numbers** (1.2.1, off by default: shows the hovered weapon's, bow's or shield's remaining uses above the D-pad quick-select frame, hidden while sliding).
- **The port's high-frame-rate fixes,** on by default and each one switchable: climbing, the two Shrine launchers'
  timing, lightning chances per frame, the audio drain, the physics bounce, the real-time clock and the cloth clock,
  plus stutter-free frame pacing.

### ZGW mod support

> [!WARNING]
> **ZGW's mimics are still not working on game 1.4.3**: the mimic chests stay closed. Until that is fixed, play ZGW on
> the game's **1.2.1** update. **v1.3.5.3 and v1.3.5.4 refuse ZGW's code on game 1.2.1** (the Mods tab shows ZGW as
> *On, not used*): update to v1.3.5.5, or run the [ZGW Converter](tools/zgw/README.md) on the install.

The large **ZGW** mod runs on the port. Its `.tkcl` archive can go straight into `mods\`, where the setup merges it
itself: the port reads TKMM's archive format, leaves out the Switch-only plugins (UltraCam, WiiXLaunch) and builds
ZGW's code plugin in. The converter in this repo still installs a TKMM export as its own `mods\ZGW` folder, and that
path is tested on game **1.2.1** (103 hooks, played) and **1.4.3** (142 hooks, booted).

- **Install (archive):** put `ZGW-1.0.8.tkcl` in `mods\` and start the game. The setup merges it (about a minute for
  2.7 GB) and starts the game again; see [docs/mods.md#tkmm-archives-tkcl](docs/mods.md#tkmm-archives-tkcl).
- **Install (no manual copying):** merge your mods in TKMM as usual, unzip the [converter zip][converter-zip],
  double-click `ZGW-GUI.cmd`, pick your TKMM merge folder and your TotK Recomp folder, and press *Install ZGW*. Simple
  4-step guide with pictures: [tools/zgw/README.md](tools/zgw/README.md).
- **A merge is made for one game update:** a 1.2.1 merge will not load on 1.4.3. The converter tells you which update a
  merge is for and warns when it doesn't match the install.
- **Your other mods stay:** ZGW installs as its own `mods\ZGW` folder, and each code plugin is judged on its own
  ([docs/mods.md](docs/mods.md#code-plugins-exefs-subsdk)).
- **The ZGW companion app** (showcase, compendium and Complete Map): the menu's **Link coordinates** toggle (General
  tab, off by default) was made for live view support in the updated companion app map editions, letting the map
  follow the player from the overlay. The [Compendium Patcher][patcher-zip] turns **your own**
  `Zelda-Gone-Wild-1.0.8-portable-x64.exe` into that map edition in two clicks (base map + live view + ZGW chests),
  and can optionally build the full map (sharper Zelda Dungeon map pictures plus shrines, koroks, 253 quests, 135
  outfits, Hyrule Compendium and save tracking) locally from a Zelda Dungeon zip you download yourself and your own
  TotK Recomp folder. It ships only code and edits — never ZGW's app, Zelda Dungeon's files, or game data
  ([what is shipped and what is not](tools/compendium-patcher/README.md#what-this-patcher-contains-and-what-it-does-not)).
- Which port builds it works on, and what the build-file patch changes: [docs/zgw.md](docs/zgw.md).

[converter-zip]: https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/releases/latest/download/ZGW-Converter.zip
[patcher-zip]: https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/releases/latest/download/ZGW-Compendium-Patcher.zip

### From upstream

Everything the base port does is unchanged: custom resolutions and FSR 1 / DLSS / DLAA / FSR 3.1 / FSR 4 upscaling,
HDR10, ultrawide and odd screen shapes, anisotropic filtering, keyboard/mouse/gamepad with rumble and gyro, surround
sound, a 12-language setup and menu, shaders prepared at install, RomFS/TKMM/ExeFS mods and HD texture packs
([docs/mods.md](docs/mods.md)), and Atmosphère cheats. The fork does not change the recompiled game's logic, the
emulation, the audio and input behaviour or the mod formats. The
[upstream project](https://github.com/valentderah/totk-pc-recomp) has the detail.

## Performance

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

## Known limitations

- **Ray tracing is not ready yet (planned).** Implementing working hardware ray tracing is in the
  [plans](ROADMAP.md#ray-tracing), but in the 1.3 line the 0.5.2 merge left the experimental tracer partly broken and
  the motion-vector work stopped half-way, so with `hwrt` on you may see wrong or missing shadows, light leaking,
  artefacts or a lost device in some scenes. It is off by default; leave it off unless you are testing.
- **The graphics suite costs frame time.** Turn on what you use, one option at a time.
- **The game's memory is a hard limit.** A high `output_res` with high `shadow_res`/`shadow_scale` and a large
  `grass_range` can exhaust the memory the game boots with. The fork clamps those combinations so they degrade instead
  of crashing, but the limit is real.
- **The second cheat tranche is 1.2.1-only.** On 1.4.3 its six rows are greyed out; the first eight work on both.
- **ZGW is per game update.** A merge made for one update will not load on another; `tools/zgw` detects and warns.
- **ZGW's mimics do not work on game 1.4.3.** The mimic chests stay closed. Play ZGW on game **1.2.1** until they
  do.

## Suggesting a feature

Have an idea for a graphics option, native cheat, quality-of-life tweak, camera tool or mod workflow?
[Open a feature request](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/issues/new?template=5-feature.yml)
on the issue tracker — suggestions are welcome. Check the [Roadmap](ROADMAP.md) first to see what is already planned
or in progress, and search [existing feature requests](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/issues?q=is%3Aissue+label%3Aenhancement)
so you can add to or upvote an existing thread.

## Reporting a problem

Open an [issue](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/issues) with:

- the port version and game update (General tab of the menu);
- your GPU and driver (*Copy system info* on the Advanced tab);
- the log, `logs\totk.log` next to `totk.exe` (after a crash, copy it before starting the game again);
- the steps to reproduce, and which of the fork's options were on.

Most visual bugs come from one of the fork's options, so turn them off one at a time first. A problem that also happens
on the [upstream port](https://github.com/valentderah/totk-pc-recomp) with every fork option off belongs there.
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
