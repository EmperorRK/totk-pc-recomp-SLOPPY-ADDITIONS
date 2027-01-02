# The in-game menu

`F1` opens the port's own settings menu. It is an overlay drawn over the game, not part of TotK, so it works on the
loading screen as well as in play.

The tabs are along the top, the tab's pages down the left with the page's settings beside them, and the game stays in
view next to the panel, so a graphics setting shows what it does while you change it. `LB`/`RB` or `Q`/`E` change tab,
`LT`/`RT` or `PgUp`/`PgDn` change page. Each tab remembers its page, and each page the row it was left on.

**The description** of the row under the cursor stands below the rows: its first sentence, and the rest after `Y` or
**More**. It also names the default and says when a setting needs a restart. Hold `RS` (press the right stick) or `H` to
put the menu aside: the game fills the window, and left and right still change the row you were on.

**Start** has the recommended preset for this PC, the settings people change most, and **Changed by you**: every setting
away from its default. `X` or **Set back** returns the row under the cursor to its default. A dot marks a changed row, and
a number beside a page counts them.

**New after an update.** A small red dot after the name marks a setting the update added, or one that got other choices or
another default; its description says which. The page and the tab it is on have the dot too, and so has a folded group. Once
a row has been in view for a second it counts as seen: the page and the tab stop counting it, and its own dot goes when you
turn the page or close the menu. Skipped versions count too. A new install marks nothing, and neither does the first
version that has these dots. The settings you have seen are listed in `seen-settings.txt` next to `totk.exe`; without that
file all count as seen. Buttons and pages without a setting in `totk.ini` get no dot.

**Finding a setting.** Press `Ctrl+F` or click **Find a setting** at the top right and type a few letters. The results are
the settings themselves, under the page each is on, so you can change one right there. The search takes words in any
order, the start of a word, small typos (`frmae rate`) and common names that are not in the label (`fps`, `vsync`, `dlss`,
`photo mode`, `F6`). `Enter` goes to the first result; `Esc` clears the field.

**Fine-tuning is folded away.** A heading with an arrow, such as *Tone* under Color, holds settings most people leave
alone; open it with `A`, `Enter` or a click. A setting that only works while another one is on shows under that one,
indented, once it is on.

On a **selector** with more than two choices, press `A` or `Enter` or click the row to open the list. Move with the
D-pad or arrow keys, then press `A` or `Enter` to choose. Press `Esc` to close the list and stay in the menu. You can
also step through the choices with left and right on the row itself.

To set a **slider** precisely, focus the row and start typing, or click the value. `Enter`, a click elsewhere or moving to
another row applies the number, and `Esc` keeps the old value; or drag its track with the mouse. Screen also accepts a
custom window size and game resolution, and Image quality an exact 3D render scale. A name, such as an armor set's, is
only taken with `Enter`, `A` or a click on its row.

The description carries a note when it matters:

| Note | Meaning |
|---|---|
| `Needs a restart` | Read once at start. Changing it does nothing until the game restarts. |
| `set by environment variable` | A `TOTK_*` environment variable is overriding `totk.ini`, so the row is greyed out and cannot be changed here. This also happens under scripted runs, which set many of them. |

**Back to the game** is at the bottom right of every page. Once a changed setting needs a restart, the bottom line says how
many do and **Restart now** appears beside it: it closes the game and starts it again with the same command line.
**Quit the game** is the last row of Start. Both ask first, and progress since the last save is lost. The game keeps
running behind the menu.

## The pages

[Every row and default](settings-menu.md)

