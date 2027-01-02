# Features

Everything TOTK: Unbound adds to the game, and where to find it in the menu. New here? Start at the [main page](../README.md).

On this page: [Features at a glance](#features-at-a-glance) · [TotK Companion](#totk-companion) · [Texture packs](#texture-packs) · [Menu themes and backgrounds](#menu-themes-and-backgrounds) · [Lighting and colour](#lighting-and-colour) · [Graphics suite](#graphics-suite) · [First-person camera](#first-person-camera) · [Inventory camera](#inventory-camera) · [Free camera and photo mode](#free-camera-and-photo-mode) · [Pipeline profiler](#pipeline-profiler) · [The settings menu](#the-settings-menu) · [Native cheats](#native-cheats) · [Controls and hotkeys](#controls-and-hotkeys) · [Amiibo](#amiibo) · [Quality of life and the port's fixes](#quality-of-life-and-the-ports-fixes) · [ZGW mod support](#zgw-mod-support) · [Also included](#also-included) · [Known limitations](#known-limitations)

| | |
|---|---|
| **Stable** | The port itself and everything listed under [Also included](#also-included). |
| **Experimental** | The graphics suite: expect visual bugs, and read the [known issues](graphics-suite.md#known-issues) before turning anything on. |
| **On by default** | The port's fixes, Descend, the higher Ultrahand part limit and muting in the background. First person, flowing garments, DualSense triggers, durability numbers, ray tracing and cheats start off. |

## Features at a glance

Press **F1** to open settings; *Where* names the tab and page. “Both” means game updates **1.2.1** and **1.4.3**. Defaults apply to a fresh install.

| Feature | Where | Game update | Default |
|---|---|---|---|
| [TotK Companion](#totk-companion) | Companion page or applications menu | both | open on demand |
| [Online co-op (beta)](online.md): two to four players, up to eight | Online › Room | both, the same in a room | off |
| [Inventory+](inventory-plus.md): new inventory screens with search | Game › Inventory | both | off |
| [Achievements](achievements.md): 53 goals with a pop-up when you reach one, and amiibo items as rewards if you like | Game › Achievements | both | off |
| [Back up, restore, import and export saves](companion.md#saves) | Companion → Saves | both | close game to edit |
| [Edit hearts, stamina, battery, item counts, durability and horse names](companion.md#edit-a-save) | Companion → Saves → Edit… | both | backup before writing |
| [Install and reorder mods](companion.md#mods) | Companion → Mods | both | changes at next start |
| [Map, temple floors, save progress and Hero's Path](companion.md#compendium) | Companion → Compendium | both | optional live tracking |
| [Actor spawner](settings-gallery.md#actor-spawner): enemies, weapons, food, Zonai devices and more | Game › Cheats · `Insert` repeats | both | — |
| [Lock focus at the centre of the frame](#free-camera-and-photo-mode) | Camera › Photos, `F5` | both | autofocus, blur off |
| [Place up to 32 lights](settings-gallery.md#placed-lights) | Graphics › Lighting · `F3` | both | enabled, no lights placed |
| [Sun rays, light beams and motion blur](#lighting-and-colour) | Graphics › Sky and weather, Effects | both | 0% |
| [Live fog](settings-gallery.md#lighting) | Graphics › Sky and weather | both | 100% |
| [Scenery lighting, bloom and clouds](settings-menu/graphics.md#sky-and-weather) | Graphics › Sky and weather, Effects | both | game or palette mod defaults, restart to apply |
| [Vignette, film grain and chromatic aberration](#lighting-and-colour) | Graphics › Effects | both | 0%, SDR only |
| [Inventory camera](settings-gallery.md#inventory-camera): frames the item under the cursor on Link | Game › Inventory | both | off |
| [Try on armor](settings-gallery.md#try-on-armor) before you equip it | Game › Inventory | both | off |
| [Move and stretch the inventory's panels](settings-gallery.md#inventory-layout) with the mouse | Game › Inventory › Layout | both | the game's own |
| [Armor sets](settings-gallery.md#armor-sets): save up to 50 outfits, nine on a key | Game › Gear; `F4` / `F2` | both | off |
| [Western button layout](settings-gallery.md#button-layout) (A on the bottom, attack on the left), also on Keybinds | Controls › Controller | both | auto |
| Xbox and PlayStation button prompts, now with ZGW too | Controls › Controller | both | Nintendo |
| [Gamepad only](settings-gallery.md#gamepad-only): keyboard and mouse ignored while a controller is connected | Controls › Controller | both | off |
| [Draw distance](settings-gallery.md#draw-distance): scenery drawn 1.20×, 1.35× or 1.50× further out | Graphics › Image quality | both | off |
| Exit to Desktop in the game's own pause and title menus | Game › Quality of life | 1.4.3 | off |
| Start menu and desktop shortcuts | Setup | — | both on |
| [First-person camera](settings-gallery.md#first-person-camera): field of view, eye position, hide Link | Camera › Game camera | both | off |
| [Flowing garments](settings-gallery.md#mods) (cloth speed above 30 fps is always fixed) | Mods › Installed mods › Built-in fixes | 1.4.3 | off |
| [Menu themes, custom colours, palettes and font](settings-gallery.md#menu-themes), menu language | System › Menu look, Language | both | black pyramid, game language |
| Mouse capture: free the cursor while playing with a gamepad | Controls › Mouse | both | on (captured) |
| [DualSense adaptive triggers, lightbar colour, battery level](settings-gallery.md#controls) | Controls › Controller | both | off |
| [TKMM mod options](companion.md#mod-options) and [loose-folder mods](mods.md) | Mods or Companion → Mods | both | the mod's defaults |
| [Community benchmark](benchmarks.md#community-performance) | Graphics › Frame rate; `Ctrl+F11` | both | — |
| [Problem reports](tester-guide.md#save-a-problem-report): screenshot, log and settings with optional 20-second video | System › Problem reports; `Ctrl+F8` | both | recorder off |
| Device-matched first-start preset, *Recommended for this PC* | Setup or Start | both | detected |
| Save backups: commit and start-up snapshots | Game › Saves | both | 3 and 10 kept |
| Mute and frame cap in the background | System › Sound, Graphics › Frame rate | both | mute on, cap off |
| Hide the red quest icon in speech bubbles | Game › Quality of life | both | off |
| [Brazilian Portuguese game text](mods.md#archive-load-order), imported from your 1.4.3 files | System › Language | 1.2.1 | — |
| [Import ZIP, 7z or RAR texture packs](#texture-packs) | Mods › Texture packs | both | no pack installed |
| [Texture heap up to 16384 MiB](mods.md#hd-texture-packs) for large packs | Mods › Texture packs | both | 0 |
| [Menu background, fit, darkening and blur](#menu-themes-and-backgrounds) | System › Menu look | both | off |
| [Master volume up to 200%](settings-gallery.md#master-volume) | System › Sound | both | 100% |
| [Custom resolution and exact render scale](settings-gallery.md#screen) | Graphics › Screen, Image quality | both | 1920×1080, game scale |
| [Window mode](settings-gallery.md#window-mode): windowed, borderless or exclusive fullscreen | Graphics › Screen; `F11` | both | windowed |
| One borderless window over all monitors, or the ones you choose (Windows) | Graphics › Screen | both | off |
| [SDR and HDR Chroma](settings-gallery.md#color) | Graphics › Color | both | 100% |
| [Camera paths and depth of field](settings-gallery.md#camera) | Camera › Camera paths, Photos | both | blur off |
| [Photo tools](settings-gallery.md#take-photos): self-timer, framing guides, photo shapes, saved views, a camera that follows Link | Camera › Photos, Free camera | both | off |
| [Descend](#quality-of-life-and-the-ports-fixes): aim downward or see which mod blocks it | Game › Quality of life | both | on |
| [Update from inside the game](install.md#updating), automatic updates | System › General (Windows) | both | manual |
| [Changed-files-only updates](install.md#updating), *What's new* list, seconds-long relink | System › General (Windows) | both | — |
| [Mod archives (`.tkcl`) merged by the setup](mods.md#tkmm-archives-tkcl) | `mods\` folder | both | on |
| [Keybinds tab](#controls-and-hotkeys): remapping, screenshot key, colour bypass key, Capture button | Controls › Keybinds | both | — |
| [Hide / show the HUD](#controls-and-hotkeys) at any resolution, hides with the free camera | Controls › Keybinds, Camera › Free camera | both | on (F12) |
| Frame rate limit: the usual rates (72 and 80 included), the monitor's rate or an exact typed rate (30–360 fps; 240 at most without frame generation), or uncapped | Graphics › Frame rate | both | 60 |
| [Coordinates feed](#zgw-mod-support) for the companion map | Companion › Live map | both | off |
| [Cursor key](#controls-and-hotkeys) (F9) and *Restart now* | Controls › Keybinds, bottom row | both | on |
| [Unlimited amiibo, rare-drop selector](#amiibo) | Game › Amiibo | both | off |
| [Autobuild share codes](autobuild-codes.md): paste a code or add a `.cai` file to your History, copy a card as a code | Game › Autobuild | both | — |
| [Durability numbers](#quality-of-life-and-the-ports-fixes) | Game › Gear | both | off |
| [Weapon durability](settings-gallery.md#weapon-durability): 1× to 10× | Game › Gear | both | 1× |
| [Sound mutes](#quality-of-life-and-the-ports-fixes): pickup chime, talk cue, A-button cues, pouch full, dialogue clicks, hearts refilling, hearts lost | System › Sound | both | off |
| [Hide item sparkle](#quality-of-life-and-the-ports-fixes) | Game › Quality of life | both | off |
| [Hide pickup popups and single HUD elements](settings-gallery.md#hide-pickup-popups) | Game › HUD | both | off |
| [Graphics presets](#graphics-suite) from *Potato* to *Savage* and for PC handhelds, with a way back to your own settings; *Use less RAM* | Graphics › Screen | both | off |
| [DLSS models M and L](#graphics-suite) | Graphics › Image quality | both | — |
| [Colour grading](#graphics-suite): curves, 10-bit SDR, `.cube` LUTs | Graphics › Color | both | off |
| [Colour ranges](settings-gallery.md#change-one-colour-at-a-time) and [split toning](settings-gallery.md#split-toning) | Graphics › Color | both | neutral, SDR only |
| [Ambient occlusion, reflections and GI](#graphics-suite) | Graphics › Lighting | both | off |
| [Color-vision filters, debanding, screen filters](#graphics-suite) (CRT, handheld LCD, pixelate, red/cyan 3D) | Graphics › Color, Effects | both | off |
| [Distance fade](#graphics-suite): distant objects blend in instead of popping up | Graphics › Image quality | both | off |
| [SMAA, SSAA, MSAA 2x/4x/8x](#graphics-suite) | Graphics › Image quality | both | off |
| [Cel shading toggle](#graphics-suite) | Graphics › Cel shading | both | on (the game's look) |
| [Resolution, shadow and grass range options](#graphics-suite), memory-guarded | Graphics › Screen, Lighting, Image quality | both | the game's own |
| [Travel to a map stamp or pin](settings-gallery.md#travel-to-a-map-stamp) | Game › Quality of life | 1.2.1 | off |
| [Quick fast travel](settings-gallery.md#quick-fast-travel) | Game › Quality of life | both | off |
| [Ragdoll button](settings-gallery.md#ragdoll-button) | Controls › Keybinds | both | no button set |
| [Teleport Link to the free camera](settings-gallery.md#teleport-to-the-camera) | Controls › Keybinds | both | `T` while flying |
| [Free camera and photo mode](#free-camera-and-photo-mode) | Camera › Free camera; Capture button | both | off |
| [Pipeline profiler](#pipeline-profiler) | `F10` (4th mode) | both | off |
| [37 native cheats](#native-cheats) | Game › Cheats | both | off |
| [Ultrahand part limit 128](#quality-of-life-and-the-ports-fixes) | Game › Quality of life | both | on |
| Free Autobuild: missing parts cost no Zonaite | Game › Quality of life | both | off |
| [High-frame-rate fixes](#quality-of-life-and-the-ports-fixes) | `totk.ini` | both | on |
| [ZGW mod support](#zgw-mod-support), converter and Compendium Patcher | Mods › Installed mods | both | — |
| [Hardware ray tracing (experimental)](settings-gallery.md#hardware-ray-tracing) | Graphics › Ray tracing | both, supported GPUs | off · Low / Medium / High |
| [Smooth shadow edges](graphics-suite.md#hardware-ray-tracing-experimental): no staircase on the edges of sun and moon shadows | Graphics › Ray tracing | both, with ray tracing | off |
| [Pause the world](controls.md#free-camera) and fly the camera around the moment | Camera › Free camera, Controls › Keybinds | both | no key set |
| [Lock on to a character, orbit, recorded flights](controls.md#free-camera), stop at walls | Camera › Free camera, Camera paths | both | off |
| [Animations and poses for Link](settings-menu/camera.md#poses) | Camera › Poses | both | — |
| [Look presets](menu.md#look-presets): save, share, switch by day, night and place | Graphics › Look presets | both | off |
| [Shader manager](menu.md#shader-manager): leave groups of the game's shaders out of the picture | Graphics › Shader manager | both | all drawn |
| [Volumetric fog, sky and environment color](settings-menu/graphics.md#sky-and-weather) | Graphics › Sky and weather | both | off |
| [Strength and color of the game's own lamps, torches and fires](settings-menu/graphics.md#sky-and-weather) | Graphics › Sky and weather | both | 100 %, game colors |
| [Wet surfaces](graphics-suite.md#wet-surfaces) and [realistic water](graphics-suite.md#realistic-water) | Graphics › Sky and weather | both | off |
| [Particles](settings-menu/graphics.md#particles): fireflies, leaves, embers, snow, drops on the lens | Graphics › Particles | both | off |
| [Actor randomizer](randomizer.md): other enemies, items and sizes from a seed | Game › Cheats | both | off |
| [Speeds, stamina, gravity, moon jump and Link's size](settings-menu/game.md#cheats) | Game › Cheats | both | the game's own |
| [Majora's Mask everywhere, animals ignore Link](settings-menu/game.md#cheats) | Game › Cheats | both | off |
| [Dye an outfit](settings-menu/game.md#gear), also ZGW's | Game › Gear | both | the game's own |
| [Auto-attach to arrows](settings-menu/game.md#gear), hide fused items | Game › Gear | both | off |
| [Teleport to coordinates and saved places](settings-menu/game.md#teleport) | Game › Teleport | both | — |
| [Enemy health, damage per second, stamina and an actor list](settings-menu/game.md#hud) | Game › HUD, Actors | both | off |
| [Bigger dream home](mods.md#bigger-dream-home): 32 rooms | Game › Quality of life | both | off |
| [Room for 100 weapons, bows and shields](mods.md#room-for-100-weapons-bows-and-shields) | Game › Gear | both | off |
| [ZGW chests on the game's map](settings-menu/game.md#quality-of-life) | Game › Quality of life | both, ZGW | off |
| [Map hints](settings-menu/game.md#quality-of-life): Koroks, shrines, caves and more you have not found, on the Purah Pad's map | Game › Quality of life | both | off |
| [Koroks and shrines for the sensor](settings.md#sensor_koroks): it reacts to those you have not found, beside your own target | Game › Quality of life | both | off |
| [Mirrored world](settings-menu/game.md#quality-of-life): all of Hyrule left for right | Game › Quality of life | both | off |
| [Start settings, safe start and a new look](companion.md) | Companion → Play | both | — |

[Browse every tab with screenshots](settings-gallery.md) · [Look up a setting by name](settings-menu.md)

## TotK Companion

Open **F1 → Companion → Open the Companion** while playing, or launch **TotK Companion** from
the Windows Start menu or Linux applications menu with the game closed. [See the menu](settings-gallery.md#totk-companion).

- **[Saves](companion.md#save-manager)** shows slots and backups while you play. Close the game to create a named
  backup, restore one, import a folder or ZIP, export a ZIP or [edit a save](companion.md#edit-a-save).
  Choose **Back up and save** to save changes. Restoring that backup restores all slots for that user.
- **[Mods](companion.md#mods)** accepts ZIP, 7z, RAR and TKMM `.tkcl` files. Browse GameBanana or open Nexus Mods
  for manual downloads. For a TKMM archive with [mod options](companion.md#mod-options), choose **Options…**
  and **Save options**. Setup merges your choices at the next start. **Put back** recovers a removed mod.
- **[Compendium](companion.md#compendium)** builds a searchable map from your own files. Pick a save to see regional
  changes and turn on **Hide done** to find remaining chests and Koroks. Choose **Temples** for
  [temple and Hyrule Castle floors](companion.md#temple-and-castle-floors). Replay
  **Hero's Path** at 1× to 200×, check quests or look up outfits. Live tracking requests coordinates temporarily
  and leaves your feed setting unchanged.
- **[Report a problem](../README.md#reporting-a-problem)** lets you inspect the files before creating a ZIP.

## Texture packs

Open **F1 → Mods → Texture packs → Get it on Nexus Mods** and download the full HDPacks 4K archive.
Choose **Import a downloaded pack**, select the ZIP, 7z or RAR file and restart. Allow 8.1 GiB free for HDPacks v1.0.
Leave **Extra texture heap** at **0** with ZGW on game 1.2.1 or 1.4.3.

Other mods win texture conflicts. Check the overridden file count on **Texture packs** and the mod names on **Mods**.
To play without a pack, switch it off and restart. [Screenshot](settings-gallery.md#texture-packs) ·
[Installation and troubleshooting](mods.md#hd-texture-packs)

## Menu themes and backgrounds

Pick a colour theme under **F1 → System → Menu look → Menu theme**: Default (the black pyramid: charcoal stone on royal blue
with gold), Zonai, Sheikah, Blood Moon, Light, Ryan Keijzer or Custom. It changes at once and stays after a restart.
**Custom** lets you pick each of the ten menu colours, save and load palettes (`menu-presets\`) and choose a menu font
from the `fonts` folder. [See them side by side](settings-gallery.md#menu-themes)

Put a PNG, JPG, BMP or TGA in `backgrounds` beside `totk.exe`. Open **F1 → System → Menu look**, select **Reload list**,
then choose **Background image**. Adjust **Fit**, **Darken** and **Blur** while the menu is open.
Choose **Off** to see the game behind the menu again. [See the controls](settings-gallery.md#menu-backgrounds)

## Lighting and colour

**Place a light with F3.** Stand where you want the light or move the free camera there for a floating
light. Press **F3** again at that spot to remove it. Lights stay in place after a restart. Up to 32 fit. Change a
light’s colour, brightness and reach, or make it a spotlight and aim it, under [Graphics → Placed lights](settings-gallery.md#placed-lights).

Open **F1 → Graphics → Sky and weather**. Try **Sun rays** looking toward the sun through trees, or **Light beams**
to see shafts of light even with the sun outside the frame. **Motion blur** on **Effects** softens the passing scenery when
you turn the camera while keeping characters sharp. All three start at 0%.

For a clearer view, lower **Fog** on the same page. The change is immediate. The page also has volumetric fog, sky and
environment color, wet ground and water. [See every setting](settings-menu/graphics.md#sky-and-weather).

Under **Graphics → Effects**, add a vignette for darker corners, moving film grain or chromatic aberration for
colour fringes. These SDR effects range from 0% (off) to 100% and leave the HUD and menus clean.

Existing lighting options also benefit. XeGTAO and contact shadows follow the game's surface shading. Screen-space
GI blends several frames to reduce speckling. Reflections use the surrounding scene when an object leaves the
screen. Water keeps the game's own reflections. [Graphics guide](graphics-suite.md)

Cloth, hair and ZGW's body physics move the same at any frame rate, on game 1.2.1 and 1.4.3.
The separate **Flowing garments** option still requires game 1.4.3.

## Graphics suite

While DLSS, FSR 3.1 or FSR 4 upscales the scene, the game holds dynamic resolution at 100% of the
selected input size. You can leave **Dynamic resolution** on without the picture shaking in DLSS. [Image quality settings](menu.md#image-quality)

<details>
<summary>Graphics options and costs</summary>

These passes sit at the scene stage, before the HUD is drawn, so the interface keeps its own colour and only the
game's picture changes. [Performance](benchmarks.md) lists the costs.

- **Colour grading:** Game / Filmic / AgX curves, 10-bit SDR output with dither, `.cube` 3D LUTs and clarity.
- **Ambient occlusion:** full-resolution XeGTAO with a depth-aware denoise, or half resolution for a little over half the cost.
- **Screen-space reflections and GI:** Hi-Z reflections and multi-bounce GI at half resolution with an A-Trous denoiser.
- **Anti-aliasing and upscaling:** SMAA 1x before the HUD, a Catmull-Rom / Lanczos-3 SSAA downscaler, true Vulkan MSAA 2x/4x/8x, and DLSS models M and L in the DLSS preset selector.
  The upstream DLSS / FSR / DLAA upscalers still run the display path.
- **Cel shading toggle:** live switch on the Cel shading page to swap cel-shaded character/gear shaders for smooth PBR shading.
- **Resolution and shadows:** output resolution, render scale, dynamic resolution, shadow map size and reach, grass
  range, each guarded so a combination that would exhaust the game's memory is clamped instead of crashing.
- **HDR and 10-bit output,** with the menu and HUD kept at their own brightness.
- **Experimental ray tracing** adds contact detail to sun shadows and lets objects cast shadows from placed lights.
  Medium adds ambient occlusion and sky visibility. High adds bounced sunlight. [Settings and GPU costs](graphics-suite.md#hardware-ray-tracing-experimental)

Every option, its cost and its caveats: [docs/graphics-suite.md](graphics-suite.md).

<p>
<img src="images/tabs/lighting.png" width="420" alt="The Lighting page: shadows, ambient occlusion and reflections">
<img src="images/tabs/image-quality.png" width="420" alt="The Image quality page: the 3D scene upscaler, render scale and anti-aliasing, with MSAA's measured cost">
</p>

</details>

## First-person camera

Turn on **F1 → Camera → Game camera → First-person camera** on game 1.2.1 or 1.4.3. The camera sits at Link's eyes while you walk, ride,
climb, swim, glide or lock on, and Link's body is hidden. The normal camera comes back for bow aim, the Purah Pad
scope, dialogue, menus, cutscenes and the free camera. Field of view (75° by default) and eye height and distance are
sliders under it. [Screenshot](settings-gallery.md#first-person-camera)

## Inventory camera

Turn on **F1 → Game → Inventory → Inventory camera** (game 1.2.1 or 1.4.3, off by default) to frame the highlighted equipment.
The camera centres weapons, bows and shields and adjusts the framing to their size. Armour moves the view to the
head, torso or legs according to the selected piece. **L3**
(Left Ctrl) switches between the item's shot and the whole of Link. The camera also moves on its own after *Show item
after* seconds (10 by default), and *Camera glide time* sets how smoothly it moves.
[Settings](settings-gallery.md#inventory-camera)

## Free camera and photo mode

**[Teleport to the camera](settings-gallery.md#teleport-to-the-camera).** Fly close to the ground
and press **T** or hold **ZL + ZR** and press the bottom face button. Link appears at the camera's height
and the free camera switches off. Teleporting from high up can cause fall damage.

**Focus lock.** Enable depth of field, centre your subject and press **F5** or choose **Measure focus distance**.
Focus switches to Manual and holds that distance while you move. Measure again for a new subject, type a distance,
or select **Reset focus distance** for 8 m. Choose Auto to resume autofocus. Rebind F5 or assign a controller
combination on **Controls → Keybinds**.

Orbit, Dutch roll, live field of view, hide-HUD, slow motion that keeps the game's physics sane, a keyframe path
recorder and bokeh depth of field. The game keeps running while you use it. Controls:
[docs/controls.md](controls.md#free-camera).

<img src="images/tabs/free-camera.png" width="640" alt="The Free camera page: the switch, framing guides, lens and flying settings">

## Pipeline profiler

44 GPU/CPU timers across 11 groups as the fourth `F10` overlay mode, with per-option and per-pass timings, a pinned
baseline and CSV export, so you can measure the options on your own card.

## The settings menu

<details>
<summary>Menu navigation and row labels</summary>

Press **F1** during play or on the loading screen. The game keeps running while the menu is open.
Press **Ctrl+F** and type a setting, a shortcut or a phrase like `photo mode`. **Enter** opens the
first match. [See the search results](settings-gallery.md#find-a-setting).

Use **Q / E** or **LB / RB** to change tab and **PgUp / PgDn** or **LT / RT** to change page. Each page remembers the last
row you selected.

| Tab | Pages |
|---|---|
| Start | the recommended preset, common settings and everything you changed |
| Graphics | Screen, Frame rate, Image quality, Cel shading, Lighting, Placed lights, Ray tracing, Sky and weather, Particles, Effects, Color, Look presets, Shader manager |
| Game | Quality of life, Teleport, Gear, Inventory, HUD, Saves, Cheats, Amiibo, Autobuild, Actors |
| Online | Room, Players, You, Voice chat, Playing together, Trading, Connection |
| Controls | Controller, Motion and rumble, Mouse, Wheels and map, Keybinds |
| Camera | Game camera, Free camera, Camera paths, Photos, Poses |
| Mods | Installed mods, ZGW patches, Texture packs |
| Companion | Companion app, Live map |
| System | Sound, Language, Menu look, General, Problem reports, Advanced |

The description below the rows explains the selected setting; press **Y** or choose **More** for the rest. A dot marks a
setting you changed, and **X** sets it back. Hold **H** or press the right stick to put the menu aside and look at the game.
Click a slider value, type a number and press **Enter** to keep it. **Esc** or **B** takes you back.

For a row with more than two choices, press **A** or **Enter** to open the list. Move with the D-pad
or arrow keys and press **A** to select a value. **Back to the game** closes the menu; changes are saved to `totk.ini`.

More: what each tab is for in [docs/menu.md](menu.md); every row with the ini key it writes, one page per tab,
in [docs/settings-menu.md](settings-menu.md), generated from the source. The screenshots show the menu over black, without a game frame.

</details>

## Native cheats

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
effect has one row. Details: [docs/cheats-native.md](cheats-native.md); mod cheat files: [docs/cheats.md](cheats.md).

![Native cheats on game 1.2.1](images/tabs/cheats.png)

</details>

## Controls and hotkeys

The **Keybinds** page (*Controls*) holds every port hotkey and the Switch button remapping,
warns about conflicts, resets to defaults and lists the fixed shortcuts.

- **Screenshot key:** saves the next frame as a PNG in `screenshots` next to `totk.exe`.
- **Hide / show HUD key (F12):** hides or shows hearts, the minimap, icons and text for a clean screenshot, with or
  without the free camera, at any game resolution; a gamepad button or combo can do the same, Home included. The
  inventory and map menus stay whole while the HUD is hidden. The HUD also hides on its own while the free camera is
  on (on by default). [Before and after](settings-gallery.md#hide-the-hud)
- **Colour grade bypass key:** switches the colour grade off and on while playing, to compare.
- **Button layout:** Nintendo, Xbox or Western face-button positions, on *Controls › Controller*. Western puts A on the bottom and attack on the left (X on Xbox, □ on PlayStation); remapped face buttons
  follow the layout. [Picture](settings-gallery.md#button-layout)
- **Gamepad only:** while a controller is connected, the keyboard and mouse no longer reach the game (off by default).
- **Capture button:** the Pro Controller's Capture button (Share on an Xbox Series pad, mute on a DualSense) toggles
  the free camera by default.
- **Cursor key (F9):** frees the mouse cursor without opening the menu, so the mouse can go to another window.
- **DualSense (PS5):** adaptive trigger resistance (off by default; the bow's draw on ZR, lighter shield resistance on
  ZL) with a strength slider, the lightbar colour, and the battery level on *Controls › Controller*. Other controllers are
  unaffected.
- **Restart now:** a button at the bottom of every page once a changed setting needs a restart.
- **Frame rate limit:** a list on *Graphics › Frame rate* with the usual rates (72 and 80 fps included) and the monitor's
  rate, and an *Exact frame rate* box under it that takes any rate from 30 to 360 fps (240 at most without frame generation).

Every binding: [docs/controls.md](controls.md).

<img src="images/tabs/keybinds.png" width="640" alt="The Keybinds page: screenshot button and key, free camera combo, teleport to camera and F12 hide / show HUD shortcuts">

## Amiibo

Both are off by default and need no mod cheat or data mod, so they work beside ZGW, on 1.2.1 and 1.4.3.

- **Unlimited amiibo:** scan the same amiibo again the same day.
- **Rare drops:** *Normal* keeps the game's roll, *Guaranteed* gives the rare drop every time, *Fabrics only* gives the
  amiibo's paraglider fabric until you own it.

## Quality of life and the port's fixes

- **Descend,** built in and on by default (game 1.2.1 and 1.4.3): while aiming Ascend, press [Left stick click](controls.md#descend-with-remapped-controls) to aim
  down. A green marker shows where Link comes out under the roof, floor or ground he stands on, and A takes him there
  through Ascend's own preview, or down to the Depths where a route leads there. *Game › Quality of life* switches it.
  A greyed-out Descend row names the conflicting mod. [See an example](settings-gallery.md#descend-conflicts).
  Based on [Ultimate Ascend](https://gamebanana.com/mods/734679) (MIT).
- **Unlimited Ultrahand parts** (*Game › Quality of life*): the part limit raised from 21 to 128 (on by default).
- **More dropped items** (*Game › Quality of life*, off by default): what you drop stays on the ground until 63
  materials, and 63 weapons, bows and shields, lie there. The game keeps 21 of each and lets the oldest vanish.
- **[Armor browser](inventory-plus.md)** (*Game › Inventory*) and **Durability numbers** (*Game › Gear*, off by default and hidden with infinite durability enabled: shows the hovered weapon's, bow's or shield's remaining uses above the D-pad quick-select frame, hidden while sliding).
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
<img src="images/tabs/quality-of-life.png" width="420" alt="The Quality of life page: travel, building, menus and less clutter">
<img src="images/tabs/sound.png" width="420" alt="Master volume and individual sound controls on the Sound page">
</p>

## ZGW mod support

Put `ZGW-1.0.8.tkcl` in `mods\` and start the game. Use a merge for your game update.
[Install ZGW, convert a TKMM export or set up the live map](zgw.md#player-guide).

ZGW’s menus and edited dialogue appear in English in every game language. Unchanged lines stay in your
selected language, including [Brazilian Portuguese imported on game 1.2.1](mods.md#archive-load-order).
Let setup merge the messages at the next start.

## Also included

It has HDR10, ultrawide display support, anisotropic filtering, gyro and rumble, keyboard and mouse controls,
surround sound, a 12-language setup and menu, shader preparation, [mods](mods.md) and [cheat files](cheats.md).
Upscaling options include FSR 1, FSR 3.1, FSR 4 and DLSS, with DLAA for native resolution.
[Linux availability differs](install.md#linux-experimental).

## Known limitations

- **Hardware ray tracing is experimental.** The controls appear only on GPUs that support ray queries.
  The published timing tests cover two scenes on one GPU. Start with Low and check frame times on your own system.
  [What still needs testing](../ROADMAP.md#ray-tracing)
- **The graphics suite costs frame time.** Turn on what you use, one option at a time.
- **The game's memory is a hard limit.** A high `output_res` with high `shadow_res`/`shadow_scale` and a large
  `grass_range` can exhaust the memory the game boots with. The port clamps those combinations so they degrade instead
  of crashing, but the limit is real.
- **Native cheats:** all 37 work on 1.2.1 and 1.4.3. Game 1.1.0 lacks the required patches.
- **ZGW is per game update.** A merge made for one update will not load on another; `tools/zgw` detects and warns.
- **ZGW's mimics work on game 1.4.3 since v1.3.5.6** (the ambush crash, and before that the closed chests, are fixed;
  1.2.1 unchanged).
