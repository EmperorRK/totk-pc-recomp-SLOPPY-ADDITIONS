# Changelog

The fork's releases, newest first. Each is a tag on `main`. The
[releases page](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/releases) offers every release of the
newest line and the last one of the older lines worth keeping. The upstream bases are
[TotK Recomp 0.5.1](https://github.com/valentderah/totk-pc-recomp) (v1.0–v1.2), its 0.5.2 line (v1.3 to v1.3.6.1)
and its 0.5.3 preview (v1.3.6.2 on).

## Current features

The latest setup includes the features below. Each dated entry records what changed in that release.

- **TotK Companion** opens from *F1 › Companion* or the applications menu. Manage saves and mods (with TKMM options),
  edit hearts, stamina, items and more with the game closed, explore the Compendium map, read the ZGW wiki from your
  own ZGW app and review diagnostics before saving a report.
- **Focus lock** measures the distance at the centre of the frame with F5 and keeps it while you reframe.
- **Sun rays and SDR film effects** add light beams, vignette, grain and chromatic aberration. Each starts off.
- **Precise settings** let you type slider values and press Enter. Choose a custom window size, game resolution
  (1280×720 to 7680×4320) or render scale (25–400%).
- **Saved presets and camera paths** let you revisit a colour grade or replay a camera move.
- **Faster setup and repeat starts** shorten prompt generation and reuse the merged resource table for unchanged mods.
- **Graphics suite:** colour grading with 10-bit SDR and `.cube` LUTs, XeGTAO ambient occlusion, screen-space
  reflections and GI, SMAA / SSAA / MSAA, DLSS models M and L, a cel shading toggle, and memory-guarded resolution,
  shadow and grass options. All off by default.
- **Texture packs tab:** import an HDPacks ZIP, 7z or RAR archive from the menu; it runs beside ZGW and keeps other
  mods' textures.
- **Menu background:** a picture of your own from the `backgrounds` folder behind the settings menu, with fit,
  darken and blur (*F1 › System › Menu look*).
- **Brazilian Portuguese on game 1.2.1 & multi-locale `.tkcl` merging:** import `Mals/USpt` from your own 1.4.3 files
  under *F1 › System › Language* and merge `.tkcl` mods such as ZGW across every shipped game locale.
- **Community performance reports:** press **Ctrl+F11** (or *F1 › Graphics › Frame rate › Benchmark*) for a 60-second run
  exported as a privacy-safe `totk-bench-<date>.txt` beside `totk.exe`.
- **Problem reports:** press **Ctrl+F8** (or *F1 › System › Problem reports*) to save one zip with the last 20
  seconds as a video, a screenshot, the frame times and inputs of those seconds, the log, your settings and mods, sized
  to attach on Discord. The video needs *Problem recorder* on (same page, off by default); the Windows user and
  computer names are taken out.
- **Presets matched to your device:** the setup detects a Steam Deck, ROG Ally, Legion Go / Go S, MSI Claw or desktop
  GPU tier and pre-fills a tested preset; *Recommended for this PC* resets to it with one click.
- **Save backup store:** commit and boot snapshots of your saves live in `save-backup` with a manifest and a
  configurable keep count (*F1 › Game › Saves*).
- **Quiet in the background:** sound fades out while the game is in the background and an optional frame cap saves
  power (Sound and General tabs).
- **Chroma** adjusts colour intensity separately for SDR and HDR while preserving hue and brightness.
- **Larger heaps on game 1.2.1** leave more room for textures, distant grass and higher-resolution shadows, with or
  without ZGW.
- **Free camera and photo mode:** orbit, roll, live field of view, slow motion, keyframe paths and depth of field.
- **Native cheats, unlimited amiibo and a rare-drop selector,** all off by default.
- **Keybinds tab:** every hotkey and the Switch button remapping in one place, a screenshot key, a colour grade
  bypass key, the controller's Capture button and the F9 cursor key.
- **General tab** offers common frame rate limits and exact values from 30 to 240 fps.
- **Hide / show the game HUD on a key or gamepad button** (F12 by default, the Home button bindable for the free
  camera combo too), and the HUD hides on its own while the free camera is on (on by default).
- **Update from inside the game on Windows:** *F1 › System › General › Updates* checks, downloads and installs a new release and starts
  the game again, or does it at every start with *Automatic updates*; it downloads only the files that changed and
  lists *What's new* in every release since yours.
- **Mods merged by the setup:** drop a TKMM `.tkcl` archive such as ZGW into `mods\` and the setup merges it itself.
  ZGW runs on game 1.2.1 and 1.4.3, and its companion map follows Link live.
- **On the upstream 0.5.3 preview:** faster game code, frames paced once the GPU has finished them, no stalls when
  a controller connects or drops, and the original TotK Recomp's other fixes up to its 0.5.3 release candidate.
- **Descend, built in:** while aiming Ascend, click the left stick to aim down through the roof, floor or ground
  under Link and come out below it (on by default, Quality of life tab). A disabled row names the mod that blocks it.
- **Quality of life:** Ultrahand part limit 128, durability numbers, a pipeline profiler and the port's high-frame-rate
  fixes.
- **Master volume** goes up to 200% on the Sound tab. Music, effects and voices keep their own sliders.
- **Sound mutes and a hidden item sparkle:** seven separate switches silence the pickup chime, the talk cue, the other
  A-button cues, the pouch-full refusal, the dialogue clicks, hearts filling up and hearts breaking (Sound tab), and
  one hides the glint on items lying on the ground (Quality of life tab). All off by default.

- **Autobuild share codes:** paste a code someone shared and the build joins your Autobuild history; share your own
  as a code or a `.cai` file (Autobuild tab).
- **Translate the menu yourself:** export a template, fill it in and your language appears under *Menu language*,
  with your name credited (*F1 › System › Language*).
- **Switch controllers:** HD rumble on a Pro Controller or a single Joy-Con, and the gyro restarts itself when it
  stays silent after a Bluetooth connection (Controls tab).
- **Hide parts of the HUD** one by one, hide the sun's lens flare, and a list of the mods in use at start.
- **Photo tools:** the free camera travels with Link, circles him or keeps aiming at him, with photo, colour look and
  framing guide buttons, five depth of field blur styles, a self-timer and cuts to common picture shapes (Camera & photo
  tab).
- **Try on armor in the inventory** before you equip it, pin pieces to build an outfit and equip them all at once
  (Inventory+ tab, off by default).
- **Arrange the inventory with the mouse:** move and stretch its panels, save layouts and switch between them
  (Inventory+ tab; the game's own layout is the default).
- **Weapon durability slider and Free Autobuild:** weapons that wear out up to 10 times slower, and Autobuild without
  Zonaite. Both off by default.
- **Window mode:** windowed, borderless or exclusive fullscreen (Display tab).
- **Actor spawner:** put enemies, weapons, food, Zonai devices, animals and more in front of Link (Cheats tab).
- **Quick fast travel, a ragdoll button and pickup popup switches,** each off by default (Quality of life and Keybinds
  tabs).

## Unreleased

- **Duels that can kill (online co-op):** *When you lose*, below *Player duels*, picks what happens when another player takes
  your last heart: hearts come back as before, a respawn on the spot, or a real death with *YOU LOST* on the game's own
  death screen. Each player picks their own (`coop_duel_end`). Suggested by kaido981.
- **Master Sword recharge:** choose how many seconds the Master Sword needs after it runs out, from 5 to 600, with a
  slider or a typed number (*F1 › Game › Gear*, `sword_recharge`). The default stays the game's ten minutes. On 1.2.1
  and 1.4.3. Suggested by insan1tytest.
- **Map hints:** hold D-pad Down on the Purah Pad's map to see the Koroks, shrines, caves, wells, mini-bosses and chests
  you have not found yet, as areas or exact spots, with a count for the region. Only regions whose Skyview Tower is
  active are shown. Open the Companion's Map tab once first. Off by default. *F1 › Game › Quality of life* (`map_hints`)
- **Mirrored world:** play all of Hyrule left for right (*F1 › Game › Quality of life*, `mirror_world`, off by default).
  The map, the minimap and the marks over enemies and items are mirrored too, the sticks, mouse and motion aiming
  follow the picture, and texts stay readable.
- **Mods that bring player animations work together:** the setup now merges the player's animation files of several mods
  instead of using the highest mod's alone. With ZGW above Master Cycle Zero, Link and Zelda get the bike's riding poses
  back (#642). The setup merges again by itself after the update.
- **New icon:** the game, Setup and the Linux apps show a gold U on emerald green, the logo of TOTK: Unbound.
- Built-in Descend now stays on beside older versions of Master Cycle Zero on 1.2.1, which used to switch it off (#53).
  Any code mod whose hook goes on to the game's own code can now share a spot with Descend.
- **Lamp and fire shadows** (*F1 › Graphics*, with ray tracing on; `hwrt_game_lights`, off by default): the game's own
  lamps, torches, fires and Zonai lights cast ray-traced shadows, up to twelve of them near you, and their light and its
  glints no longer shine through floors and walls.
- **Game lamps** (*F1 › Graphics › Sky and weather*; `lamp_strength`, `lamp_tint`, `lamp_hue`): make the light of the
  game's own lamps, torches, fires and Zonai lights weaker or stronger, or give it a colour of your own, with or without ray
  tracing.
- **The Flamebreaker armor with stars is back in its set too:** 2.0.2 brought only the piece without stars back to Whole
  outfits and Find in the new inventory. All upgrade levels now show with their set and flame guard, and so do ZGW's
  upgraded Well-Worn Hair Clips (#549).
- **Breaking free of a Like Like takes as long at any frame rate (1.2.1 and 1.4.3):** above 30 fps each button press counted
  for less, so it held you longer the higher the frame rate. The same goes for Gloom Hands. On 1.2.1 the stick also had to
  be turned faster to break free.

- **Rain in sunshine lasts as long at any frame rate (1.2.1 and 1.4.3):** above 30 fps these short showers ended too soon.
- **The rupee counter counts at the same speed at any frame rate (1.2.1):** above 30 fps it ran too fast, twice as fast at
  60 fps.

- **Room for 100 weapons, bows and shields:** 80 more places for weapons and shields and 86 more for bows, at once, on 1.2.1
  and 1.4.3; sorting keeps them all. Off by default (*F1 › Game › Gear › Weapons*, `pouch_slots`, restart). A save with items
  in the extra places loses them on a Switch, in an emulator or in an older version; a copy from before is kept (#555).
- **Shadows of bracelets, collars and anklets:** with ray tracing and *Detailed character shadows* on, they now start right
  at the jewellery. Before, the skin beside it stayed lit and the shadow could look like a loose stroke.
- **Fog of war on the map:** darkens the parts of the Purah Pad's map you have never been near, also where a Skyview Tower
  has already revealed them; going there clears it. It follows your save's own Hero's Path, so places you visited before
  are clear from the start (*F1 › Game › Travel*, `map_fog`, off by default). On 1.2.1 and 1.4.3.
- **Volumetric fog and wet ground stay in a pause:** the fog used to vanish and wet ground lost the sky's shine while the
  world was paused, for example in the free camera.
- **Spin attacks at any frame rate (1.2.1 and 1.4.3):** above 30 fps the stick had to be turned faster before Link did a
  spin attack, twice as fast at 60 fps. The speed of 30 fps is now enough.

- **Save profiles keep their own map marks:** what you tick off on the Companion's Compendium map in one save profile no
  longer shows in the others. A copied profile starts with the marks of the original. The marks you have now stay with
  *Default*.
- **Thrown spears spin as fast at any frame rate (1.2.1 and 1.4.3):** above 30 fps a spear you throw turned too fast in
  the air, twice as fast at 60 fps.

- **Long names in menus scroll at the same speed at any frame rate (1.2.1 and 1.4.3):** above 30 fps names too long for
  their box, such as some in the Hyrule Compendium, started to scroll too soon and ran too fast.
- **Wind and hot air at any frame rate (1.2.1 and 1.4.3):** above 30 fps the waves of wind in grass and trees and the
  shimmer of hot air ran too fast, twice as fast at 60 fps. They now move as they do at 30 fps.
- **Faster updates:** Setup compiles with more of your processor when memory is short: it set aside about three times what
  a compile job needs. ZGW's skin textures are also kept through an update unless they come out different, where any change
  to that tool made Setup write all of them again, and cleaning the skin colors takes less time. The textures are written
  once more on the first update to this version.
- **Calm fish at any frame rate (1.2.1 and 1.4.3):** above 30 fps fish kept turning about restlessly. They now swim as they
  do at 30 fps.
- **No black screen after a slow first start:** when the picture stands still for more than 2 seconds while the game
  loads, the sound now waits with it. Before, a new game's opening could be lost to a long freeze and the screen stayed
  black.
- **Grass burns at the same pace at any frame rate (1.2.1 and 1.4.3):** above 30 fps burning grass turned black too soon,
  in half the time at 60 fps.
- **The camera in conversations turns at the same speed at any frame rate (1.2.1):** above 30 fps the right stick turned it
  too fast while someone speaks, twice as fast at 60 fps.
- **Smoother co-op on an uneven connection:** other players' things, enemies and what they throw are shown a little later while
  their updates arrive unevenly, so they stutter far less.
- **ZGW converter for Windows:** knows the releases from 1.4 on, which need no patch, and patches the 1.0 to 1.3 line again
  (it stopped with "missing or damaged").
- **Dialogue text speed:** words appear two or four times as fast when someone speaks, or each page at once with
  *Instant* (*F1 › Game › Quality of life*, `text_speed`, off by default). On 1.2.1 and 1.4.3 (#531).
- **New settings are marked:** after an update, a small red dot shows which settings are new or got other choices or another
  default, and which page and tab they are on. A dot goes away once you have seen the row. It starts with the update after
  this one, because the game first has to know which settings you already have
  ([#630](https://github.com/EmperorRK/TOTK-Unbound/issues/630)).
- **More dropped items** now also covers what enemies leave: up to 63 pieces of loot, also from ore deposits and crates, and
  31 of their weapons stay on the ground instead of 20 and 15. While very many items and enemies are around you, or the
  game runs low on memory for them, all limits fall back to the game's own (`more_dropped_items`, off by default, #554).
- **Inventory themes:** the new inventory screens can be light, dark text on near white, follow the settings menu's theme or
  use three colors of your own. A picture from the `backgrounds` folder can stand behind Link and the items
  (*F1 › Game › Inventory › Look of the inventory screens*, `inv_theme`, `inv_colors`, `inv_bg`, `inv_bg_fade`). Suggested by
  apharisc.
- **Graphics presets:** one choice from *Potato* (for weak PCs) through *Original* and *High* to *Savage*, and one for PC
  handhelds (*F1 › Graphics*). The menu lists what a preset would change and asks before it applies it, and *Your own
  settings* brings back what you had before the first one, also after a restart. DLSS stays on where it works. **Use less
  RAM** beside it saves about 0.8 GB of video memory, which is the PC's own memory on integrated graphics.
- **New picture options,** all off by default (*F1 › Graphics*): distant objects that fade in over about a second instead
  of popping in, ambient occlusion at half resolution for a little over half of its cost, debanding for skies and fog,
  color-vision filters for protanopia, deuteranopia and tritanopia over the scene and the game's HUD, and screen filters:
  CRT, handheld LCD, pixelate and red/cyan 3D.
- **Frame rate limits of 240, 360 and uncapped.** The game itself runs at 240 frames a second at most, because its physics
  crash above that; frame generation can show up to twice as many. A key or button of your choice holds the game at 30 fps
  and gives the old limit back at the second press (`fps_panic_key` and `fps_panic_pad`, none by default).
- **Setup and the game from a terminal:** `python -m installer.cli` installs, checks and starts the game, changes settings and
  backs up saves; the AppImage takes `--cli`. Setup can keep the game data on another drive (`--data-dir`).
- **Add to Steam and launch options:** the Companion's *Start settings* page puts the game into Steam's library and keeps your own
  start options, environment variables and a program to start through.
- **Developer console and quieter benchmarks:** `dev_console = 1` and the key left of 1 open a console with commands such as `tp`,
  `time` and `set`. A benchmark can hide the picture and the sound while it runs, and its report shows the spread of frame times.
- **Achievements:** 53 goals of the story, shrines, exploration, combat and collecting unlock while you play, with a pop-up
  and a chime (*F1 › Game › Achievements*, off by default). Each save profile has its own; what your save
  has already reached counts. Nothing unlocks while a cheat is on. They can also be reported to RecompLauncher, off by
  default. On 1.2.1 and 1.4.3. The idea comes from Savage Wind Recomp.
- **Amiibo rewards for achievements:** 35 achievements can put amiibo items into your inventory, each once per playthrough and
  without an amiibo (*F1 › Game › Achievements › Amiibo rewards*, off by default). On 1.2.1 and 1.4.3.
- **ZGW headgear without the mask:** 15 new switches in *F1 › Mods › ZGW patches › Take masks off* leave the mask out of the Rubber
  Mask, Sheikah Mask, Majora's Mask, Yiga Mask and others, so that Zelda's face and hair show. Each is off by default and
  applies at the next start. The models are the ZGW team's work, changed on your PC. Suggested by kaido981 on Discord.
- **Perfect dodge window:** choose how long before a hit a hop still counts as a perfect dodge, from 0 to 500 % of the
  game's own time, and switch its slow motion off (*F1 › Game › Cheats*, `dodge_window`, `dodge_slowdown`). Without the slow
  motion the flurry rush is still offered, but its button prompt stays for only about 0.25 s instead of 2 s. The window is the
  same at every frame rate. On 1.2.1 and 1.4.3.
- **Perfect guard window:** choose how long a parry wards off attacks, from 100 to 3000 % of the game's own time
  (*F1 › Game › Cheats*, `parry_window`). The same at every frame rate. On 1.2.1 and 1.4.3.

## 2.0.3 — 2027-01-01

In short: A menu page for ZGW's patches, settings for gameplay clips, saved outfits that go on exactly as saved, and fixes for crashes and modded models.

Highlights:

- **ZGW patches page:** all ZGW choices in one place, with Zelda's own right arm plain, with rings, with markings or both; off by default (*F1 › Mods › ZGW patches*).
- **Gameplay clips:** choose size, frame rate, length, quality and sound; they now start at 720p and 30 fps (*F1 › Camera › Photos*).
- **Actor watcher:** set an enemy's health, fill it, or defeat the enemy so that it leaves its drops (*F1 › Game › Actors*).
- **Armor and Inventory+:** saved outfits take off what they leave empty, a button goes back to the previous set, food shows its hearts and stamina, and modded weapons show the right damage.
- **Co-op (beta):** works beside Master Cycle Zero on game version 1.2.1.
- **Languages:** on-screen messages follow the menu language, and long ones fit the picture.
- **Fixes:** a crash while changing armor with contact shadows on, crashes with some modded models, the back tattoo of ZGW's dark skin and a wrong CPU temperature.

- **Saved outfits go on exactly as saved:** an outfit with an empty slot now takes off what Link wears there, with the keys,
  the menu, automatic wearing and the new armor screen. A slot whose piece you no longer own stays as it is.
- **ZGW patches page:** ZGW's patches and choices now have their own page (*F1 › Mods › ZGW patches*, also opened from
  ZGW's row in the mods list), grouped into Zelda's right arm, poses and expressions, gear and hood, and world and look.
  Patches for other mods stay in the list.
- **Zelda's own right arm in the menu:** with ZGW installed, Setup now always makes the arm, and the ZGW patches page
  has one choice for it: Off (the default), Plain, With rings, With markings, or Rings and markings; restart after a
  change. Before, the arm needed a `zgw_arm` line in `totk.ini` and had no row. An install with that line keeps its
  arm on.
- **Gameplay clips:** holding the screenshot button now saves 720p at 30 fps instead of 480p at 15 fps. *F1 › Camera ›
  Photos* sets size (up to 1080p), frame rate (up to 60), length (5 to 60 seconds), quality, sound and how long to hold
  the button, and has a button that opens the clips folder. Clips stay off until you turn them on. Suggested by xthik806.
- **On-screen messages** of the free camera, damage meter, world pause, benchmark flight and animations appear in the
  chosen menu language, and a long one goes on in a second line instead of running out of the picture. The Vietnamese
  and Traditional Chinese menus have the texts they were missing.
- **New inventory, Armor tab:** pressing **A** twice while putting a piece on no longer takes it straight off again.
- **CPU temperature in the overlay (Windows):** a temperature zone whose value never changes is no longer shown as the CPU's,
  for example a constant 75 °C on some laptops. The row shows no temperature until a zone changes (#602).
- Models added by mods now get enough memory for their materials. A small model with several materials could crash the
  game when it first loaded, for example when the inventory showed a modded weapon (game 1.4.3). If a model still runs
  out, 1.4.3 now names it in the crash report and gives it more room at the next start, as 1.2.1 already did.
- **New inventory screens, Zonai Devices:** the first device you take out shows its icon instead of a white dot, the
  counts in the grid are right, and the selected device stays in view while you pick more.
- **Online co-op with Master Cycle Zero** works on game version 1.2.1: the mod turned off nearly all of the co-op's changes to the game, without a word in the menu. Now only the exact place of other players' things can be a little off. If another mod's code clashes with the co-op's main part, co-op stays off and *F1 › Online › Room › Status* says why.
- **Previous armor set:** a key and a controller combination that go through the saved quick sets backwards, beside *Next
  armor set* (*F1 › Controls*, `armor_prev_key` and `armor_prev_pad`, none by default). Suggested by stoya27.
- **Modded weapons in Inventory+** show the same damage as the game's own inventory. Some showed the number of the weapon
  they were made from, alone and with a fused part. Reported by insan1tytest.
- **ZGW skin with cel shading off:** the light tattoo on the lower back of ZGW's dark skin is whole again; the step that
  removes ZGW's painted pen lines faded it down the spine. The patterns at the neck of other skin colors stay too. Setup
  makes the skin again at the next update. Reported by kuromeru9483.
- **Menu language:** the first choice now reads *Automatic* instead of *Automatic (from Windows)*, which was wrong on
  Linux. Reported by gurkenjaeger.
- **Fixed a crash to desktop while changing armor or dye in the inventory** (game 1.2.1, with the world drawn at the full
  output size, for example under DLAA, and contact shadows on). The contact shadows kept using a picture of the world that
  the game had already freed. Reported by .motenai.
- **Actor watcher:** set the health of an enemy or animal, restore it in full, or kill it so that it falls as in a fight and
  leaves its drops (*F1 › Game › Actors*). Story bosses whose fights go by stages keep their health. A Stalnox
  only falls when its eye is destroyed, so it has no Kill button (#559).
- **Food in Inventory+:** a dish now shows how many hearts or how much stamina its effect gives, as the game's own inventory
  does, instead of leaving the amount out.
- Help texts in the settings menu that named an old page or row now name the right one, such as *Problem recorder* under
  *F1 › System › Problem reports*.

## 2.0.2 — 2026-12-31

In short: Fireworks for New Year, save profiles, armor looks, rain and thunder settings, cheaper ray tracing, tap to sprint, and fixes for saves, Setup and co-op.

Highlights:

- **Fireworks:** place spots that send up shells over Hyrule, also for everyone in a co-op room (*F1 › Graphics › Particles › Placed particles*).
- **Save profiles:** separate playthroughs, each with its own saves, made in the Companion under *Saves*.
- **Looks:** show other armor than you wear and keep its effects (*F1 › Game › Gear*), or let Setup give ZGW's Zelda her own right arm (`zgw_arm` in `totk.ini`, off by default).
- **Graphics:** ray tracing at High costs the graphics card less and its shadow edges lose their dot grid, and one borderless window can cover several monitors (*F1 › Graphics › Screen*).
- **Tap to sprint and two buttons per action:** both under *F1 › Controls*.
- **Quality of life:** choose how often it rains and thunders (*F1 › Cheats › World*), skip the Blood Moon cutscene, hide Ultrahand glue and keep more dropped items (*F1 › Game*).
- **Co-op (beta):** now on game version 1.2.1 too, and on Linux. Setup makes the Online tab again.
- **Fixes:** new saves arrive when another program holds the save folder, and Setup updates without the game files.

- **Zelda's own right arm for ZGW:** with `zgw_arm = on` in `totk.ini`, Setup gives ZGW's Zelda a right arm like her left
  one in place of the Zonai arm, made from your own ZGW files, with ZGW's nails and dyes; `rings`, `tattoos` or `rings+tattoos` keep the Zonai rings or ZGW's markings.
  It works with cel shading on and off. Off by default.
- One borderless window can now cover all monitors or the ones you choose, on Windows (*F1 › Graphics › Screen › Monitors
  to fill*, off by default). Game resolutions up to 48:9, three 16:9 monitors side by side, get a HUD layout too (#111).
- **Save profiles:** keep several playthroughs apart, each with its own saves, album, compendium, Hero's Path and options.
  Create, copy, rename, delete and switch them in the Companion under *Saves*, with the game closed. The saves you have
  stay where they are, as *Default*. [How it works](docs/save-profiles.md)
- **Manual save history:** keep a copy of every save you make yourself, apart from the autosaves that replace each other
  (*F1 › Game › Saves*, `save_manual_history`, off by default). The Companion puts one back on every game version; on
  1.4.3 you can also load one from the F1 menu.
- **Arabic and Hebrew text** for text packs you supply yourself: letters join and read from right to left (`rtl_text`, off
  by default).
- **Fireworks:** placed particles have a new kind, *Fireworks*. A spot keeps sending up shells that burst into balls, rings,
  gold willows, crackling sparks or a Triforce, light up the ground and bang. Turn it on under *F1 › Graphics ›
  Particles › Placed particles*; amount sets how often they go up, reach how big they get. In online co-op everyone
  in the room sees the same show (`coop_fireworks = 0` keeps yours to yourself and hides theirs).
- **More dropped items** (*F1 › Game › Quality of life*, off by default): what you drop stays on the ground until 63
  materials, and 63 weapons, bows and shields, lie there, instead of 21 each. Enemies' drops keep the game's limits
  (`more_dropped_items`, game 1.2.1 and 1.4.3, #554).
- **Report privacy:** problem reports and copied system info now hide co-op passwords, room codes, player names in the
  settings and connection details. Older report ZIPs may still contain them.
- **Extended draw distance on 1.4.3:** content mods that leave the texture heap at its original size can get 128 MiB more
  room, to lower the risk of repeated panic Blood Moons. Problem reports now say how full the texture heap is and was.
- Setup finds the game that is already installed and updates it without the game files, the update or the keys (#552). It
  asks only for what the game folder really lacks. A first install checks everything as before.
- **Tap to sprint:** tap the sprint button and Link keeps sprinting until you let go of the left stick or press it again
  (*F1 › Controls › Controller*, `tap_sprint`, off by default). On 1.2.1 and 1.4.3 (#560).
- Lowering the game's own ambient occlusion now preserves character self-shadows and cel shading on 1.2.1 and 1.4.3. Thanks to Kadu2137 for identifying the separate lighting shaders (#499).
- **Armor look:** Link can show other armor than he wears, piece by piece and with its own dye, and keeps the defense, effects and set bonus of what he wears (*F1 › Game › Gear › Armor look*, `armor_look`, off by default).
- **Remove armor:** the armor list can take a piece Link does not wear out of the inventory for good (`armor_delete`, off by default).
- Lowering the game's own ambient occlusion no longer leaves a yellow shade in the corners of shrines. The game also
  made the light there more colorful, and that now fades with the occlusion. Thanks to Kadu2137 for the report.
- Hiding a fused weapon attachment now shows the weapon's own blade again, and turning the setting off brings back the
  attachment as it was, without a second copy.
- Ray tracing costs the graphics card less, and its shadow edges no longer show a fine dot grid. While it can build on the
  frame before, it traces about half the rays; `hwrt_temporal = 0` keeps the full number.
- **The Online tab was missing on 1.4.3:** the 2.0.0 and 2.0.1 downloads left out the files Setup makes the other players
  from, and Setup then leaves online co-op out. Run the new Setup over your folder to get it. Reported by kaido981.
- **Online co-op on Linux (beta):** the AppImage now sets it up too, with the server program, and Linux and Windows
  players can share a room. The Companion's **Servers** page shows the address friends need on Linux, not `127.0.0.1`.
- **Online co-op on game version 1.2.1 (beta):** all of it, as on 1.4.3. A room is for one game version, so everyone in it
  needs the same one. Run the new Setup over your folder: it makes the other players' files and turns the Online tab on.
- HD rumble no longer freezes the buttons and sticks of a Switch Pro Controller, or of a controller that connects as
  one, for as long as it shakes (#551).
- The Companion's map follows Link between the Sky, the Surface and the Depths while **Live** is on (#550).
- Setup now opens in the language Windows is shown in. It followed the browser it draws its window with, which could be
  another one (#556). A list at the top of the window changes it at any time, separately from the game language.
- **People notice the Princess' New Clothes:** with ZGW, villagers, travellers and other people can react to this set as if
  Link wore nothing, in the world and in conversations. The set keeps its defense and its bonus. Off by default
  (*F1 › Mods*, under ZGW), on 1.2.1 and 1.4.3. Suggested by shadowstar765.
- **Linked mods:** a mod in the `mods` folder that is a link to a folder or file elsewhere, on another drive for example, now loads
  whole. On Linux the game left its files out without saying so, while a linked ZGW still ran its code.
- **Skip the Blood Moon cutscene:** the Blood Moon still brings enemies and items back, without its movie. Off by default.
  *F1 › Game › Quality of life* (`skip_blood_moon`)
- **Rain and thunderstorm frequency:** choose how often each comes (less, more, never, always) and whether rain is light
  or heavy. The weather still changes as usual, and dry regions stay dry. All three start on Normal. *F1 › Cheats › World*
  (`weather_rain_freq`, `weather_thunder_freq`, `weather_rain_intensity`)
- New saves reach `profile/save` again when another program, such as an open Explorer window, keeps a save folder busy.
  They stayed in `profile/save-tx` until a later save or start, so the Companion showed old progress.
- **Hide Ultrahand glue:** turn it on under *F1 › Game › Quality of life*, and the green glue between the parts of a
  build is no longer drawn, so it looks like one piece. Builds hold and come apart as before. The glue comes back while
  you use Ultrahand; a second switch hides it then too. Off by default (`glue_hide`, `glue_in_ultrahand`). Suggested by
  grayson_07962.
- The new inventory shows the Flamebreaker armor without stars with its set again, in Whole outfits and in Find, with its
  defense and flame guard. A piece whose data stands under another name is now read from there (#549).
- In online co-op, changing your outfit or its dye no longer changes what the other players wear on your screen, and
  ZGW's colors no longer mix between you (#553).
- Every action can now have two controller buttons, as it could have two keys: *Controls › Keybinds* has a second
  controller column. Put a back paddle there and the first button keeps working, in play and in menus (#505).
- **New inventory screens:** Materials and Food now show the game's description of the item in hand. On the Armor tab,
  **A** takes off the piece Link wears. Both suggested by xthik806.
- **ZGW pose favorites:** choose favorite poses for exploring and for the inventory, put them in your own order, and save or
  load the list as a file (*F1 › Camera*, Poses).
- **Descend** keeps Link on the floor he lands on. At high frame rates he could fall through it, so with the high frame rate
  fixes on the game runs at 30 fps for 2.5 seconds after you confirm a drop. The target below no longer jumps around, and on
  1.4.3 it no longer clashes with the Fieldworks and MCZ mods.
- **More memory for heavy mods:** when mods outgrow the game's own memory, it can get up to 2 GB more in steps, as long as
  the PC has room. On by default (`phys_reserve_mib`, 0 turns it off).
- *Animals ignore Link* now covers more animals. Dogs and bees behave as in the game.
- More items show their own picture in the inventory, and the light stays on Link while you turn him.
- Resource size tables without file names, which some texture packs have, are no longer skipped.
- Setup asks before it starts a game in which the code of a mod could not be built, removes a copy that was cut off, reads
  more of ZGW's face models and does not repeat its work for ZGW files that did not change.

## 2.0.1 — 2026-12-29

In short: Recovers 2.0.0 saves, adds gameplay clips, startup progress, item search, encrypted co-op room codes, full 12-language menu translations, and fixes.

Highlights:

- **2.0.0 saves kept beside the game & recovered:** fresh installs use `<install>/profile` again, and Setup automatically recovers misplaced 2.0.0 saves before rebuilding.
- **20-second gameplay clips:** turn on *Gameplay clips* (*F1 › Camera › Photos*) to hold the screenshot button for a 20-second clip with audio.
- **Live startup progress & stall reports:** clear startup milestones (*Loading game files*, *Merging mods*, *Preparing shaders*), a Linux SDL3 loading panel, and 30 s stall detection with *Open log* and *Save stall report*.
- **Inventory+ upgrades:** Ctrl+F item search, Materials right-stick fast scroll, fused base weapon damage, full multi-part armor variants, upgraded outfit cards, prompt/layout-aware button hints with clickable tabs, and custom mod icon decoding.
- **Online co-op (beta, 1.4.3):** encrypted traffic, native room codes (with a self-hostable broker), and isolated Companion mod-list syncing.
- **Full 12-language menu translations:** every 2.0.0 and 2.0.1 menu setting is now translated across all 12 built-in languages.
- **Gameplay, display & Setup fixes:** high-FPS follow camera and ragdoll crash guard on 1.2.1 & 1.4.3, Windows borderless/exclusive fullscreen independent of VSync, Windows 10 pre-2004 SSE4.2 detection, mod-replaced built-in patch conflicts, Companion benchmarks, Setup CPU thread picker, ZGW's Zora Royal Sash waterfall climb patch (*F1 › Mods*), and Linux fixes (awaiting hardware confirmation).

- **Saves & 2.0.0 profile recovery:** fresh 2.0.0 installs could write saves into a temporary AppImage mount on Linux or inside `build-kit` on Windows. Setup now creates `<install>/profile`, passes `--profile`, and recovers any surviving 2.0.0 saves automatically before rebuilding (keeping originals under `profile-recovery-*` on Windows). The game also defaults to `<install>/profile` when both game data folders sit beside `totk.exe`.
- **20-second gameplay clips:** opt-in *Gameplay clips* toggle under *F1 › Camera › Photos* (`screenshot_clips`, off by default). Tapping the screenshot key/button takes a normal screenshot on release; holding it for half a second saves the last 20 seconds with audio to `clips/clip-YYYYMMDD-HHMMSS.avi`, independent of Ctrl+F8 problem reports.
- **Online co-op (beta, 1.4.3):** co-op sessions now use encrypted transport and support native room codes with direct connections and an optional self-hostable broker/relay (no public broker is deployed yet; configure a broker address to use online room codes). TotK Companion can also compare mod lists and sync approved mods into an isolated co-op profile without touching your single-player profile.
- **Inventory+ additions & fixes:**
  - **Item search:** press **Ctrl+F** or click **Find** on the seven item tabs to filter by name while keeping actions locked to the real game slot.
  - **Materials fast scroll:** tilt the right stick up or down in the new Materials tab to scroll quickly while keeping horizontal rotation and ZL/ZR category jumps.
  - **Weapon & equipment rows:** fused weapons now display the base weapon's name and base damage below the attached material, and large attack/defense/durability values no longer overlap.
  - **Whole Outfits & outfit cards:** multi-part armor sets with alternate pieces for the same slot (such as Gerudo Royal and Lobster) show every variant side by side; two-piece mixes sit beside their matching set; saved outfits sharing a series' name keep their own slot; and outfit cards now match upgraded armor ranks and restore dyes and body colors.
  - **Custom mod icons, 3D previews & recordings:** expanded the BNTX icon decoder to cover BC1, BC2, BC4, RGBA8/BGRA8, all BC7 modes, all 14 ASTC block sizes, non-square icons, and icons up to 2048 px, with a live game-grid capture fallback; fixed Autobuild showing a red dummy 3D model and oversized Zonai device previews (Portable Pot, Spring); drew L/R prompts as shoulder bumpers; hid the inventory effect list on tabs without Link and over recipe cards (with a generic star fallback for unmapped effects); and included the Inventory+ overlay in Ctrl+F8 problem recordings.
  - **Button prompts & clickable tabs:** Inventory+ button hints now follow *Button prompts*, *Gamepad layout*, and live keybind remaps across Switch, Xbox, PlayStation, and PC; top tab icons and L/R shoulder prompts are now clickable on both 1.2.1 and 1.4.3.
- **Startup progress, Linux loading panel & stall diagnostics:** startup now shows live milestones (*Loading game files*, *Checking installed mods*, *Merging mods (X/Y)*, *Preparing shaders*, *Starting game*) through first-frame handoff, adds a native SDL3 loading panel on Linux, detects 30 s stalls with *Open log* and privacy-safe *Save stall report*, and shows elapsed/stall status during Setup rebuilds.
- **Full 12-language menu translations:** translated all 3,740 missing 2.0.0 and 2.0.1 menu strings across Russian, Brazilian Portuguese, German, French, Spanish, Italian, Dutch, Japanese, Korean, Simplified Chinese, Traditional Chinese, and Vietnamese.
- **Companion benchmarks & Compendium:** TotK Companion can now discover, compare, privacy-preview, and export community benchmark runs, and labels Lookout Landing plaza runs. Retrying **Open vanilla map** in Compendium after moving or renaming RomFS now keeps the selected RomFS folder instead of asking again.
- **Gameplay & mod fixes (1.2.1 & 1.4.3):**
  - **High-FPS follow camera:** fixed the follow camera swinging behind Link at reduced strength when running sideways above 30 fps (`TOTK_HIGHFPS_FIX`).
  - **Ragdoll spike crash guard:** moved the null-body guard for multi-part ragdoll updates into its own standalone patch set covering both 1.2.1 and 1.4.3 (`TOTK_BODY_PARTS_GUARD`, on by default).
  - **ZGW Zora Royal Sash climbs waterfalls:** opt-in built-in patch (`zgw-zora-waterfall`, off by default) under ZGW in *F1 › Mods* that adds `ClimbWaterfall` to all five upgrade levels; startup-only built-in patches now show a restart-needed indicator.
  - **Mod-replaced built-in patch sets:** built-in patch sets replaced by an ExeFS mod now stay off even when runtime code later switches them, fixing the Armor Sets mod conflict with ZGW's auto-hood patch.
- **Windows display & Setup fixes:**
  - **Borderless vs. exclusive fullscreen:** keeps borderless and exclusive fullscreen independent of VSync on Windows by explicitly requesting `DISALLOWED` for borderless/fallback and retrying exclusive fullscreen after present-mode changes.
  - **Windows 10 SSE4.2 / AVX2 detection:** Setup now falls back to `CPUID` and `GetEnabledXStateFeatures()` on Windows 10 builds earlier than 2004 (build 19041) instead of falsely reporting a missing SSE4.2 CPU.
  - **Setup CPU headroom:** Setup now leaves 1–2 logical CPU threads free while building so the PC stays responsive, and adds a CPU thread count picker (with estimated build times) remembered for future mod and update rebuilds.
- **Linux fixes:** fixed native Linux (`-no-pie`) inventory poses getting stuck after the first pose until reopening the menu; passed discovered RomFS roots to the mod merger for nested/case-sensitive mod folders on Linux; and avoided copying suspect overlapping render targets after a replay split on AMD RADV.
- **Known issues:** the Linux RADV inventory hang fix and the CachyOS mod-boot black-screen fix passed automated tests but still await confirmation on the reporters' hardware. No public co-op room-code broker is hosted yet.

<details>
<summary>Technical detail</summary>

- Merged PRs `#511`–`#533`, `#535`–`#542`, `#544`, `#546`, and `#547` on top of `v2.0.0`, plus 12-language menu translations, repository URL updates to `EmperorRK/TOTK-Unbound` (`#512`), menu screenshot cleanup (`#511`), and README community benchmark reports 10–13.
- Patch sets added: `bodyparts` (`TOTK_BODY_PARTS_GUARD`, 1.2.1 `main+0x191d5fc`, 1.4.3 `main+0x1f4f2f4`) and `camerafollow` (`TOTK_HIGHFPS_FIX`, 1.2.1 `main+0xae435c`, 1.4.3 `main+0x19069c`).

</details>

## 2.0.0 — 2026-12-27

In short: The port is now TOTK: Unbound, with online co-op on game 1.4.3 (beta), new inventory screens and a rewritten core.

Highlights:

- **New name:** the port is called **TOTK: Unbound**. Your install folder, saves, settings and mods stay as they are.
- **Online co-op (beta, game 1.4.3 on Windows only):** play in one world with friends (*F1 › Online*). Copy your save first and read [the guide](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/blob/main/docs/online.md).
- **Online, known problems:** crashes at very high speed, differences in boss fights and cutscenes, and no encryption. What happens in a room stays in your save.
- **New inventory screens:** a fitting room for armor, search, whole outfits and items in 3D (*F1 › Game › Inventory*, off at first).
- **Placed lights:** up to 32 lights and spotlights in any color (*F1 › Graphics › Placed lights*).
- **Ray tracing:** light in the shade comes from the surroundings, and it uses less graphics memory.
- **Rewritten core:** the translator, the system services, the renderer and Setup are now largely our own code.

- **New name, TOTK: Unbound:** the menu, Setup, the companion, the shortcuts and the downloads carry it. Setup replaces the
  old desktop and Start menu shortcuts. The program is still `totk.exe`, and your install folder keeps its name. The project
  began as a fork of [TotK Recomp](https://github.com/valentderah/totk-pc-recomp) by valentderah.
- **Menu languages:** new settings show in English for now in the other languages. The translations come with the next update.
- **Rewritten core:** most of what runs under the game is now our own code: the translator, files and saves, controls, sound,
  the clock, system services, the renderer and Setup. It should play as before. If something worked in 1.9.3 and does not
  now, please [report it](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/issues/new/choose).
- **Online co-op (beta), for game version 1.4.3 only:** play in one world with friends, two to four people and up to eight
  as an experiment. One player hosts, the others join by address (*F1 › Online*); chat, voice chat, map markers, pings,
  shared enemies and, if you want, shared quests and shrines come with it. On 1.2.1, 1.1.0 and Linux there is no online.
  **Copy your save first:** what happens while you play together stays in your save, and Shared progress changes it for
  good. [The guide](docs/online.md) has the steps, [what each option does to your save](docs/online.md#what-it-does-to-your-save)
  and the [known problems](docs/online.md#known-problems). The main ones:
  - the game can stop when someone dives, glides or travels very fast;
  - boss fights, people, animals, sages and cutscenes are not the same for every player;
  - a guest can stand still for some seconds every few minutes on some connections;
  - the connection is not encrypted: use Tailscale or your home network.
- **Inventory+, redesigned inventory screens:** turns the entire pause inventory into a full-screen layout. The Armor tab
  becomes a fitting room where Link stands in the middle wearing what you flip to, with pieces arranged by head, body and
  legs, whole outfits and saved sets (**X**), effect/name search (**Y**), pose wheel (**ZL / ZR**), and armor split info
  for ZGW pieces that hide parts of another piece. Weapons, bows, shields, materials, food, Zonai devices, key items and
  System share the same look with fused weapon pictures and names, in-place material holding with Link beside the grid,
  interactive 3D item previews on the right, animated key-item icons, and background preloading on save load. **R3**
  switches back to the game's own inventory. **New inventory screens** is off by default under *F1 › Game › Inventory*.
  ([guide](docs/inventory-plus.md#new-inventory-screens))
- **Inventory+, Look mode:** press **L3** in the inventory with **Inventory camera** on, and the panels go. Turn, tilt,
  zoom and move the view of Link with the sticks and ZL / ZR, or with the mouse, and walk through your items meanwhile.
  Hold **Y** to compare with what you wear. **L3** keeps the view for every item, **B** undoes it, **R3** resets it. L3 no
  longer switches to the item's shot by itself: that is **X** in Look mode.
  ([guide](docs/inventory-plus.md#look-mode))
- **Ray-traced ambient light (new):** a slider under Ray tracing on the Lighting tab (`rt_ambient`) takes the light in the
  shade from what surrounds the place instead of one colour, for the world and for characters. It is off by default and
  in no preset, because cards with 8 GB can already run short of memory with ray tracing on.
- **Ray tracing uses less graphics memory:** turning it off in the menu now gives its memory (about 480 MB) back a
  moment later; before, that took a restart. On a card with little memory to spare it uses smaller buffers, about
  290 MB, so there is more left for textures. In the largest views, far ground may then cast no ray-traced shadow.
- **Placed lights, much more of them:** up to 32 lights instead of four, on a page of their own (*F1 › Graphics › Placed
  lights*). Pick any colour in a colour field or as #RRGGBB (`world_light_color`; the old names still work), and change a
  light that is already placed while you watch: its colour, brightness (5 to 1000 %), reach (1 to 100 m) and place.
- **Spotlights:** a placed light can shine in a beam (`world_light_shape`) with its own width and edge
  (`world_light_cone`, `world_light_softness`). Point it where the camera looks, at the character or by compass and tilt,
  or let it follow the character (`world_light_follow`). The beam shows in the volumetric fog.
- **Placed particles:** up to 32 spots instead of eight.
- **Look at the camera, fixed:** ZGW's eyes no longer come out through the eyelids when the character looks at the free
  camera from the side, above or below. The eyes also turn a little less far (`freecam_player_look`).
- **Material colour view, explained:** the view now shows a legend on the screen with the materials in view and what each
  one does. *F1 › Graphics › Cel shading* lists all the colours; select one to go to that material's sliders. Colours that
  looked almost the same are now easy to tell apart.
- **ZGW patches listed once:** with ZGW merged into another mod and its own folder still in the mods folder, the Mods tab
  showed the ZGW patches under both. They now stand only under the one that is used.

## 1.9.3 — 2026-12-26

In short: Dream homes past 31 rooms no longer stop the game, saves stay safe beside backup tools, and two looks are fixed.

Highlights:

- **Dream home:** the shop stops at 32 rooms; bigger houses stopped the game at "I'm done" or lost rooms.
- **Saves:** a backup or sync tool holding a save file open can no longer make the game load an older save.
- **ZGW's two-colored skin:** no more blurry grey spots on the back and chest with Cel shading off.
- **Ray tracing:** the soft shadow on the back of a bare calf is back with detailed character shadows.
- **Menu texts:** the dream home setting says 32 rooms in every language.

- **Bigger dream home, fixed:** the shop now stops at 32 rooms instead of 128. Above that the game stopped at "I'm done",
  or lost rooms (`dream_home`).
- **A save held open by another program:** when a program such as a backup or sync tool kept a file of a waiting save open
  while the game saved again, the next start could load a half-deleted older save. It now always loads the newest one.
- **ZGW's two-colored skin, fixed:** with cel shading off, Zelda's dark and light patterned skin had blurry grey spots
  down the back, under the breasts and at the collarbones. The pattern is sharp again. The update makes the skin again.
- **Ray tracing, soft shadow on the calf again:** with detailed character shadows on, the back of a bare calf had a hard,
  wavy shadow edge since 1.9.2, where 1.9.0 was soft. The leg no longer shades itself with a hard edge; the nose and
  chin shadows are kept.

## 1.9.2 — 2026-12-25

In short: Share outfits as picture cards, make any surface glossy, and use several sound and effect mods together.

Highlights:

- **Outfit cards:** a portrait of Link that carries his whole outfit, dyes and ZGW colors in the picture, to share and load.
- **Sound and effect mods work together:** every mod's own sounds and effects count now, not only the highest mod's.
- **Gloss:** a slider for each type of item, and a key that makes the surface you look at satin, polished or wet.
- **ZGW:** four more patches, chest mimics to choose, and poses on a key.
- **Ray tracing:** smoother shadows on faces and legs, no more shade from hidden caves and no black patches in the grass.
- **Companion:** share your mods as a list, start a profile from the desktop, and use a controller.
- **Auto-attach on a button:** press A while aiming to take the material off the arrow or put it back on.
- **Fixes:** the HUD no longer drops out, the dream home shop goes past 15 rooms, steady armor effect icons, no more square
  blocks on lava falls, and no white patches on hair in the inventory.

- **Bigger dream home, fixed:** the shop still stopped at 15 rooms. With *Bigger dream home* on it now sells, previews and
  takes out rooms up to 128, and every room you take out appears. Your saves need no change.
- **The HUD no longer drops out:** with a color profile, SMAA or another picture effect on, the hearts, the map and the rest
  of the HUD could vanish for a moment, and the wheel menus and photo mode could show glitches, mostly on processors with
  many cores. Found and fixed by DedoGamingONE (#394).
- **Auto-attach on a button:** with *Auto-attach to arrows* on, press A while aiming to take the material off the arrow
  or put the last one on again, without opening the quick menu (*F1 › Game › Gear*, `auto_attach`).
- **Grass range reaches further on game 1.2.1:** *Grass range* now also moves the spot where grass blades pop in and the
  distant grass behind them, as it already did on 1.4.3. From about 180 % up, blades show 1.35 times as far away; the game
  places none beyond that. High values cost CPU and GPU time. The default (100 %) draws what it did before.
- **Several mods with custom sounds or effects work together:** the game keeps one file for all its sounds and one for all
  its effects (`SLink2`, `ELink2`), so until now only the highest mod's copy counted. The setup now combines what each mod
  changed; where two mods change the same value, the higher mod wins. ([details](docs/mods.md#mods-that-change-the-same-files))
- **Shore foam and light through waves (new):** two more strengths in the Water group (*F1 › Graphics › Sky and weather*,
  `water_foam`, `water_glow`), both off by default. Foam gathers where the water meets the shore and around rocks, posts and
  legs, and waves glow when the sun stands behind them. With *Finer waves* on, water far away also sparkles less.
  ([details](docs/graphics-suite.md#realistic-water))
- **Smoother slanted edges with SMAA:** *High* and *Ultra* now draw one straight line through the small stairs of an edge near
  45 degrees, such as roofs, ropes and fences. Until now they made such edges a little rougher than *Medium* did.
- **SMAA with DLAA:** the SMAA cost note no longer says to keep DLAA off. The two work together: SMAA smooths the edges DLAA
  leaves stepped while they move, for a slightly softer picture.
- **Free camera with one button:** turn on *Free camera button also leaves* (Keybinds tab, `freecam_cycle`, off by
  default) and each tap goes one step on: fly, lock the view, back to the game's camera. *Leave free camera combo* now
  also offers the Home button, Capture and the stick clicks. A button the free camera uses no longer takes a screenshot
  as well.
- **More ZGW patches (new):** four more switches under ZGW on the Mods tab, all off by default. Your character keeps the
  *expression* you picked in ZGW's menu in normal play; takes a *pose when left alone*; their *gear hides by itself* while you
  explore and returns when you draw something or an enemy is near; and the Hylian *hood follows the weather*, up in rain,
  snow and cold.
- **Chest mimics (ZGW):** a choice under ZGW on the Mods tab for fewer, more or no treasure chests that turn out to be monsters
  (`zgw_mimics`). *More* uses plain crates and barrels, so no real chest is lost.
- **ZGW poses on a key:** a key or controller combo steps through ZGW's poses while you play, all of them or the
  favorites you keep on *F1 › Camera › Poses* (`zgw_pose_key`, `zgw_pose_pad`; none by default).
- **Steady armor effect icons:** the extra effect icons in the armor inventory no longer flicker. They used to vanish while
  the list scrolled or was sorted, while Equip was open, and during short hitches. Ravio's Bunny Suit Ears (ZGW) no longer
  list *Climb Speed Up* twice.
- **Poses with a weapon out:** an animation picked on *F1 › Camera › Poses* now moves the whole body. With a weapon, bow or
  shield in hand only the legs followed it and the upper body stood still; the same went for Link walking a camera path. A
  held ZGW pose now ends when you draw a weapon.
- **The game's own ambient occlusion can be turned down or off** (Lighting tab, Ambient occlusion, `game_ao`), so XeGTAO or the ray-traced occlusion can take its place (issue #435).
- **Time stop always stops the clock:** the cheat left out the length of the clock's step instead of making it zero, which
  relied on a leftover number being zero. It is now always zero.
- **Outfit cards and codes** (Game › Outfits): make a portrait of Link that carries his outfit inside the picture, or
  copy the outfit as a line of text. Others load it from the picture, a copied image or the text. Dyes and ZGW's skin,
  hair, eye and nail colors go along if you want. A loaded outfit can be tried on in the inventory, put on or saved as an
  armor set. Share cards in the Discord server's outfit forums, where a bot reads every card.
- **No more square blocks on lava falls:** the foot of a lava fall flickered in small squares, with ray tracing on or off.
  The game draws it as overlapping pieces that blend with each other, and each piece now waits for the one below it.
- **Share your mods as a list:** *Share mods* on the companion's Play page saves a small file with a profile's mods, their
  order and options. *Load a mod list* makes a profile from one, says what is missing and downloads what it can from
  GameBanana. No mod files are shared.
- **Start a profile from the desktop, Steam or Playnite:** *Shortcut* beside a profile makes a desktop shortcut that starts
  the game with it. ([guide](docs/companion.md#start-a-profile-directly))
- **The companion with a controller:** move, press and change pages from the couch.
- **No more white patches on hair in the inventory with Cel shading off:** the hair of the character in the pause menu had
  hard white spots and a thin white rim. It now has a soft shine, as in the game world.
- **Pause with the free camera:** turn on *Pause the world with free camera* (*F1 › Camera › Free camera*,
  `freecam_pause`, off by default) and the world stops as soon as the free camera flies, and goes on when you lock the
  view or leave. A pause you made yourself stays.
- **Gloss by type of item:** *F1 › Graphics › Cel shading* has a gloss slider for each kind of thing: armor and outfits, weapons,
  enemies, people and animals, items, and the environment's stone, ground, wood, metal, cloth and plants, with one more for
  other objects. 0 % leaves a type as the game has it, which is where all of them start. Higher makes it shinier, lower
  duller, and it changes while you look. With screen-space reflections on, glossy stone also mirrors its surroundings.
- **Make the surface you look at glossy:** set a *Gloss key* or *Gloss button* (*Controls › Keybinds*, none by default), point
  the middle of the screen at a floor, a wall or a piece of an outfit and press it: satin, polished, wet, then back to
  normal. The Cel shading page lists what you picked, and `glossy-surfaces.txt` keeps it.
- **Companion, every armor piece says how to get it:** three cards under Outfits had no source. ZGW's Hylian Royal Hood
  now says that Cece in Hateno Village makes it from the Hylian Hood, with a hint when you carry one. The Zora Armor links
  to its quest, and the Lightning Helm names the Yiga training that has it as a prize.
- **Smoother shadows on faces and legs:** *Detailed character shadows* no longer draws the nose's shadow as jagged
  pieces, bands down the shins or a crisp shadow with a haze beside it. The chin's shadow reaches the neck, and on skin
  the game's own coarse shadow no longer shows beside the ray-traced one.
- **No more shade from a cave under your feet:** with ray tracing on, hidden parts of a cave could darken the ground and
  characters above it, as on the hill at the Hateno shrine.
- **No more black patches in the grass** with ray tracing on: grass some way off is drawn as flat cards, and the rays took
  them for walls. Leaving plants out of the ray tracing scene also saves graphics card time in grassy places.

## 1.9.1 — 2026-12-25

In short: Setup works on Linux again, and updates from inside the game no longer get stuck.

Highlights:

- **Linux:** Setup finishes again. 1.9.0 stopped at its last step with "link failed" on every Linux PC.
- **In-game updates:** a leftover folder that Windows will not delete no longer blocks them.
- **Clearer reports:** when an update does fail, `logs/update-fail.log` names the file and the reason.
- **ZGW's Zelda with Cel shading off:** one navel in the right place instead of two marks.
- **Checks:** a Linux package with this fault can no longer be built.

- **Setup finishes on Linux again:** 1.9.0 stopped at its last step on every Linux PC with "link failed" and
  "undefined symbol: plat_mem_read_stats". Run the 1.9.1 AppImage over the same folder; saves and settings stay.
- **In-game updates no longer get stuck on a leftover folder:** the update stopped with "setup is in use" every time when
  Windows would not delete what an earlier update left behind. Read-only files are now deleted, anything else that
  is stuck is left aside while the update goes on, and `logs/update-fail.log` names the file and Windows' reason. An
  update that is stuck now needs one full Setup of 1.9.1.
- **Zelda's navel sits in its hollow with Cel shading off:** ZGW draws it as a grey dot over a pale patch, a little below
  the hollow in her body's shape, so smooth lighting showed two marks. The recomp no-cel-shading changes for ZGW's Zelda now
  shade the hollow itself, on all 18 skin tones. Her original model is the ZGW team's work.

## 1.9.0 — 2026-12-25

In short: A new settings menu, weather and water you can shape, look presets, a stronger free camera, an actor randomizer, movement settings and dyes.

Highlights:

- **A new settings menu** with tabs along the top, one page per subject and the game in view beside it.
- **Weather, water and air:** volumetric fog, sky color, wet ground, puddles, clearer water, fireflies and falling leaves.
- **Look presets** you can save and share, which can switch by day, night and place, and every color preset in one list.
- **Free camera:** pause the world, lock on to a character, record flights, stop at walls, pose Link and take sharper photos.
- **Actor randomizer** and a bigger spawner, a live actor list, enemy health and damage numbers.
- **Your Link:** walking, running and gliding speeds, stamina, gravity, size, dyed outfits and saved places to teleport to.
- **No-cel-shading changes for ZGW's Zelda,** by courtesy of the ZGW team: no line across the forehead, metal and gems that look it.
- **Faster game code and a Setup that recovers from crashes.** The first update builds the game's code again, so allow time for it.

- **Mod merging with our own file code:** the part of Setup that merges TKMM mods reads and writes the game's archives, data
  and messages with code written for this project. Mods merge as before, checked with ZGW on 1.2.1 and 1.4.3.
- **Every color preset in one list, and a new one:** *Color profile* (*F1 › Graphics › Color*) now holds the built-in presets, the
  eight looks from Setup and your own files from `color-presets`, where the files had a row of their own further down. A file
  you put in the folder shows up without a restart, and the row keeps the name of the preset you picked. New among them is
  **Nostalgic Daydream**, next to Lulu Preset, both for SDR.
- **Gold, gems and stone on two outfits with Cel shading off:** the Gerudo outfit's gold trim looks like metal and its
  rubies, blue drops and inlays like gems and polished stone, instead of cloth. On the Hylian set the belt buckles, the
  glove hardware and the cape's clasp are metal, apart from the leather around them. Part of the recomp no-cel-shading
  changes for ZGW's Zelda; Setup makes the new maps the next time it runs.
- **ZGW chests on the map:** each ZGW chest you have opened gets a chest icon on the game's own map, on the layer it is on
  (`map_zgw_chests`, off by default). Unopened chests stay hidden, and nothing goes into your save. Open the Companion's
  map once with ZGW as its source to make the list. Asked for by Oompha.
- **Fixed: a line on the ground where contact shadows stopped.** With DLSS or FSR below native, the grass above a level line
  had no contact shadows when the camera pointed down toward the sun.
  ([#376](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/issues/376))
- **Fixed: a glowing or dark outline behind the inventory.** With ambient occlusion on, the world behind the inventory got
  darker the longer it stayed open, and Link's outline glowed in it.
  ([#388](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/issues/388))
- **Free camera: one button to fly and to lock:** once the free camera is on, each tap of its button switches between
  flying and a locked view with Link free to move, and the position, angle, roll and zoom stay, so you can correct the
  framing as often as you like. Hold the button for half a second to go back to the game's camera, or set a button of
  its own for that (*Leave the free camera*, `freecam_exit_pad` and `freecam_exit_key`). Until now the second press
  locked the view and the third left it.
- **Menus and conversations with the view locked:** ZGW's D-pad down wheel did not show, with the world behind it half
  empty, and conversations had no text. Both came from the free camera hiding the game's HUD, which now lets menus and
  conversations through.
- **Fixed: ambient occlusion showed black through fog.** With XeGTAO on, creases and corners in a foggy cave, or in the
  haze over distant land, stayed dark while the surfaces around them faded into the fog. The occlusion now darkens only
  the surface and leaves the fog in front of it alone.
  ([#393](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/issues/393))
- **Full-size Purah Pad photos:** with *Full-size Purah Pad photos* on (*Camera*, *Photos*; `pad_photo_full`), each photo you
  keep in the album is also saved in the screenshots folder at the game's resolution. Off by default; a 4K picture takes
  about 33 MB. ([#381](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/issues/381))
- **Companion, mod options while you play:** the options of a TKMM mod can be chosen and saved while the game runs.
  They were greyed out until you closed it. Close the game and start it again to merge the mod with your choice.
- **The project's own license comes with every download:** Setup's `licenses` folder now holds it as
  `TotK-Recomp-LICENSE.txt`, on Windows and Linux. The license texts of the parts inside our tools and the Linux
  AppImages were missing and are there too, and an update download now brings the folder along.
- **Smoother Purah Pad photos:** the photo is made from every pixel of the picture, where the game skipped most of them at
  a high resolution, so edges and fine detail come out clean. Photos keep their size, so the album and the photo quests
  work as before. ([#381](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/issues/381))
- **Ray tracing explains a lost frame:** each frame now has its own camera data in the ray tracing history pass, which frames
  shared before, and the log names the reason when ray tracing drops out for a frame. A few such lines while a save loads or
  after a teleport are normal.
- **Setup copes with a PC that fails at random:** a translation worker that crashes no longer leaves Setup waiting forever at
  "Writing C code". Setup writes only the missing parts again, and tries a failed tool or a crashed compiler once more with
  less load. One random failure no longer costs you a mod's code: when Setup did have to leave it out (ZGW stays off then),
  the last page says so and the next Setup run tries again. If a tool only worked on another try, Setup warns that the
  processor or memory may be unstable. It cannot repair such a PC. The log names the processor, and each try keeps its own log.
- **Cheaper calls inside the game code:** the calls between the game's own functions do less work, about 5 % fewer processor
  instructions in the busiest code on 1.2.1 and 1.4.3. Frame rates have not been compared yet. Setup rebuilds the game's
  code once for it.
- **No more line across Zelda's forehead with Cel shading off:** the skin's shine stepped in a hard line above the
  brows, down the middle of the forehead and around the nose, brighter on one side and moving with the sun. Skin
  shine now has 48 levels instead of 7, and the recomp no-cel-shading changes for ZGW's Zelda blend it over her face
  and body, across the seams of ZGW's texture layout. Setup makes the new skin maps the next time it runs; until then
  the old ones keep working. Thanks to death0425 for the report.
- **Faster game code:** Setup compiles the game's floating-point math in a lighter form, taken from TotK Recomp 0.5.4.
  Test builds without the recorded speed profile ran about 4 % faster on 1.2.1 and 6 % faster on 1.4.3 on our test PC.
  Setup rebuilds the game's code once for it.
- **Fixes from TotK Recomp 0.5.4:** new inventory pictures no longer miss parts of the item (`pipe_icon_wait`, on by
  default; pictures already saved stay as they are), and reverb in 5.1 sound goes to the right speakers. Pressing a
  key right after the controller's menu button no longer closes the game, textures fall back to normal memory when the
  graphics card is full, and a mod's plugin gets another try when Windows has taken its memory address. Setup tries
  again after a compiler crash and recovers a build kit left half upgraded. Thanks to the TotK Recomp team.
- **Placed objects finish fading in above 63 fps (1.4.3):** one more place where the game added 2.1 x the frame time, cut to a
  whole number, to an object's opacity. Above about 63 fps that is 0, so the object could stay see-through or invisible until a
  slower frame. The other four places were fixed before.
- **Smaller picture fixes:** rendered textures that exist only on the graphics card are kept longer when very many
  textures are in memory, a grass distance below 100 % reuses the last frame's grass cut map as the full distance does,
  and HDR is found on displays whose driver lists more than 64 picture formats.
- **Hood up / down:** a key or a controller combo lowers or raises the Hylian Hood in play, as Cece in Hateno Village
  does (`hood_key`, `hood_pad`, on the Keybinds tab; none by default), with and without ZGW. A saved armor set still
  counts as worn with the hood the other way.
- **Inventory+ in clean photos:** a screenshot with *Clean photos* on (the default) still leaves out the FPS counter,
  messages and the port's other overlays, and now keeps the Inventory+ screens, which take the place of the game's own
  inventory. With *Photo size* on the game's resolution, a photo with such a screen is the window's size.
- **ZGW poses on the ability wheel (ZGW patch, new):** a switch under ZGW on the Mods tab turns the wheel's Map slot into
  *ZGW*, with the logo from your own ZGW files, and opens ZGW's pose menu from there. In it, `A` picks the pose and `B`
  leaves. The map still opens with Minus. Off by default, works at once; game 1.2.1 and 1.4.3.
- **ZGW poses in normal play (ZGW patch, new):** with this switch under ZGW on the Mods tab, your character holds the pose you
  picked in ZGW's pose menu whenever you stand still, not only in the selfie camera. Walk and the game's own animations
  return; pick the pose again to stop. Off by default, works at once; game 1.2.1 and 1.4.3.
- **Several patches per mod:** a mod such as ZGW can now have more than one patch, each with its own switch under the
  mod on the Mods tab (`mod_patches_off`, `mod_patches_on`). A patch can be off by default and bring its own
  description. When two patches change the same file, the one shown first is used and the log says so.
- **Every effect of an armor piece in the inventory:** a piece with more than one effect, as many of ZGW's are, now shows
  all of their icons in the armor grid, and the list beside Link names every effect of what he wears with its level. The
  game itself showed one effect per piece. The effects always worked, only the inventory left them out. Works on game
  1.2.1 and 1.4.3.
- **Looks at the camera:** under *F1 › Camera › Free camera › Follow Link*, *Look at the camera* makes the player
  look at the free camera, with the eyes or with the head and eyes, and look ahead again when it goes behind. The
  head turns up to 45° and the eyes lead it; the eyes move on characters with movable eyes, such as ZGW's Zelda. Off
  by default (`freecam_player_look`).
- **Majora's Mask everywhere (cheat, new):** a switch on the Cheats tab makes monsters act as if you wore Majora's
  Mask. They see you and leave you alone until you hit one, which fights back. Bosses and enemies that ignore the mask
  still attack. Off by default; game 1.2.1 and 1.4.3.
- **Animals ignore Link (cheat, new):** birds, deer, boar, fish, blupees and other wildlife no longer notice you, for
  hunting and photos. Farm animals and dogs ignore you too; hits, fire and blasts still scare them, and bears, wolves,
  horses and cuccos act as usual. On the Cheats tab, off by default (`cheat_animals`); game 1.2.1 and 1.4.3.
- **Look presets:** save your picture settings (color, light, fog, depth of field, effects) as a small text file, share it
  and load one somebody shared, under *F1 › Graphics › Look presets*. Presets can also switch by themselves: one for the
  day and one for the night with a fade between them, and one each for the sky, the Depths, caves and shrines. The page
  shows where the game says Link is and which presets are in the picture. Your own settings stay as they are and come back
  when you turn it off. Off by default (`look_auto`). ([guide](docs/menu.md#look-presets))
- **Shader manager:** take groups of the game's own shaders out of the picture while you play, such as grass, water, gloom,
  rain, far lights, lens flare or cel shading, under *F1 › Graphics › Shader manager*. Each row shows how
  many of these shaders the game has and how many are drawing now. Everything is on again at the next start.
  ([guide](docs/menu.md#shader-manager))
- **A new settings menu:** tabs along the top, one page per subject, and the game in view beside the settings while you
  change them. Start gathers the common settings and everything you changed, each row says what it does in one sentence,
  fine-tuning stays folded away, and the search shows the settings themselves so you can change them there. Hold `H` or
  the right stick to put the menu aside, press `X` to set a row back to its default, and drag sliders with the mouse.
  Type an exact value on any slider or number row; it shows the range it takes. Enter, a click elsewhere or moving to
  another row sets it, `Esc` cancels, and a double-click no longer closes the box. *Restart* and *Quit game* stand at the
  bottom right of every page, and a page where you changed something can be set back to its defaults in one go.
  It replaces the old menu. ([guide](docs/menu.md))
- **Wet surfaces:** in the rain, ground, stone and grass turn darker and glossier, and puddles spread on level ground
  that mirror what stands around them. It builds up and dries slowly, and places under roofs and in caves stay dry. A
  second strength keeps the world wet in any weather, for photos. Off by default, under *F1 › Graphics › Sky and
  weather*. ([details](docs/graphics-suite.md#wet-surfaces))
- **Realistic water:** finer waves, clearer water, a tint in six colors, sunlight dancing on the bed of shallow water
  and rings around raindrops, each with its own strength. All off by default, on the same page.
  ([details](docs/graphics-suite.md#realistic-water))
- **Two more settings in the menu:** *Mouse speed with the bow drawn* (`mouse_aim_scale`, game 1.4.3 with the direct
  mouse camera) and *Ray-traced shadow distance* (`hwrt_shadow_dist`), which were only in totk.ini.
- **Inventory+, save the outfit you try on:** hold **ZR** on the Armor tab to save the pinned pieces, with what you wear
  next to them, as the first empty armor set, without putting anything on. A tap still equips them, now when you let the
  button go. The grid's blue marks of worn pieces and the effect list follow at once after ZR and after a saved set,
  instead of at the next tab switch or the next time you open the inventory.
  ([guide](docs/inventory-plus.md#try-armour-on))
- **Actor spawner, more control:** spawn up to 100 actors at once, from a tenth to ten times their size, in front of Link, at
  the free camera or at map coordinates, with a shift in every direction. Set their health, what they drop and any other value
  the game's own placed actors carry, and save whole setups to load again or share
  (*F1 › Game › Cheats*). ([guide](docs/spawner.md))
- **Actor randomizer:** other enemies, bosses, items, weapons and sizes across Hyrule and the Depths, each with its own switch
  and all drawn from a seed you choose. Quest and story actors keep their places. Off by default; use a save you do not mind
  losing (*F1 › Game › Cheats*). ([guide](docs/randomizer.md))
- **Auto-attach to arrows:** turn it on under *F1 › Game › Gear*, and the material you last
  attached goes on the next arrow after every shot. Each arrow still uses one from your pouch. Pick another material to
  switch, remove it to stop; it also stops when you run out. Off by default (`auto_attach`).
- **Bigger dream home:** your house in Tarrey Town can have 128 rooms instead of 15, and its shop stocks 99 of most rooms.
  Turn it on under *F1 › Game › Quality of life* and restart. Keep it on once you have more than 15 rooms, or the game
  drops the rest. Off by default (`dream_home`). Suggested by motenai. ([guide](docs/mods.md#bigger-dream-home))
- **Pause the world:** stop Link, enemies, physics, weather, effects and sound where they are and fly the free camera
  around the moment; the settings menu works too. Use the row on *F1 › Camera › Free camera*, or set a key or a pad
  combo on *Keybinds* (`pause_key`, `pause_pad`, both off by default).
- **Teleport to coordinates and to your own places:** on *F1 › Game › Teleport*, type the three numbers the minimap
  shows and Link goes there, at once when it is near and with a loading screen when it is far. Save the spot he stands
  on, name your places, go to them again or delete them; *Go back* undoes the last trip. The list is `teleports.txt`
  next to `totk.exe`, plain text you can share.
- **See Link while you change settings:** turn on *Show Link beside the menu* under *F1 › Camera › Game camera*,
  and the camera moves in front of him when the menu opens and back when it closes. Set the side, height, distance and
  zoom, blur what is behind him, and keep or hide the HUD. Off by default (`menu_cam`).
- **Poses and expressions:** *F1 › Camera › Poses* lists every animation your game has for Link, well over a thousand, and
  plays the one you pick: repeat it, slow it down, pause it or step through its frames for a photo. Hold an expression
  with it or on its own. It works with Zelda from ZGW and her own animations too. Save a favorite and play it with a key
  or button of your choice (*Keybinds*). Stop, and the game's own animation is back at once.
  ([guide](docs/poses.md))
- **No idle fidgeting** (*F1 › Camera › Poses*, off by default): Link stands still instead of yawning, stretching or shaking
  his hand when you leave him alone (`anim_no_idle`).
- **Slower, exact free camera moves:** hold the left stick's click or Left Shift in flight, and the camera moves, turns,
  rolls and zooms at a fifth of the speed. L and R still halve and double the flight speed; the new speed now shows on
  screen, and your next flight keeps it. Change or turn off the button and key under *Keybinds* (`freecam_slow_pad`,
  `freecam_slow_key`).
- **More free camera hotkeys:** in flight, hold both triggers and press a button, or use a key. Left face button or `H`
  brings the camera back to Link, right face button or `U` undoes the last teleport, D-pad up or `K` adds a path
  keyframe, top face button or `P` plays or stops the path, D-pad right or `V` goes to the next saved view, and D-pad
  down or `B` saves the view in an empty slot. `U` also works right after a teleport, with the free camera off. Change
  them under *Keybinds*.
- **Camera paths at an even speed:** a path keeps one speed all along, however far apart its keyframes are. Put two
  keyframes in the same spot for a pause. Your saved paths play this way too; turn *Even speed* off to get the old
  timing back (`freecam_path_even`).
- **A camera sequencer:** camera paths have a page of their own, *F1 › Camera › Camera paths*. Give each keyframe its own
  time and movement (smooth, even, slow start or stop, stay and cut), jump to it, reorder, replace, insert or remove it,
  and play one stretch or from any keyframe on. Pause, go to any second, and hold the last frame at the end. Move and
  turn a whole path about its root point, bring a saved one to where you stand, and keep the camera on that point or on
  Link. A line in the world and a time bar show the path; both start off. Your saved paths load and play as before.
- **Lock the free camera on to anyone:** point it at a person, enemy, animal or horse and press D-pad left with both
  triggers held, or `L`. Follow, aim, orbit, dolly zoom and automatic focus then work on that character instead of Link,
  and *Aim height* picks the head or the feet. Press it again to go back to Link.
- **Record and replay a free camera flight:** both triggers and the right stick's click, or `O`, record what you fly, up
  to five minutes; the left stick's click, or `I`, plays it again. *Smooth the replay* evens out shaky steering. The
  last flight is kept in `freecam-flight.txt` (*F1 › Camera › Camera paths*).
- **A free camera that stops at walls:** turn on *Stop at walls and ground* and the camera slides along them instead of
  flying through. It works around Link, where the game has its collision loaded. Off by default (`freecam_walls`).
- **Flight readout:** speed, field of view, tilt, height and distance to Link or your subject in the corner while you
  fly, never in a screenshot. Off by default (`freecam_readout`).
- **Actors on a path:** let the actor you spawned last, Link, or the creature in the middle of the picture travel along a
  camera path, on the ground or at the path's height, by itself or while the camera follows a path of its own. They walk
  or run in step with it and go back to their own animation at the end; kinds without a walking animation glide. Up to
  eight at once (*F1 › Camera › Camera paths › Actors on a path*).
- **Texture packs take less memory:** the game no longer sets aside twice the extra texture heap. With the 4K pack and
  ZGW it reserves about 15 GB instead of 18, and with the heap at 16384 MiB about 29 GB instead of 44; textures get as
  much room as before. *F1 › Mods › Texture packs* now also shows how much texture memory is in use and the most since
  the start, so you can see whether you need a larger **Extra texture heap**.
- **Extra texture heap no longer asks for more than your PC has:** at 16384 MiB the game reserves about 29 GB, which could
  stop it at start on a PC with less memory. It now lowers the extra to what the PC can spare and says so under
  *F1 › Mods › Texture packs*. What a texture pack needs is never cut. Turn it off with `tex_heap_guard = 0`.
- **Mute the heart sounds** (*F1 › System › Sound*, off by default, applied at the next start): one switch silences
  hearts filling up, extra hearts and broken hearts coming back, the other hearts broken by gloom. The low-health alarm
  stays. Handy with a mod that heals Link little by little. Suggested by insan1tytest.
- **Normal colors on Autobuild parts:** turn it on under *F1 › Game › Quality of life*, and parts Autobuild makes from
  Zonaite keep their own colors instead of turning green; the glue between them stays green. They still vanish like
  Zonaite copies, so you can no longer tell them from real parts by looking. It applies to the next thing you build.
  Off by default (`autobuild_normal_look`).
- **Start the game from the Companion, with profiles:** the Companion's first page has a **Play** button and your
  profiles, each with its own saves and mod list. Make one for a second playthrough, or copy your save into one with
  all mods off to see whether a mod causes a problem. Each profile keeps its own marks on the Compendium map.
  ([guide](docs/companion.md#play-and-profiles))
- **Problem reports hide more:** the Ctrl+F8 report now also takes out the game folder, your home folder, key files,
  32-digit hex values and e-mail addresses, as the Companion's report does. The Companion's report now also takes out the
  computer name.
- **Exact time, faster days, climate and clouds** (*F1 › Game › Cheats*, World): pick the minute as well as the hour,
  let a day last a half to a thirtieth of its length, give all of Hyrule one region's climate (*Dark woods* turns the
  sky black), and swap the pattern of the clouds (`world_time_min`, `cheat_day_length`, `world_climate`,
  `world_clouds`). *Day length* 2x to 4x now lengthens days by that much at any frame rate; at 60 fps they used to last
  half as long as shown.
- **Camera speed per direction:** left/right and up/down each have a slider under *F1 › Camera*, for the stick and the
  mouse (`cam_speed_x`, `cam_speed_y`).
- **Map cursor speed:** a slider under *F1 › Controls* for how fast the stick moves over the map (`map_cursor_speed`).
- **Lens flare strength:** 0 to 300 % of the game's own, under *F1 › Graphics › Effects* (`lens_flare`).
- **Frame limits for menus and cutscenes:** a lower limit while the inventory or map is open, and one for cutscenes, for
  example 30 fps as on the Switch (*F1 › Graphics › Frame rate*, `menu_fps`, `cutscene_fps`).
- **Benchmark flight:** the camera flies the same path over Kakariko Village, Lookout Landing and a Faron forest at
  10:00 under a clear sky and writes a benchmark report for each, once or over and over (*F1 › Graphics › Frame rate*).
- **Hidden fuses:** two switches under *F1 › Game › Gear* stop drawing what is fused to Link's weapon or shield, so they
  keep their own look while the fuse still gives its power and effects. Magic rods keep showing their gem. Off by
  default (`fuse_hide_weapon`, `fuse_hide_shield`).
- **No more reddish lines on the ground with the 4K texture pack:** the HDPacks 4K pack's ground texture has a faint
  reddish band in nearly every tile, which draws long parallel lines across snow and other open ground. Setup now
  makes a corrected copy from your own pack, for its 1440p copy too; the pack itself is not changed. Run Setup again if
  you add the pack or make the 1440p copy later. Its switch is under the pack in the Mods tab.
- **Dye your outfit from the menu:** *F1 › Game › Gear › Dye outfit* dyes the clothes you wear at once, all together or
  piece by piece, free and without the dye shop. With ZGW, its skin, hair, eye and nail colors are there too, for all
  outfits or only the one you wear. Both are saved like a choice made in the shop.
  ([guide](docs/inventory-plus.md#dye-your-outfit-from-the-menu))
- **Detailed character shadows (ray tracing):** turn it on under *F1 › Graphics › Ray tracing*, and people get their own
  rays at full resolution: an arm, the hair or a fold of clothing now shades what lies right under it, instead of the
  game's blurry blocks. Works within 28 m of the camera and switches live, so you can compare. Off by default
  (`hwrt_chars`).
- **Ray tracing at 1440p:** at output sizes where the scene has an odd width or height, such as 2560x1440 with DLAA, the
  ray-traced sun shadows darkened the finished picture instead of only the sunlight, and the sky light and the bounce
  light did nothing. All three now work at every size.
- **Spawn actors from your mods:** the spawner's list (*F1 › Cheats › Spawn*) now includes the new enemies, armor and
  objects of any mod you have on, with the mod's name under each. It follows the game's language and the names your
  mods change, and updates when you turn mods on or off. The setup no longer makes the list.
- **Movement speeds as sliders:** set how fast Link sprints, walks, climbs, swims and glides, each from a quarter to five
  times the game's speed (the glider to ten), under *F1 › Cheats › Movement*. They change while you play. The old climbing, swimming and
  glider speed cheats are now these sliders; what you had switched on carries over (`speed_run`, `speed_walk`,
  `speed_climb`, `speed_swim`, `speed_glider`).
- **Stamina, your way:** two sliders under *F1 › Cheats › Stamina* set what actions cost and how fast the wheel fills up
  again, and four switches make only sprinting, gliding, climbing or swimming free (`stamina_drain`,
  `stamina_recovery`, `stamina_free_*`).
- **Moon jump:** choose a button under *F1 › Cheats › Movement* and Link rises for as long as you hold it, as fast as you
  set (`moon_jump`, `moon_jump_speed`).
- **Gravity:** make Link lighter or heavier, or the whole world with everything in it, from none at all to five times the
  game's; a switch keeps the paraglider at its height (`gravity_link`, `gravity_world`, `glider_float`).
- **Link's size:** from a fifth to five times his own, while you play (`link_size`).
- **Fixed: ray-traced lighting on 1.4.3** now follows the game's own curve for dark corners where the place has one of
  its own, as it already did on 1.2.1.
- **Add armor to your inventory:** pick any armor under *F1 › Cheats › Spawn*, your mods' armor included, and choose
  **Add to inventory**. Spawned armor used to hang in the air where Link could not pick it up.
- **Loose cloth:** a slider under *F1 › Mods › Installed mods* that makes capes, hoods, scarves and skirts swing more from less
  movement, much like in the Switch 2 version. It works on both game versions and with ZGW's outfits; hair and ZGW's
  body physics stay as they are. At high values cloth can pass through the body. Off by default (`cloth_loose`).
- **Fixed: long lists in the menu stopped at 128 entries,** which hid most of the spawner's armor and materials.
- **Actor watcher:** a new page, *F1 › Game › Actors*, lists everything the game has loaded around Link, with distance,
  type and health. Search and sort it, follow one actor on the screen, and freeze, hide, move or delete it. Off by
  default (`actor_watcher`).
- **Enemy health on the screen:** *F1 › Game › HUD › Enemy health* shows a bar, numbers or both above the enemies near
  Link, up to the distance you choose. Off by default (`enemy_health`, `enemy_health_range`).
- **Damage per second:** *F1 › Game › HUD › Damage per second* counts what the enemies near Link lose in a fight, with the
  total and the last hit. Off by default (`damage_meter`).
- **Stamina bar:** *F1 › Game › HUD › Stamina bar* keeps Link's stamina on the screen as a bar, numbers or both. Off by
  default (`stamina_bar`).
- **Durability always visible:** *F1 › Game › HUD › Durability always visible* keeps the uses left on Link's weapon, bow
  and shield on the screen. Off by default (`durability_hud`).
- **Particles in the air:** fireflies at night, butterflies by day, falling leaves, ash and embers around Death Mountain
  and extra snowflakes, each with its own amount under *F1 › Graphics › Particles*. They follow the time and the weather
  and stay out of caves and houses, or show all the time when you set *When they show* to Always. All off by default.
  ([guide](docs/graphics-suite.md#particles))
- **Rain you can see on things:** drops on the camera lens, and water dripping from roofs, rocks and branches while it
  rains and for a while after (*F1 › Graphics › Particles*, off by default).
- **Placed particles:** set down up to eight spots in the world that give off fireflies, butterflies, leaves, embers,
  snow or sparkles, and choose their amount and reach. They stay after a restart. Turn it on under *F1 › Graphics ›
  Particles*; you can pick a key or gamepad button under *Keybinds*. Off by default (`emitters`).
- **Cheats for Link and enemies** (top of the *Cheats* tab): set the damage Link deals (0.1 to 100 times, in place of the
  old 2/4/10/30 choice) and takes (0 to 10 times), and let him heal slowly out of combat. Heal or defeat Link, or
  defeat every enemy nearby, with one press. Change his hearts, heart containers, stamina and stamina wheels while you
  play; the maximum values are saved with your game. Dropped materials, weapons, bows and shields can come with up to 20 extra copies
  (`cheat_damage`, `damage_taken`, `health_regen`, `health_regen_delay`, `drop_copies`).
- **Fairy and arrow material cheats:** fairies are not used up, or do not save Link at all, and materials put on arrows
  stay in your pouch, also with *Auto-attach to arrows* (`cheat_fairies`, `cheat_no_fairy`, `cheat_arrow_materials`).
- **Mods with bigger models load:** a model or outfit no longer goes missing when a mod's version of it is much larger
  than the game's and the mod brings no size table of its own. The memory set aside for it now follows the size the
  model file states, not a guess from its compressed size.
- **Volumetric fog:** fog that lies over the ground and that light shines into. The sun stands in it in shafts, light falls
  through a cave's mouth, and torches, lanterns, campfires and your placed lights glow. Set its strength, height, clear
  distance, sunlight, lamps and tint under
  *F1 › Graphics › Sky and weather*. Off by default (`vfog`).
- **Cloud shadows in every weather:** the game's drifting cloud shadows can also show under a cloudy sky, and darker than
  the game has them. *Sky and weather*, Clouds; 0 keeps the game's own (`cloud_shadows`).
- **Sky color and environment color:** brightness, saturation and a tint for the sky, and the same for the light on the
  land. Changes at once (*Sky and weather*; `sky_brightness`, `env_brightness` and their siblings).
- **Compare without effects:** one key or gamepad button turns every picture effect of the port off, so you see the
  game's own picture, and the next press brings them all back with your settings as they were. Set it under *Keybinds*
  (`effects_bypass_key`, `effects_bypass_pad`, none by default), or use the switch at the top of *F1 › Graphics ›
  Effects*. ([guide](docs/graphics-suite.md#compare-without-effects))
- **Sharpening for every resolution (off by default):** Graphics → Image quality → *Sharpening* (`scene_sharpen`, 0 to
  100 %) sharpens the 3D picture before the HUD, at native resolution and with DLSS, FSR or TAA, in SDR and HDR.
- **Watercolor look (off by default):** Graphics → Effects → *Watercolor* (`watercolor`, the brush size, and
  `watercolor_edges`, how hard the strokes' edges are) paints the 3D picture and leaves the HUD as it is.
- **Depth effects (off by default):** Graphics → Effects → Depth. *Color only in focus* (`depth_color`) greys and darkens
  everything outside a range around the focus. *Distance fog* (`depth_fog`) lays a colour over the far picture; with
  *Hard cutoff* it is a green screen, and *Set up a green screen* sets it all with one press. *Depth view* shows the
  distances while you tune. The focus is the one the depth of field uses: the middle of the picture, a distance or Link.
- **Adaptive exposure (off by default):** Graphics → Effects → *Adaptive exposure* (`auto_exposure`) darkens glaring scenes
  and brightens dark ones over a time you set, within limits you set, in SDR and HDR.
- **Motion blur for moving objects (off by default):** *Blur moving objects* under Motion blur (`motion_blur_objects`)
  blurs enemies, Link's limbs and anything else along its own path, not only the world along the camera's.
- **TAA without DLSS or FSR (off by default):** Graphics → Image quality → Upscaler → *TAA (built in)*
  (`scene_upscaler = taa`) smooths edges and shimmer over several frames on any graphics card. It also takes the smaller
  scene sizes of the Quality to Ultra performance modes. After a restart.
- **Infinite durability and infinite health are safer:** both cheats now ask the game for the maximum. Until now they
  read it from a place in memory where it only usually is. Nobody reported a wrong number.
- **A new look for the TotK Companion:** it wears the colours of your F1 menu theme, your own colours included. The Play
  page and the save slots show the picture of where you left Link, and the pages lost their clutter.
- **Start settings before the game starts:** the companion's new page sets the resolution, upscaler, ray tracing, HDR,
  language and more, and each profile keeps its own. **Fill in for this PC** picks them for your graphics card.
- **Before you start:** the Play page says when your mods make the game rebuild and can do it ahead of time, backs up your
  save, and finds and installs updates.
- **Safe start:** starts once without mods and with plain settings on a copy of your save, to find out whether a mod or a
  setting stops the game from starting.
- **A rebuild keeps your language:** when mods made the game rebuild, the setup put the language back to the one chosen
  at the first install.

## 1.8.0 — 2026-12-23

In short: Spawn actors, try on armor, rearrange the inventory, travel faster and take better photos, with cloth physics fixed at high frame rates.

Highlights:

- **Actor spawner** (Cheats tab): put enemies, weapons, food, Zonai devices and more in front of Link.
- **Inventory+** lets you try on armor before you equip it, and move its panels with the mouse.
- **Quick fast travel** takes about half as long, and the picture no longer freezes in the loading screen.
- **Photo tools and more colour:** a self-timer, framing guides, saved views, five blur styles and split toning.
- **Cloth, hair and body physics** move the same at any frame rate, also with ZGW.
- **New switches:** Free Autobuild, weapon durability, a ragdoll button, pickup popups and exclusive fullscreen.
- **Bigger texture heap,** up to 16384 MiB, for the 4K pack beside ZGW's Zelda patch.
- **Sharper DLSS and FSR** below native, and TKMM merges with ZGW work as they are.

- **Updating keeps mods with code working (#367):** the first 1.8.0 download, withdrawn the same day, could leave ZGW and
  other mods with code *On / not used* after an update, because Setup reused the previous build's mod code in a step
  that cannot link it. Setup now builds that step fresh, and running it on an affected install repairs it. If you
  already have that first 1.8.0, download 1.8.0 again and run Setup on the same folder: the version number is the same,
  so the game does not offer it as an update.
- **Extra texture heap goes up to 16384 MiB** (*F1 › Content › Texture packs*, `tex_heap_extra_mb`; was 6400) on game
  1.2.1 and 1.4.3, with up to 1024 MiB more on top for mod patches. The 4K pack at 6400 MiB beside ZGW's Zelda patch no
  longer comes up 464 MiB short. Set only what a pack needs: at 16384 with the 4K pack the game uses about 22 GB of RAM
  and reserves about 43 GB of RAM and page file.
- **Music volume works on the music already playing:** setting it to 0 now silences the music at once. Before, music
  that had started before you moved the slider could play on as a sound effect. Boss, dragon and stable music and
  music from mods now follow the Music slider too, and sounds such as a heart refilling, which followed it by mistake,
  are effects again. A story cutscene's soundtrack is one recording with its effects, so it still follows the SFX
  slider. Reported by sephiroth86.
- **Compendium map positions match the game:** a place's coordinates, the ones under the mouse, *Copy coordinates* and
  the Hero's Path now read like the minimap. The height was about 106 too high and north and south were swapped.
  Reported by xthik806.
- **Linux: the setup makes the no-cel-shading changes for ZGW's Zelda.** The AppImage carried only the Windows program
  that writes the textures, so the step always failed with *Permission denied* and Zelda kept ZGW's own textures.
  Install the new AppImage over your folder and the setup makes them. Reported by xthik806 and xxfireballxx.
- **Zoom works in the Purah Pad camera with first person on:** the view no longer jumps back to the first-person width
  whenever the camera is held still, so zooming in and out works again and the zoom stays where you left it (1.2.1 and
  1.4.3).
- **Quick fast travel** (*F1 › Play › Quality of life*, off by default): Link leaves and arrives in about a second each
  instead of about five. In a test four trips took 9 to 11 seconds instead of 17 to 20; the loading in between is the
  same (`quick_travel`).
- **Ragdoll button** (Keybinds tab): a key or gamepad combo of your choice makes Link go limp and tumble the way he
  was moving. It does no damage by itself, though a fall still hurts, and he gets up on his own. Game 1.2.1 and
  1.4.3, off until you pick a button. Suggested by Lulu.
- **Actor spawner (Cheats tab, Spawn):** spawn enemies, weapons, bows, shields, food, materials, Zonai devices,
  animals, armor and objects in front of Link, picked by the names the game shows. Enemies can get a weapon, shield,
  bow and a fuse on the weapon; a spawned weapon takes a fuse. Insert repeats the last spawn, *Take
  away spawned actors* removes them, and *Actor name* spawns any actor typed by name. The setup makes the list from
  your game files. Game 1.2.1 and 1.4.3. ([docs/spawner.md](docs/spawner.md))
- **Inventory layout editor** (*F1 › Play › Inventory+ › Inventory layout › Edit with the mouse*): drag the inventory's panels (items and
  tabs, description, hearts, stamina, energy cells, rupees) to move them, pull an edge or corner to stretch them, and
  save the result as a layout. Switch between your layouts and the game's own at any time; the game's own is the
  default and comes back exactly as it was (`ui_layout`).
- **No more circle in the sky overhead (#328):** with *Higher clouds* on (until now called *Clouds among the sky
  islands*), a disc of bare sky no longer hangs straight above you with the clouds cut off at its edge. The game stops
  drawing the clouds when they are too far away, so the raised clouds now sit lower than before (`scenery_cloud_high`).
- With Eye highlights on, outfits with glossy or non-skin faces (such as ZGW's Chuchu Queen's Heart) no longer glow, flicker, or shift hue between eyes.
- **Photo tools for the free camera** (*F1 › Play › Camera & photo*). While it flies, **A** takes a photo, **Y** steps
  through your colour looks (`color-luts`) and **X** through framing guides (thirds, golden ratio, centre cross). The
  camera can travel with Link, keep aiming at him, circle him by itself, fly level, sway as if hand-held and dolly
  zoom, and five views can be saved and returned to. Depth of field can focus on Link.
- **Better screenshots:** a self-timer of up to 10 seconds, photos at the game's own resolution when it is above the
  window's, cuts to square, 4:5, 9:16, 4:3 or 21:9, a switch that hides the HUD for the photo only, and a button that
  opens the folder. **Screenshots now leave out the port's own overlays** such as the FPS counter; *Clean photos* off
  brings them back.
- **More colour (SDR):** hue and saturation of red, yellow, green, cyan, blue and magenta one at a time, split toning
  with a colour each for shadows and highlights, and a fade. All neutral until you move them.
- DLSS and FSR below native (Quality, Balanced, Performance) are much sharper: the game's own FXAA no longer blurs
  the picture before the upscaler gets it, and FXAA off now works in those modes too.
- **Photo-Mode Depth of Field — smoother bokeh & 5 blur styles:** Rewrote the DoF pass as a 5-pass half-resolution
  CoC-weighted bokeh pipeline with mip-assisted concentric-ring gathering, removing the halftone/stipple grain on
  blurred edges at 4K while keeping sharp foreground silhouettes clean. Adds five live-switchable **Blur style**
  options (*F1 › Play › Camera & photo*): Circular Bokeh, Soft Gaussian, Hexagonal (6-blade), Anamorphic Oval, and
  Soap-Bubble / Swirl (`dof_style`).
- **TKMM merges work as they are:** put TKMM's export in its own folder in `mods`, also when TKMM splits it into
  `RomfsLiteEX` parts, as it does with ZGW. The setup joins the parts at the next start and leaves out UltraCam and
  WiiXLaunch. ZGW no longer has to be a separate `.tkcl` or go through the converter.
- **A second ZGW in the mods folder no longer switches off ZGW's memory growth.** With `ZGW-1.0.8.tkcl` on and an unpacked
  `ZGW` folder beside it (even switched off), ZGW took the other copy for UltraCam and left the game's memory for textures
  and menus at its normal size, which its own files can fill. The game then started one panic Blood Moon after another.
  The benchmark report and Discord status also show ZGW again in that case.
- **Problem reports carry the sound:** with *Problem recorder* on, the video in a Ctrl+F8 report now has the game's
  sound. The log also says when the game stops feeding the sound output or starts no new sound for 30 seconds, to
  track down reports of sound that dies or loops until a restart.
- **Soft shadows and contact shadows change at once:** both sliders under *F1 › Graphics › Lighting* now work while you
  play, without a restart (`pcss`, `contact_shadows`).
- **Window mode:** *F1 › Graphics › Display* now offers Windowed, Borderless fullscreen and Exclusive fullscreen in
  place of the Fullscreen switch, which was always borderless. Exclusive fullscreen (`fullscreen = exclusive`) takes
  over the screen while the game is in front and gives it back on Alt+Tab; where the driver refuses, the window stays
  borderless and the row says so. Existing `fullscreen = 0` and `1` settings keep their meaning.
- **Cloth, hair and body physics at any frame rate (1.2.1 and 1.4.3, #262):** above 33 FPS the game's cloth solver now
  always steps by 1/30 s, the step its cloth and ZGW's outfits and body are made for, and each frame shows the motion
  between two steps. Before, ZGW's capes, shawls and body bounce grew stiffer, faster and more jittery with every
  extra frame. No setting to turn on.

- **Free Autobuild:** a new switch under *F1 › Play › Quality of life › Building* lets Autobuild supply missing parts
  for no Zonaite, even with none in your pouch. Off by default, and it changes no other Zonaite cost
  (`free_autobuild`).
- **Weapon durability slider:** under *F1 › Play › Gameplay & saves*, make weapons, bows and shields wear out up to
  10 times slower. They still break, and 1x keeps the game's own wear (`durability_mult`).
- **No more freeze during fast travel (1.2.1 and 1.4.3):** the picture no longer stands still for up to 0.8 seconds in
  the loading screen of a fast travel or save load. The game used that time to tidy its texture and model memory, more
  often the longer a session lasted; it now does one short step instead (`travel_freeze_fix`).
- **Try on armor:** with this on under *F1 › Inventory+ › Armor*, Link in the inventory shows the piece under the
  cursor, or the set picked in the set rows, in its own dye, before you equip it. **ZL** pins a piece so it stays on
  while you try others, and holding **ZL** unpins all. **ZR** equips everything you pinned at once. Moving on or closing
  the inventory brings your own outfit back. Off by default (`armor_preview`).
- **Armor sets and costumes:** putting a saved set, a set row or an automatic outfit on over a costume that fills all
  three slots now takes the costume off, and putting a costume on empties the other two slots, as the game's own
  inventory does. An automatic costume comes off again when the Depths or the night end, and *Previous
  outfit* also brings back a slot that was empty.
- **Inventory camera frames each armor piece by its own size** instead of three fixed shots, with a zoom and a height
  slider for head, body and leg armor. Bows are framed by their full length.
- **Quicker starts and updates:** the game reaches the loading window sooner with large mods and texture packs, and
  with cel shading off its shaders are prepared on all cores. Setup rebuilds ZGW's skin files only when they changed
  (seconds instead of about a minute).
- **Fewer hitches:** the port stops setting memory pages aside for the rest of the session once doing so holds up a
  frame.
- **Menu translations:** everything new is translated in twelve languages, and the Autobuild and free camera pages
  were corrected; several rows there had been translated without their context.
- **The Materials page is translated:** it was in English in every language. Its rows and material names can also be
  changed in a community translation file now.
- **Better Simplified Chinese:** over 700 menu texts were rewritten in natural Chinese. Many had been translated word by
  word and said the wrong thing. Thanks to 咕咕嘎嘎呀 for the polished translation; the menu credits them.
- **Autobuild crash guard on 1.4.3:** the check that keeps the preview of a blueprint holding an actor, such as
  Ganondorf, from crashing on 1.2.1 now covers the same code in 1.4.3 (`autobuild_guard`).
- **Steady detail under load is now Steady resolution under load:** the old name and text said it kept model and texture
  detail, as the emulator mod it comes from does. It really empties the game's list of dynamic resolution steps, so the
  3D scene stays at full size, the same as *Dynamic resolution* off. The setting works as before; only its name and
  texts changed, in every language (`lod_steady`).

- **Pickup popups (Quality of life tab):** switch off the counter that pops up when your rupees or your Poes change,
  each on its own and at once. Two more switches hide the item name shown after a pickup, or every top-right counter;
  those two need a restart. All off by default.

## 1.7.3 — 2026-12-20

In short: A reorganised 21-page menu adds Inventory+, Materials, Quality of life and Companion tabs, and Cel shading off stops popping in and flickering.

Highlights:

- **Inventory+** under *F1 › Play › Inventory+*: 50 saved outfits, nine quick slots and a browser for the armour you own.
- **Materials** under *F1 › Graphics*: with Cel shading off, outfits and ZGW gear get cloth, leather, metal and fur looks.
- **Quality of life and Companion tabs** return in a reorganised menu, with shortcuts to the Companion's map, saves and mods.
- **Cel shading off** no longer pops objects in or flashes the lighting at each start, and hair loses its dark streaks.
- **Armor sets** save outfits with pieces past the first 150 of ZGW's longer armour list.
- **The Blood Moon loop is fixed** with ZGW's Zelda changes and no texture pack.
- **The Companion** lists every checked Autobuild and opens the desktop's own file dialogs on Linux.

- **Inventory+:** Adds *F1 › Play › Inventory+* with a master switch (off by default), 50 saved outfits and nine quick
  slots, an owned armour browser with in-memory icons, ZL/ZR single-slot views, projected outfit stats, favourites,
  Ctrl+F fuzzy search and an R3 overlay on the game's Armor tab.

- **Outfit material layer & Materials tab:** With Cel shading off, outfits and ZGW gear now use 5-bit per-material
  PBR profiles (cloth, leather, satin, fur, metal, skin, matte hair, and SSR skipped on hair), generated
  automatically by Setup alongside ZGW Clean Skin and tuned live under *F1 › Graphics › Materials*. Legacy ZGW skin
  maps are converted in memory, and exiting Free camera restores all driven camera roll offsets cleanly.

- **F1 menu — Quality of life and Companion tabs:** Quality of life returns under *Play* with grouped sections
  (Exploration, Building, Equipment, Convenience, Visual clutter and HUD elements), mouse-wheel gameplay tweaks move
  to *Controls*, and a dedicated *Companion* tab under *System* adds live connection status, direct shortcuts to the
  Companion's map, saves, mods, wiki and problem report pages, the coordinates switches and **Open log folder**.

- **Companion Builds tab lists every checked build:** each build posted in the Discord server's `#autobuild-codes`
  shows in the tab a few minutes after the bot accepts its code, the ones staff marked Featured first. Before, the tab
  stayed empty until staff featured a post.
- **Companion file windows on Linux** open the desktop's own dialog (zenity, or kdialog on KDE) before Tk, so they
  work on Wayland without XWayland. When none can open, the Saves, Mods and ZGW wiki pages now ask for the path as
  text too, as the map already did.
- Armor sets save and wear outfits with pieces past the first 150 of the armour list, which ZGW's longer list reaches. Saving with no armour worn keeps the set as it was.
- With Cel shading off, hair keeps more light in its own shade, and character shadow edges no longer shimmer.
- With Cel shading off and ZGW, hair no longer shows dark grey streaks along its shine.
- With Cel shading off, smooth character, item and menu pipelines are now saved in `pipeline-keys.bin` and prewarmed at boot instead of rebuilding and skipping draws on every start, eliminating objects popping in and lighting flashes when entering the world or opening the inventory. Also fixes UNORM8 G-buffer bit decoding (`round` instead of `trunc`) in `cel_off.glsl` and signed/unsigned `OpIEqual` type matching in softened eye-gloss shaders.
- With ZGW and Cel shading off, outfits no longer keep loading and the Blood Moon no longer repeats without a texture
  pack. The game now grows its texture memory for the larger Zelda textures of the recomp no-cel-shading changes (#318).

## 1.7.2.1 — 2026-12-20

In short: Lulu Preset brings automatic colour correction, soft bloom and controlled sharpening to SDR, with separate controls for each effect.

Highlights:

- **Choose Lulu Preset** under *F1 › Color & HDR › Color profile* in SDR. No preset file is needed.
- **Automatic colour correction** adjusts shadows, white balance and midtones as the scene changes. Set how quickly it adapts.
- **Bloom** adds a soft glow to bright areas. Adjust the strength, threshold and width without affecting the HUD.
- **Clarity limit** keeps sharpening from drawing bright or dark outlines along edges.
- **Anti-aliasing** switches to FXAA and High SMAA when you select Lulu Preset.

- **Lulu Preset** adds automatic colour correction, soft bloom and limited sharpening in SDR.
  Choose it under *F1 › Color & HDR › Color profile*. It also enables FXAA and sets SMAA to High.
  You can adjust the black point, white balance, midtones, bloom and sharpening limit separately.

## 1.7.2 — 2026-12-20

In short: Choose from eight colour presets, see more natural skin and hair with Cel shading off, and keep Link’s right arm sharp while gliding.

Highlights:

- **Eight colour presets** range from Golden Hour to Noir. Pick one under *F1 › Colour › User preset*. Setup keeps your saved edits when you update.
- **Skin keeps its own colour** with Cel shading off. Light scattering through blue-grey or grey-green skin no longer turns it brown.
- **Hair looks less glossy** with Cel shading off. Highlights follow the strands and backlighting picks up the hair colour.
- **Motion blur** leaves Link's right arm, hand and held items sharp while gliding and diving.
- **A restart reminder** appears under *F1 › Lighting › Cel shading* when ZGW's Zelda changes are waiting for a restart.
- **Eight colour looks come with the game:** Hyrule Vivid, Cinematic, Golden Hour, Nordic Matte, Storybook, Bleach
  Bypass, Twilight and Noir, each a 3D LUT with a preset. Pick one under *F1 › Colour › User preset*. A preset you
  saved over is kept when Setup updates.
- **Skin and hair with Cel shading off:** the light that scatters under skin takes the skin's own colour, so
  grey-green and blue-grey skins (Midna) no longer turn brown and pale skin looks as before. Hair is far less shiny,
  its highlights follow the strands painted in its texture, and light glows through it in its own colour.
- **Motion blur keeps the right arm sharp while gliding and diving:** the arm and hand, and items held in it, are
  left out of the blur like the rest of Link.
- **Cel shading switches immediately.** The ZGW patch for Zelda loads at startup. The Lighting tab now shows
  when you need to restart for that patch to take effect.

## 1.7.1 — 2026-12-20

In short: Autobuild share codes, Switch controller rumble and gyro fixes, menu translations anyone can write, HUD and lens flare switches, and sky biomes.

Highlights:

- **Autobuild share codes:** paste a code someone posted and the build lands in your Autobuild history; share yours the same way. *F1 › Autobuild*
- **Switch controllers:** HD rumble on Pro Controllers and Joy-Cons, and a gyro that wakes up on the first Bluetooth connection. *F1 › Controls*
- **Translate the menu yourself:** export a template, fill it in, and your language shows up with your name credited. *F1 › General*
- **Hide parts of the HUD:** clock, minimap, hearts and six more, one switch each, plus Hide lens flare. *F1 › Gameplay & saves*, *F1 › Lighting*
- **Sky biomes:** each sky island takes the weather and light of the land below it. *F1 › Lighting › Clouds*
- **Softer skin and hair with Cel shading off,** and the recomp's no-cel-shading changes for ZGW's Zelda for everyone with ZGW. *F1 › Lighting*
- **Mods list at start** shows which mods loaded, and Master Sabers no longer crashes the game at start. *F1 › Mods*

- **Community translations:** anyone can translate the F1 menu into a new language, or correct a built-in one,
  without rebuilding. **General → Community translations** exports a template with every English text beside the
  current translation. A `lang/<code>.txt` file next to the game adds its language to **Menu language**, and the menu
  shows it after **Reload translation files**. Lines whose `%` placeholders differ from the English are left out, so a
  file cannot break the menu. The menu credits each file's translators. Translations accepted in the Discord's
  `#translations` forum ship inside the next version. `tools/lang_file.py` writes, checks and updates files without
  the game. [How to translate](docs/translating.md).
- **Switch controllers:** a Switch Pro Controller or a single Joy-Con now plays the game's own HD rumble, both bands
  with their frequencies, as on the Switch (`rumble_hd = 0` gives them the two-motor rumble other pads get; a Joy-Con
  pair keeps that one). A Pro Controller or Joy-Con that connects over Bluetooth with its gyro silent, which happened
  on the first connection, gets its motion sensors turned on again until data arrives, instead of needing a
  reconnect. SDL 3.4.22 for its Switch driver fixes. SDL still cannot read Switch 2 controllers on Windows, so
  they keep needing a bridge program. [Details](docs/controls.md#nintendo-controllers).
- **Mods list at start (Mods tab):** the top right corner lists the mods that are on, such as ZGW with its file
  count and Cheats, from the first frame until about 10 seconds into the world, so you can see at a glance that
  your mods loaded; a mod the game could not use shows in amber. On by default; `mods_overlay = 0` hides it.
- **Autobuild share codes (new Autobuild tab):** share Zonai builds as text. Paste a code someone posted (it starts
  with `AUTOBUILD1:`) or add a `.cai` or `.txt` build file, and the build becomes the newest card in your Autobuild
  History. Copy any History card as a code, or save it as a `.cai` file. Codes with parts this game does not have, or
  with characters, are refused. [How it works](docs/autobuild-codes.md).
- **Compendium map reads ZGW from TKMM and on Linux:** **Add ZGW from its .tkcl file (TKMM)…** takes a ZGW packed
  by TKMM, read from the copy TotK Recomp Setup merges, so players without a loose ZGW romfs folder get ZGW's chests
  and names. Picking the mod folder instead of the romfs folder inside it works too, folder names match in any case,
  and a failed choice now shows why next to the map data list instead of doing nothing. When no file window can open,
  the page asks for the path as text, with `~` and Wine paths understood.
- **Tenbez Shrine launchers on 1.2.1:** `shutter_fix` now also works on game 1.2.1. Above about 45 fps the two
  launchers threw the stone ball too slowly, so it stuck on the other launcher's rim or fell into the pit. The RomFS
  overlay marks the two launchers in the shrine's map, and the game code scales only that marked speed by the frame
  rate, as on 1.4.3. Rebuild the overlays (run setup again) to get the map change.

- **Keep your character visible near the camera (Camera & photo tab):** the game fades the character out when the
  camera comes close, against a wall or in a tight space. With this on the character stays drawn; the Purah Pad camera,
  the scope and first person still hide it. Takes effect after a restart and works on 1.2.1 and 1.4.3, with ZGW too.
- **Softer skin with cel shading off:** skin gets a broad soft highlight plus a faint tight one in place of one
  plastic-looking shine. Behind this sits a new material layer: `glossy.txt` and material maps can mark surfaces as
  cloth, leather, silk, metal, fur, skin or thin skin with their own gloss; without them the layer stays off.
- **Skin maps from ZGW in Setup:** with ZGW installed, Setup now builds the skin material maps from your own ZGW
  files (gloss per face and body region, light through the ears, nose wings and hands), so the softer skin look
  works without extra downloads. They sit in the ZGW patch's `material-maps` folder; maps of your own beside
  `totk.ini` still apply. ZGW's first skin tone gets no maps, because the Zonai arm and eyelashes share its textures.
- **Hide lens flare (Lighting tab, Atmosphere):** a new switch removes the sun's lens flare, the rings and the green
  spot that cross the picture when you look toward the sun. It turns on the game's own "no lens flare" request,
  which cutscenes use, every frame, so it costs nothing and applies at once. The golden haze around the sun is
  bloom and stays (Scenery Bloom slider). Off by default.
- **Sky biomes (Lighting tab, Clouds):** a new switch gives each sky island the climate of the land below it, with
  that land's weather and light, as the Hebra and Gerudo skies already have. Off by default; restart to apply. With it
  off, most sky islands share one sky climate.
- **HUD elements (Gameplay tab):** hide single parts of the HUD instead of all or nothing: the clock, the weather
  icons, the minimap (the full map stays), the noise meter, the sensor, the hearts, the temperature gauge, the d-pad
  weapon, shield and material icons, and the power icon by the L button. Each takes effect after a restart and works on
  1.2.1 and 1.4.3, with ZGW too.
- **Mods that add many entries no longer crash at start:** Master Sabers 1.0.4 crashed the game at every start on
  1.2.1. Its weapon Compendium table gains 50 entries in only about 1 KB, and the size table grown by bytes left that
  file's memory about 9 KB short. Grown tables are now sized by their entry count too. Content mods also get some fixed
  extra room in the game's memory heaps (`mod_heap_room`, on by default). If a heap still runs out, the crash report
  names it, and the next start gives that heap more room.
- **Recomp no-cel-shading changes for ZGW's Zelda** are now on for everyone with ZGW, as a folder mod or a `.tkcl`
  archive. The setup makes them on your PC from your own ZGW files. Zelda's skin loses the lines and highlights
  painted for the cel look, and her face, eyes and nails are redrawn sharper. Both eyelid creases are one solid
  line. The game uses them only when it starts with Cel shading off, so the cel-shaded look stays ZGW's own.
  Untick them under the setup's Options & details or switch them off in the Mods tab. Zelda's model and
  textures are the work of the ZGW team.
- **Zelda's face has shape with Cel shading off:** ZGW bends her face's normals toward the camera so cel shading
  draws it flat, which left the nose, cheeks and jaw without shading once cel shading was off. The same patch now
  turns them 60 % of the way toward the face's real shape, in all 112 of ZGW's head and helmet models that carry her
  face. It also mends the face model's layout above her left eye, where the eyelid crease bent upward in the middle.
  Only with Cel shading off; the files are made from your own ZGW models.

- **Hair with Cel shading off** no longer looks like moulded plastic: the mirror-like film is gone, the sun and
  the sky leave a soft band across the strands, and light from behind shines through the edge. Skin gets a soft
  sheen. The grey smudges that lay over sunlit characters are gone too.
- **Ray-traced occlusion** no longer prints dark, blocky patches on characters' hair, ears and necks.
- **Characters with Cel shading off** shade smoothly: the bands with hard edges in the creases of a model (under
  the chin, in an armpit, between fingers) are one gradient now, and the shadow that hair or an arm throws on
  the body has a soft edge instead of a staircase.

- **Far Ascend with the port's own Descend (`descend_own = 1`, game 1.2.1):** Ascend now reaches ceilings far above
  Link, as the old built-in Descend did, for example from the ground up to Great Sky Island, instead of stopping at
  19.5 m. Long rises go faster (up to 40 times, so 1,400 m takes about 10 s), and a ceiling whose collision is not loaded
  yet is found from the game's own ceiling height. Open sky still refuses, as in the game.
- **Radiant armor reach (Lighting tab):** a new slider, next to Radiant armor glow, sets how far the Radiant set's
  light reaches around Link, from 50 % to 400 % (200 % lights twice as far, the third level 24 m instead of 12 m), so it
  lights more of the Depths. Takes effect after a restart. The glow and reach texts now use each language's own name
  for the set.
- **Eye highlights** (Lighting tab, Style; `eye_light`, off by default): gives the eyes of characters a round
  highlight and a small second one, and keeps the eyes from going darker than the face around them. In the world
  the eyes showed no highlight at all, which with cel shading off left them flat and dull. The highlight takes its
  brightness from the light on the face, so it is bright by day and faint at night. Works with cel shading on and
  off, on game 1.2.1 and 1.4.3; not with hardware MSAA. Costs 0.04 ms on an RTX 4090.
- **Descend prompt language (the port's own Descend, `descend_own = 1`):** French showed the Italian word and
  Traditional Chinese the Dutch one, while Spanish, Italian and Dutch showed English. Each language now shows its own.
- **ZGW wiki links open in your browser:** a link to another website on a page of the companion's **ZGW wiki** tab
  (TKMM's docs, an armour piece's page) now opens in your default browser, signed in and with your tabs, instead of
  a bare window of the companion's own browser. Copies of the wiki made with 1.7.0 get this too.

## 1.7.0 — 2026-12-19

In short: armour sets you swap with one key, time and weather from the menu, a 1440p texture pack copy, a first-person hotkey and faster starts.

Highlights:

- **Armour sets:** save outfits and swap them with one key or a controller combo; a set can go on by itself in the Depths or at night. *F1 › Gameplay & saves*
- **Time of day, weather and a Blood Moon sky** to set and hold. *F1 › Cheats › World*
- **1440p copy of the 4K texture pack** for graphics cards with less memory. *F1 › Texture packs*
- **First person:** a hotkey or controller combo, and a View direction choice. *F1 › Keybinds*, *F1 › Camera & photo*
- **Faster starts:** the world loads sooner, and the first start after an update or a mod change is about 2.5 s faster.
- **More options:** 19 more native cheats on game 1.4.3, zero shield-surf friction, and faster quick menus. *F1 › Cheats*, *F1 › Gameplay & saves*
- **Companion and fixes:** the ZGW wiki in the companion, every menu text in all 12 languages, and Ultrahand fixed on AMD driver 26.12.1.

- **Black patches with split draws:** with *split_draws* on (the default), some graphics cards showed irregular black
  patches that flickered in one spot, for example near New Serenne Stable (#168). A new texture's first setup could
  wipe an image an earlier part of the same frame had just drawn; those images are now kept.
- **Mod rebuild progress:** turning on a mod with code plugins (ZGW) no longer leaves the rebuild window on "Writing
  C code N/N" while the game compiles and starts the plugins. That part now shows its own compile count and steps. It
  takes several minutes, longer on a Steam Deck, and players took the frozen count for a hang (#127).
- **ZGW wiki in the companion:** choose your ZGW app (its portable or setup `.exe`) on the companion's Home page and
  its wiki opens in a **ZGW wiki** tab: guides, troubleshooting and the armour catalogue, with search. The pages are
  copied from your copy of the app; nothing is downloaded. A chest's **Map** link opens the Compendium at that chest.
- **The port's own Descend (experimental, off by default, game 1.2.1):** `descend_own = 1` in `totk.ini` replaces the
  built-in Descend with one written for the port: while aiming Ascend, a click of the left stick aims down, and A
  takes Link to the open space below. It sets Link down on the floor under a roof, where the built-in one sometimes
  left him sunk into the Hateno porch after a short stall, and Ascend goes up through village roofs with it on.
  It doesn't reach as far as the built-in one yet. On 1.4.3 it stays off.
- **Loading screens are timed:** each in-game loading screen (a save load, fast travel, a shrine or the Depths)
  writes one line to `totk.log` and to `loading-screens.txt` in the profile folder: how long it took, and how much it
  read and unpacked. It gives later loading-time work numbers to compare.
- **The game starts sooner:** it no longer waits at start for the shaders and pipelines known from earlier runs. They
  are built while the game boots, at a lower priority than the game itself. The game window opens about 0.8 s sooner
  (median of four starts each, 1.2.1 with ZGW, 16,000 recorded pipelines), with no more pipeline waits in the
  first frames. `prewarm_wait = 1` in `totk.ini` brings back the wait.
- **Faster start with many mod files:** the game no longer opens every mod file at start just to note its size and
  date; it reads them from the folder listing. With ZGW and the 4K texture pack (about 48,000 files) that step went
  from about 2.6 s to under 0.1 s. Should a listing ever disagree with a file (a hard-linked texture pack copy whose
  4K file was rewritten), the game stops once with "restart the game" when it first reads that file, and every
  start after that opens each mod file as before.
- **Faster first start after an update or a mod change:** the mods' resource size table is built again whenever the
  port or a mod changes, and building it now takes about 0.55 s instead of about 3 s with ZGW (also with the 4K pack
  and Master Cycle Zero). The table it writes is the same, byte for byte.
- **Why an update failed:** when an in-game update fails, `logs/update-fail.log` in the game folder now says why:
  the time, the step (check, download, install), the releases involved and the reason, also when the updater crashed,
  never started, or the setup window's install failed or was cancelled. The Updates row names the file, and the
  Ctrl+F8 problem report includes it.
- **Gyro after a controller reconnects:** a controller that reconnected while the game ran could come back without
  its gyro until the game restarted, because the game asked once whether it had motion sensors before the controller
  had finished connecting. The game now asks again every second until the sensors turn on; `totk.log` says
  "motion sensors on ... after a retry" when that happened.
- **Faster on AMD by mossy Zonai walls:** on Great Sky Island by Nachoyah Shrine, in the Lightning Temple and wherever
  moss and dirt decals cover walls and floors, AMD graphics cards lost up to two thirds of their frame rate since 1.4.2.
  The fix for Hyrule Castle's floor squares now adds at most 256 barriers a frame on AMD. The *feedback_split* setting
  in `totk.ini` restores the old behaviour (`1`) or turns the fix off (`0`).
- **First-person camera hotkey (Keybinds tab):** a key or gamepad combo of your choice now turns the first-person
  camera on or off in play, with a short note at the top of the picture. Both are unset by default.
- **Map travel to pins:** travelling to a coloured pin on the map put Link in the same spot in Hyrule Field every
  time, sometimes under water, because the pin's position was read as 0 0 0. Pins are now read the way the map reads
  them, and travel refuses a 0 0 0 position.
- **Map travel on game 1.4.3:** travel to a map stamp or pin (left stick click, then A) now sets Link on the ground on
  1.4.3 too, and its row shows on the Gameplay tab for both versions.
- **Faster quick menus (Gameplay tab, off by default):** the d-pad menus for weapons, bows, shields and materials open
  without their opening animation. They and the ability wheel close as soon as the d-pad is let go, without waiting
  for the equip to finish, close to Breath of the Wild's speed. The setup edits the game's own menu files on your PC.
  Takes effect at the next start. Game 1.2.1 and 1.4.3. The idea comes from Catzy123's Faster Quick Menu mod.
- **Zero shield-surf friction (Cheats tab, off by default):** shield surfing loses no speed to friction, with every
  shield, modded ones too. Slopes, collisions and other forces still act on you. Switches live, game 1.2.1 and 1.4.3.
  The idea comes from vtheabyss's Zero Shield Friction Plus mod.

- **First person, View direction (Camera tab):** a new *View direction* choice sets where the first-person view points.
  *Camera*, the default, works as before. *Link's facing* turns the view toward the way Link runs while he moves, and
  a *Follow smoothing* slider sets how fast. *Head* locks the view to Link's head.
- **Ultrahand grabs things again on AMD Adrenalin 26.12.1:** with that driver, Ultrahand could grab nothing. Fixed.
- **Translations:** every menu text, including the text new in 1.6.0, is now translated in all 12 menu languages,
  wrong translations found in game are fixed, and long labels fit their rows.
- **ZGW converter for Linux:** every release now has `ZGW-Converter-x86_64.AppImage` beside the Linux game AppImage.
  It installs a TKMM merge of ZGW as `mods/ZGW` with the same window, checks and command line as the Windows converter,
  which needs Windows PowerShell. Steam Deck included.
- **19 more native cheats on game 1.4.3:** comfortable temperature, ignore gloom, instant Sage abilities, faster bow
  charge, quickfire bow, the Master Sword beam, no slipping while climbing, faster climbing and swimming, dive boost,
  higher jumps, always run, endless Zonai device time and food effects, shrines, caves and Korok seeds on the map, no
  Zonai device limit, an instant Blood Moon and free armour and horse upgrades. All 37 now work on both versions.
- **Discord status shows ZGW:** with Rich Presence on and ZGW switched on, the status shows the ZGW logo
  (`discord_zgw_image`) and says ZGW.
- **Setup no longer shows up as another game in Discord:** setup's copy of Ninja is now `bin\totk_ninja.exe`.
  Discord recognised the old `ninja.exe` as Mark of the Ninja and showed that in your status while setup compiled.
- **Recursive spin lock on 1.4.3:** waits on the game's recursive spin lock (ten inlined copies, for example
  main+0xabe808) now pass the spin gate, as the same lock already does on 1.2.1. The 1.4.3 build clears its exclusive
  reservation (`clrex`) on the retry path, which kept `tools/spin_waits.py` from listing these loops.
- **Armor sets (Gameplay tab, off by default):** save what Link wears as one of nine named sets and put the next one
  on with one key (F4) or a controller combo, with no game menu; another key (F2) puts back the outfit worn before, so
  a second press swaps back. For a moment after a change a list at the right shows every set with its defense, effects
  and set bonus, and marks pieces no longer in the inventory. A set can also go on by itself in the Depths or at night
  (21:00 to 5:00), and the outfit before comes back when that ends, unless the player changed clothes meanwhile. The
  idea comes from TakeyaSaito's Armor Sets mod. Game 1.2.1 and 1.4.3.
- **Set bonus needs (Gameplay tab):** the set bonus for wearing all three pieces of a series can ask one star on each
  piece, or no upgrade, instead of the game's two stars. Takes effect at the next start. Game 1.2.1 and 1.4.3.
- **Time of day, weather and a Blood Moon sky (Cheats tab, World):** *Time of day* sets an hour and holds it there
  (or holds the clock where it is), *Weather* keeps one weather everywhere, fast travel included (clear, cloudy, rain,
  heavy rain, snow, heavy snow, thunderstorm, thunder and rain, sunshower) until set back to the game's, and *Blood
  Moon sky* tints the sky the Blood Moon's red, as on the night before one rises, without starting a Blood Moon. Game
  1.2.1 and 1.4.3.
- **Ray tracing's scenery cache is measured and stays off by default (experimental feature):** at the High level
  the static world cache (`rt_static_cache`) lets the bounce light meet scenery with 33 to 56 % of its rays
  instead of 17 to 45 %, yet outdoors the picture changes by less than 1 %. It costs 0.1 to 0.5 ms of GPU time at
  rest, up to 0.9 ms while walking (RTX 4090), and 140 MB of VRAM; the menu's cost note says so now. In a cave it
  does more, without changing much: three views of an ice cave east of Hateno came out 6 % darker to 3 % brighter
  with it, the rock taking a little of its own colour from the bounce light, for 0.4 ms. The 1.6.0 notes said the
  cache's old view test was several metres off the camera; it was kilometres off, and the entry below is corrected.
- **Ray tracing no longer darkens rooms (experimental, off by default):** at the Medium and High levels a closed
  room came out darker than the game lights it, a house in Hateno by about a fifth at Medium. The game does not draw
  the roof behind the camera, so the sky light took the room for a shaded place in the open. It now leaves alone
  what the game itself marks as an interior, and the room looks as it does with ray tracing off. Outdoors and the
  Depths are unchanged, and caves keep their darker look (next entry).
- **Caves are darker with ray tracing, on purpose (experimental, off by default):** ray-traced ambient occlusion
  darkens the creases of the rock, the ground under plants and the walls around a cave's mouth, so a cave gains
  depth and its opening reads brighter. Measured in an ice cave east of Hateno against ray tracing off: Low 2 to
  5 % darker, Medium 13 to 18 %, High 15 to 22 %, the most when looking out of the mouth. The view outside and
  glowing ore and plants do not change. One fault is fixed for the scenery cache (`rt_static_cache`, off by
  default): with it on, the camera sees no sky deep inside a cave, and the sky light then took all of the game's
  cave light it could, 15 % of the picture in a view where it is 8 % now. The sky light fades out where the camera
  sees less than 15 % of the sky.
- **Ray tracing costs less underground (experimental, off by default):** beside a lightroot in the Depths the
  levels cost 0.6, 0.7 and 1.0 ms of GPU time a frame (RTX 4090, 1600x900), under half of what they cost on the
  surface.
- **1440p texture pack.** **Make a 1440p copy** on the Texture packs tab writes a copy of the HDPacks 4K pack whose
  textures are at most 1440 pixels: 3.7 GB of textures instead of 6.6 GB, about 0.8 GiB of new disk space, and the
  4K pack stays as it is. [Texture packs](docs/mods.md#hd-texture-packs)

## 1.6.0 — 2026-12-18

In short: the F1 settings menu is rebuilt into 16 pages with Find a setting (Ctrl+F); the companion gets a save editor and options for TKMM mods; travel to a map stamp and teleport to the free camera; game 1.2.1 can use more than 4 GiB of texture memory, so the 4K pack with ZGW no longer stops on the title screen; ZGW keeps its text in every game language; experimental hardware ray tracing becomes Low, Medium or High with shadows, sky light and bounce light; and light beams no longer flood menus with one colour.

- **Translations:** some menu text new in this version is still in English in the other menu languages; a full translation pass follows in the next update.
- **Big texture packs on game 1.2.1 (the 4K pack with ZGW):** game 1.2.1 kept all texture memory under 4 GiB, and
  with ZGW and the 4K pack it could stop on the title screen when its texture allocator met a free block of 4 GiB
  or more. The port now widens 1.2.1's texture offsets to 64 bits, as 1.4.3 has them, and fixes that allocator, so
  **Extra texture heap** (`tex_heap_extra_mb`) goes up to 6400 MiB on 1.2.1. `TOTK_POOL64_PATCH=0` keeps the old
  limit.
- **Ray tracing in three levels (experimental, off by default):** the *Hardware ray tracing* row on the Lighting tab
  now offers Low, Medium and High instead of a list of techniques. Low gives sun shadows contact detail and placed
  lights real shadows, Medium adds ray-traced ambient occlusion and dims places the sky does not reach, High adds
  light that bounces off sunlit surfaces. They cost about 1.2, 2.3 and 2.5 ms of GPU time a frame on an RTX 4090.
  The rows under it (parts, strength, softness, sky light shadowing, bounce light, placed light shadows) fine-tune
  a level. Turning ray tracing on still needs a restart, but with it on the levels and parts now switch at once.
  The group is no longer shown on graphics cards that cannot run it.
- **Hardware ray tracing is marked experimental instead of broken:** the row on the Lighting tab now reads
  *Hardware ray tracing (experimental)* in every menu language, and its description and cost note no longer say to
  leave it off. The shadow flicker and the dark picture in a camera turn are fixed (next two entries). It stays off
  by default: it adds sun shadows and ambient occlusion only, it was measured in two scenes on one graphics card,
  and it costs about 1.4 ms of GPU time a frame at 1080p on an RTX 4090.
- **Ray tracing flickers no more than the game without it (experimental, off by default):** the pass that steadies
  ray-traced shadows and occlusion over time was switched off because it darkened the picture whenever the camera
  turned. It is rewritten and on by default with ray tracing. In a slow camera turn, ray tracing used to flicker 18
  to 25 % more than no ray tracing; it now flickers no more. `hwrt_temporal = 0` shows the old behaviour for
  comparison.
- **Light beams: fix for menus opening over a picture flooded with one colour:** with Light beams on, some menus
  opened over a scene flooded bright red, green or yellow (reported on an RX 7800 XT, about one menu in seven).
  On the frame a menu opens, the beams took their colour from the wrong one of the game's small light cubes. They
  now read only the right one. The flood did not appear on our test GPUs, so if you still see it, please say so on
  issue #193.
- **Ray-traced sun shadows take away sunlight only (experimental, off by default):** a ray-traced sun shadow used
  to darken the finished picture, which also dimmed sky light, lamps and glowing surfaces inside it. The shadow
  now goes into the game's own sunlight before the game adds up its lighting, so it removes direct sunlight and
  nothing else, as the game's own shadows do. `hwrt_sunlight = 0` shows the old behaviour for comparison.
- **Placed lights cast real shadows with ray tracing on (experimental, off by default):** a placed light's shadows
  used to be short ones behind what the screen shows. With hardware ray tracing on, characters, pillars and walls
  now shade a placed light as far as it reaches, whether or not they are in the picture. `hwrt_lights = 0` turns
  it off.
- **Ray-traced sky visibility (experimental, off by default):** the game gives a wall under a roof's eaves, the
  ground under a bridge and a cave seen from outside the same ambient light as open ground. With hardware ray
  tracing on, surfaces that see less of the sky than you do now lose that share of their ambient light, while
  sunlight, lamps and reflections stay as they are. `hwrt_sky` sets how much (0 to 100, default 60; 0 is off).
- **Ray-traced bounce light (experimental, off by default):** with hardware ray tracing on and `rtgi` above 0,
  sunlight that lands on the ground, a wall or a rock now lights what stands next to it, in the colour of that
  surface: the shaded side of a trunk over sunlit sand, the wall beside a lit floor. Light probes around you measure
  it with rays and it is added to the game's ambient light. `rtgi` is the strength in percent (0 to 300; 100 is what
  the rays measured, which is subtle in the open). Characters take up only a little of it.
- **Ray tracing no longer streaks and flickers grass (experimental, off by default):** with hardware ray tracing
  on, grass blades and flowers shaded each other, which streaked the grass dark and made it flicker when the camera
  moved. They now cast no ray-traced shadow or occlusion; grass still receives shadows, and the game's own shadows
  on grass are unchanged. Test view `hwrt_debug = 7` shows the marked grass in yellow.
- **Texture packs tab shows when a pack is short of memory:** under Memory, a line says how much texture memory
  this start asked for and how much the game got. When it got less, the line turns red, warns that the game may start
  its Blood Moon again and again, and says why: the resolution, shadow map and grass range leave no more room, Extra
  texture heap is above 0 and its limit also cut the pack's own request, or game 1.2.1's 4 GiB texture memory limit.
  The log has the same numbers.
- **Ultrawide and tall maps show every name on 1.2.1 too:** on a screen that isn't 16:9, the full map now draws
  place names, caves, dungeons, Koroks and Zonai reliefs out to its edges on game 1.2.1, as it already did on 1.4.3.
  The resolution code switches it on by itself (`map_view_patch`).
- **Teleport to the free camera (game 1.2.1 and 1.4.3, new):** while the free camera flies, hold ZL+ZR and press the
  bottom face button (LT+RT+A on an Xbox pad), or press T, and Link appears where the camera is, with the free camera
  switched off. Any distance; from high up he falls. Both are rebindable on the Keybinds tab.
- **Mods keep their text in every game language:** a folder mod that ships its text in one language only, such as
  `mods\ZGW` from the ZGW converter (US English), used to lose all of its text in any other game language: the game
  reads the archive for the chosen language, so ZGW's own menus, such as the Hateno dye shop's Advanced
  Customisation with its skin tone options, had no text or did not open in Spanish, French, British English and the
  rest. The setup now merges the mod's added and changed lines onto the game's text for the chosen language, as it
  did for imported Brazilian Portuguese in 1.5.2: the game's lines stay in your language, and the mod's lines appear
  as the mod wrote them where it has no translation. The game asks for the merge at its next start after you change
  the language or a mod.
- **Scene effects measure distance correctly:** ambient occlusion, reflections, bounce light, contact shadows, light
  beams, sun rays, motion blur, photo depth of field and placed lights placed everything one metre too close to the
  camera, because the game's depth starts at its near plane and not at the camera. Near the camera that made occlusion
  wider and contact shadows longer than set, and ambient occlusion drew the flat facets of distant rock faces. The
  facets are gone; the rest changes only slightly.
- **Hardware ray tracing no longer slows the frame rate on a fast graphics card (experimental feature):** turning it
  on used to switch off the renderer's recorder thread, which cost 6 to 10 % of the frame rate whatever the ray tracing
  itself did. The thread now stays on. Ray tracing stays off by default.
- **Hardware ray tracing traces the real scene (experimental feature):** three faults made its picture of the world
  mostly wrong. Textured objects were read with the wrong record size and became scrambled triangles (the black blotch
  on rocks), every object kept only a third of its triangles, and every ray started one metre in front of its surface,
  which left the ray-traced ambient occlusion blank and made contact shadows impossible. With them fixed, Link, palm
  fronds and rocks cast sharp shadows and the occlusion shades where things touch. Two parts are now off by default:
  the static world cache, which can cast shadows from outdated geometry, and the shadow-map casters, which the game's
  own shadow map already covers (`rt_static_cache`, `hwrt_casters`). New test views `hwrt_debug = 7` and `11` show the
  traced scene and whether it lies on the visible surfaces. Ray tracing stays off by default.
- **Ray tracing's memory of the scenery behind the camera works (experimental feature, off by default):** the static
  world cache (`rt_static_cache`, "RT world static cache" on the Lighting page) cast wedge-shaped shadows from
  nothing: a full cell let two triangles write the same slot and mixed their corners. It is rebuilt. A cell now
  replaces what is in view with what the game draws and keeps the rest, rays use it only outside the picture, leaf
  cards stay out (they would shade as solid sheets), and a full cell drops its smallest triangles first. Walls,
  trunks and rocks behind the camera cast ray-traced shadows again once the camera has looked at them. It costs
  up to 0.2 ms of GPU time (RTX 4090) and 140 MB of VRAM. New test view `hwrt_debug = 21` shows what the
  rays find behind the camera. The ray-traced GI probe (`hwrt_gi`, a test feature) now sees this frame's geometry:
  its rays passed through everything but the cache before, so it read open sky everywhere.
  The cache also judged what is in view from the wrong place, kilometres from the camera: everything counted as
  in view while the camera faced the world's origin and nothing otherwise, so it stored scenery only now and then
  and used it along the wrong stretch of a ray. It now tests the real view and holds about twice as much of the
  scenery after a camera turn, at the same GPU cost.
- **Save editor (TotK Companion):** besides rupees, edit a slot's hearts, stamina and battery, the count of every
  material, arrow, Zonai device and key item you carry (Korok seeds, Poes, Lights of Blessing, Bubbul gems), the
  durability of your weapons, bows and shields, and your horses' names, on game 1.2.1 and 1.4.x. Items are named from
  your own game files. Every edit writes only the changed values after a verified backup.
- **Mod options in the companion:** choose a TKMM `.tkcl` archive's options on the Mods page before the game starts,
  so the setup merges it with them the first time. TKMM project folders are packed into a `.tkcl` on install (or with
  **Pack with options**), and a package with several variants installs each one you pick as a mod of its own.
- **Travel to a map stamp (game 1.2.1, new):** turn on *Travel to map stamps* on the Gameplay & saves page, then on the
  map hold the left stick click (Left Ctrl) and press A on a stamp or pin. The game's own warp takes Link there and sets
  him on the ground below, on the Surface, in the Depths or on a sky island. Plain A still opens the stamp menu. Off by
  default; not on game 1.4.3 yet.
- **Inventory camera keeps the shield in view:** with no weapon, bow or shield equipped, the item shots keep the whole
  of Link instead of dropping to his empty hand at hip height. Item shots stand further back and put the piece above
  the item's panel and clear of the screen's edge, so a shield held at the hip is no longer cut off. A newly equipped
  shield no longer sometimes sends the camera to a spot below Link's feet.
- **Settings menu reorganised** into 16 pages in four groups: Graphics (Display, Performance, Image quality, Lighting,
  Color & HDR), Play (Gameplay & saves, Camera & photo, Controls, Keybinds), Content (Mods, Texture packs, Cheats,
  Amiibo) and System (Sound, General, Advanced). The frame-rate rows moved to Performance, HDR output leads Color & HDR,
  and the camera and free camera share one page.
- **Find a setting** (`Ctrl+F`) searches every page, takes typos and common names (`fps`, `photo mode`, `F6`, `zgw`)
  and opens the row; `Esc` goes back to the results.
- **Jump to section** on long pages, rows that show a setting owned by another page and open it, Back over those
  jumps, and each page remembers the row it was left on.
- Rows away from their default say *changed*; *restart needed* appears only once a value differs from the one the
  game started with. Recommended for this PC lists what it would set before applying it.
- Fixed: Presentation's Immediate and Adaptive were swapped; choosing a colour profile from the list skipped its
  values and Custom was stored as Vivid; Reset all no longer resets Dream Home, which could put an expanded
  home at risk; Quit and Reset now focus Continue first and close with `Esc` or `B`; quick save is greyed out off game 1.4.3.
- Fixed: with another ExeFS plugin loaded before ZGW (TotK House Limit, for one), a 4K texture pack crashed the game at
  start or set off a Blood Moon over and over. The port no longer lost track of ZGW, so its texture memory limits apply again.

## 1.5.2 — 2026-12-16

In short: place up to four lights of your own in the world, the companion map adds temple and Hyrule Castle floors and follows your save's story, DLSS stops shaking with dynamic resolution on, ZGW keeps its text with the imported Brazilian Portuguese on game 1.2.1, and the new menu text is translated.

- **Placed lights (new):** press F3 (Keybinds → Place light key, or a gamepad combo) to set a light down above the
  character; it stays there while you walk away and after a restart. Up to four, each with its own color, brightness,
  reach and shadows (Lighting → Placed lights). Press the key again at a light to take it away. With the free camera
  on, the light goes where the camera is, so it can hang anywhere. Characters are lit as the material they are: metal
  and eyes gleam, skin, cloth and hair stay matte, and with cel shading on they keep the game's two-tone look.
- **Companion map, temples and search:** the map names Hyrule's regions. One search box finds places, quests, armor
  and Compendium entries. Temple bosses and their rematches are ticked off from your save. A new Temples layer shows
  each temple's floor maps with their chests and locks. When Link is inside a temple or Hyrule Castle, Live and
  "Show where this slot was saved" open the right floor. The map draws the Zora sludge, the Rito blizzard, the
  Lightning Temple and the sky islands as the chosen save has them, as the game does. Each chasm also shows on the
  Depths where the fall lands; the Mini Stables, Forge Constructs and Crystal Refineries sit with the stables and
  shops; and towns, stables and temples show once. The companion shows the plain version number too.
- **Mods keep their text in Brazilian Portuguese on game 1.2.1:** the imported Portuguese text is now a base layer under
  every mod, as texture packs are. A folder mod such as `mods\ZGW`, which ships English text only, used to lose all of
  its text to the Portuguese archive: characters said "Link" where ZGW says "Zelda", and ZGW's own menus such as the
  dye shop's Advanced Customisation had no text. The setup now merges each mod's message changes onto the Portuguese
  text; lines a mod leaves alone stay Portuguese. Players of British English with the import present no longer get
  the Portuguese text through a `.tkcl` mod's merged messages.
- **DLSS no longer shakes the picture with dynamic resolution on:** the game's dynamic resolution now stays at 100 %
  while DLSS upscales the scene, as it already did for FSR 3.1 and FSR 4. Before, a wide game resolution such as
  3840x2160 kept changing the scene's size, and DLSS shook the whole picture.
- **Translations:** every new menu text of this release is translated into all 11 menu languages.

## 1.5.1 — 2026-12-16

In short: far mountains stop flickering, the companion map catches up with the old ZGW Complete Map (sharper pictures, every collectible with save progress, quests, outfits, Hero's Path playback), a live Fog slider, light beams, camera motion blur, scenery settings for light, bloom and clouds, every new menu text translated, and players see a plain version number.

- **Companion map, now as complete as the old ZGW Complete Map:** pictures up to ten times sharper as you zoom,
  place names, a layout with filters, search and our own icons; every chest, Korok, boss and collectible read from
  your own RomFS and ticked off from the save you pick; the quest log, an outfit guide and compendium spawn points;
  Goddess Statues, Gloom Spawn, Koltin, Zonaite deposits and more; Hero's Path playback at 1 to 200x with deaths,
  a pin where each save slot was made, and a Settings tab for marker size, Korok paths and place names.
- **Plain version number:** Setup, the game and the companion show `1.5.1` instead of `1.5.1-custom+<commit>`. Test
  builds from a branch show the branch too, so they can't be mistaken for a release.
- **Translations:** every new menu text of this release is translated into all 11 menu languages.

- **Far mountains stop flickering:** snow on distant peaks no longer switches to rock for single frames while the
  camera stands still or turns slowly. A cached texture binding gave the far terrain a depth snapshot that belonged to
  an earlier draw. The workaround `bind_fast = 0` in totk.ini is no longer needed.
- **Light beams (new, off by default):** Lighting → Atmosphere → Light beams (`light_beams`, 0 to 100 %). Sunlit air
  shows between the shadows of trees, roofs and cliffs, read from the game's own shadow maps, also with the sun
  outside the picture.
- **Camera motion blur (new, off by default):** Lighting → Atmosphere → Motion blur (`motion_blur`, 0 to 100 %). The world blurs
  along the camera's movement when you turn or run, as through a film camera; Link and other characters stay sharp.
  50 % is a film camera's look.
- **Fog (new):** Lighting → *Fog, light and bloom* → Fog (`fog`, 0 to 400 %) scales the game's own fog live: the haze
  over the land, cave fog and the murk under water. 0 removes it and you see to the horizon. No GPU cost.
- **Light, bloom and clouds (new):** Lighting → *Fog, light and bloom* and *Clouds*. Thirteen settings scale the game's
  own environment tables at start: the fog seen from the sky islands, cave and indoor fog, bloom, day, night and cave
  light, the Radiant set's glow, and the clouds' density, opacity, size, speed and height. 100 % keeps the game's look
  (or your palette mod's); restart to apply. No GPU cost.

## 1.5.0 — 2026-12-16

**TotK Companion** brings saves, mods, the map and problem reports together in one window.
This release also adds manual camera focus lock and new lighting options.

**Game versions.** Use game update 1.2.1 or 1.4.3. The port's version is 1.5.0. Game update 1.5.0 remains unsupported.
Some new controls still use English labels.

- **Problem capture.** Ctrl+F8 saves a local report with a screenshot, log and settings. Enable the optional
  recorder to include the last 20 seconds of video. Review the files for personal information before sharing.

- **Film look (new, off by default):** Color → Film look → Vignette, Film grain and Chromatic aberration
  (`color_vignette`, `color_grain`, `color_chromatic`, each 0 to 100 %). Darker corners, fine moving grain and colour
  fringes toward the corners, as through a camera lens. They are applied before the HUD is drawn, so hearts, map and
  menus stay clean. SDR only for now.
- **Cloth constraints match the frame rate on 1.2.1 too:** above 30 FPS, capes, tunics and other cloth panels on
  1.2.1 get the same constraint-strength fix as 1.4.3, so they no longer turn stiff as the frame rate rises. It is
  part of the existing cloth fix (`TOTK_CLOTH_REALTIME`). Flowing garments (`garment_motion`) stay on 1.4.3 only.
- **Inventory camera aims at the item itself:** the weapon, bow and shield shots look at the middle of the item the
  inventory's Link holds or carries and frame it by its size, instead of at his hand, so a long weapon is seen whole.
  Armour now goes to the hovered piece's place: a hat or helmet to his head, a tunic to his upper body, trousers or
  boots to his legs (before, every piece got the upper-body shot).
- **Focus lock** in Free camera → Depth of field lets you press **F5** or select *Measure focus distance* to
  lock the distance to the centre of the frame. The distance stays fixed as you move the camera. You can also
  type a distance or choose *Reset focus distance* to return to 8 m. Change the key or assign a controller
  combo on the Keybinds tab.
- **Sun rays (new, off by default):** Lighting → Atmosphere → Sun rays (`sun_shafts`, 0 to 100 %). Rays of sunlight
  in the air around the sun, with darker streaks behind trees, cliffs and clouds. They are made from the
  game's own sky as it is drawn, so they have the colour of the hour, fade under cloud and are absent indoors.
- **Ambient occlusion follows the game's shading normals:** XeGTAO measured its horizons around a normal rebuilt from
  depth, which drew the edges of large flat polygons as hard dark lines on cliffs. It now reads the game's own normal
  where the frame has one: the lines are gone and normal-mapped rock gets a light shading of its relief.
- **Smoother screen-space GI:** SSGI casts its rays around the shading normal, changes its ray pattern every frame and
  accumulates the result over about ten frames in a history that follows the camera, so the dots and blotches of a
  single frame average out.
- **Reflections that settle and do not stop at a line:** screen-space reflections (Lighting → Screen-space
  reflections) now blend each frame into a history that follows the reflected picture, so they stop shimmering: on
  the Lightning Temple's polished floor the frame-to-frame flicker fell from about 6 % of the reflection's brightness
  to about 1 %. Where a reflected thing is off screen, the reflection continues in the game's own environment probe
  (a coarse picture of the surroundings the game renders around Link) instead of ending at an edge, so a glossy floor
  is covered whole. Water is left to the game's own reflections. Measured cost at High on an RTX 4090 at 1600×900:
  0.1 ms a frame.
- **Contact shadows follow the shading normals:** how strongly a pixel takes a contact shadow now follows the normal
  the game lit it with, so low-polygon ground no longer shows its triangles as steps in the shadow's strength.
- **TotK Companion (first part: the window):** a window beside the game for the tools that follow (saves, Report a
  problem, mods, the map, the save editor). Open it from the Start menu entry *TotK Companion* with the game closed,
  or from *F1 › General › Open the Companion*. It is an app window of Edge (or Chrome, Brave, Chromium) served by the
  setup's own Python on this PC only; it remembers its place and size, also on a second monitor, and comes back on the
  main monitor when that place is gone. Opening it again shows the page in the window you have. See
  [docs/companion.md](docs/companion.md).
- **Companion › Saves:** your save slots (when saved, rupees, hearts) and every backup in the save backup store, also
  while you play: the companion reads a copy that is one whole in-game save and takes the game's own profile lock, so it
  never reads a half-written save and never writes while the game runs. With two installs that hold saves it asks which
  one you play.
- **Companion › Saves** can edit rupees while the game is closed. It verifies a full backup first and
  preserves other slots and unknown mod data.
- **Companion › Saves, save manager:** back up your save under a name, restore any backup (your save is backed up
  first and the backup is checked before it is used), import a save from Ryujinx, yuzu, Eden, JKSV or Checkpoint (a
  folder or a .zip, shown before anything changes) and export your save as a .zip. It changes saves only with the
  game closed.
- **Companion › Mods:** your mods in the game's order, to move, switch on or off and remove (moved aside, never
  deleted); install a mod from a .zip, .7z, .rar or TKMM .tkcl; browse and search GameBanana and install from there;
  open Nexus Mods to download by hand. Only mods the companion recognises are installed; the rest are labelled
  untested, and UltraCam and WiiXLaunch are refused.
- **Companion › Compendium** opens a searchable map built from your own files. Browse the Surface, Sky and Depths,
  see story variants, chest locations and Hero Path, and choose a ZGW folder for extra data. Mark places done,
  hide completed places or import your old map progress. Follow live position requests coordinates temporarily
  without changing the game's own feed setting.
- **Companion › Report a problem** (also *F1 › General › Report a problem*): one zip on your Desktop with the game's
  last logs, the mod and patch reports, your settings and a system line, shown file by file before it is written.
  It holds no saves, game files or keys; your user name, folders above the game folder and key-length hex values are
  replaced.

## 1.4.9 — 2026-12-15

In short: the HUD hide works at the game's own resolution, an inventory camera that frames the item under the cursor, a Western button layout, Xbox and PlayStation prompts with ZGW, draw distance presets, no more geoglyph flicker, a Gamepad only switch, Start menu and desktop shortcuts, and the rest of upstream TotK Recomp 0.5.3.

- **Inventory camera (1.2.1 & 1.4.3, off by default):** Camera → Inventory camera frames the inventory's Link by the item under the cursor, aimed at his skeleton's bones: a weapon in his right hand, a bow or shield in his left, armour on his upper body (one shot for every piece for now). L3 (Left Ctrl) shows the item's shot or goes back to the whole of Link; the camera also moves by itself once an item has stayed under the cursor for *Show item after* seconds (10 by default, 0 for L3 only), or at once with *Show items at once*. Shots glide with a critically damped spring whose time is adjustable (350 ms by default, 0 cuts), and the near clip drops to 5 cm so close shots show Link instead of cutting him open.
- **Hide HUD works at the game's own resolution:** the HUD hide key (F12), its controller combo, *Hide game HUD*
  and the free camera's auto-hide left the HUD and the button prompts on screen unless the game resolution was
  raised. The game draws its HUD after scaling the picture up to the output size, and the hide looked only at the
  smaller scene size. It now covers the output size too, so hearts, the map, the icons, text and the prompts near
  objects all disappear. The game's own menus (the inventory, the map) and their blurred backdrop stay whole while
  the HUD is hidden, and the hide works the same with `replay_workers` and every scene upscaler.
- **Gamepad only:** Controls → Gamepad only (`gamepad_only`, off by default). While a controller is connected the
  keyboard and mouse no longer reach the game and the pointer stays free, so a stray click or key press does nothing;
  unplug the controller and they work again. Thanks to ShannoonRuaaa (upstream #1861).
- **Western button layout:** Controls → Button layout gains Western (A bottom, attack left). A and B sit as on an
  Xbox pad (confirm and interact on the bottom button, cancel on the right), while attack and jump keep their Switch
  places: attack on the left button (X on Xbox, □ on PlayStation) and jump on the top one. With Xbox or PlayStation
  prompts the game names those buttons (attack shows X or □) after a restart.
- **Xbox and PlayStation prompts with ZGW:** a RomFS mod that ships its own UI layout archive or message archive
  (ZGW ships both) no longer turns the Xbox, PlayStation and keyboard prompts off. The game puts the prompts on the
  mod's own copies in the background, and from the next start they show with the mod. Before, every ZGW player kept
  the Switch prompts whatever Button prompts said.
- **Geoglyphs no longer flicker or show through solid objects:** the geoglyph decals could drop out for a few frames or
  show through terrain and rocks, because the depth they read had been copied before the terrain drew. The copy is now
  refreshed when the terrain writes that depth (`feedback_snap_writes`, on by default).
- **Button layout on the Keybinds tab, with remaps on top:** the *Button layout* row (Nintendo, Xbox or Western
  face-button positions) now also heads the Keybinds tab's buttons. On a PlayStation controller, Nintendo puts attack
  on square and jump on triangle, as on a Switch. A face button remapped on the tab now follows the layout, so
  switching layouts later still swaps all four face buttons, the remapped ones included. Before, the first remap
  pinned them. `bind_` lines gain `pad:face_a` to `pad:face_y` for this. Other names stay physical buttons. The game's
  prompts follow the layout from the next start with Button prompts set to Xbox or PlayStation. A remapped button
  still shows the prompt of its Switch button.
- **Draw distance presets:** Screen → Draw distance (`draw_distance`) keeps scenery such as rocks, trees and ruins
  drawn 1.20×, 1.35× or 1.50× further out and widens the middle level of detail. It grows the actor heaps by 32 or
  64 MiB, counted in the same memory budget as the shadow map, grass range and texture heap. Off by default. Restart to
  apply.
- **Exit to Desktop in the game's own menus (game 1.4.3):** Controls → *Exit to Desktop in the game's menus*
  (`exit_buttons`) adds the button above *To Title Screen* on the pause menu's System tab and at the bottom of the
  title menu. It asks first. Off by default.
- **Start menu and desktop shortcuts:** an install or update from the setup window ends with a Start menu entry,
  *TotK Recomp SLOPPY ADDITIONS*, and a desktop shortcut; untick *Create a desktop shortcut* under Options & details
  to skip the desktop one. Rebuilds for mods and self-updates leave your shortcuts as they are. On Linux the AppImage
  adds an applications menu entry instead.
- **72 and 80 FPS** in the frame rate list (72 divides 144 Hz evenly, 80 divides 240 Hz).
- **Upstream TotK Recomp 0.5.3:** the rest of the release is merged. It brings swapchain and device-loss hardening,
  shader and pipeline cache recovery, the previous grass cut map kept for a late fence (`wb_grass_lag`) and GPU sample
  weighting, plus installer updates that keep the automatic game language and restore the build kit when an update is
  cancelled. This fork's own updater and installer window stay as they are. Thanks to Valiantsin Dzerakh,
  ShannoonRuaaa, TromptZ, dx09271, Jaxx497, itaskaev2 and byronlai99.
- **Horse spur chime fixed on 1.2.1 too:** a recovered spur now chimes once at any frame rate on 1.2.1, as it
  already did on 1.4.3, instead of several times (four at 120 fps). Same switch, `horse_spur_chime_fix`.

## 1.4.8 — 2026-12-14

In short: no boot crash with many native cheats on, no Ascend flash on NVIDIA, menu themes with your own colours and font, a simpler installer, separate mods that merge on their own, a Mouse capture setting and 24 upstream stability and pacing fixes.

- **No purple and white flash when Ascend starts or the ability wheel closes:** on NVIDIA GPUs the scene could flash
  for a frame or two, because a new render target was prepared while earlier GPU work still used its memory. New
  targets now wait for that work.
- **Mouse capture setting:** Controls → Mouse capture (`mouse_camera`). Off keeps the cursor free for other programs, such as a
  companion app, with no mouse camera. Automatic frees the cursor while you play with a gamepad and gives it back on a
  key press or a click in the window. The mouse sensitivity slider now reads Off at 0.
- **No crash at boot with many native cheats on:** with about 15 or more native cheats switched on, 1.4.7 closed at
  start. The list of cheats it writes to `totk.log` ran past its buffer. The list now has room for every switch and
  is cut short safely if it ever runs out.
- **Faster file loading on 1.2.1:** the game's zstd decoder now runs on the host's libzstd on 1.2.1 too, as it
  already did on 1.4.3 (`TOTK_ZSTD_NATIVE`, on by default). In a test load of a ZGW save the host decoded 16,385
  frames (268 MiB in, 764 MiB out) in 808 ms where the game's own decoder took 1,485 ms, with no differences in
  `TOTK_ZSTD_CHECK=1` mode.
- **Separate mods that change the same files merge on their own:** two mods kept apart in `mods` (a ZGW folder
  and the DotK archive, or two folders) that both change a pack, map unit or data table are now merged at the next
  start, as a TKMM merge does. Before, the game asked for this merge only when the set of `.tkcl` archives changed,
  so the higher mod's whole file hid the other's changes (DotK and ZGW apart: invisible trees and objects in the
  Depths). `totk.log` names the mods and the number of shared files.
- **Upstream stability and pacing fixes (TotK Recomp v0.5.3):** frame pacing with a limit above 30 fps is even again (`present_ready` now defaults to off), integer limits pace right on 59.94 / 119.88 Hz monitors, the shader and pipeline caches survive an interrupted write, the swapchain and present retry after transient failures, frame generation no longer draws Link, his horse or vehicles twice, texture write-backs are faster when the camera turns (`wb_fast`), and fixes for Steam-hidden controllers, the overlay reopening on a held stick click, keyboard-only item selection, typing leaking into the free camera, save transactions, screenshots, GPU selection and totk.ini line endings. Thanks to Valiantsin Dzerakh, ShannoonRuaaa, Aidem12 and Trompt.
- **Installer and ZGW converter are simpler and warn less:** both follow the Windows light or dark theme, open in a compact view with the optional settings under Options & details, and show the rebuild as a stage track with a percentage and time left. The converter no longer warns about build-kit files that match the verified release set, and another mod's refused plugin no longer makes ZGW look broken. Error messages name the fix and keep their codes and log paths.
- **Menu colours, palettes and fonts:** General → Menu theme gains Ryan Keijzer (the channel logo's outline black and hair brown with its teal) and Custom. Custom lets you pick each of the ten menu colours, save and load palettes (`menu-presets\`) and choose the menu font. The default theme is now the black pyramid: charcoal stone on royal blue with gold accents. The colour rows show the current theme's colours after you leave Custom.
- **Option rows and performance overlay rewritten:** both were rebuilt clean-room in our own code, so the SavageWindRecomp notice is gone.
- **First-person camera no longer looks out from inside Link:** looking down used to sink the eye into the neck and
  show the inside of the body. The forward offset now follows the horizontal view direction, the eye moves up to
  15 cm further forward as the view tilts down, a negative eye height rises back towards the head while looking down,
  and the near clip shrinks so it no longer cuts the chest open.

## 1.4.7 — 2026-12-14

- **Material-aware SSR:** full-resolution screen-space reflections now read material smoothness from G-buffer slot 3
  (alpha bits 2–7) after upsampling so dry matte terrain no longer turns mirror-like while glossy surfaces keep
  reflections; skips extra SSR cleanly when slot 3 is unavailable without affecting SSGI.
- **First-person camera (1.2.1 & 1.4.3):** mounts the camera on Link's live Head/Neck bone under
  **F1 → Camera → First person** (`first_person`, `first_person_fov`, `first_person_height`, `first_person_forward`,
  `first_person_hide_player`), with zero-drift native stick/mouse look, engine camera-proximity player hiding, and
  automatic yielding during bow aim, Purah Pad scope, dialogue, menus, cutscenes, and Free Camera.
- **High-FPS cloth physics & optional flowing garments (1.4.3):** ported upstream PRs #1883 and #1884 — cloth
  automatically follows the game clock with frame-rate-matched garment constraint strength above 30 FPS, and
  **F1 → Mods → Built-in → Flowing garments** (`garment_motion = 0` by default, live toggle on 1.4.3) adds
  softer drape, native body contacts, wind, rain, and wet-fabric response.

## 1.4.6 — 2026-12-13

- **Complete F1 menu translations & Traditional Chinese (`zh-Hant`):** integrated 5,029 TranslateGemma 27B menu
  translations across all 11 TotK languages (including full Traditional Chinese support selectable under
  *F1 › General › Menu language* and `menu_lang = zh-Hant`).
- **Ultrahand on 1.4.3.** Enable *Ultrahand part unlimited* in Quality of life to attach up to 128 parts.
  The experimental house expansion and its third-party module are excluded from this release.
- **AMD Lightroot fix.** The Depths map reveal uses a temporary image on affected AMD drivers to prevent
  horizontal stripes. Other drivers keep their existing default.
- **Brazilian Portuguese import.** Fixed extraction from a 1.4.3 update NSP and added NSZ unpacking.
- **Horse stamina compatibility.** The built-in option preserves flag updates when an external cheat
  also changes horse stamina, avoiding a build failure.
- **TKMM native support:** conflict-only TkSharp merging for loose folder mods alongside `.tkcl` archives, game-language-aware
  Mals merging, `.tkcl` option group selection in `totk.ini` (`mods_options`) and *F1 › Mods*, and an optional portable
  Windows TKMM desktop build (`tools/tkmm/build_desktop.py`) with **Merge & play**.
- **Optional F1 menu themes:** five original colour palettes (*Default*, *Zonai*, *Sheikah*, *Blood Moon*, and *Light*)
  selectable live under **F1 → General → Menu background → Menu theme** (`menu_theme` in `totk.ini`), with high-contrast
  text, distinct keyboard/controller focus highlights, persistence across restarts, and Reset restoring *Default*.
- **DualSense adaptive triggers, lightbar and battery (PS5):** opt-in adaptive trigger resistance via SDL3
  (`dualsense_triggers`, default off; `dualsense_trigger_strength`, 0–100%, default 70%) with ZR bow-draw tension and
  lighter ZL shield resistance, lightbar colour selection (`dualsense_led`: default, off, green, blue, gold, crimson),
  and live battery status under *F1 › Controls*. Zero effect on Xbox, Switch or other controllers.
- **23 more native cheats on the Cheats tab:** implemented every remaining clean code-site cheat from the 1.2.1
  cheat list (infinite horse stamina, comfortable temperature, ignore gloom, instant Sage skills, faster weapon/bow
  charge, quickfire bow, Master Sword beam upgrade, no climbing slip, climbing/swimming speed, dive boost, jump higher,
  always run, infinite Zonai duration, infinite food buff timer, free armor/horse upgrades, show all shrines/caves,
  show all Korok seeds, remove 21 Zonai spawn limit, instant Blood Moon, attack speed 1.5x/2x, and 2x/3x/4x day length;
  4 also live on 1.4.3).

## 1.4.5 — 2026-12-13

**In short:** Brazilian Portuguese import on game 1.2.1 with multi-locale `.tkcl` mod merging, 60-second community
benchmark reports (`Ctrl+F11`), background-thread coordinates feed without micro-stutters, and full texture heap growth
with multiple code plugins.

- **Brazilian Portuguese on game 1.2.1 & multi-locale `.tkcl` merging:** `totk_tkmerge` now merges every shipped
  `Mals/<locale>.Product.<ver>.sarc.zs` locale (fixing Portuguese and other non-`USen` languages alongside ZGW on both
  1.2.1 and 1.4.3). On game 1.2.1, **F1 → General → Language → Import 1.4.3 Portuguese (Brazil)** extracts `Mals/USpt`
  from your own 1.4.3 files locally into `romfs-pt-br/` (nothing shipped) and exposes `Português (Brasil)` in Game
  language.
- **Community performance reports:** press **Ctrl+F11** (or **F1 → Screen → Community benchmark**) to record a
  60-second run with game vs generated frames, 1%/0.1% lows, spike count (≥ 50 ms), shader warm-up detection and peak
  VRAM into a privacy-safe `totk-bench-<date>.txt` beside `totk.exe`. Plain **F11** fullscreen now ignores modifier
  chords on Windows and Linux. Added the **Performance report** GitHub issue form, `tools/bench_table.py` and the
  Lookout Landing guide in `README.md`.
- **Coordinates feed stutter fix (#76):** `live-position.json` is now written on a dedicated background thread without
  synchronous `FlushFileBuffers` / `MOVEFILE_WRITE_THROUGH` flushes on the present thread, and skips redundant writes
  while Link is standing still (keeping a 2-second heartbeat).
- **Heap growth with multiple plugins:** unrelated second code plugins (such as Zonai Fieldworks alongside ZGW) no
  longer clamp `TextureHeap` growth or re-enable the 3008 MiB pool cap, preventing continuous Panic Blood Moons with 4K
  texture packs (`TOTK_TEX_HEAP_EXTRA_MB`). Also settles resolution heap budgets before reserving the texture pool.

## 1.4.4 — 2026-12-13

**In short:** presets matched to your device on first start, a save backup store with manifests, sound and frame
rate that relax while the game is in the background, named functions in crash reports, GPU cost notes on the
graphics tabs and a switch that hides the red quest icon in NPC speech bubbles.

- **Hide quest hint in speech bubbles** in Quality of life hides the red quest icon and its shadow after a restart.
  Text, map markers and quest notifications stay visible. Off by default.

- **Per-device presets on first start:** detects Steam Deck (LCD/OLED, 1280×800 16:10), ASUS ROG Ally, Lenovo Legion
  Go / Go S, MSI Claw and desktop GPU tiers (high/mid/entry) from DMI and GPU adapter name. Pre-fills a tested preset
  on fresh installs in the setup window and exposes a one-click *Recommended for this PC* reset in both the setup and
  *F1 › Screen*; every setting stays freely editable.
- **Graphics cost notes:** every row on the Screen, Lighting, Anti-aliasing and Color tabs now shows a one-line GPU
  cost and tuning note under its description, pulled from a single table (`runtime/ui/gfx_costs.h`) that also drives
  the installer's DLSS/FSR descriptions and the generated Graphics tab docs.
- **Save backup store:** automatic commit and startup boot snapshots live in `<profile>/save-backup/<UTC>-<reason>/`,
  each published atomically with a `manifest.json` (reason, timestamp, user, game version, SHA-256 content hash, file
  count and size). Boot snapshots skip unchanged saves across all snapshot categories; *Save commit backups* (default
  3) and *Save boot snapshots* (default 10, 0 off) are configurable separately on the General tab without touching
  manual or safety copies.
- **Function names in crash reports:** each build writes a compact `totk.sym` map of host functions next to `totk.exe`
  (or `totk` on Linux), verified against the running executable. Crash reports name the host function at the fault and
  in each host stack frame, while lifted game code continues to report `main+0x…` (and module offsets on host frames
  too).
- **Quiet in the background:** the sound fades out while another window is in front or the game is minimised, and
  back in when you return (on by default, Sound tab). A background frame limit of 10 to 30 FPS saves power while you
  are away (off by default, General tab).

## 1.4.3 — 2026-12-13

**In short:** texture packs from the menu, your own menu background, a faster game on 1.2.1 and quicker starts with
ZGW, and clear notes where Descend or ray tracing cannot work.

- **Faster game on 1.2.1 with ZGW:** the setup builds with a new speed profile recorded from a 29-minute ZGW play
  session. In repeated tests frames took 6 to 14 % less time than with 1.4.2 (Lookout Landing 6.9 against 7.3 ms,
  Hyrule Field 5.7 against 6.2 ms, tall grass 5.0 against 5.8 ms). Game 1.4.3 keeps its earlier profile.
- **Quicker start with ZGW:** setting up the built-in Descend took 1.6 seconds at every start and now takes about
  15 milliseconds.
- **Texture packs** in the F1 menu opens the HDPacks download page and imports a local ZIP, 7z or RAR archive.
  Other mods keep their textures, including textures split into several files. The tab shows how many files were
  overridden. Switch a pack off and restart to play without it.
- **ZGW and HDPacks** can run together with Extra texture heap left at 0. On 1.2.1 the port keeps texture offsets
  within 32 bits. On 1.4.3 it recognises the ZGW heap settings and reserves space for the pack and its parent heap.
- **Descend says why it is off.** When an enabled mod changes the same game code as the built-in Descend (Master
  Cycle Zero, Ultimate Ascend installed as a mod), Descend stays off. The Quality of Life row now shows that greyed out
  with the mod's name, instead of an "on" that does nothing (#53).
- **Hardware ray tracing is marked broken** in the Lighting tab. Its shadows flicker all the time, so leave it off
  until it is fixed (#37).
- **Menu background:** put a PNG, JPG, BMP or TGA picture in the `backgrounds` folder next to `totk.exe` and pick it
  on the General tab of the settings menu. It fills the screen behind the menu while the menu is open; Fit (cover,
  contain, stretch), Darken and Blur set how it looks. A request from the community Discord.

## 1.4.2 — 2026-12-12

**In short:** Version 1.4.2 brings in fixes from upstream TotK Recomp (the Colgera fight on 1.2.1, three rendering
glitches, audio and save safety, gamepad bindings), makes the setup faster, and adds a first, experimental Linux
download.

- **Experimental Linux AppImage:** every release from now on also has `SLOPPY-ADDITIONS-<version>-linux-x86_64.AppImage`.
  It has passed its build and setup-window checks but has not been played on Linux yet; the README's "Linux
  (experimental)" section lists what does not work there.
- **Faster setup:** finding the game's functions took about 109 s on game 1.4.3 and now takes about 3 s, with the same
  generated code byte for byte.

- **Colgera finishes its fight above 30 fps on 1.2.1:** the boss turned at half speed at 60 fps, circled too wide and
  never started its second-phase tornado attack. It now turns at the 1.4.3 rate (`ai_turn_fix`, on by default).
- **Rendering:** the shrine monk's last line no longer shows a glow of shuffled blocks; black rectangles no longer
  flicker on shrine floors; Hyrule Castle's floor tiles and dirt no longer swap in small squares; contact shadows stay
  out of caves and wells the sun cannot reach; an out-of-range colour setting no longer turns the picture black.
- **Audio:** a silent looping sound can no longer stop all game audio; music, effects and voice keep their own volume
  when streams share a buffer; a new audio device that fails to start keeps the old one playing; master volume goes
  up to 200%.
- **Saves:** quicksave keeps the previous copy until the new one is complete; a damaged folder listing can no longer
  publish an incomplete save; manually named folders in `save-backup` are never rotated away; a second game started on
  the same profile is refused; profile and save folders may be symlinks or junctions.
- **Input:** reassigning a button in Controls moves it off every other action that shared it; a motion controller
  Steam Input hides is retried after a failed open; `gyro_roll_free` keeps aim level on a rolled handheld.
- **Smaller fixes:** cheat files with old Mac line endings load every entry; the settings menu reopens on the row you
  left; the Controls page notices when its prompt files are ready; the build kit is restored when an upgrade is
  cancelled; RecompLauncher asks for `prod.keys` per game; AMD-only GPU markers stay off on NVIDIA.

## 1.4.1 — 2026-12-12

**In short:** Version 1.4.1 fixes two things: a value typed into a settings row after clicking it is kept when you
press Enter, and the photo-mode depth of field no longer crawls with grain or pumps while it focuses.

- **Typed values set on Enter after a click:** clicking a value to type over it and then pressing Enter dropped the
  number; only a click elsewhere kept it. Enter now sets it, the same as on a row reached with the keyboard.

- **Steadier depth of field in the free camera:** the blur was sampled in a pattern that turned every frame, so it
  crawled with grain even with the camera standing still; the pattern now stays put. Auto-focus eases to a new
  distance over a few frames instead of jumping each time grass, an arm or a particle crosses the middle of the
  picture. A wide blur takes more samples (up to 64) so it no longer breaks into separate copies of the image, counted
  from the blur at 1080p so a 4K screen does not pay twice: about 4 ms a frame at 4K, as before.

## 1.4 — 2026-12-12

**In short:** Version 1.4 speeds up setup and repeat starts with ZGW, expands heaps on game 1.2.1, adds SDR and HDR
Chroma controls, fixes missing geometry in experimental ray tracing and lets you type precise values in the settings menu.

- **Larger heaps on game 1.2.1, with ZGW too:** the 3008 MiB heap limit and the small growth budget were ZGW's doing:
  past about 3000 MiB of heap ZGW switches the game to a larger heap layout, which does not fit beside the port's own
  growth, and the game crashed while it loaded. The port now keeps ZGW 1.0.8 at its first layout (ZGW would read that
  setting from its Heap.ini, which it cannot reach in the port), and the heap grows with the settings: a 4096 shadow
  map, a 400 % grass range and a texture heap extra up to 4096 MiB (HD texture packs) fit at 4K, where the extra was
  cut to almost nothing before. The texture heap extra grows the memory pool by twice its size, which the game needs.
  Without ZGW the same holds. Tested at 3840x2160 and 1920x1080 on game 1.2.1.

- **Faster setup:** the step that writes the game data patches for the Nintendo, Xbox and PlayStation prompts took
  about two and a half minutes; it now takes about half a minute. The files are the same byte for byte. The keyboard
  prompts, the screen shapes and the folders the game makes itself after a settings change are faster too.

- **Faster start with mods:** the resource size table merged from your mods is kept and served again at the next start
  when no mod file, the mod list, the game files or the game changed. With ZGW the game code starts about 3 s sooner
  (4.8 s instead of 7.9 s from launch); the first start after a mod change still merges. `restbl_cache = 0` turns it
  off.

- **Chroma slider on the Color tab, for SDR and HDR:** makes every colour more or less intense by the same amount while
  its hue and brightness stay put (OkLab). Saturation blends towards grey in RGB, which drifts blue towards purple and
  changes how bright saturated colours look; Chroma doesn't. Colours raised past what the screen can show are eased
  back to its edge at the same hue instead of being clipped. 100 % (the default) changes nothing.

- **Hardware RT fixed and extended (experimental, off by default):** ray-traced triangles read another draw's flags,
  material and record stride, because slices were recorded in vertex units but looked up by triangle index; each
  triangle now finds its own draw, and static geometry reaches the ray-traced scene again (the docs reported none
  since aa9d71a). The sun's shadow-cascade passes are captured into the RT scene too (`hwrt_casters`, `hwrt_cascades`),
  so casters the camera culls still cast RT shadows. The extra geometry is not cost-measured yet; leave `hwrt = off`
  unless you are testing RT.

- **Clearer descriptions:** the rows whose text was out of date or full of jargon say what they do in every menu
  language: the colour presets, HDR, FXAA, the shadow map size and resolution, the presentation modes, the 60 fps
  patch and the frame rate limit, the Advanced tab's speed-ups, the GPU memory and ASTC modes and the rumble curve.
  The lighting, anti-aliasing, colour and free camera rows were rewritten in English, and the headings and status rows
  the menu still wrote in English only now come from the text catalog, ready for translation.
- **Type a value in:** every slider takes a typed value (Enter, a click on the value or a digit typed on the row), and
  new rows take any window size, any game resolution from 1280x720 to 7680x4320 and any 3D render scale from 25 to
  400 %.
- **Saved colour presets and camera paths:** a list picks the file to load, and saving takes the next free name, so a
  save after a restart no longer replaces `user_01.ini` or `path_01.path`.
- **Free camera roll:** D-pad left and right roll the view, and so do the keys bound to them (1 and 3); Q and E no
  longer do, since Q is also the speed halving key.
- **Menu fixes:** a list of more than 32 entries shows all of them, Esc in an open list closes only the list, the tabs
  do not switch while a value is being typed, and the jump and action rows no longer show reorder arrows or act on
  left and right.

<details><summary>Technical detail</summary>

- `tools/make_romfs_patches.py` compresses its files on threads (at most four; two for the game's `--background`
  runs). zstd releases the GIL, and each file is still one single-threaded level 19 frame, so the output is unchanged.
- `installer/steps.py` `RomfsPatches` runs its five `make_romfs_patches.py` runs at once through the new
  `run_tools_parallel`, which stops every tool still running when the setup is cancelled. On the 1.2.1 RomFS: 163 s
  one after another before, 22 s now, every manifest identical; about 2.8 GB of memory at the peak.

`runtime/romfs.c` `restbl_overlay` reads `TOTK_RESTBL_CACHE` with a default of 1 instead of 1 only while
`build-cache/mods-merged` is served. The key (`restbl_cache_key`) is unchanged: each input's path and identity (volume,
file id, size, write and creation time), the mod order, the RomFS image and `totk.exe`. Measured on 1.3.7.1 with ZGW as
a folder mod, 4 alternating starts per case: off 7852 ms to the game code (7628–8085), on 4778 ms (4652–4949) after
the first start, which misses.

`color_sdr_chroma` and `color_hdr_chroma` (0–200 %) run after Saturation and Vibrance: `runtime/shaders/scene_grade.comp`
step 7 decodes to linear sRGB for it, `runtime/shaders/hdr_tonemap.frag` runs it in linear BT.709 before the display
mapping. `oklab_chroma` scales OkLab a and b by the factor; above 100 % the new chroma is eased, past the larger of the
old chroma and 80 % of the gamut edge's (bisection along the hue at that lightness), towards the edge along 1 - e^-x,
so the clamp after it no longer moves the hue (SDR: channels 0..1; HDR: non-negative). The factor reaches the shaders
in the grade UBO's free `lut_inv.w` and the support buffer's `cg[3].y` (`runtime/vk_color_grade.c`).

`runtime/vk_hwrt.c` `vk_hwrt_draw_begin` and `runtime/shaders/hwrt_compact.comp` `find_slice`: `tri_cursor` numbers
triangles and each slice stores the `byte_off` of its first record, so a triangle reads its own draw's flags, material
and stride. `vk_hwrt_pass_prepare` captures the sun's shadow-cascade passes as well (`hwrt_casters`, default 1;
`hwrt_cascades` bitmask, default 15): `cascade_inverse` reads each draw's vertex-stage c4 block as of the submit
(`vk_usnap_bytes`), checks VP == P*V and inverts VP in double, `vk_rt_scene_upload_slices` folds the camera in, and
OWN_XFORM slices place their draws with p = (M*clip).xyz/(M*clip).w. `RT_MAX_DRAW_SLICES` grows 4096 -> 16384.
Checked on 1.2.1 with ZGW: a start to the world with RT off plus `--selftest` (0 failures), and a start to the world
with `hwrt = both` under the Vulkan validation layer (0 validation errors; static triangles reach the BLAS; the
cascade capture reports refused 0, table full 0).

</details>

## 1.3.7.2 — 2026-12-11

**In short:** RecompLauncher's Easy Setup no longer installs the small update download, and a game dump whose
`main.npdm` a dumper or converter re-signed starts again instead of being refused.

- **One Windows download only:** releases no longer attach the small `-update-windows.zip`; the 1.3.7.1 release lost
  it too. RecompLauncher picks a download by the words in its name, and both said "windows". Installs of 1.3.7 and
  earlier take the full download once, as their in-game update asks.
- **A clear message instead of a missing path:** the update download carries no RecompLauncher files any more, and the
  launcher's setup step in a folder without the setup's Python names the full download and stops with its own code.
- **Re-signed dumps start:** nxdumptool's NPDM ACID option, NSZ/XCI converters and repackers rewrite `main.npdm` while
  the game code stays the same. The game reads only its main-thread values, so it now accepts such a file and notes it
  in `totk.log`. The code modules are still checked byte for byte.

<details><summary>Technical detail</summary>

`tools/make_release.py` `update_entries` leaves out `recomplauncher.json` and `recomplauncher.cmd` (an install the
launcher manages never updates itself, and a setup folder the zip goes over keeps its own copies), and
`RECOMPLAUNCHER_CMD` checks `python\python.exe` first: missing, it prints two lines naming
`SLOPPY-ADDITIONS-<version>-windows.zip` and exits with 4 (`RECOMPLAUNCHER_MISSING_PYTHON`), a code the setup never
uses. Before, cmd printed "The system cannot find the path specified." and exited with 3, the setup's "cancelled".
Tests: `tests/installer_test.py` `UpdateZipTest`, `tests/recomplauncher_test.py`
`test_the_setup_step_names_the_full_download_when_python_is_missing`.

`runtime/boot.c` `check_npdm` reads `main.npdm` with the new `runtime/loader.c` `ldr_read_checked`, which reports
whether the SHA-256 matches `tools/data/expected-<version>.json` instead of stopping the start, and logs one line on a
mismatch. The META checks stay: the magic, and priority 44, core 0 and a 1 MiB stack as `runtime/kernel.c` builds the
main thread. `main`, `rtld`, `sdk` and `subsdk*` still load through `ldr_read_verified`.

</details>

## 1.3.7.1 — 2026-12-11

**In short:** one download per release, an in-game update that fetches only the files that changed, and a *What's
new* list of every release you skipped.

- **One download:** each release has one Windows zip, `SLOPPY-ADDITIONS-<version>-windows.zip`, for installing and
  updating. The in-game update reads it in pieces and downloads only the files that differ from your install: 1.3.6.4
  to 1.3.7 would have been 21.5 MB instead of the 47 MB small update download. A server that does not serve pieces gets
  the whole zip downloaded and checked. Installs of 1.3.7 and earlier take the full download
  once: their in-game update knew only the small update download, which releases no longer carry.
- **What's new:** *F1 › General › Updates › What's new* lists the changes of every release since yours, newest first,
  taken from the release pages without their shared feature list and technical detail. A opens the release page. The
  first start after an in-game update says where to find it.

<details><summary>Technical detail</summary>

`installer/selfupdate.py` `prepare` reads the full download's zip directory and `release-files.json` with HTTP range
requests (`RangeFile`), hashes the build kit's files of the listed size, and fetches only the members whose SHA-256
differs, a run of neighbouring members per request; each is checked against its CRC and listed SHA-256, and files the
release dropped leave the staged copy. Without range support it downloads the whole zip and checks its GitHub digest; a
release with only the old small download is staged from that as before. `check` writes `build-cache/update/notes.txt`
from the release list (`installer/updatecheck.py` `release_list`, `notes_since`, `release_changes`), and the first
check after an in-game update writes the installed release's notes when the kit that staged it predates them.
`runtime/update.c` `update_notes` reads the file for the new *What's new* row (`option_rows.cpp`
`opt_long_desc_next` shows it whole in the description pane), and `update_boot` runs that check and a toast at the
first start after an in-game update. `tools/release_notes.py` ends the notes with one "Install or update" section.

</details>

## 1.3.7 — 2026-12-11

**In short:** five sound mutes and a switch that hides the sparkle on items on the ground, each off by default and
applied at the next start, and ZGW starts about 15 s sooner on game 1.4.3. On game 1.2.1 and 1.4.3.

- **Sound mutes** (Sound tab, each off by default, applied at the next start): the item pickup chime, the cue when you
  talk to someone, the cue of the other A-button actions (open, examine, take, sit, ...), the refusal when a pouch is
  full (weapons, bows and shields too) and the dialogue clicks (going on to the next line, choosing a reply). Only the
  named cue goes: Link putting an item away and a door's own sound stay. On game 1.2.1 and 1.4.3.
- **Hide item sparkle** (Quality of life tab, off by default, applied at the next start): the glint on items lying on
  the ground goes; the items stay and can be picked up. On game 1.2.1 and 1.4.3.
- **ZGW starts about 15 s sooner on game 1.4.3:** during plugin start each cache instruction now publishes only the
  page it names instead of ZGW's whole 43.7 MiB code alias (issue #32, found and fixed by akashroshan135). The ZGW
  Converter puts the new file in place too.

## 1.3.6.4 — 2026-12-10

**In short:** the release download carries `recomplauncher.json` again, so RecompLauncher can find, set up and start
the game. Nothing changes in the game itself. On game 1.2.1 and 1.4.3.

- **RecompLauncher:** 1.3.6.3's download was built without the launcher's `recomplauncher.json` and
  `recomplauncher.cmd`, so RecompLauncher could not read it. Both are back in the full and the update download.

## 1.3.6.3 — 2026-12-10

**In short:** Descend is built in: while aiming Ascend, click the left stick to go down through the roof, floor or
ground under Link. Game 1.4.3 gets the durability numbers and every native cheat 1.2.1 has, and the port works with
RecompLauncher. On game 1.2.1 and 1.4.3.

- **Descend, built in:** while aiming Ascend, click the left stick to aim down through the roof, floor or ground
  under Link, and A takes him to the open space below (or down to the Depths). On by default on game 1.2.1 and 1.4.3,
  switchable on the Quality of life tab. Based on Ultimate Ascend (MIT).
- **Game 1.4.3 catches up with 1.2.1:** durability numbers, and the native cheats that were 1.2.1 only (time stop, no
  fall damage, stealth, and the damage multiplier, glider speed and item pickup selectors), now work on 1.4.3 too.
- **Mods with new code of their own** (code caves, such as Ultimate Ascend's) run: the setup compiles their new code
  into the game.
- **RecompLauncher:** the game and the setup window no longer check for or install updates when RecompLauncher starts
  them (it installs every release itself): *F1 › General › Updates* says so, and *Automatic updates* is greyed out
  there. Its setup asks for `prod.keys` for this game only, for the XCI, NSP, XCZ and NSZ files that need it, checks
  the base game's and the update's title IDs, and finishes at once with "Already built" when a new release has nothing
  to rebuild. Its Looks filters stay off for this game, which has its own colour grading.

## 1.3.6.2 — 2026-12-10

**In short:** the port is caught up with the preview of the original TotK Recomp's next update (valentderah's 0.5.3,
release candidate 2 and the fixes after it): faster game code, steadier frame pacing, no more stalls when a controller
connects or drops, and many smaller fixes. The frame rate limit becomes a list of the usual rates with a box to type
an exact rate. On game 1.2.1 and 1.4.3.

- **Upstream 0.5.3 preview:** the lifted game code runs fewer instructions per frame (calls go straight to their
  target, lighter floating-point checks), the render thread prepares each frame with less work (replay groups and
  incremental draw preparation are on by default), frames are shown once the GPU has finished them, so a frame limit
  spaces them evenly, and a 60 or 30 fps limit follows a 59.94 Hz monitor exactly. Controllers are read on their own
  thread, so plugging one in or losing it no longer freezes the game for up to 0.8 s. Frame generation no longer
  shimmers, crash reports are complete, the pipeline cache is written at exit and every 30 minutes instead of every
  30 seconds, and large ASTC textures decode in bands. The community fixes of that update come along: amiibo taps
  mount once, the horse spur chime plays once at any frame rate on 1.4.3, Xbox-style prompts lose a duplicate
  letter, and the window's focus click no longer attacks.
- **Frame rate limit:** *F1 › General › Frame rate limit* picks 30, 40, 45, 60, 90, 120 or 144 FPS or the monitor's
  rate from a list, and *Exact frame rate* under it takes any rate from 30 to 240: press A or Enter, type the number
  and press Enter (left and right step it by one). A typed rate that is not in the list shows as *Custom*.

<details>
<summary>Technical detail</summary>

- Upstream `dev` at 54b60ad5 is merged into the fork. The fork's ZGW trampolines and upstream's PLT binding both live
  in `recomp/gen.py`; the amiibo rare-drop tier moves from patch page +176 to +96, as 1.4.3's grass range now writes
  +168..187; upstream's auto-clear nfp events replace the fork's own deactivate signal. The Unicorn differential tests
  pass on both game versions.

</details>

## 1.3.6.1 — 2026-12-10

**In short:** the setup merges `.tkcl` mods such as ZGW again, and the frame rate limit row shows its number instead
of 0. Hotfix, on game 1.2.1 and 1.4.3.

<details>
<summary>Technical detail</summary>

- **`.tkcl` mods (issue #29):** the 1.3.6 downloads carried a `bin/totk_tkmerge.exe` built before the helper learnt
  `merge --index`, so it never wrote `index.tsv` and the setup stopped in the mod merge step with a
  `FileNotFoundError`. The helper is rebuilt from the current source, and `tools/make_custom_setup.py` now refuses to
  pack a helper whose `.id` does not match `tools/tkmerge`. The new helper's id re-prepares each archive once.
- **Frame rate limit row (issue #28):** the *Frame rate limit* slider printed its value with an integer format, which
  showed 0 on Windows; the limit itself always followed the slider (`runtime/ui/menu.cpp` `row_fps_limit`). Each
  press still moves it by 1 fps, holding the button by 10.

</details>

## 1.3.6 — 2026-12-10

**In short:** hide or show the game HUD on a key or gamepad button, and it hides on its own while the free camera is
on, so a clean screenshot needs no key at all. On game 1.2.1 and 1.4.3.

- **HUD toggle:** the Keybinds tab's *Hide / show HUD key* (F12 by default) or *Hide / show HUD button* (a gamepad
  button or combo, the Home button included, off by default) hides or shows hearts, the minimap, icons and text at
  any time, in play and in the free camera, with or without the free camera itself; the F1 menu stays visible. Both
  change while the game runs.
- **HUD follows the free camera:** the HUD hides while the free camera is on and comes back when it leaves
  (`hud_toggle_auto = 1`, the default; the Free camera tab's *Hide HUD with free camera* row turns it off, and the
  `freecam_hide_hud` setting still overrides it when it is not off). The free camera's combo can now be the Home
  button (`freecam_pad = guide`), so the Capture button stays free for screenshots.

## 1.3.5.6 — 2026-12-09

**In short:** ZGW's mimic chests work on game 1.4.3: the ambush that crashed the game since v1.3.5.3 is fixed, and the
port's own ZGW fixes are credited to the analysis behind them. Hotfix, on game 1.2.1 and 1.4.3.

<details>
<summary>Technical detail</summary>

- **ZGW's mimics on game 1.4.3 (confirmed in game):** the mimic ambush crashed twice over. First at plugin0+0x6d290,
  a ZGW getter that reads the 1.4.3 AS component as an older nested wrapper: on 1.4.3 the getter now returns the
  component's actor (`tools/exefs_plugins.py` `as_getter_sites`). Then in ZGW's callback trampoline
  (plugin0+0x7a110), which re-bases LR from a runtime slot before entering its callback: the lift's tail call made
  the callback's return unwind to the hook site's caller instead of back to the continuation. The trampoline is now
  emitted as a fixed body that calls the callback and resumes at the slot's continuation (`recomp/patches.py`
  `trampoline`, `recomp/gen.py` `trampoline_fn`), on both game versions. Both fixes follow
  [akashroshan135's ZGW adapter](https://github.com/akashroshan135/zgw-adapter-for-totk-recomp) and his analysis in
  issue #26; the code is ours. The cache sync that lets the mimics' AI hook install comes back for 1.4.3 only
  (`runtime/plugin_init.c` `environment`): 146 hooks on 1.4.3, 1.2.1 unchanged.
- **Compendium Patcher:** asks for "the ZGW 1.0.8 portable exe" and finds it in Downloads by its version, and finds
  the app's own exe inside it after unpacking, so neither the patcher nor its README spells out ZGW's long name.

</details>

## 1.3.5.5 — 2026-12-08

**In short:** ZGW works on game 1.2.1 again after v1.3.5.3 and v1.3.5.4 broke it. ZGW's mimic chests on 1.4.3 stay
closed. Hotfix, on game 1.2.1 and 1.4.3.

<details>
<summary>Technical detail</summary>

- **ZGW's code runs on game 1.2.1 again:** v1.3.5.3 and v1.3.5.4 refused ZGW's plugin on 1.2.1 ("the trampoline
  plugin0+0x4710 starts with 0xd503201f, not the original 0x97ba159e relocated"), so the Mods tab showed ZGW as *On,
  not used*. v1.3.5.3's cache-sync change for the 1.4.3 mimics is taken out (`recomp/lifter.py`, `runtime/cpu.h`,
  `runtime/plugin_init.c`): ZGW runs as in v1.3.5, 103 hooks on 1.2.1 and 142 on 1.4.3. The 1.4.3 mimics stay
  closed again; they did not work with the change either (the ambush crashed the game).
- **ZGW Converter:** it recognises the build files of releases 1.3.5 to 1.3.5.5 instead of calling them unsupported,
  and on a v1.3.5.3 or v1.3.5.4 install it puts the 1.3.5 plugin start back, which fixes ZGW on 1.2.1 there too.

</details>

## 1.3.5.4 — 2026-12-07

**In short:** update the port from the settings menu, or let it update itself at start. On game 1.2.1 and 1.4.3.

- **Update from inside the game:** the settings menu's General tab has an Updates group: *Check for updates* asks
  GitHub for a newer release, *Download update* fetches its small update in the background (checked against the
  size and SHA-256 GitHub lists) and stages it next to the game, and *Install now* closes the game, installs it with the
  setup window and starts the game again. *Automatic updates* (`auto_update`, off by default) checks and downloads at
  every start and installs at the start after; a toast says when a download is ready. A release without a small update
  for this install opens its release page instead. Needs an install made by the setup (its `build-kit` folder).

## 1.3.5.3 — 2026-12-07

**In short:** an attempt to open ZGW's mimic chests on game 1.4.3. It broke ZGW on 1.2.1 and was taken out again in
1.3.5.5; skip this release. Hotfix, on game 1.2.1 and 1.4.3.

<details>
<summary>Technical detail</summary>

- **ZGW's chest mimics work on game 1.4.3 again:** ZGW's code plugin writes some of its hooks through a second mapping
  of the game's code and reads them back before that mapping is closed. The port copied those writes back only when the
  mapping closed, so on 1.4.3 four hooks (among them the one that registers the mimics' AI) were seen as not installed
  and left out. The cache maintenance instructions the plugin runs after each write (`DC CVAU`, `DC CVAC`, `DC CIVAC`,
  `IC IVAU`) now copy the writes back at once while a plugin starts (`recomp/lifter.py`, `runtime/plugin_init.c`
  `cache_sync`): ZGW installs 146 hooks on 1.4.3 instead of 142. The ZGW tool's copy of `plugin_init.c` carries the fix
  too, and the 1.4.3 mimic warnings are gone from the README and the ZGW docs.

</details>

## 1.3.5.2 — 2026-12-07

**In short:** opening the inventory no longer crashes the game with DLSS and colour grading or 10-bit SDR on.
Hotfix, on game 1.2.1 and 1.4.3.

<details>
<summary>Technical detail</summary>

- **Fix inventory crash with DLSS and SDR 10-bit / colour grading:** opening the inventory with DLSS upscaling on runs
  both a scene-resolution tonemap pass and a full-resolution inventory tonemap pass in the same submission. Previously
  the 16F SDR scene alias (`vk_color_grade.c`) destroyed and reallocated its images immediately on size change via
  `vkDeviceWaitIdle`, freeing an image still referenced by the command buffer being recorded and causing an invalid GPU
  memory fault (`VK_ERROR_DEVICE_LOST`). The 16F alias and SMAA intermediate targets now cache up to four resolution
  slots and defer eviction via `vk_defer_image` / `vk_defer_view` (along with LUT reload, SDR 10-bit output resize, and
  Hi-Z resize in `vk_scene.c`).

</details>

## 1.3.5.1 — 2026-12-07

Faster updates, on game 1.2.1 and 1.4.3:

- **Fast incremental updates:** a newer setup keeps the extraction, the prepared shaders, the RomFS patch folders and a
  mod plugin's lift when the release did not change their inputs, and syncs the build kit in place (unchanged files keep
  their timestamps, so Ninja recompiles nothing). A runtime-only update now relinks `totk.exe` in seconds instead of
  rebuilding everything; only a game version change or a lifter, patch table, shader translator or shader/pipeline
  change rebuilds its part. The 17 GB RomFS image is hashed again only when its timestamp changed or `--verify` is
  given. The first update from a release made before these keys (1.3.5 or earlier) reruns the affected steps once,
  because their records cannot be checked against the new inputs; updates from this release on are incremental.
- **Small update download:** each release can ship `SLOPPY-ADDITIONS-<version>-update-windows.zip` with only the files
  that change between releases; unpack it into an existing setup folder and start `TotK-Setup.exe`. The setup checks
  the pinned `python`, `llvm`, `runtime/deps` and `bin` files against its manifest and names them if the folder holds
  another toolchain.
- **Newer release check:** the setup window asks GitHub once at start whether a newer release exists and links to its
  release page. The request carries no account or player data; offline, or when GitHub cannot be reached, the window
  stays as it was.

## 1.3.5 — 2026-12-07

Mods, map and controls update, on game 1.2.1 and 1.4.3:

- **Native mod merging:** a TKMM `.tkcl` mod archive dropped into `mods` is merged by the setup itself (a minute or
  two at start), with no TKMM run. The setup shows the archives, the expected merge time and the disk space before it
  starts, and the time left while it runs. `mods_merge = off` in `totk.ini` turns it off.
- **Keybinds tab:** every port hotkey and the Switch button remapping in one tab under *System*, with conflict
  warnings, a reset to defaults and a list of the fixed shortcuts. New on it:
  - **Capture button:** the Switch Pro Controller's Capture button (Share on an Xbox Series pad, the DualSense's mute
    button) works as `capture`, and toggles the free camera by default.
  - **Screenshot key:** saves the next frame as a PNG in `screenshots` next to `totk.exe` (`screenshot_pad`,
    `screenshot_key`).
  - **Colour grade bypass key:** switches the colour grade off and on while playing, to compare
    (`color_bypass_key`, `color_bypass_pad`).
- **Coordinates feed** (General tab, off by default): writes Link's position to
  `%LOCALAPPDATA%\TotK Recomp\live-position.json` five times a second and draws nothing, so the companion map can
  follow Link without the Link coordinates overlay on screen. Nothing is written while a save loads.
- **ZGW companion map edition in two clicks:** the Compendium Patcher turns your own ZGW 1.0.8 portable exe into
  the map edition (live position, ZGW chest progress, Sky / Surface /
  Depths) and installs it with shortcuts, with no Node.js, build tools or `app.asar` needed. The optional step builds
  the full markers, quests, outfits and compendium on your PC from your own game files and a Zelda Dungeon download.
  The map edition follows Link from the coordinates feed without capturing the game window
  ([guide](tools/compendium-patcher/README.md)).
- **Frame rate limit slider:** the General tab's frame rate limit is a slider from 30 to 240 fps, with the monitor's
  rate at its top end (`fps_limit = display`); any whole rate in between can be picked.
- **Disabled mods' cheats stay off:** a cheat of a mod that is switched off no longer turns on from its
  `cheat_<id> = 1` line in `totk.ini`; it turns on again with its mod.
- **Amiibo lifted off the reader:** lifting the amiibo in the menu, or the auto-remove after a scan, now tells the game
  the figure left the reader, as the console's reader does.

The ray-tracing known issue is unchanged.

## 1.3.4.1 — 2026-12-06

Two controls the players asked for:

- **Cursor key:** F9 by default (`cursor_key` in `totk.ini`, `none` turns it off; the *Cursor key* row of the Controls
  tab remaps it) frees the mouse cursor without opening the settings menu, so the game window keeps the keyboard and
  the gamepad and the mouse can move to another window; its next press, or a click in the game window, captures it
  again. The mouse camera and the mouse buttons stop while the cursor is free, and the key presses no binding.
- **Restart now in the menu:** the settings menu's bottom row has a Restart now button on every tab, next to Quit game,
  so a controller can restart the game after a setting marked *after restart* without closing the window by hand. It
  writes `totk.ini` first, then relaunches with the same command line, as the prompts' Restart now does; it asks for
  confirmation, and progress since the last save is lost.

## 1.3.4 — 2026-12-06

Amiibo update: the two amiibo additions below, in code, on game 1.2.1 and 1.4.3. Both are off by default and live, on
the Amiibo tab and on the Cheats tab. They need no mod cheat and no data mod, so they work beside ZGW.

- **Unlimited amiibo:** scan the same amiibo again the same day; the game no longer answers "This amiibo can't be used
  again today". The short wait between two scans stays. It replaces the "Inf. Amiibo Usage" mod cheat: while it is on,
  that cheat's row is hidden and turned off.
- **Amiibo rare drops:** a selector for what a scan's chest holds. *Normal* keeps the game's roll. *Guaranteed* gives
  the rare drop every time (a paraglider fabric, armour or a weapon, depending on the amiibo). *Fabrics only* gives the
  amiibo's paraglider fabric while you don't own it yet, and its next-best rare drop once you do.

Also in this release:

- **Quality-of-life tab layout:** the tab gets the rows column and description pane the other tabs have.
- **Portuguese:** a Portuguese Windows gets the game's Brazilian Portuguese text, and the menu takes upstream's
  Portuguese locale work.
- **Alt-Tab fix:** the click that brings the window back no longer reaches the game after the cursor is captured again.
- **Setup robustness:** an extraction copied from another system (other line endings or file times) is kept instead of extracted again, the extraction
  key carries over for installs that record no version, and the kit step retries a blocked file swap.
- **Contact shadow fixes:** the sun visibility survives a later G-buffer pass and is used only within the frame that
  drew it, and frames without it are skipped.
- **Version information:** `totk.exe` and `TotK-Setup.exe` carry Windows version information, and the README explains
  antivirus warnings on these new unsigned files.
- **Link coordinates:** the tooltip notes that the switch was made for live view in the updated ZGW companion app map
  editions.

The ray-tracing known issue is unchanged.

## 1.3.3.1 — 2026-12-06

Repair release: puts back what the 0.5.2 merge dropped, and gives 1.2.1 more room for graphics settings.

- **Colour and render features work again:** the 0.5.2 merge took upstream's draw path and left the fork's features
  unconnected, so their settings did nothing. The colour grade (Color tab), Hide HUD, the scene effects (GTAO, SSR,
  SSGI, depth of field), MSAA and the hardware ray-tracing hooks are connected again.
- **Larger heap budget on game 1.2.1:** settings that grow the game's memory (shadow map 2048, a long grass range) were
  cut back at about 917 MB because more crashed while loading the material shaders. The cause was the size of the game's
  own heap; the port now holds it at the largest size that boots (3008 MiB), and the growth budget rises to 990208 KiB.
  Default settings are unchanged; 1.1.0 and 1.4.3 keep the old budget.
- **Settings table fixes:** removed two stray rows the merge added (`hud_width`, `input`), gave `lod_bias` its -1..1
  range, and `--probe-cfg` passes again.
- **Probe fix:** `--probe-vkexec` no longer crashes reading the quick-select menu when no game is loaded.

The ray-tracing known issue is unchanged.

## 1.3.3 — 2026-12-06

Quality-of-life, DLSS and cel-shading update on the 0.5.2 base:

- **Durability numbers** (Quality-of-life tab, off by default, game 1.2.1): shows the hovered weapon's, bow's or
  shield's remaining uses above the D-pad quick-select selection frame, hides while the strip slides, reads live
  equipped state from GameData, and follows the game picture on letterboxed screens.
- **Cel shading toggle fix:** restored the per-draw shader swap (`vk_cel_select`) in `runtime/vk_exec_draw.c` that the
  0.5.2 merge dropped in v1.3.2, so turning Cel shading off on the Lighting tab changes the picture again.
- **DLSS models M and L:** added `m` (steadiest, slower) and `l` (Ultra Performance) to `dlss_preset` and the
  12-language menu selector.
- **Documentation:** reworked the README, added `CHANGELOG.md`, `ROADMAP.md`, `docs/README.md`, `docs/frame-times.md`,
  and updated the ZGW tool guides.

The ray-tracing known issue is unchanged.

## 1.3.2 — 2026-12-05

The upstream **0.5.2** merged onto the 1.3 line (its six group performance switches and the reworked exec/draw path),
with the quick wins of 1.3.1. The ray-tracing known issue is unchanged.

## 1.3.1 — 2026-12-05

Quick wins on the 1.3 base:

- the **Link coordinates** overlay (General tab, off by default; made for live view support in the updated ZGW
  companion app map editions);
- a **texture LOD bias** selector (Advanced → Render fixes, nine steps from -1 to +1, clamped to the GPU's limit,
  0 by default);
- a toast when a non-16:9 output falls back to 16:9 with bars for want of its HUD layout;
- the selector list now opens in the right-hand pane.

The ray-tracing known issue is unchanged.

## 1.3 — 2026-12-04

The **0.5.2 merge**: upstream 0.5.2 (release-candidate base) plus every fork feature on one branch, one setup for
1.2.1 and 1.4.3.

- The **1.4.3 native cheats** (the first eight).
- The **second 1.2.1 cheat tranche**: time stop, no fall damage, stealth, and the damage, glider and pickup selectors.
- The **selector list** on every multi-value settings row.

Ray tracing is left in a partially broken state ([README, Known limitations](README.md#known-limitations)).

## 1.2 — 2026-12-04

The first native cheats (the eight), the Cheats tab's translated rows, and the RT 10B alpha-cutout work; upstream 0.5.1.

## 1.1 — 2026-12-03

Adaptive VSync, `refresh_cap`, the guarded texture heap, the present-mode enumeration fix; upstream 0.5.1.

## 1.0 — 2026-12-03

The first release of the fork: the graphics suite, the free camera, the profiler, the rebuilt menu; upstream 0.5.1.