| Tab | Page | Holds |
|---|---|---|
| Start | | the recommended preset, common settings, everything you changed, quitting the game |
| Graphics | **Screen** | window, presentation, graphics card, game resolution, picture shape, HDR output |
| | **Frame rate** | frame-rate limit, frame generation, frame queue, Low Latency, background frame rate, the on-screen counter, the benchmark |
| | **Image quality** | the 3D scene upscaler and render scale, anti-aliasing, supersampling, texture filtering, draw distance, grass range, console mode |
| | **Cel shading** | cel shading, eye highlights and the material kinds |
| | **Lighting** | shadows, ambient occlusion, bounce light, reflections, placed lights, radiant armor |
| | **Placed lights** | lamps and spotlights you set down in the world |
| | **Ray tracing** | the ray tracing level and its parts |
| | **Sky and weather** | day, night and cave brightness, sun rays, fog, clouds |
| | **Particles** | fireflies, butterflies, leaves, ash and embers, snow, drops on the lens, dripping edges, placed particles |
| | **Effects** | bloom, lens flare, motion blur, vignette, grain, chromatic aberration |
| | **Color** | colour profile, LUT and the colour grading (see below) |
| Game | **Quality of life** | fast travel, Descend, walking speed, Ultrahand parts, Free Autobuild, quick menus, item sparkle |
| | **Gear** | weapon durability, set bonus, saved outfits |
| | **Inventory** | [Inventory+](inventory-plus.md): try-on, layouts, the item camera, the armour browser |
| | **HUD** | which parts of the HUD and which popups show, HUD width |
| | **Saves** | quick save and load, save backups, play time |
| | **Cheats** | time and weather, the spawner, the randomizer, the port's own switches, then the cheats from enabled mods |
| | **Amiibo**, **Autobuild** | the amiibo browser and scanning; shared Zonai builds ([autobuild-codes.md](autobuild-codes.md)) |
| Controls | **Controller**, **Motion and rumble**, **Mouse** | layout, prompts, sticks, DualSense; gyro and vibration; mouse camera and pointer |
| | **Wheels and map** | Ultrahand rotation and distance, the weapon and quick-menu wheels, map zoom |
| | **Keybinds** | port hotkeys, fixed shortcuts and Switch button remapping |
| Camera | **Game camera**, **Free camera**, **Photos** | field of view and first person; the free camera and its film tools; screenshots and depth of field |
| Mods | **Installed mods**, **Texture packs** | the mod list with each mod's options and the port's own fixes; texture packs and their import |
| Companion | **Companion app**, **Live map** | opens [TotK Companion](companion.md) on each of its pages; Link's coordinates and their feed |
| System | **Sound**, **Language**, **Menu look** | volume, device and cue mutes; game and menu language; theme, font and background picture |
| | **General**, **Problem reports**, **Advanced** | updates, Discord, version; reports and logs; scheduling, shaders, memory and diagnostics |

## Screen

**Recommended for this PC** (on Start) opens the list of device presets; its description lists every value the preset for this
computer would set, with the current one in brackets. **Window:** Window mode (windowed / borderless / exclusive fullscreen), Window size, Presentation (mailbox / FIFO
/ immediate / adaptive), Graphics card. **Picture:** Game resolution, Picture shape, Movie shape, Scaling to the window (FSR 1
/ bilinear), FSR sharpness. **HDR:** HDR output; its brightness rows show while it is on.

## Frame rate

