# Changelog

The fork's releases, newest first. Each is a tag on `main` with a setup on the
[releases page](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/releases). The upstream bases are
[TotK Recomp 0.5.1](https://github.com/valentderah/totk-pc-recomp) (v1.0–v1.2), its 0.5.2 line (v1.3 to v1.3.6.1)
and its 0.5.3 preview (v1.3.6.2 on).

## Current features

The latest setup includes the features below. Each dated entry records what changed in that release.

- **Precise settings** let you type slider values and press Enter. Choose a custom window size, game resolution
  (1280×720 to 7680×4320) or render scale (25–400%).
- **Saved presets and camera paths** let you revisit a colour grade or replay a camera move.
- **Faster setup and repeat starts** shorten prompt generation and reuse the merged resource table for unchanged mods.
- **Graphics suite:** colour grading with 10-bit SDR and `.cube` LUTs, XeGTAO ambient occlusion, screen-space
  reflections and GI, SMAA / SSAA / MSAA, DLSS models M and L, a cel shading toggle, and memory-guarded resolution,
  shadow and grass options. All off by default.
- **Chroma** adjusts colour intensity separately for SDR and HDR while preserving hue and brightness.
- **Larger heaps on game 1.2.1** leave more room for textures, distant grass and higher-resolution shadows, with or
  without ZGW.
- **Free camera and photo mode:** orbit, roll, live field of view, slow motion, keyframe paths and depth of field.
- **14 native cheats, unlimited amiibo and a rare-drop selector,** all off by default.
- **Keybinds tab:** every hotkey and the Switch button remapping in one place, a screenshot key, a colour grade
  bypass key, the controller's Capture button and the F9 cursor key.
- **General tab** offers common frame rate limits and exact values from 30 to 240 fps.
- **Hide / show the game HUD on a key or gamepad button** (F12 by default, the Home button bindable for the free
  camera combo too), and the HUD hides on its own while the free camera is on (on by default).
- **Update from inside the game:** *F1 › General › Updates* checks, downloads and installs a new release and starts
  the game again, or does it at every start with *Automatic updates*; it downloads only the files that changed and
  lists *What's new* in every release since yours.
- **Mods merged by the setup:** drop a TKMM `.tkcl` archive such as ZGW into `mods\` and the setup merges it itself.
  ZGW runs on game 1.2.1 and 1.4.3, and its companion map follows Link live.
- **On the upstream 0.5.3 preview:** faster game code, frames paced once the GPU has finished them, no stalls when
  a controller connects or drops, and the original TotK Recomp's other fixes up to its 0.5.3 release candidate.
- **Descend, built in:** while aiming Ascend, click the left stick to aim down through the roof, floor or ground
  under Link and come out below it (on by default, Quality of life tab).
- **Quality of life:** Ultrahand part limit 128, durability numbers, a pipeline profiler and the port's high-frame-rate
  fixes.
- **Sound mutes and a hidden item sparkle:** five separate switches silence the pickup chime, the talk cue, the other
  A-button cues, the pouch-full refusal and the dialogue clicks (Sound tab), and one hides the glint on items lying on
  the ground (Quality of life tab). All off by default.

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
