# Changelog

The fork's releases, newest first. Each is a tag on `main` with a setup on the
[releases page](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/releases). The upstream bases are
[TotK Recomp 0.5.1](https://github.com/valentderah/totk-pc-recomp) (v1.0–v1.2), its 0.5.2 line (v1.3 to v1.3.6.1)
and its 0.5.3 preview (v1.3.6.2 on).

## Current features

The latest setup includes the features below. Each dated entry records what changed in that release.

- **TotK Companion** opens from General or the applications menu. Manage saves and mods (with TKMM options),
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
  darken and blur (General tab).
- **Brazilian Portuguese on game 1.2.1 & multi-locale `.tkcl` merging:** import `Mals/USpt` from your own 1.4.3 files
  under *F1 › General › Language* and merge `.tkcl` mods such as ZGW across every shipped game locale.
- **Community performance reports:** press **Ctrl+F11** (or *F1 › Screen › Community benchmark*) for a 60-second run
  exported as a privacy-safe `totk-bench-<date>.txt` beside `totk.exe`.
- **Problem reports:** press **Ctrl+F8** (or *F1 › Advanced › Save problem report*) to save one zip with the last 20
  seconds as a video, a screenshot, the frame times and inputs of those seconds, the log, your settings and mods, sized
  to attach on Discord. The video needs *Problem recorder* on (Advanced tab, off by default); the Windows user and
  computer names are taken out.
- **Presets matched to your device:** the setup detects a Steam Deck, ROG Ally, Legion Go / Go S, MSI Claw or desktop
  GPU tier and pre-fills a tested preset; *Recommended for this PC* resets to it with one click.
- **Save backup store:** commit and boot snapshots of your saves live in `save-backup` with a manifest and a
  configurable keep count (General tab).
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
- **Update from inside the game on Windows:** *F1 › General › Updates* checks, downloads and installs a new release and starts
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
- **Sound mutes and a hidden item sparkle:** five separate switches silence the pickup chime, the talk cue, the other
  A-button cues, the pouch-full refusal and the dialogue clicks (Sound tab), and one hides the glint on items lying on
  the ground (Quality of life tab). All off by default.

## Unreleased

- **Compendium map reads ZGW from TKMM and on Linux:** **Add ZGW from its .tkcl file (TKMM)…** takes a ZGW packed
  by TKMM, read from the copy TotK Recomp Setup merges, so players without a loose ZGW romfs folder get ZGW's chests
  and names. Picking the mod folder instead of the romfs folder inside it works too, folder names match in any case,
  and a failed choice now shows why next to the map data list instead of doing nothing. When no file window can open,
  the page asks for the path as text, with `~` and Wine paths understood.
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
