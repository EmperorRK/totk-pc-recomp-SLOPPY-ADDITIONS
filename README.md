# TotK Recomp — SLOPPY ADDITIONS

Play *Tears of the Kingdom* as a native x86-64 program with Vulkan. It has a free camera, photo mode,
graphics controls, mod merging and gameplay options. [How it works](docs/architecture.md)

[![Latest release](https://img.shields.io/github/v/release/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS?label=latest%20release)][latest-release]
[![Release date](https://img.shields.io/github/release-date/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS?label=released)][latest-release]
[![Downloads](https://img.shields.io/github/downloads/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/total)][latest-release]
[![Discord](https://img.shields.io/badge/Discord-join%20the%20server-5865F2?logo=discord&logoColor=white)](https://discord.gg/SwQAXwrNHd)
[![Leave a tip for EmperorRK](https://img.shields.io/badge/Leave_a_tip-DonationAlerts-DC5424)](https://www.donationalerts.com/r/emperorrk)

**[Download for Windows][latest-release]** · **[Download for Linux (experimental)][latest-release]** · [Linux guide](#linux-experimental) · [Install](#installing) · [Update](#updating)

> [!IMPORTANT]
> **No game files are included.** Use your own legally obtained base game and update dumped from your console.
> **1.2.1** is the most tested. **1.4.3** also works. Setup accepts **1.1.0**, which is untested here.
> The port and game have separate version numbers. **Game update 1.5.0** is unsupported ([request #52](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/issues/52)).
> The program built on your machine contains game data. Keep it private. We don't provide dumping instructions.

Windows is the supported platform. Each release also has an experimental, untested Linux AppImage: see
[Linux (experimental)](#linux-experimental) for what does not work there.

<a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

## What's in 1.9.3

[Full changelog](CHANGELOG.md) · [Compatibility requests](ROADMAP.md#compatibility-requests)

1.9.3 fixes dream homes of more than 31 rooms, saves held open by backup tools, ZGW's two-colored skin and a calf shadow. New in 1.9.2:

- **Outfit cards:** a portrait of Link that carries his outfit in the picture. Share it, or load someone else's
  (*F1 › Game › Outfits*).
- **[Sound and effect mods together](docs/mods.md#mods-that-change-the-same-files):** the setup combines what each mod changes.
- **Gloss** for each type of item, or for the one surface you look at (*F1 › Graphics › Cel shading*).
- **ZGW:** gear that hides by itself, a hood that follows the weather, chest mimics and poses on a key (*F1 › Mods*).
- **[Shore foam and light through waves](docs/graphics-suite.md#realistic-water)**, and smoother ray-traced shadows on faces.
- **[The companion](docs/companion.md)** shares mod lists, makes desktop shortcuts and works with a controller.

> [!NOTE]
> Update with Setup or from inside the game. The first update to 1.9.3 builds the game's code again, which takes about as long
> as a first install.

<details>
<summary><b>Earlier releases</b></summary>

- **[1.9.2](CHANGELOG.md#192--2026-12-25)** added outfit cards, sound and effect mods together, gloss per item type and more ZGW options.
- **[1.9.1](CHANGELOG.md#191--2026-12-25)** repaired Setup on Linux and in-game updates that got stuck.
- **[1.9.0](CHANGELOG.md#190--2026-12-25)** added the new settings menu, weather and water, look presets, a stronger free camera and the actor randomizer.
- **[1.8.0](CHANGELOG.md#180--2026-12-23)** added the actor spawner, trying on armor, the inventory layout editor and quick fast travel.
- **[1.7.3](CHANGELOG.md#173--2026-12-20)** added Inventory+, Materials and a reorganised 21-page menu.
- **[1.7.2.1](CHANGELOG.md#1721--2026-12-20)** added Lulu Preset with automatic colour correction, bloom and a sharpening limit.
- **[1.7.2](CHANGELOG.md#172--2026-12-20)** added eight colour looks, softer hair highlights and a motion blur fix for gliding.
- **[1.7.1](CHANGELOG.md#171--2026-12-20)** added Autobuild share codes, Switch controller fixes, community translations and individual HUD switches.
- **[1.7.0](CHANGELOG.md#170--2026-12-19)**: armour sets on one key, time and weather from the menu, a 1440p texture pack copy, a first-person hotkey and faster starts.
- **[1.6.0](CHANGELOG.md#160--2026-12-18)**: a new 16-page settings menu with **Find a setting**, a save editor in the companion, travel to map stamps and experimental ray tracing.
- **[1.5.2](CHANGELOG.md#152--2026-12-16)**: lights you place yourself (F3) and temple and castle floors on the companion map.
- **[1.5.1](CHANGELOG.md#151--2026-12-16)**: far mountains stop flickering, a complete companion map and a live Fog slider.
- **[1.5.0](CHANGELOG.md#150--2026-12-16)**: the TotK Companion, lock focus (F5) and problem reports (Ctrl+F8).
- **[1.4.9](CHANGELOG.md#149--2026-12-15)**: hide the HUD at any resolution, the inventory camera and a Western button layout.
- **[1.4.8](CHANGELOG.md#148--2026-12-14)**: menu themes, colours and fonts, and mouse capture.
- **[1.4.7](CHANGELOG.md#147--2026-12-14)**: the first-person camera and cloth that keeps up with high frame rates (game 1.4.3).
- **[1.4.4 to 1.4.6](CHANGELOG.md#146--2026-12-13)**: the menu in 11 languages, DualSense support, 37 native cheats and save backups.
- **[1.4 to 1.4.3](CHANGELOG.md#143--2026-12-13)**: texture packs from the menu, menu backgrounds, 200% volume and a faster setup.

</details>

> [!TIP]
> **Hardware ray tracing** is experimental and off by default. On supported GPUs, open
> **F1 → Graphics → Ray tracing**, choose **Low** and restart. Then switch levels while playing.
> [Compare the levels](docs/settings-gallery.md#hardware-ray-tracing)

**Settings gallery** · [Released 1.9.3 menu](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/blob/v1.9.3/docs/settings-gallery.md) · [Current development menu](docs/settings-gallery.md)

Press **Ctrl+F** to search every page.

| [Find a setting](docs/settings-gallery.md#find-a-setting) | [First person](docs/settings-gallery.md#first-person-camera) | [DualSense](docs/settings-gallery.md#dualsense) |
|---|---|---|
| [![Find a setting with Ctrl+F](docs/images/focus/find-setting.png)](docs/settings-gallery.md#find-a-setting) | [![First-person camera on the Game camera page](docs/images/focus/first-person.png)](docs/settings-gallery.md#first-person-camera) | [![DualSense triggers on the Controller page](docs/images/focus/dualsense.png)](docs/settings-gallery.md#dualsense) |

**[Every page in pictures](docs/settings-gallery.md)** · [Features at a glance](#features-at-a-glance) ·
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

> [!NOTE]
> **The Linux download is experimental.** It is built from the same code as the Windows release and players run it,
> but it is tested less than Windows. Report what breaks in a
> [bug report](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/issues/new/choose) with `logs/totk.log`
> from the install folder.

**Requirements:** x86-64 Linux 6.7 or later (SteamOS 3.8 qualifies), glibc 2.34 or later, a Vulkan 1.3 driver (Mesa
RADV or NVIDIA) and the same disk space as on Windows.

1. Download `SLOPPY-ADDITIONS-<version>-linux-x86_64.AppImage` from the [latest release][latest-release].
2. Make it executable (`chmod +x`, or *Properties › Allow executing*) and start it from a desktop session. On a Steam
   Deck, use Desktop Mode.
3. Pick the game files and an install folder as on Windows. The setup builds the game there; start `totk` in that folder.

**What does not work on Linux:**

- **In-game updates.** *F1 › System › General* says updates are not supported. To update, download the new AppImage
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

Back up `profile/save` first. Both platforms keep your saves, settings and mods when you select the existing install folder.

| Platform | How to update |
|---|---|
| Windows | Use **F1 → System → General** (**F1 → General → Updates** in 1.8.0 and earlier) or run the setup from the latest `-windows.zip`. |
| [Linux (experimental)](#linux-experimental) | Download the new `-linux-x86_64.AppImage`, make it executable and run it on the same folder. |

The following steps apply to Windows.

**From the game (recommended):** in the settings menu (`F1`), *System*, *General*, press *Check for updates*, then
*Download update* and, when it is ready, *Install now*. The game fetches only the files of the new release that differ
from your install's own copy of the setup tools (`build-kit`): usually a few tens of MB, not the whole download. The
game closes, the setup window installs the update and starts the game again. Turn on *Automatic updates* to have every
start check and download in the background; the start after a download installs it. *What's new* on the same page
lists the changes of every release since yours, newest first, and the first start after an update points to it. When an
update fails, `logs/update-fail.log` in the game folder says why; attach it (or a Ctrl+F8 problem report, which
includes it) when you ask for help.

<img src="docs/images/tabs/general.png" width="560" alt="The General page: updates, what's new and how the game behaves in the background">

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
| **Current release** | [What's in 1.9.3](#whats-in-193) · [Download][latest-release] · [Release history](CHANGELOG.md) |
| **Stable** | The port itself and everything listed under [Also included](#also-included). |
| **Experimental** | The graphics suite: expect visual bugs, and read the [known issues](docs/graphics-suite.md#known-issues) before turning anything on. |
| **On by default** | The port's fixes, Descend, the higher Ultrahand part limit and muting in the background. First person, flowing garments, DualSense triggers, durability numbers, ray tracing and cheats start off. |

## What this fork adds

### Features at a glance

Press **F1** to open settings; *Where* names the tab and page. “Both” means game updates **1.2.1** and **1.4.3**. Defaults apply to a fresh install.

| Feature | Where | Game update | Default |
|---|---|---|---|
| [TotK Companion](#totk-companion) | Companion page or applications menu | both | open on demand |
| [Back up, restore, import and export saves](docs/companion.md#saves) | Companion → Saves | both | close game to edit |
| [Edit hearts, stamina, battery, item counts, durability and horse names](docs/companion.md#edit-a-save) | Companion → Saves → Edit… | both | backup before writing |
| [Install and reorder mods](docs/companion.md#mods) | Companion → Mods | both | changes at next start |
| [Map, temple floors, save progress and Hero's Path](docs/companion.md#compendium) | Companion → Compendium | both | optional live tracking |
| [Actor spawner](docs/settings-gallery.md#actor-spawner): enemies, weapons, food, Zonai devices and more | Game › Cheats · `Insert` repeats | both | — |
| [Lock focus at the centre of the frame](#free-camera-and-photo-mode) | Camera › Photos, `F5` | both | autofocus, blur off |
| [Place up to four lights](docs/settings-gallery.md#placed-lights) | Graphics › Lighting · `F3` | both | enabled, no lights placed |
| [Sun rays, light beams and motion blur](#lighting-and-colour) | Graphics › Sky and weather, Effects | both | 0% |
| [Live fog](docs/settings-gallery.md#lighting) | Graphics › Sky and weather | both | 100% |
| [Scenery lighting, bloom and clouds](docs/settings-menu/graphics.md#sky-and-weather) | Graphics › Sky and weather, Effects | both | game or palette mod defaults, restart to apply |
| [Vignette, film grain and chromatic aberration](#lighting-and-colour) | Graphics › Effects | both | 0%, SDR only |
| [Inventory camera](docs/settings-gallery.md#inventory-camera): frames the item under the cursor on Link | Game › Inventory | both | off |
| [Try on armor](docs/settings-gallery.md#try-on-armor) before you equip it | Game › Inventory | both | off |
| [Move and stretch the inventory's panels](docs/settings-gallery.md#inventory-layout) with the mouse | Game › Inventory › Layout | both | the game's own |
| [Armor sets](docs/settings-gallery.md#armor-sets): save up to 50 outfits, nine on a key | Game › Gear; `F4` / `F2` | both | off |
| [Western button layout](docs/settings-gallery.md#button-layout) (A on the bottom, attack on the left), also on Keybinds | Controls › Controller | both | auto |
| Xbox and PlayStation button prompts, now with ZGW too | Controls › Controller | both | Nintendo |
| [Gamepad only](docs/settings-gallery.md#gamepad-only): keyboard and mouse ignored while a controller is connected | Controls › Controller | both | off |
| [Draw distance](docs/settings-gallery.md#draw-distance): scenery drawn 1.20×, 1.35× or 1.50× further out | Graphics › Image quality | both | off |
| Exit to Desktop in the game's own pause and title menus | Game › Quality of life | 1.4.3 | off |
| Start menu and desktop shortcuts | Setup | — | both on |
| [First-person camera](docs/settings-gallery.md#first-person-camera): field of view, eye position, hide Link | Camera › Game camera | both | off |
| [Flowing garments](docs/settings-gallery.md#mods) (cloth speed above 30 fps is always fixed) | Mods › Installed mods › Built-in fixes | 1.4.3 | off |
| [Menu themes, custom colours, palettes and font](docs/settings-gallery.md#menu-themes), menu language | System › Menu look, Language | both | black pyramid, game language |
| Mouse capture: free the cursor while playing with a gamepad | Controls › Mouse | both | on (captured) |
| [DualSense adaptive triggers, lightbar colour, battery level](docs/settings-gallery.md#controls) | Controls › Controller | both | off |
| [TKMM mod options](docs/companion.md#mod-options) and [loose-folder mods](docs/mods.md) | Mods or Companion → Mods | both | the mod's defaults |
| [Community benchmark](#community-performance) | Graphics › Frame rate; `Ctrl+F11` | both | — |
| [Problem reports](docs/tester-guide.md#save-a-problem-report): screenshot, log and settings with optional 20-second video | System › Problem reports; `Ctrl+F8` | both | recorder off |
| Device-matched first-start preset, *Recommended for this PC* | Setup or Start | both | detected |
| Save backups: commit and start-up snapshots | Game › Saves | both | 3 and 10 kept |
| Mute and frame cap in the background | System › Sound, Graphics › Frame rate | both | mute on, cap off |
| Hide the red quest icon in speech bubbles | Game › Quality of life | both | off |
| [Brazilian Portuguese game text](docs/mods.md#archive-load-order), imported from your 1.4.3 files | System › Language | 1.2.1 | — |
| [Import ZIP, 7z or RAR texture packs](#texture-packs) | Mods › Texture packs | both | no pack installed |
| [Texture heap up to 16384 MiB](docs/mods.md#hd-texture-packs) for large packs | Mods › Texture packs | both | 0 |
| [Menu background, fit, darkening and blur](#menu-themes-and-backgrounds) | System › Menu look | both | off |
| [Master volume up to 200%](docs/settings-gallery.md#master-volume) | System › Sound | both | 100% |
| [Custom resolution and exact render scale](docs/settings-gallery.md#screen) | Graphics › Screen, Image quality | both | 1920×1080, game scale |
| [Window mode](docs/settings-gallery.md#window-mode): windowed, borderless or exclusive fullscreen | Graphics › Screen; `F11` | both | windowed |
| [SDR and HDR Chroma](docs/settings-gallery.md#color) | Graphics › Color | both | 100% |
| [Camera paths and depth of field](docs/settings-gallery.md#camera) | Camera › Camera paths, Photos | both | blur off |
| [Photo tools](docs/settings-gallery.md#take-photos): self-timer, framing guides, photo shapes, saved views, a camera that follows Link | Camera › Photos, Free camera | both | off |
| [Descend](#quality-of-life-and-the-ports-fixes): aim downward or see which mod blocks it | Game › Quality of life | both | on |
| [Update from inside the game](#updating), automatic updates | System › General (Windows) | both | manual |
| [Changed-files-only updates](#updating), *What's new* list, seconds-long relink | System › General (Windows) | both | — |
| [Mod archives (`.tkcl`) merged by the setup](docs/mods.md#tkmm-archives-tkcl) | `mods\` folder | both | on |
| [Keybinds tab](#controls-and-hotkeys): remapping, screenshot key, colour bypass key, Capture button | Controls › Keybinds | both | — |
| [Hide / show the HUD](#controls-and-hotkeys) at any resolution, hides with the free camera | Controls › Keybinds, Camera › Free camera | both | on (F12) |
| Frame rate limit: the usual rates (72 and 80 included), the monitor's rate or an exact typed rate (30–240 fps) | Graphics › Frame rate | both | 60 |
| [Coordinates feed](#zgw-mod-support) for the companion map | Companion › Live map | both | off |
| [Cursor key](#controls-and-hotkeys) (F9) and *Restart now* | Controls › Keybinds, bottom row | both | on |
| [Unlimited amiibo, rare-drop selector](#amiibo) | Game › Amiibo | both | off |
| [Autobuild share codes](docs/autobuild-codes.md): paste a code or add a `.cai` file to your History, copy a card as a code | Game › Autobuild | both | — |
| [Durability numbers](#quality-of-life-and-the-ports-fixes) | Game › Gear | both | off |
| [Weapon durability](docs/settings-gallery.md#weapon-durability): 1× to 10× | Game › Gear | both | 1× |
| [Sound mutes](#quality-of-life-and-the-ports-fixes): pickup chime, talk cue, A-button cues, pouch full, dialogue clicks, hearts refilling, hearts lost | System › Sound | both | off |
| [Hide item sparkle](#quality-of-life-and-the-ports-fixes) | Game › Quality of life | both | off |
| [Hide pickup popups and single HUD elements](docs/settings-gallery.md#hide-pickup-popups) | Game › HUD | both | off |
| [DLSS models M and L](#graphics-suite) | Graphics › Image quality | both | — |
| [Colour grading](#graphics-suite): curves, 10-bit SDR, `.cube` LUTs | Graphics › Color | both | off |
| [Colour ranges](docs/settings-gallery.md#change-one-colour-at-a-time) and [split toning](docs/settings-gallery.md#split-toning) | Graphics › Color | both | neutral, SDR only |
| [Ambient occlusion, reflections and GI](#graphics-suite) | Graphics › Lighting | both | off |
| [SMAA, SSAA, MSAA 2x/4x/8x](#graphics-suite) | Graphics › Image quality | both | off |
| [Cel shading toggle](#graphics-suite) | Graphics › Cel shading | both | on (the game's look) |
| [Resolution, shadow and grass range options](#graphics-suite), memory-guarded | Graphics › Screen, Lighting, Image quality | both | the game's own |
| [Travel to a map stamp or pin](docs/settings-gallery.md#travel-to-a-map-stamp) | Game › Quality of life | 1.2.1 | off |
| [Quick fast travel](docs/settings-gallery.md#quick-fast-travel) | Game › Quality of life | both | off |
| [Ragdoll button](docs/settings-gallery.md#ragdoll-button) | Controls › Keybinds | both | no button set |
| [Teleport Link to the free camera](docs/settings-gallery.md#teleport-to-the-camera) | Controls › Keybinds | both | `T` while flying |
| [Free camera and photo mode](#free-camera-and-photo-mode) | Camera › Free camera; Capture button | both | off |
| [Pipeline profiler](#pipeline-profiler) | `F10` (4th mode) | both | off |
| [37 native cheats](#native-cheats) | Game › Cheats | both | off |
| [Ultrahand part limit 128](#quality-of-life-and-the-ports-fixes) | Game › Quality of life | both | on |
| Free Autobuild: missing parts cost no Zonaite | Game › Quality of life | both | off |
| [High-frame-rate fixes](#quality-of-life-and-the-ports-fixes) | `totk.ini` | both | on |
| [ZGW mod support](#zgw-mod-support), converter and Compendium Patcher | Mods › Installed mods | both | — |
| [Hardware ray tracing (experimental)](docs/settings-gallery.md#hardware-ray-tracing) | Graphics › Ray tracing | both, supported GPUs | off · Low / Medium / High |
| [Pause the world](docs/controls.md#free-camera) and fly the camera around the moment | Camera › Free camera, Controls › Keybinds | both | no key set |
| [Lock on to a character, orbit, recorded flights](docs/controls.md#free-camera), stop at walls | Camera › Free camera, Camera paths | both | off |
| [Animations and poses for Link](docs/settings-menu/camera.md#poses) | Camera › Poses | both | — |
| [Look presets](docs/menu.md#look-presets): save, share, switch by day, night and place | Graphics › Look presets | both | off |
| [Shader manager](docs/menu.md#shader-manager): leave groups of the game's shaders out of the picture | Graphics › Shader manager | both | all drawn |
| [Volumetric fog, sky and environment color](docs/settings-menu/graphics.md#sky-and-weather) | Graphics › Sky and weather | both | off |
| [Wet surfaces](docs/graphics-suite.md#wet-surfaces) and [realistic water](docs/graphics-suite.md#realistic-water) | Graphics › Sky and weather | both | off |
| [Particles](docs/settings-menu/graphics.md#particles): fireflies, leaves, embers, snow, drops on the lens | Graphics › Particles | both | off |
| [Actor randomizer](docs/randomizer.md): other enemies, items and sizes from a seed | Game › Cheats | both | off |
| [Speeds, stamina, gravity, moon jump and Link's size](docs/settings-menu/game.md#cheats) | Game › Cheats | both | the game's own |
| [Majora's Mask everywhere, animals ignore Link](docs/settings-menu/game.md#cheats) | Game › Cheats | both | off |
| [Dye an outfit](docs/settings-menu/game.md#gear), also ZGW's | Game › Gear | both | the game's own |
| [Auto-attach to arrows](docs/settings-menu/game.md#gear), hide fused items | Game › Gear | both | off |
| [Teleport to coordinates and saved places](docs/settings-menu/game.md#teleport) | Game › Teleport | both | — |
| [Enemy health, damage per second, stamina and an actor list](docs/settings-menu/game.md#hud) | Game › HUD, Actors | both | off |
| [Bigger dream home](docs/mods.md#bigger-dream-home): 32 rooms | Game › Quality of life | both | off |
| [ZGW chests on the game's map](docs/settings-menu/game.md#quality-of-life) | Game › Quality of life | both, ZGW | off |
| [Start settings, safe start and a new look](docs/companion.md) | Companion → Play | both | — |

[Browse every tab with screenshots](docs/settings-gallery.md) · [Look up a setting by name](docs/settings-menu.md)

### TotK Companion

Open **F1 → Companion → Open the Companion** while playing, or launch **TotK Companion** from
the Windows Start menu or Linux applications menu with the game closed. [See the menu](docs/settings-gallery.md#totk-companion).

- **[Saves](docs/companion.md#save-manager)** shows slots and backups while you play. Close the game to create a named
  backup, restore one, import a folder or ZIP, export a ZIP or [edit a save](docs/companion.md#edit-a-save).
  Choose **Back up and save** to save changes. Restoring that backup restores all slots for that user.
- **[Mods](docs/companion.md#mods)** accepts ZIP, 7z, RAR and TKMM `.tkcl` files. Browse GameBanana or open Nexus Mods
  for manual downloads. For a TKMM archive with [mod options](docs/companion.md#mod-options), choose **Options…**
  and **Save options**. Setup merges your choices at the next start. **Put back** recovers a removed mod.
- **[Compendium](docs/companion.md#compendium)** builds a searchable map from your own files. Pick a save to see regional
  changes and turn on **Hide done** to find remaining chests and Koroks. Choose **Temples** for
  [temple and Hyrule Castle floors](docs/companion.md#temple-and-castle-floors). Replay
  **Hero's Path** at 1× to 200×, check quests or look up outfits. Live tracking requests coordinates temporarily
  and leaves your feed setting unchanged.
- **[Report a problem](#reporting-a-problem)** lets you inspect the files before creating a ZIP.

### Texture packs

Open **F1 → Mods → Texture packs → Get it on Nexus Mods** and download the full HDPacks 4K archive.
Choose **Import a downloaded pack**, select the ZIP, 7z or RAR file and restart. Allow 8.1 GiB free for HDPacks v1.0.
Leave **Extra texture heap** at **0** with ZGW on game 1.2.1 or 1.4.3.

Other mods win texture conflicts. Check the overridden file count on **Texture packs** and the mod names on **Mods**.
To play without a pack, switch it off and restart. [Screenshot](docs/settings-gallery.md#texture-packs) ·
[Installation and troubleshooting](docs/mods.md#hd-texture-packs)

### Menu themes and backgrounds

Pick a colour theme under **F1 → System → Menu look → Menu theme**: Default (the black pyramid: charcoal stone on royal blue
with gold), Zonai, Sheikah, Blood Moon, Light, Ryan Keijzer or Custom. It changes at once and stays after a restart.
**Custom** lets you pick each of the ten menu colours, save and load palettes (`menu-presets\`) and choose a menu font
from the `fonts` folder. [See them side by side](docs/settings-gallery.md#menu-themes)


Put a PNG, JPG, BMP or TGA in `backgrounds` beside `totk.exe`. Open **F1 → System → Menu look**, select **Reload list**,
then choose **Background image**. Adjust **Fit**, **Darken** and **Blur** while the menu is open.
Choose **Off** to see the game behind the menu again. [See the controls](docs/settings-gallery.md#menu-backgrounds)

### Lighting and colour

**Place a light with F3.** Stand where you want the light or move the free camera there for a floating
light. Press **F3** again at that spot to remove it. Lights stay in place after a restart. Choose the next
light’s colour, brightness, reach and shadows under [Graphics → Lighting → Placed lights](docs/settings-gallery.md#placed-lights).

Open **F1 → Graphics → Sky and weather**. Try **Sun rays** looking toward the sun through trees, or **Light beams**
to see shafts of light even with the sun outside the frame. **Motion blur** on **Effects** softens the passing scenery when
you turn the camera while keeping characters sharp. All three start at 0%.

For a clearer view, lower **Fog** on the same page. The change is immediate. The page also has volumetric fog, sky and
environment color, wet ground and water. [See every setting](docs/settings-menu/graphics.md#sky-and-weather).

Under **Graphics → Effects**, add a vignette for darker corners, moving film grain or chromatic aberration for
colour fringes. These SDR effects range from 0% (off) to 100% and leave the HUD and menus clean.

Existing lighting options also benefit. XeGTAO and contact shadows follow the game's surface shading. Screen-space
GI blends several frames to reduce speckling. Reflections use the surrounding scene when an object leaves the
screen. Water keeps the game's own reflections. [Graphics guide](docs/graphics-suite.md)

Cloth, hair and ZGW's body physics move the same at any frame rate, on game 1.2.1 and 1.4.3.
The separate **Flowing garments** option still requires game 1.4.3.

### Graphics suite

While DLSS, FSR 3.1 or FSR 4 upscales the scene, the game holds dynamic resolution at 100% of the
selected input size. You can leave **Dynamic resolution** on without the picture shaking in DLSS. [Image quality settings](docs/menu.md#image-quality)

<details>
<summary>Graphics options and costs</summary>

The fork's passes sit at the scene stage, before the HUD is drawn, so the interface keeps its own colour and only the
game's picture changes. [Performance](#performance) lists the costs.

- **Colour grading:** Game / Filmic / AgX curves, 10-bit SDR output with dither, `.cube` 3D LUTs and clarity.
- **Ambient occlusion:** full-resolution XeGTAO with a depth-aware denoise.
- **Screen-space reflections and GI:** Hi-Z reflections and multi-bounce GI at half resolution with an A-Trous denoiser.
- **Anti-aliasing and upscaling:** SMAA 1x before the HUD, a Catmull-Rom / Lanczos-3 SSAA downscaler, true Vulkan MSAA 2x/4x/8x, and DLSS models M and L in the DLSS preset selector.
  The upstream DLSS / FSR / DLAA upscalers still run the display path.
- **Cel shading toggle:** live switch on the Cel shading page to swap cel-shaded character/gear shaders for smooth PBR shading.
- **Resolution and shadows:** output resolution, render scale, dynamic resolution, shadow map size and reach, grass
  range, each guarded so a combination that would exhaust the game's memory is clamped instead of crashing.
- **HDR and 10-bit output,** with the menu and HUD kept at their own brightness.
- **Experimental ray tracing** adds contact detail to sun shadows and lets objects cast shadows from placed lights.
  Medium adds ambient occlusion and sky visibility. High adds bounced sunlight. [Settings and GPU costs](docs/graphics-suite.md#hardware-ray-tracing-experimental)

Every option, its cost and its caveats: [docs/graphics-suite.md](docs/graphics-suite.md).

<p>
<img src="docs/images/tabs/lighting.png" width="420" alt="The Lighting page: shadows, ambient occlusion and reflections">
<img src="docs/images/tabs/image-quality.png" width="420" alt="The Image quality page: the 3D scene upscaler, render scale and anti-aliasing, with MSAA's measured cost">
</p>

</details>

### First-person camera

Turn on **F1 → Camera → Game camera → First-person camera** on game 1.2.1 or 1.4.3. The camera sits at Link's eyes while you walk, ride,
climb, swim, glide or lock on, and Link's body is hidden. The normal camera comes back for bow aim, the Purah Pad
scope, dialogue, menus, cutscenes and the free camera. Field of view (75° by default) and eye height and distance are
sliders under it. [Screenshot](docs/settings-gallery.md#first-person-camera)

### Inventory camera

Turn on **F1 → Game → Inventory → Inventory camera** (game 1.2.1 or 1.4.3, off by default) to frame the highlighted equipment.
The camera centres weapons, bows and shields and adjusts the framing to their size. Armour moves the view to the
head, torso or legs according to the selected piece. **L3**
(Left Ctrl) switches between the item's shot and the whole of Link. The camera also moves on its own after *Show item
after* seconds (10 by default), and *Camera glide time* sets how smoothly it moves.
[Settings](docs/settings-gallery.md#inventory-camera)

### Free camera and photo mode

**[Teleport to the camera](docs/settings-gallery.md#teleport-to-the-camera).** Fly close to the ground
and press **T** or hold **ZL + ZR** and press the bottom face button. Link appears at the camera's height
and the free camera switches off. Teleporting from high up can cause fall damage.

**Focus lock.** Enable depth of field, centre your subject and press **F5** or choose **Measure focus distance**.
Focus switches to Manual and holds that distance while you move. Measure again for a new subject, type a distance,
or select **Reset focus distance** for 8 m. Choose Auto to resume autofocus. Rebind F5 or assign a controller
combination on **Controls → Keybinds**.

Orbit, Dutch roll, live field of view, hide-HUD, slow motion that keeps the game's physics sane, a keyframe path
recorder and bokeh depth of field. The game keeps running while you use it. Controls:
[docs/controls.md](docs/controls.md#free-camera).

<img src="docs/images/tabs/free-camera.png" width="640" alt="The Free camera page: the switch, framing guides, lens and flying settings">

### Pipeline profiler

44 GPU/CPU timers across 11 groups as the fourth `F10` overlay mode, with per-option and per-pass timings, a pinned
baseline and CSV export, so you can measure the options on your own card.

### The settings menu

<details>
<summary>Menu navigation and row labels</summary>

Press **F1** during play or on the loading screen. The game keeps running while the menu is open.
Press **Ctrl+F** and type a setting, a shortcut or a phrase like `photo mode`. **Enter** opens the
first match. [See the search results](docs/settings-gallery.md#find-a-setting).

Use **Q / E** or **LB / RB** to change tab and **PgUp / PgDn** or **LT / RT** to change page. Each page remembers the last
row you selected.

| Tab | Pages |
|---|---|
| Start | the recommended preset, common settings and everything you changed |
| Graphics | Screen, Frame rate, Image quality, Cel shading, Lighting, Ray tracing, Sky and weather, Particles, Effects, Color, Look presets, Shader manager |
| Game | Quality of life, Teleport, Gear, Inventory, HUD, Saves, Cheats, Amiibo, Autobuild, Actors |
| Controls | Controller, Motion and rumble, Mouse, Wheels and map, Keybinds |
| Camera | Game camera, Free camera, Camera paths, Photos, Poses |
| Mods | Installed mods, Texture packs |
| Companion | Companion app, Live map |
| System | Sound, Language, Menu look, General, Problem reports, Advanced |

The description below the rows explains the selected setting; press **Y** or choose **More** for the rest. A dot marks a
setting you changed, and **X** sets it back. Hold **H** or press the right stick to put the menu aside and look at the game.
Click a slider value, type a number and press **Enter** to keep it. **Esc** or **B** takes you back.

For a row with more than two choices, press **A** or **Enter** to open the list. Move with the D-pad
or arrow keys and press **A** to select a value. **Back to the game** closes the menu; changes are saved to `totk.ini`.

More: what each tab is for in [docs/menu.md](docs/menu.md); every row with the ini key it writes, one page per tab,
in [docs/settings-menu.md](docs/settings-menu.md), generated from the source. The screenshots show the menu over black, without a game frame.

</details>

### Native cheats

<details>
<summary>Cheat effects and game compatibility</summary>

37 switches built into the port rather than read from a cheat file. Each one replaces game instructions while it is
on, takes effect at once, and is undone by switching it off or restarting.

**On game 1.2.1 and 1.4.3 (all 37):** infinite health, stamina, durability, arrows, Zonai devices, food, free shopping,
battery and horse stamina, time stop, no fall damage, stealth, faster weapon charge, comfortable temperature, ignore
gloom, instant Sage abilities, faster bow charge, quickfire bow, the Master Sword beam at full power, no slipping while
climbing, faster climbing and swimming, dive boost, higher jumps, always run, endless Zonai device time and food
effects, all shrines and caves on the map, all Korok seeds on the map, no 21-device Zonai limit, an instant Blood Moon,
free armour and horse upgrades, and the **damage dealt** (0.1 to 100x), **glider speed** (1.5/2/3x), **item
pickup multiplier** (2/4/8x), **attack speed** (1.5/2x) and **day length** (2/3/4x) selectors.

All are off by default. A mod cheat that does the same thing as a live native switch is hidden on the Cheats page, so one
effect has one row. Details: [docs/cheats-native.md](docs/cheats-native.md); mod cheat files: [docs/cheats.md](docs/cheats.md).

![Native cheats on game 1.2.1](docs/images/tabs/cheats.png)

</details>

### Controls and hotkeys

The **Keybinds** page (*Controls*) holds every port hotkey and the Switch button remapping,
warns about conflicts, resets to defaults and lists the fixed shortcuts.

- **Screenshot key:** saves the next frame as a PNG in `screenshots` next to `totk.exe`.
- **Hide / show HUD key (F12):** hides or shows hearts, the minimap, icons and text for a clean screenshot, with or
  without the free camera, at any game resolution; a gamepad button or combo can do the same, Home included. The
  inventory and map menus stay whole while the HUD is hidden. The HUD also hides on its own while the free camera is
  on (on by default). [Before and after](docs/settings-gallery.md#hide-the-hud)
- **Colour grade bypass key:** switches the colour grade off and on while playing, to compare.
- **Button layout:** Nintendo, Xbox or Western face-button positions, on *Controls › Controller*. Western puts A on the bottom and attack on the left (X on Xbox, □ on PlayStation); remapped face buttons
  follow the layout. [Picture](docs/settings-gallery.md#button-layout)
- **Gamepad only:** while a controller is connected, the keyboard and mouse no longer reach the game (off by default).
- **Capture button:** the Pro Controller's Capture button (Share on an Xbox Series pad, mute on a DualSense) toggles
  the free camera by default.
- **Cursor key (F9):** frees the mouse cursor without opening the menu, so the mouse can go to another window.
- **DualSense (PS5):** adaptive trigger resistance (off by default; the bow's draw on ZR, lighter shield resistance on
  ZL) with a strength slider, the lightbar colour, and the battery level on *Controls › Controller*. Other controllers are
  unaffected.
- **Restart now:** a button at the bottom of every page once a changed setting needs a restart.
- **Frame rate limit:** a list on *Graphics › Frame rate* with the usual rates (72 and 80 fps included) and the monitor's
  rate, and an *Exact frame rate* box under it that takes any rate from 30 to 240 fps.

Every binding: [docs/controls.md](docs/controls.md).

<img src="docs/images/tabs/keybinds.png" width="640" alt="The Keybinds page: screenshot button and key, free camera combo, teleport to camera and F12 hide / show HUD shortcuts">

### Amiibo

Both are off by default and need no mod cheat or data mod, so they work beside ZGW, on 1.2.1 and 1.4.3.

- **Unlimited amiibo:** scan the same amiibo again the same day.
- **Rare drops:** *Normal* keeps the game's roll, *Guaranteed* gives the rare drop every time, *Fabrics only* gives the
  amiibo's paraglider fabric until you own it.

<img src="docs/images/tabs/amiibo.png" width="640" alt="The Amiibo page: the amiibo folder, the NFC reader with Tap and Lift, auto-lift time and Unlimited amiibo">

### Quality of life and the port's fixes

- **Descend,** built in and on by default (game 1.2.1 and 1.4.3): while aiming Ascend, press [Left stick click](docs/controls.md#descend-with-remapped-controls) to aim
  down. A green marker shows where Link comes out under the roof, floor or ground he stands on, and A takes him there
  through Ascend's own preview, or down to the Depths where a route leads there. *Game › Quality of life* switches it.
  A greyed-out Descend row names the conflicting mod. [See an example](docs/settings-gallery.md#descend-conflicts).
  Based on [Ultimate Ascend](https://gamebanana.com/mods/734679) (MIT).
- **Unlimited Ultrahand parts** (*Game › Quality of life*): the part limit raised from 21 to 128 (on by default).
- **[Armor browser](docs/inventory-plus.md)** (*Game › Inventory*) and **Durability numbers** (*Game › Gear*, off by default and hidden with infinite durability enabled: shows the hovered weapon's, bow's or shield's remaining uses above the D-pad quick-select frame, hidden while sliding).
- **Sound mutes** (*System › Sound*, seven switches, each off by default and applied at the next start): the item pickup
  chime; the cue when you press A to talk; the cue of the other A-button actions (open, examine, take, sit, ...); the
  refusal when a pouch is full, weapons, bows and shields included; the dialogue clicks (the next line, choosing a
  reply); hearts filling up; and hearts broken by gloom. Only the named cue goes: Link putting an item away, a door's
  own sound and the low-health alarm stay.
- **Hide quest hint in speech bubbles** (*Game › Quality of life*, off by default): removes the red quest icon from NPC
  speech bubbles.
- **Flowing garments** (game 1.4.3, *Mods › Installed mods › Built-in fixes*, off by default): softer cloth with wind, rain and wet fabric.
  Cloth speed above 30 fps is fixed either way.
- **Hide item sparkle** (*Game › Quality of life*, off by default, applied at the next start): the glint on items lying on
  the ground goes; the items stay and can be picked up.
- **The port's high-frame-rate fixes,** on by default and each one switchable: climbing, the two Shrine launchers'
  timing, lightning chances per frame, the audio drain, the physics bounce, the real-time clock and the cloth clock,
  plus stutter-free frame pacing.

<p>
<img src="docs/images/tabs/quality-of-life.png" width="420" alt="The Quality of life page: travel, building, menus and less clutter">
<img src="docs/images/tabs/sound.png" width="420" alt="Master volume and individual sound controls on the Sound page">
</p>

### ZGW mod support

Put `ZGW-1.0.8.tkcl` in `mods\` and start the game. Use a merge for your game update.
[Install ZGW, convert a TKMM export or set up the live map](docs/zgw.md#player-guide).

ZGW’s menus and edited dialogue appear in English in every game language. Unchanged lines stay in your
selected language, including [Brazilian Portuguese imported on game 1.2.1](docs/mods.md#archive-load-order).
Let setup merge the messages at the next start.

### Also included

It has HDR10, ultrawide display support, anisotropic filtering, gyro and rumble, keyboard and mouse controls,
surround sound, a 12-language setup and menu, shader preparation, [mods](docs/mods.md) and [cheat files](docs/cheats.md).
Upscaling options include FSR 1, FSR 3.1, FSR 4 and DLSS, with DLAA for native resolution.
[Linux availability differs](#linux-experimental).

## Performance

Players' own measurements on real hardware are in [Community performance](#community-performance) below; add yours
with **Ctrl+F11**.

**ZGW speed profile.** With ZGW on game 1.2.1, frame times fell by 6–14% in repeated tests. Lower
numbers mean faster frames. Game 1.4.3 kept its earlier profile.

| Scene | Release 1.4.2 | Release 1.4.3 |
|---|---:|---:|
| Lookout Landing | 7.3 ms | 6.9 ms |
| Hyrule Field | 6.2 ms | 5.7 ms |
| Tall grass | 5.8 ms | 5.0 ms |

[Release notes and test details](CHANGELOG.md#143--2026-12-13)

<details>
<summary>Measurements and test conditions</summary>

GPU time of one frame of the cave test scene on an RTX 4090 at native 3840×2160, from the in-game profiler:

| Scenario | GPU ms at 4K | What it adds |
|---|---:|---|
| **Base port**, every fork option off | **5.30** | — |
| **+ SSR/SSGI, XeGTAO, SMAA and colour grading** | **10.51** | +5.21 ms |

MSAA is left out on purpose: 4x costs 8.52 ms, more than the screen-space techniques combined. These are GPU times only;
the profiled frame was 20.7 ms of GPU work inside a 39.5 ms frame.

`python tools/perf_estimate.py --table` prints estimates for 14 cards at any resolution (1440p costs about 0.44× the 4K
figure, 1080p 0.25×). How the numbers were measured and how to replace them with your own:
[docs/frame-times.md](docs/frame-times.md).

</details>

### Community performance

Share a 60-second run from **Lookout Landing** so players on similar GPUs and handhelds can see real measured frame rates:

1. Fast-travel to **Lookout Landing** and stand on the central stone plaza facing **north toward Hyrule Castle** (Skyview Tower behind you, main gate ahead).
2. Wait **30 seconds** after loading so shaders finish warming up.
3. Press **Ctrl+F11** (or **F1 → Graphics → Frame rate → Benchmark**) and stay still for **60 seconds**.
4. Open `totk-bench-<date>.txt` beside `totk.exe` (excludes usernames, paths and hardware serials) and paste or attach it in a **[Performance report](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/issues/new?template=6-performance-report.yml)** issue.

<!-- BENCH_TABLE_START -->
| GPU | Resolution | CPU | Build / Game | Preset & scale | FG | Mods | Avg FPS | 1% / 0.1% low |
|---|---|---|---|---|---|---|---:|---:|
| NVIDIA GeForce GTX 1650 Ti | 1920x1080 | AMD Ryzen 5 4600H with Radeon Graphics (12 threads) | 1.4.5-custom+68a006ef / 1.2.1 | Entry desktop (100) | off | 1 active (includes ZGW) | 59.8 | 44.4 / 41.2 |
| NVIDIA GeForce GTX 1650 Ti | 1920x1080 | AMD Ryzen 5 4600H with Radeon Graphics (12 threads) | 1.7.0-custom+e13192f7 / 1.2.1 | Entry desktop (100) | off | 1 active (includes ZGW) | 60.0 | 50.0 / 47.1 |
| NVIDIA GeForce RTX 3050 | 1920x1080 | AMD Ryzen 5 4500 6-Core Processor (12 threads) | 1.4.5-custom+68a006ef / 1.2.1 | Entry desktop (game) | off | 2 active (includes ZGW) | 55.3 | 38.5 / 30.3 |
| NVIDIA GeForce RTX 3050 | 1920x1080 | AMD Ryzen 5 4500 6-Core Processor (12 threads) | 1.7.0-custom+e13192f7 / 1.2.1 | Entry desktop (game) | off | 2 active (includes ZGW) | 51.0 | 35.7 / 26.3 |
| NVIDIA GeForce RTX 3060 Ti | 2560x1440 | 12th Gen Intel(R) Core(TM) i5-12600KF (16 threads) | 1.4.5-custom+68a006ef / 1.4.3 | Mid-range desktop (100) | off | 2 active (includes ZGW) | 60.0 | 57.1 / 54.8 |
| NVIDIA GeForce RTX 4090 | 3840x2160 | AMD Ryzen 9 9900X 12-Core Processor (24 threads) | 1.4.5-custom+68a006ef / 1.2.1 | High-end desktop (100) | off | 3 active (includes ZGW) | 95.4 | 60.6 / 53.3 |

<details>
<summary>Nonstandard, frame-generation, or shader-warmup runs</summary>

| GPU | Resolution | CPU | Build / Game | Preset & scale | FG | Mods | Avg FPS | 1% / 0.1% low | Note |
|---|---|---|---|---|---|---|---:|---:|---|
| NVIDIA GeForce RTX 3060 Ti | 2560x1440 | 12th Gen Intel(R) Core(TM) i5-12600KF (16 threads) | 1.4.5-custom+68a006ef / 1.4.3 | Mid-range desktop (100) | off | 2 active (includes ZGW) | 60.0 | 52.6 / 50.0 | shader warm-up |
| NVIDIA GeForce RTX 4070 Ti SUPER | 2560x1440 | AMD Ryzen 7 9800X3D 8-Core Processor (16 threads) | 1.4.7-custom+d5a9c59d / 1.2.1 | Mid-range desktop (100) | off | 4 active (includes ZGW) | 119.9 | 85.1 / 74.1 | scene: location unconfirmed |
| NVIDIA GeForce RTX 5060 Ti | 2560x1440 | Intel(R) Core(TM) i7-8700K CPU @ 3.70GHz (12 threads) | 1.7.0-custom+e13192f7 / 1.2.1 | Mid-range desktop (100) | off | 3 active (includes ZGW) | 58.7 | 47.6 / 41.7 | scene: location unconfirmed |

</details>
<!-- BENCH_TABLE_END -->

## Known limitations

- **Hardware ray tracing is experimental.** The controls appear only on GPUs that support ray queries.
  The published timing tests cover two scenes on one GPU. Start with Low and check frame times on your own system.
  [What still needs testing](ROADMAP.md#ray-tracing)
- **The graphics suite costs frame time.** Turn on what you use, one option at a time.
- **The game's memory is a hard limit.** A high `output_res` with high `shadow_res`/`shadow_scale` and a large
  `grass_range` can exhaust the memory the game boots with. The fork clamps those combinations so they degrade instead
  of crashing, but the limit is real.
- **Native cheats:** all 37 work on 1.2.1 and 1.4.3. Game 1.1.0 lacks the required patches.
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

| What you need | How to save it |
|---|---|
| A screenshot of something that just happened | Press **Ctrl+F8** or use **System → Problem reports**. The [capture ZIP](docs/tester-guide.md#save-a-problem-report) includes logs and settings. Enable **Problem recorder** beforehand for the last 20 seconds of video. |
| Diagnostics you can preview, including after a crash | Open **Companion → Report a problem** or launch [Companion](docs/companion.md#report-a-problem) with the game closed. Review the files and save the ZIP to your Desktop. It excludes screenshots and saves. |

Review either archive for personal information before sharing it.

Open an [issue](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/issues) with:

- the port version and game update (*System › General* in the menu);
- your GPU and driver (*Copy system info* in the menu);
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

## Support the project

If you enjoy SLOPPY ADDITIONS, you can [leave EmperorRK a tip on DonationAlerts](https://www.donationalerts.com/r/emperorrk)
to support development, testing and documentation. Tips are optional. All features remain free.

## License

The code is under the [MIT License](LICENSE). Code from other projects keeps its own licence, listed in
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