Frame rate limit (the usual rates, the monitor's rate or an exact typed rate from 30 to 360, or uncapped), Frame
generation, Frame queue, Low Latency, Frame rate in the background. **On-screen
counter:** the overlay (cycles `off → fps → full → pipeline` on `F10`) and, with the overlay on `pipeline`, the
profiler view, *Pin profiler baseline* and *Export pipeline CSV*; then the community benchmark (`Ctrl+F11`).

## Image quality

**Upscaling:** the scene upscaler, DLSS model, character trails, fixed exposure, particles after DLAA, 3D render
scale and Dynamic resolution. **Smooth edges** ends with what MSAA costs, because that is the one setting here that
can halve a frame rate: at 3840x2160 it was measured at **8.5 ms of a 20.7 ms frame**, 56 % of everything the custom
stack adds, and 8x with supersampled shading took the same scene from 52.3 to 33.6 fps. It holds SMAA, hardware
MSAA and its shading mode, the game's own FXAA and the downscale filter. **Textures and distance:** Texture filtering,
LOD bias, Draw distance (off, 1.20×, 1.35×, 1.50×; restart), Grass range, Console mode (docked / handheld).

**Dynamic resolution** normally lets the game lower the scene resolution under load. While DLSS, FSR 3.1
or FSR 4 upscales the scene, the game keeps it at 100% of the selected input size even if the switch is on.
This keeps the input steady without changing your output resolution.

## Lighting

Open **F1 → Graphics → Lighting** to adjust shadows, ambient occlusion, screen-space reflections and global illumination.
[All Lighting rows and defaults](settings-menu/graphics.md#lighting)

- **[Placed lights](settings-gallery.md#placed-lights)** have a page of their own: lamps and spotlights with any colour,
  placed with **F3** and changed while you watch. Rebind the key or assign a controller shortcut in **Keybinds**.

## Sky and weather

- **Sun rays** and **Light beams** start off.
- **Fog** changes haze immediately, including in caves and under water.
  The brightness rows apply after restart. For brighter caves without changing daylight,
  raise **Cave light**.
- **Clouds** changes cover, opacity, size, speed and height after restart. Set **Cloud speed** to 0%
  to stop the clouds, or turn on **Higher clouds** to raise the cloud layer.

## Ray tracing

**Hardware ray tracing (experimental)** is off by default and shown only on a graphics card with ray tracing. Its
row picks a level: **Low** gives sun shadows contact detail and placed lights real shadows, **Medium** adds ambient
occlusion and dims places the sky does not reach, **High** adds light that bounces off sunlit surfaces. Turning it
on needs a restart; after that the levels switch at once. The rows under it change the parts one by one.
[What it does and what is still open](graphics-suite.md#hardware-ray-tracing-experimental).

A fixed shadow map and the grass range share one heap budget — see
[graphics-suite.md](graphics-suite.md#settings) for the ceiling and what happens when a pair does not fit.

## Effects and Color

**Lens and film** (on Effects) has three SDR controls. Vignette darkens corners, Film grain adds moving texture and
Chromatic aberration separates colours near the edges. Each starts at 0% and goes up to 100%.

**Color** holds the scene-stage colour grading. The grade rows follow the output: with HDR
off the page shows the SDR grade, with HDR on (`hdr = 1`) the HDR grade, so a label such as "Contrast" or "Gamma"
appears once and acts on the output in use. The SDR and HDR values are separate ini keys (`color_sdr_*`,
`color_hdr_*`), kept while the other output is shown.

The page opens with the **Color profile**: one list of the built-in presets (Lulu Preset and Nostalgic Daydream among
them), the eight looks Setup puts in `color-presets/` (Hyrule Vivid, Cinematic, Golden Hour, Nordic Matte, Storybook,
Bleach Bypass, Twilight, Noir) and your own files in that folder. Below it are the `.cube` LUT (read from `color-luts/`) with its strength, and **Compare with
the game's colors**. **Basics** has exposure, contrast, saturation, brightness and temperature. **Your presets** saves the
current values as a preset of your own, copies SDR grading to HDR and resets the profile. The folded groups hold
the fine-tuning: Tone (curve, black and white point, pivot, shadows, highlights, gamma), Color balance (vibrance, chroma,
hue, gains, monochrome), One color at a time, Split toning and fade, Clarity (SDR only), Automatic correction, and Output
(SDR depth, dither, LUT interpolation and the live state of the grade).

## Look presets

A look preset is a text file with your picture settings: color, light, fog, depth of field and effects. It lives in
`look-presets/` next to `totk.exe`, holds only what differs from the defaults, and works on another PC as it is, so you can
send it to a friend. Resolution, upscaling, HDR brightness and settings that need a restart are not part of it.
A preset that uses a `.cube` LUT names the file; send that file along.

- **Load a preset** makes it your own settings. What you had before is kept as the preset `before last load`.
- **Save as a new preset**, **Save under a name** and **Save over** write your settings as they are now.
- **Include the weather** also saves and sets the forced weather and the Blood Moon sky.

**Switch presets by themselves** uses a preset per time of day and place: day and night on the surface with the hours they
start and a fade, and the sky, the Depths, caves and shrines. A place without a preset uses the fallback, and without a
fallback your own settings. **Link is** and **Preset in use** show what the game reports and the mix on screen. Numbers
fade; a choice such as a tone curve changes once, halfway.

Your own settings are never touched by this. The menu keeps showing them, says when a preset covers one, and turning the
switch off brings them all back. To change a preset, set **Show now** to *Your own settings*, load the preset, change what
you like and save over it.

For developers: a picture setting joins presets by writing `LOOK` instead of `LIVE` in its row of
`runtime/cfg_table.c`. A range fades, a list switches.

## Shader manager

**F1 › Graphics › Shader manager** takes groups of the game's own shaders out of the picture while you play: grass, water,
gloom, rain, far lights, lens flare, cel shading and more. It is for screenshots, for curiosity and for
finding out what costs frame rate or causes a glitch. Only the picture changes: Link still swims in invisible water.

Each row says how many shaders of that kind the game files hold and how many of them drew in the last second. The first
look at the page reads the game's shader files, which takes a few seconds. Nothing here is saved: every group is on again
at the next start, and **Turn everything back on** does it at once.

For developers: `runtime/shader_groups.c` names a draw by its code, from the names in the game's own archives, so it needs
no list per game version. Which names make a group is in its `rules` and `effect_rules`; `TOTK_SHADER_CENSUS=5` logs what
draws every five seconds.

## Quality of life, Gear and Saves

Use [Armor sets](settings-gallery.md#armor-sets) to save up to nine outfits. **Set bonus needs**
changes the upgrade requirement after a restart.

Descend and the higher Ultrahand limit are on by default (the limit works on 1.2.1 and 1.4.3). Durability numbers, Hide
item sparkle and Hide quest hint start off. [Bigger dream home](mods.md#bigger-dream-home)
gives the house in Tarrey Town 32 rooms and starts off too. **Saves:** Quick save and load (game 1.4.3, with its `F6` / `F7` keys shown in a row that opens Keybinds), and
*Save commit backups* and *Save boot snapshots*, how many automatic save backups stay in `save-backup` (3 and 10).

| row | what it does |
|---|---|
| Ultrahand part limit | raises Ultrahand's cap from 21 parts to 128. The cap is enforced by five separate gates in the game (attach gate, bond-list cap, safety valve, bind-point reject, overflow walk), all patched together; measured sites are in `recomp/patches-v121.txt`. Off is vanilla. A build past roughly 40 parts is untested |
| More dropped items | what Link drops stays on the ground until 63 materials, and 63 weapons, bows and shields, lie there. The game takes the oldest away past 21 of each. Enemies' drops keep the game's limits. Turned off, what lies over the limit vanishes the next time an item is dropped or picked up. The sites are in `recomp/patches-v121.txt` |
| Durability numbers | while the weapon (right), bow (right while aiming) or shield (left) quick-select is open, draws the hovered item's remaining uses above the selection frame, hidden while the strip slides and shown again once the cursor locks on the next item. The equipped item's count comes live from the durability read hook, and any other hovered item's from GameData by its offset from the equipped slot. Game versions 1.2.1 and 1.4.3; nothing is drawn while infinite durability is on. Off (the default) is the stock strip |
| Descend | While aiming Ascend, press Left stick click to aim down. A greyed-out row explains what prevents it from running and names any mod that replaces it. [Troubleshooting](controls.md#descend-with-remapped-controls) |
| Sparkle on items | Hidden removes the glint on items on the ground after restart. You can still pick them up. |
| Quest hint in speech bubbles | Hidden removes the red quest icon from NPC speech bubbles. |

## Camera

The game's own camera first: **Field of view** and **Keep the 16:9 width**, then **First person** (game 1.2.1 and 1.4.3,
off by default). First person puts the camera at Link's eyes and hides his body; the normal camera returns for bow
aim, the Purah Pad scope, dialogue, menus, cutscenes and the free camera. Its sliders set the field of view (75° by
default), the eye height and how far forward the eye sits. [Screenshot](settings-gallery.md#first-person-camera)

**Item camera** (Game, Inventory; game 1.2.1 and 1.4.3, off by default) centres equipment and frames it by size.
Armour selection moves the view to the head, torso or legs.
**L3** (Left Ctrl) switches between the item's shot and the whole of Link; *Camera glide time*, *Show item after* and
*Show items at once* set how it moves. [Screenshot](settings-gallery.md#inventory-camera)

### Free camera

The camera that leaves Link behind. It has a page of its own on the Camera tab. The bindings and how the camera patch works are in [controls.md](controls.md#free-camera).

**Status and mode.** A live telemetry row (state, position, yaw/pitch/roll, FOV, speed) and *Fly / lock the
view*, which starts the camera and then switches between **Free fly** and **Lock view** without losing the framing. Free
fly takes the game's input so Link stands still while the camera flies; Lock view leaves the camera where it was and
gives the input back. *Leave the free camera* goes back to the game's camera; in play, hold the free camera button for
half a second. Then *Reset camera pose*, which also clears the roll and
FOV overrides.

**Lens and framing.** Roll / Dutch angle (−180° to +180°, D-pad left/right or `1`/`3` by default), reset roll, Live FOV
override (15° to 120°, live on the mouse wheel or D-pad up/down), and Hide game HUD — dropped after tonemapping, so the
menu stays visible. *Framing guides* draw thirds, golden ratio or a centre cross while flying, *Dolly zoom* keeps Link's
size while you zoom, and *Hand-held sway* lets the camera drift a little.

**Photos.** *Photo buttons* (A takes a photo, Y the next colour look, X the next guide, in flight), size (window or game
resolution), shape, self-timer, *Clean photos*, *Hide HUD for the photo*, *Full-size Purah Pad photos* and *Open the photo folder*. See
[controls.md](controls.md#screenshots).

**Flight and feel.** Orbit mode (circle Link instead of flying) with *Turntable speed*, *Travel with Link*, *Keep aiming
at Link*, *Level flight*, smoothing / inertia (0–95 %), move speed scale,
turn speed scale, invert pitch. L and R halve and double the speed in flight, and the slow camera button or key
(Keybinds tab) cuts every movement to a fifth while held.

**Saved views.** Five camera positions with angle and zoom, kept in `freecam-views.txt`: choose one, go to it, or save
the current view there. In flight, hotkeys go to the next one and save into an empty slot (Keybinds tab).

**Time scale.** Slow-motion speed (15 %–200 %) and its scope (free camera only, or always). The display rate is capped
automatically so Havok physics stay stable at low time scales.

**Keyframe spline paths.** Add keyframe (position, yaw, pitch, roll and FOV, up to 64), remove last, clear, play / stop
(Catmull-Rom, at least two keys), duration, even speed, loop, ease in / out, save to `freecam-paths/`, and load a saved `.path`. With *Even speed* on (the default) the camera keeps one speed however far
apart the keys are, slows down only where it has to turn or zoom fast, and pauses where two keys share a pose. Off,
every stretch between two keys takes the same time. Hotkeys add a keyframe and play or stop the path in flight.

**Photo-mode depth of field.** Enable, focus mode, focus distance, aperture (f-stop), max blur radius, near-field blur,
bokeh highlight gain. Press **F5** or choose **Measure focus distance** to switch to Manual and hold the distance
to the centre of the frame. **Reset focus distance** restores 8 m. Change the shortcut or assign a controller
combination on [Keybinds](#keybinds).

## Controls

**Controller:** Gamepad only (keyboard and mouse ignored while a controller is connected), Button layout (Nintendo,
Xbox, Western or automatic), Button prompts. **Motion:** motion controls, gyro bias calibration, calibrate gyro,
gyro drift learning at rest. **Vibration:** strength, curve, trigger vibration (Xbox). **Mouse:** mouse capture (off frees the cursor for other programs while you play with a gamepad), mouse camera,
sensitivity, mouse in the game's menus, left click on the map, clicks in dialogue, game pointer. **Sticks:** left and right dead zone, stick camera speed.
**DualSense (PS5):** adaptive triggers (off by default) and their strength, the lightbar colour and the controller's
battery level. *Hearts* makes the lightbar follow Link's hearts; the lightbar row also works with a PS4 controller. Other
controllers ignore these rows.

## Keybinds

All remappable bindings and port hotkeys in one place (`runtime/ui/binds_page.cpp`, `tab_keybinds` in `runtime/ui/menu.cpp`):

- **Port hotkeys:** Screenshot button & key, Free camera button & key, Bypass grade (A/B) button & key, Quick save &
  quick load keys, Cursor release key, Walk key, plus *Reset hotkeys to defaults*. Cross-hotkey and Switch-binding
  conflicts are flagged under the row.
- **Fixed shortcuts:** Read-only reference for Settings menu (`F1`/`Esc`, `Minus+Plus`), Performance overlay (`F10`,
  `L3+R3`), Fullscreen (`F11`), and Flight recorder (`F8`).
- **Switch bindings:** Per-action remapping for all Switch buttons, stick directions and shake (two key cells and two
  controller cells per row), plus *Reset all buttons*.

## Amiibo, Autobuild, Mods, Texture packs, Cheats

**Amiibo** is drawn as its own panes rather than option rows (`runtime/ui/amiibo_page.cpp`); its files live in `amiibo/`. **Autobuild** is drawn the same way (`runtime/ui/autobuild_page.cpp`); its files live in `autobuild/`. **Installed mods** opens
with *Open mods folder*, then the list with *Rebuild the game now* ([mods.md](mods.md)). A `.tkcl` mod with
options shows **Configure options** with how many it has and whether any were changed; its single choices say
*Chosen* or *Choose one*, and *Restore author defaults* puts them back. The built-in **Flowing garments** (game 1.4.3,
off by default) is under **Built-in fixes** with the port's own patches. **Texture packs** lists the installed packs first when there
are any; a pack that another mod overrides has a row that opens that mod in the list. It also shows
whether the HDPacks 4K texture pack is installed, opens its Nexus Mods download page, imports the downloaded archive
into the mods folder, lists every texture pack with its switch and memory cost, and repeats the texture compression
choice ([mods.md](mods.md#hd-texture-packs)). The [1440p copy](settings-gallery.md#make-a-1440p-copy)
option appears when the 4K pack is installed.

**Cheats** opens with [World](settings-gallery.md#time-and-weather) for time, weather and sky colour, then the port's own switches — one code patch set each, greyed out when this game version's build has no sites for it
([cheats-native.md](cheats-native.md)) — then lists the cheats in enabled mods with a rebuild prompt when a code cheat
needs the game re-lifted ([cheats.md](cheats.md)).

## Sound

**Volume** adjusts the master level from 0 to 200% and starts at 100%. Music, SFX and Voice each have a separate
0–100% slider. Seven switches mute the pickup chime, talk cue, action cue, pouch-full cue, dialogue clicks, heart
refills and heart loss individually after a restart. **Mute in the background** (on by default) fades the sound out while another window is
in front. Choose stereo or surround and the output device here too. [Screenshot](settings-gallery.md#sound)

## Companion, Language, Menu look and General

**Companion** opens [TotK Companion](companion.md) for saves, mods and the map. **Report a problem** opens
its diagnostic preview directly. To capture the current frame instead, use **Ctrl+F8** or **System → Problem reports**.

**Language:** Game language, Menu language (with the credits of a community translation under it). **Community
translations:** one row per translation file with its coverage and translators, Export translation template, Reload
translation files and Open translation folder ([how to translate](translating.md)). **Companion → Live map:** Link
coordinates (live player position overlay, made for live view support in the updated ZGW companion app map editions),
Coordinates feed (the same position written to a file for the companion app, with nothing drawn).
**General** has Discord Rich Presence, Keep running out of focus and **Version**, which shows the port version and the game update separately. For example, a player can run port
**1.5.1** with game **1.2.1**. Include both numbers in a bug report. Test builds also show the branch name.

**Menu theme.** Default (black pyramid), Zonai, Sheikah, Blood Moon, Light, Ryan Keijzer or Custom; the change is
immediate. Custom picks each menu colour, saves and loads palettes and sets the menu font. [Compare them](settings-gallery.md#menu-themes)

**Menu background.** Put a PNG, JPG, BMP or TGA in `backgrounds` next to the executable. Select **Reload list**
and choose **Background image**. The default is Off. [Compare the fit options](settings-gallery.md#menu-backgrounds).

**Updates.** Windows can check for updates, install them and display release notes here. On Linux,
[run the new AppImage](install.md#updating) against the existing installation.

## Advanced

Testing and troubleshooting, in six folded groups and **Reset all settings to defaults**:

- **Scheduling:** Virtual core preemption, Quick core hand-over, One frame ahead of the GPU, GPU frame prep on its own
  thread, 1 ms Windows timer.
- **Shaders and pipelines:** Waiting draw handling, Draws skipped while a pipeline builds, Stage library prebuild,
  Pipeline prebuild, Graphics pipeline library.
- **Textures and memory:** ASTC texture decoding, GPU memory mode, Texture aliasing, Texture memory limit, Compress
  ASTC to BC3.
- **Render fixes:** LOD bias, Anisotropic filtering guard, Constant buffer fix, Zero new GPU memory, Skip repeated binds, Shader memo, Pipeline
  memo, Texture binding memo, Descriptor templates, Skip repeated push constants, Early GPU submission.
- **Vulkan:** Validation layer, Dynamic vertex state, Dynamic alpha to coverage, Pin subgroup size.
- **Diagnostics:** Flight recorder and freeze threshold, GPU pass marks. The log folder and Copy system info are on
  **Problem reports**.
