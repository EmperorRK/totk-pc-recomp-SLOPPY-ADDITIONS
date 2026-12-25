# Installer

A public release that turns the player's own game files into a playable TotK folder. The release carries no game
data and no code derived from the game: the installer builds the game on the player's machine. On Windows the
installed folder also holds the build kit, the installer's tools the game rebuilds itself with for code mods, so the
setup folder can be deleted after the install and the install folder moved.

## What the player does

Download the setup for your platform from the [latest release](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/releases/latest).
For [experimental Linux](../README.md#linux-experimental), make the `-linux-x86_64.AppImage` executable and run it
from the desktop. To update, run the new AppImage on the same install folder.

### Windows setup

1. Unpack `SLOPPY-ADDITIONS-<version>-windows.zip` and start `TotK-Setup.exe`.
2. Select your base game (XCI or NSP), update (NSP) and `prod.keys`. Setup also unpacks NSZ and XCZ files.
   Game updates **1.2.1** and **1.4.3** are recommended. The installer accepts **1.1.0**, which is untested on this fork.
3. Choose the game language and install folder. For Chinese, Korean or Traditional Chinese text, select the
   firmware folder (`system/Contents/registered` from unpacked firmware or an emulator installation).
4. Wait for setup to finish, then launch the game from the Start menu, the desktop shortcut or `totk.exe` in the
   install folder. The installed build kit handles code mod rebuilds. Keep your original game dump separate from the
   setup and install folders.

### Shortcuts

When an install or update from the setup window ends ok, the window creates a per-user Start menu entry named
**TotK Recomp SLOPPY ADDITIONS** that starts `totk.exe` in the install folder (`installer/shortcuts.py`,
`create_shortcuts`; `installer/gui.py`, `App.make_shortcuts`). **Create a desktop shortcut** under Options & details,
on by default, adds the same shortcut to the desktop. On Linux the AppImage's window writes
`totk-sloppy-additions.desktop` to `~/.local/share/applications` and, when ticked, to the desktop folder. The name
differs from upstream TotK Recomp's, so an upstream install on the same machine keeps its own shortcuts.

- A run that failed or was cancelled creates none. Rebuilds for mods and self-updates (`--rebuild`) start the game
  instead and leave the shortcuts as they are, so a shortcut the player deleted stays deleted; the next run from the
  window creates them again.
- A folder that refuses a shortcut gives a warning after the finished install, which stays installed.
- RecompLauncher and the command-line setup create no shortcuts: the launcher starts the game itself.
- Moving the install folder breaks the shortcuts; running the setup window on the new folder makes new ones.

The install folder (`main.c` `portable_paths()` reads this layout; it stays portable):

```
<install folder>/
  totk.exe, SDL3.dll, libopus-0.dll, totk_xlate.exe
  nvngx_dlss.dll                 NVIDIA DLSS, downloaded by the setup's DLSS step when the player keeps it ticked
  amd_fidelityfx_*_vk.dll        AMD FSR 4 (loader and upscaler), downloaded by the setup's FSR step likewise
  totk.ini                       language; the other keys as commented defaults (totk.ini.example)
  exefs/, romfs/                 extracted from the player's files
  shared-fonts/                  the Switch system fonts, with Chinese, Korean or Traditional Chinese text
  profile/                       saves
  mods/                          the player's mods, one folder per mod (created by the menu's "Open mods folder")
  logs/                          totk.log of the last run, totk.1.log to totk.4.log of the runs before it
  shader and pipeline caches     prepared by the setup; shader-cache/shader-cache.pack holds the translations
  totk-install.json              what built this folder: release version, input hashes, finished steps
  build-kit/                     Windows: the release folder without TotK-Setup.exe (about 0.65 GB); the game's rebuild
                                 for code mods runs the setup window from it
  build-cache/                   what the rebuild built in (cheats.status, exefs.status, plugins.status), rebuild.txt,
                                 and work/: the generated C, the lift cache and the objects (about 1.6 GB, Windows)
```

## Updating the port

The player runs a newer installer on the same folder. It reads `totk-install.json`, keeps `romfs/`, `exefs/`,
`shared-fonts/`, `profile/` and `totk.ini` (the ExeFS and RomFS checked against the expected hashes; the 17 GB RomFS
image is hashed again only when its timestamp changed or `--verify` is given), updates `build-kit/` in place and
rebuilds only what the release changed. A runtime-only release (menu, controls, graphics settings, bugfixes) relinks
`totk.exe` from the kept objects and keeps the prepared shaders, the RomFS patch folders and a plugin lift: seconds, not
minutes. A release that changes the lifter or a patch table lifts and compiles only the affected chunks; a game version
change or a shader-translator change still builds from the new extraction. The setup is an installer and updater:
nothing after the install needs its folder. An install made by a setup before the build kit kept its temp folder in
that setup's folder (`<setup>/temp/<install name>-<hash>`, the setup `build-cache/rebuild.txt` named); the first newer
setup moves it into `build-cache/work` when both are on one disk (on another it starts empty) and writes the new
`rebuild.txt`. Until then the old `rebuild.txt` keeps using the old setup folder. A newer release that changes nothing
game-derived skips the rebuild. The window starts with the last install folder and the base, update, keys and firmware
paths it ran with (paths only, never the keys file's contents), kept in
`%LOCALAPPDATA%\TotK Recomp\setup.json` (`$XDG_STATE_HOME/totk-recomp/setup.json` elsewhere). Entries that no longer
exist stay empty. A reinstall or a switch to another game version starts filled in.

**One download:** a release ships one Windows zip, the whole setup folder under one top folder, with
`release-files.json` (`tools/release_manifest.py`) naming every build kit file's size and SHA-256. It installs, and it
updates an install picked in its window. The in-game update fetches only the parts of it that differ (below).

**Update download (releases up to 1.3.7; later releases do not attach it):** RecompLauncher picks a release's download by
the words in its file name, and with this zip beside the full one it installed the update download (1.3.7.1), so a
release carries the full zip alone. The zip carries no `recomplauncher.json` or `recomplauncher.cmd`, and the
`recomplauncher.cmd` of a full release stops with exit code 4 and names the full download when `python\` is missing.
`tools/make_release.py --update-zip` (and `tools/make_custom_setup.py --update-zip`) still writes it, a small zip: the files that change between releases (`runtime/` without `deps/`, the installer,
`recomp/`, `tools/`, the translator, the shader list and the launcher) at the zip's root, plus `update-manifest.json`.
Unpacking it into the setup folder of an earlier full setup (the folder with `TotK-Setup.exe`, `python/`, `llvm/` and
`bin/`) and starting `TotK-Setup.exe` updates the install without downloading the toolchain again. The manifest names
the pinned `python/`, `llvm/`, `runtime/deps/` and `bin/` files the update expects, with their size and SHA-256; the
check step hashes them and refuses the update, naming the files, when the folder holds another toolchain. A change to
the toolchain pins therefore needs the full download. The update keeps the earlier setup's execution profile
(`data/pgo-*.profdata`); a release that retrains it is best installed from the full download. Windows only.

**Newer release check:** when the window starts it asks GitHub's releases API once for the latest tag
(`installer/updatecheck.py`, `api.github.com/repos/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/releases/latest`, no
account and no player data) and, when the tag is newer than the release string in `VERSION`, shows a link under the
intro and on the finish screen that opens the release page. The request runs in the background with a four-second
timeout; offline, rate-limited or broken answers are ignored and the setup runs exactly as before. `--selftest` and the
tests do not ask.

**Updating from the game:** the settings menu's *System › General* page has an Updates group (`runtime/update.c`) that does the
quick update for the player, with the build kit as the earlier setup folder. The game runs
`installer/selfupdate.py` with the kit's Python (the one `build-cache/rebuild.txt` names) as a detached process and
reads what it writes to `build-cache/update/status.json`; it never waits for it.

- `check` asks the releases API as above and compares the tag with the kit's `VERSION`. When a newer release
  exists it also reads the release list (`releases?per_page=30`) and writes `build-cache/update/notes.txt`: the own
  section of every published release after the installed one up to the latest, newest first, as plain text
  (`updatecheck.release_changes` drops the shared feature list, the download advice and the `<details>` technical
  blocks). The Updates group's *What's new* row shows it in the description pane, and A opens the release page. The
  first start after an in-game update checks once more, *Automatic updates* or not: that check writes the installed
  release's notes when the kit that staged it wrote none, and a toast points to the row.
- `prepare` stages the newer release in `build-cache/update/setup`: the kit's files hard-linked (copied on a file
  system without hard links), with every file of the release that differs written over them. It reads the full
  download's directory and `release-files.json` with HTTP range requests (`selfupdate.RangeFile`), hashes the kit's
  files of the same size, and fetches only the members whose SHA-256 differs, a run of neighbouring members in one
  request; files the release no longer has leave the staged copy. Each member is checked against its CRC and its
  listed SHA-256. A server that answers a range request with the whole file gets the whole zip downloaded and checked
  against the SHA-256 GitHub lists for it first. A release with only the old `-update-windows.zip` is staged from that,
  checked the same way, and offered as a full download when the kit lacks a file its `update-manifest.json` expects.
  A member replaces its file by unlinking it first, so the kit's own copy is never written through the link, and a
  member name that would leave the folder fails the download.
  What an earlier update left in `setup` is deleted first, read-only files too. When Windows still refuses (a file in
  use, no permission), the release is staged in `setup-2` (up to `setup-9`) instead, `build-cache/update/stage.txt`
  names that folder for `apply` and the game, and the failure log gets Windows' reason and the file. Every later
  command tries to delete the leftovers again.
- `apply`, which "Install now" and the automatic update start from the staged setup itself, waits until the game's
  process has exited and starts the staged setup's window in its rebuild mode on the install folder
  (`installer/gui.py --rebuild DIR --self-update`). From there it is an ordinary update by a setup folder: the check
  step hashes the toolchain the manifest names, the kit step copies the staged setup into `build-kit/`, and the window
  starts the game again when the run succeeds. The kit cannot run the update itself, as the kit step replaces the
  folder its Python runs from.

**Why an update failed:** every failure is appended to `logs/update-fail.log` in the install folder, beside
`totk.log`, with the time, the step (check, download, staging, install), the installed and the latest release, the
reason and, for an exception, its traceback (`selfupdate.log_failure`, called from `Status.set` whenever a new error
is written; `main` turns an exception nothing expected into an error instead of dying without a word). The game adds
what only it sees (`runtime/update.c update_fail_log`): a command that did not start and why, a command that stopped
writing its status (killed, crashed), and an install that left the game on the old release, each logged once
(`build-cache/update/fail-logged`). The setup window adds the reason a self-update's install failed or was cancelled
and the path of its full install log (`installer/gui.py note_update_failure`). The Updates row's note names the file,
the file keeps its newest 256 KiB, and the problem report (Ctrl+F8) carries it as `update-fail.log`.

`auto_update = 1` (off by default) runs `prepare` in the background at every start that is not a scripted run, and
the start after a download installs it before the window opens, as the rebuild for mods does.
`build-cache/update/apply.skip` holds the version a start tried to install, so a failed or cancelled install is not
started again at every start; Install now tries again. The next check deletes a staged setup the install already
runs. A source build and the Linux AppImage have no build kit, and the rows say so.

Given an update file other than the recorded one (1.1.0, then 1.2.1, then 1.4.3), the installer extracts and builds again from it
and keeps `profile/`. Saves carry over both ways between 1.2.1 and 1.4.3: 1.4.3 converts a 1.2.1 save on load, and 1.2.1
loads the saves 1.4.3 wrote.

## Setup steps

1. **Check** before writing anything: an NSZ or XCZ input is unpacked first (below), the files open with the keys, the update is 1.1.0, 1.2.1 or 1.4.3 (by hash, as
   `tools/extract.py`), the keys are new enough for the update, enough space is free on the target disk (about 36 GiB at the peak of a
   first install, 20 GiB after it), the CPU is at least x86-64-v2 (SSE4.2; with AVX2/FMA the faster `v3` build is used,
   otherwise the `v2` one), a Vulkan 1.3 GPU exists. Each failure is one clear message.
2. **Kit** (Windows): copy the release folder without `TotK-Setup.exe` into `build-kit/` in the install folder
   (`installer/steps.py` `Kit`, `installer/layout.py` `KIT_ITEMS`); every step after it runs its tools from there, so
   the commands the build records (the compiler's path in the Ninja file) are the ones the game's rebuild runs later.
   A newer setup's kit reuses the files that did not change from the old kit, through `release-files.json` (every kit
   file's size and SHA-256), keeping their timestamps; only changed files are copied. Ninja compares timestamps, so a
   fresh copy of unchanged inputs would recompile every lifted chunk.
   A newer setup replaces the kit; the kit's own rebuild keeps it. The steps' keys fingerprint file contents, not
   paths (`runtime_key` leaves out the lines of `clang --version` that name its folder), so a rebuild from the kit
   or from a moved install folder keeps every step the setup recorded.
3. **Fonts** with Chinese, Korean or Traditional Chinese text and a firmware folder: extract the Switch system fonts
   from the firmware into `shared-fonts/` (MacNativeGames' `extract_shared_fonts.py`, which verifies every NCA layer
   and BFTTF header). Without a firmware folder the setup warns and goes on; the game then lacks those glyphs.
4. **Extract** ExeFS and RomFS into the install folder and verify the hashes. The mods in `mods\` are then merged
   (step `merge_mods`, [mods.md](mods.md)), and with ZGW among them the **recomp no-cel-shading changes for ZGW's
   Zelda** are made from the player's own ZGW files into `mod-patches/zgw-clean-skin` (step `zgw_skin`; the window's
   tick box under Options & details, on by default, or `--zgw-skin on|off`, kept in `totk.ini` as `zgw_clean_skin`;
   [mods.md](mods.md#recomp-no-cel-shading-changes-for-zgws-zelda)). A 4K texture pack's ground colours are corrected
   the same way (step `ground_bands`, [mods.md](mods.md#reddish-lines-on-the-ground)).
5. **Lift** the ExeFS to C (`recomp/gen.py`, `recomp/patches-v121.txt` or `patches-v143.txt`) into the temp folder,
   `build-cache/work` in the install folder (`.setup-temp` on Linux, `--temp DIR` elsewhere). The code cheats of the
   mods' cheat files and the mods' ExeFS patch files become patch sets first (`tools/cheats.py`,
   `tools/exefs_patches.py`, status in `build-cache/cheats.status` and `exefs.status`); a file the tools refuse costs
   those cheats or patches, not the install. The patch files' writes into main's data go to `build-cache/exefs.data`,
   which the game stores into main at start; after the lift they are checked against the bytes the lifted code read as
   constants (`<gen>/main/folded.txt`, its jump tables).
6. **Compile** the generated C, `modules.c`, `romfs.c`, `patches.c` and `ov_zstd.c` (they bake the per-install layout, RomFS
   hashes and the game version's patch page) and link
   them with the prebuilt runtime library for the host's level (`libtotkrt.a` or `libtotkrt-v2.a`) into `totk.exe`
   (`build_game.py --runtime-lib`; about 3 min on 24 cores).
7. **Write the game data patches** (step `romfs_patches`): `tools/make_romfs_patches.py` writes the 60 fps/RomFS
   patches into `romfs-patches`, and the same patches with the other prompts styles into `romfs-patches-xbox`,
   `romfs-patches-xbox-label`, `romfs-patches-playstation` and `romfs-patches-playstation-xbox` (`--prompts`: Xbox
   button prompts for `prompts = xbox`, the first for `pad_layout = nintendo`, the second for `xbox` and `auto`;
   PlayStation prompts likewise). All are written on every install, so the menu choices work without another run of
   the setup. The five runs go side by side (`steps.py` `run_tools_parallel`), and each compresses its files on up to
   four threads: about 22 s instead of 163 s on 1.2.1. The prompt folders are optional: when one cannot be made, the
   setup warns and finishes. The step is keyed by the extraction and the patch generator only, so a runtime change
   that does not touch the generator keeps the folders.
   **PC prompts** (step `pc_prompts`): `romfs-patches-pc`, the keyboard and mouse prompts for `prompts = pc`, drawn
   from the `bind_` lines of `totk.ini` (`--binds`). Its key holds those lines, so a setup run after a change of the
   bindings draws only these again. Optional like the Xbox prompts. All six 16:9 folders are always written, so a
   switch of the prompts style at 16:9 needs no setup run.
8. **Prepare the shaders** (step `prepare_shaders`, when the extraction, the translator, the shader list or the shader
   part of the runtime changed, not for a new lift): `tools/prepare_shaders.py` reads the shaders from the extracted
   RomFS/ExeFS and runs `totk.exe --prepare-shaders`, which translates each variant into the shader cache, writes
   `shader-prepared.bin` and builds its stage library once; then `tools/pack_shader_cache.py` folds the cache's loose
   files (four per shader, about 117,000) into `shader-cache/shader-cache.pack`. totk.exe reads the pack first and
   writes the translations it makes in play as loose files; running the tool again with the game closed folds those in.
   The step's runtime key is `tools/runtime_abi.py`'s shader digest of the shader and pipeline sources, not the whole
   runtime, so a menu, input or gameplay change keeps the prepared shaders; a release built before that digest existed
   falls back to the full runtime key.
   When the graphics driver crashes while building the shaders, `prepare_shaders.py` runs that part again without the
   variants it was building ([building.md](building.md), step 6), and the setup finishes with a warning that names how
   many were left out.
9. **Shapes**: the UI laid out for each screen shape this player needs, `romfs-patches-<w>x<h>`
   (`--aspect`), and with Xbox or PC prompts in `totk.ini` that layout with those prompts too,
   `romfs-patches-<style>-<w>x<h>` (`--prompts <style> --aspect --reuse romfs-patches-<style>`, which hard-links every
   file but the UI archive; for `pc` with the same `--binds` as the PC prompts step, whose key the step follows). The shapes are those of every connected display (Windows: `EnumDisplayDevices`; Linux:
   `xrandr`, else the DRM connectors), of the `output_res` the game defaults to on each, and of the `totk.ini`
   `output_res` (`installer/screens.py`). One folder per shape, named after the shape's size in `ASPECT_SIZES` (the
   closest within 1%; `5120x2160` uses `2560x1080`), or for an unlisted shape from 4:3 to 32:9 its own size (a
   `totk.ini` `output_res` of `2560x1200`, say; a display of an unlisted shape gets none, as the game keeps 1920x1080
   there); `runtime/rom_patches.c` `rom_patches_load` maps the game resolution the
   same way, and a folder of the exact size from an older setup still wins. A 16:9 player gets none. The step runs
   again when the displays, the prompts or the patches change. At a game resolution whose shape has no folder the
   game draws 16:9 with bars and starts the generator itself, in the background, for the next start: at start and
   when the settings menu changes the resolution, the HUD width, the prompts or the pad layout
   (`runtime/rom_folders.c`, `romfs_folders_prepare`, with the Python and tools that `build-cache/rebuild.txt` names; a
   missing 16:9 prompts folder too). Those runs use `--background`: below-normal priority, and a folder that has a
   manifest is never written into. Every `make_romfs_patches.py` run writes `<folder>.part-<pid>` and renames it into
   place when complete; the clean-up step removes the `.part` folders of stopped runs once they are an hour old.
10. **Colour looks**: the eight colour looks that come with the game (`tools/color_looks.py`), a 33³ LUT each in
   `color-luts/` and a preset that selects it in `color-presets/` (Hyrule Vivid, Cinematic, Golden Hour, Nordic Matte,
   Storybook, Bleach Bypass, Twilight, Noir), listed under F1 › Colour › User preset. The looks are OkLab math on
   display sRGB written in the tool, not game data. Each file starts with the tool's marker line, and the tool rewrites
   only files that carry it or are missing: a preset the player saved over (the menu writes no marker) is kept. The
   key is the tool's hash, so the step runs again only when the looks change; a failure is logged and retried on the
   next run.
11. **DLSS** (the window's tick box, on by default, or `--dlss`; Windows with an NVIDIA RTX GPU): download
   `nvngx_dlss.dll` from NVIDIA's own DLSS SDK repository (github.com/NVIDIA/DLSS, a pinned tag, NVIDIA RTX SDK
   license) into the install folder and check its size and SHA-256 (`steps.py`, `Dlss`). The release does not ship
   the library; NGX loads it from the folder of totk.exe for `dlaa` and the DLSS modes. A DLSS library already in the
   folder (a newer one the player put there) is kept. Without an RTX GPU the step only logs and does nothing; a failed
   download warns, the game runs without DLSS, and the next run of the setup tries again.
12. **FSR** (the window's tick box, on by default when Windows lists an AMD display adapter, `screens.py`
   `windows_adapter_names`; or `--fsr`; Windows): download
   `amd_fidelityfx_loader_vk.dll` and `amd_fidelityfx_upscaler_vk.dll` from AMD's FSR SDK repository
   (github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK, tag `v2.4.0`, `Kits/FidelityFX/signedbin/`, AMD FSR SDK
   license) into the install folder and check their sizes and SHA-256 (`steps.py`, `Fsr`). Both go in only when both
   downloaded and matched. `scene_upscaler = fsr4` loads them from the folder of totk.exe and runs FSR 4 where they
   offer it for the GPU. Libraries already in the folder are kept; a failed download warns, the game runs without FSR
   4, and the next run tries again.
13. **Clean up** the temp folder, except the generated C and the objects (about 1.3 GB), and write
   `build-cache/rebuild.txt` in the install folder.

A cancelled or failed setup resumes from the last finished step (`totk-install.json`).

## Rebuilding for the mods

The generated C and the objects stay in the temp folder, inside the install folder. The next lift lifts again only the
chunks whose inputs changed (the lift cache of `recomp/gen.py`: the patch sites inside a chunk, with their set indices)
and rewrites only those whose C changed, and Ninja recompiles only those. A new or edited code cheat costs a few seconds
of lift (discovery and a hash of the kept chunks; 7 s for one changed cheat word on 12 cores, against 102 s for the
whole lift) and the compile of the chunks that hold its sites, not a full compile, and the shaders stay prepared. A
cheat set added or removed before others in the patch file moves their set indices, so the chunks of their sites are
lifted too. A change to `recomp/*.py` lifts everything.

`build-cache/rebuild.txt` holds the command that opens the setup window in its rebuild mode on the install folder
(`installer/gui.py --rebuild <install folder>`, started through `python -c` so the release folder is on `sys.path`
whatever the working folder), one argument per line. On Windows it names the build kit relative to the install folder
(`build-kit\python\pythonw.exe`, `build-kit`, `--rebuild .`): `totk.exe` takes the program from its own folder and
starts the command there, so no path of the setup or of the install folder is stored. When an enabled mod has code
cheats or ExeFS patch files the build lacks, `totk.exe` runs it at start and exits (`runtime/mods_rebuild.c`
`mods_rebuild_start`); the window runs the setup on the folder at once and starts the game again when it succeeds. A
failed or cancelled rebuild offers to start the game with the code it has; `build-cache/rebuild.skip` then keeps the
same files from starting it again, until "Rebuild the game now" on the Cheats page or the Mods tab. A command that does not start
at all leaves no `rebuild.skip`, so the next start tries it again. `[mods] mods_rebuild = off` turns it off. A moved
install folder keeps its incremental rebuild: the kit's builds run `tools/build_game.py --portable`, whose Ninja file
and deps log name every path relative to the kit (3.5 s to rebuild after a move instead of a full compile). A build with
a mod plugin names the plugin's file by its absolute path (`recomp/layout.py`), so after a move the game finds it gone
and runs the rebuild once. On Linux the command starts the AppImage file itself (`$APPIMAGE --rebuild <install
folder>`), because the AppImage's mounted folder is gone once the setup exits; a moved or deleted AppImage means running
a setup again. Installs set up by an AppImage before this change hold a command into that mount: running the new setup
once on the install folder writes the new one.

## Command line

`installer/` (stdlib only; `installer/layout.py` maps the release folder and, in a repository, the dev toolchain):

```
python -m installer --base FILE --update FILE --keys FILE --lang CODE --dest DIR [--firmware DIR] [--root DIR] [--temp DIR] [--verify]
```

- On a folder with `totk-install.json` only `--dest` is needed; the game files only when the extraction must run again.
- `--firmware DIR` is the folder holding the firmware NCAs: an unpacked firmware, or the emulators' installed
  `Contents/registered` (the parent `Contents` folder works too). It is read only with Chinese, Korean or Traditional
  Chinese text, and only when `shared-fonts/` is not already in the install folder.
- stdout: one JSON event per line, types `start`, `plan`, `step` (started, done, skipped), `progress` (step, phase,
  done/total/unit), `space` (bytes needed and free on the install disk and the temp disk), `warning`, `error`, `end` (`installer/events.py`). Messages are ids with parameters;
  `installer/text/en.json` holds their English text. The human-readable log goes to `<temp>/logs/`, beside a log per tool
  run: `lift-gen.log`, then `lift-gen-2.log` and so on when the same Setup run runs the tool again. Those of the run
  before are in `logs/previous/`.
- Random failures (an unstable processor or memory): `steps.py` `run_steady` runs a failed lift tool once more, and
  `run_build` a crashed compiler once more with half the jobs; `recomp/gen.py` `emit_chunks` replaces a dead worker. When
  the second try works, `warn.unsteady_build` tells the player. Mod code left out after all is recorded in
  `build-cache/lift-skipped.json`, and the next Setup run tries again until two runs in a row fail for the same reason
  without a crash (`note_skipped`).
- Exit codes: 0 done, 1 failed, 2 bad command line, 3 cancelled. The window cancels with Ctrl+Break to the
  installer's process group.
- Each step records a key over its inputs (runner.py). A step with the recorded key and intact output is skipped, so
  resume and update are one rule; output kept from another release is re-hashed first, except the extraction: its cheap
  check (the ExeFS and index hashes and the image's size) is already the full check, and the 17 GB image is hashed only
  when its timestamp changed or `--verify` is given.
- Peak space on the install disk is about 36 GiB, not 22: the extraction copies both Program NCAs (16.3 GiB) next to
  the merged RomFS (15.9 GiB) before it deletes them. The check computes the exact figure.
- Window (`python -m installer.gui`, `installer/gui.py` draws, `installer/guilogic.py` decides): form (game files and
  install sections, the explanations under More details, the share notice next to Start) in the Sun Valley ttk theme
  (`installer/vendor/sv_ttk/`, the platform theme when it does not load), step list with progress, space line,
  collapsible log, Cancel (Ctrl+Break to the CLI's process group, then it waits for the exit), finish screen with Open
  folder. English, Russian, Brazilian Portuguese, Simplified Chinese, German, French, Spanish, Italian, Dutch, Japanese,
  Korean or Vietnamese (`guilogic.UI_LANGUAGES`), chosen from the Windows display language (every Chinese, zh-TW and zh-HK
  included, gives Simplified Chinese; pt-PT and languages without a catalog give English), switchable in the window;
  every sentence is an id in `installer/text/<lang>.json`. The game language starts as the window's when the game has
  it; a Chinese or Korean window still starts with English, because that game text needs the Switch shared fonts,
  which the setup extracts only from a firmware folder. A folder with
  `totk-install.json` needs only the folder. `--selftest [--shots DIR]` builds every screen in every language and
  closes itself. The window is not stretched on a display whose scale is the system DPI: `installer/dpi.py` makes the
  process system DPI aware before Tk starts, Tk then draws the fonts at the display's scale and `dpi.px` sizes the
  paddings and wrap widths with it; the launcher does the same for its error box.
- `tests/installer_gui_test.py`: event model, form, catalogs, cancel, the display scale, the self-closing window and
  one end-to-end run of the CLI in `--verify` mode (needs `build/install-test` and `build/extracted/v121`; see its
  docstring).
- `tests/installer_test.py`: bookkeeping with fake steps. `tests/installer_e2e.py`: a dev-mode run with the files of
  `config.local.toml`.

## Release layout

The unpacked release; `tools/make_release.py` assembles it and `--zip` packs it:

```
TotK-Setup.exe        starts python/pythonw.exe -m installer.gui (installer/launcher/launcher.c, no console); the
                      rest is what the Kit step copies into the install folder's build-kit/
installer/            the installer: steps, CLI, window, text catalogs (text/<lang>.json), Sun Valley theme (vendor/)
python/               Python 3.14.9 embeddable + numpy, lz4, cryptography, cffi, pycparser (+ tkinter for the window)
recomp/, tools/       the lifter and the build, extraction and shader scripts the steps run (copied from the repo)
llvm/                 llvm-mingw, x86_64-only subset (Apache-2.0 with LLVM exception; mingw-w64 parts permissive)
runtime/              libtotkrt.a, libtotkrt-v2.a and the headers the generated code and modules.c/romfs.c/patches.c
                      include
bin/                  totk_xlate.exe, hactool.exe, SDL3.dll, libopus-0.dll, totk_ninja.exe
data/                 shader_list.tsv (MacNativeGames, MIT); pgo-<ver>.profdata + .json, the execution profile an
                      update's code and the runtime libraries compile with (pgo.md)
THIRD_PARTY_NOTICES.md
totk.ini.example, VERSION  the default ini; the release string (the repository's VERSION plus the commit)
release-files.json  every kit file's size and SHA-256 (tools/release_manifest.py): the kit step reuses unchanged
                    files with their timestamps across updates
```

- SDL3 comes from the upstream release, not MSYS2: MSYS2's DLL imports the LGPL libiconv.
- Every bundled third-party piece gets a row in `THIRD_PARTY_NOTICES.md`.
- The release contains no code, data, text or assets of the game; `make_release.py` runs `tools/check_content.py` over
  the folder before it finishes. The execution profiles name lifted functions by address (`f_<address>`) and hold
  branch counts and control-flow hashes of the generated C.

## Switch system fonts

Simplified Chinese, Traditional Chinese and Korean text needs the Switch system fonts (`0-standard.bfttf` and the other
nn::pl shared fonts). The game does not ship them. Without them it exits before its first frame in those languages
(`rt_fatal` in `runtime/ov_system.c`). Supply them from your own console, in either way:

- Give the setup the firmware folder (`--firmware DIR`, or the window's firmware field); the Fonts step extracts them to
  `shared-fonts/` in the install folder.
- Run `python tools/extract_fonts.py --firmware <dir>` with `.venv-py314` and the keys from `config.local.toml`, or
  point `TOTK_SHARED_FONTS` at a folder that holds the extracted fonts.

## Linux release

`tools/make_release_linux.py` builds the same setup for Linux and packs it as `TotK-Setup-x86_64.AppImage` (the static
type-2 runtime: no libfuse2 needed on the host). The player makes it executable and starts it; on a Steam Deck, from
Desktop Mode. The command-line setup needs the desktop session's display (`DISPLAY` or `WAYLAND_DISPLAY`) because preparing the
shaders opens a window; the check step fails at once without it. Building the release also needs `make` and `pkg-config`. The bundled Tcl/Tk 9.0.4 is rebuilt with
Xft against the sniper sysroot so Russian text uses system TrueType fonts. The setup builds the game into the folder they pick, as on Windows, and the game is `totk` there with
`libSDL3.so.0` beside it. The folder inside the AppImage:

```
AppRun                starts python/bin/python3 -m installer.gui (no bytecode written into the read-only mount)
totk-setup.desktop, totk-setup.png
installer/, recomp/, tools/, data/, licenses/, THIRD_PARTY_NOTICES.md, totk.ini.example, VERSION   as on Windows,
                      the execution profiles in data/ included (make_release_linux.py --no-pgo leaves them out)
python/               python-build-standalone 3.14 (with tkinter) + the installer's packages; a .pth puts the folder,
                      tools/ and recomp/ on sys.path
llvm/                 LLVM 23 (clang, lld, llvm-ar) and llvm/sysroot: the files of the Steam Runtime 3 "sniper" SDK the
                      game's compile and link read (about 130 files)
runtime/              libtotkrt.a, libtotkrt-v2.a, headers, the install-side sources, totk.png; deps/ with the Vulkan
                      headers, VMA and a static zstd
bin/                  totk_xlate, hactool, ninja, libSDL3.so.0
tools/astcenc/        astcenc-avx2 and astcenc-sse2, which write the textures of the ZGW skin step
```

- What we compile is built against the sniper sysroot (glibc 2.31): the game, hostcheck, hactool, astcenc and the
  translator need no newer glibc. (ARM's own Linux astcenc needs 2.38, so the release compiles it.) The game links
  Opus, libvpx, zstd and libstdc++ statically and needs only glibc, the system's Vulkan loader and the SDL3 beside it. The setup itself needs glibc 2.34 (Ubuntu 22.04, Debian 12, Fedora 35,
  SteamOS 3): the official LLVM binaries and the `cryptography` wheel are built against it. `make_release_linux.py`
  checks every ELF file in the folder against that floor (`check_glibc`), stops when a Windows program is in the folder
  or astcenc cannot code a texture (`check_programs`), and the setup's check step stops with one
  message on an older system.
- The setup's temp folder is `.setup-temp` inside the install folder (`--temp` changes it): the AppImage is mounted
  read-only, and a Steam Deck's `/home` is often too full for the generated C while the game goes to the SD card.
- The game keeps Mesa's shader cache in `mesa-cache` beside `totk` unless `MESA_SHADER_CACHE_DIR` is set, for the
  same reason: RADV fills its default folder in `~/.cache` up to 1 GB.
- The window follows `LANG` for English or Russian, cancels through SIGTERM to the CLI's process group (the CLI handles
  it as Ctrl+Break on Windows) and opens the finished folder with `xdg-open`.
- After a successful graphical install, the setup writes `totk.desktop` to the user's XDG applications directory
  and, if selected, to the desktop reported by `xdg-user-dir DESKTOP`. Some desktops require the user to allow
  launching the desktop file. Rebuilding for mods leaves both entries alone.
- Requirements beyond Windows': Linux 6.7 or later (the write watch, `docs/building.md`) and glibc 2.34.
- Building the release needs one game version extracted and lifted (`tools/extract.py`, `recomp/gen.py`, either
  version): the runtime library includes the generated `layout.h`, whose shared part (`MOD_COUNT`, `MOD_MAIN_BASE`)
  is the same for both. `tools/make_release.py` takes `generated/v121`, else `generated/v143`.

## RecompLauncher

[RecompLauncher](https://recomplauncher.com) installs the release for the player: it downloads the Windows zip or the
AppImage, unpacks it into its game folder (the AppImage too: it starts AppRun from the unpacked folder) and reads
`recomplauncher.json` at its top. `tools/make_release.py` and `tools/make_release_linux.py` copy that file from the
repository's root; the copy in the repository alone does nothing.

- **Setup**: the launcher asks for the base game, the update, `prod.keys` and, optionally, the firmware folder, then runs
  `recomplauncher.cmd` (Windows) or AppRun `--launcher-prepare` (Linux) with no window. The launcher runs the first
  name in `prepare.program` that its folder holds, so only the Windows zip ships `recomplauncher.cmd`: in the unpacked
  AppImage it would win over AppRun and run under Proton. Both run
  `installer/recomplauncher.py`, which runs the command-line setup on `game/` inside the release folder and prints
  `progress <share> <text>` lines, the warnings and the error, and `wrong-input <input> <reason>` for a file the check
  refuses. The ticked options add `--dlss` and `--fsr` (NVIDIA or AMD GPUs on Windows, with their licenses shown);
  the ZGW changes follow `totk.ini` there (on unless `zgw_clean_skin = 0`).
  `prod.keys` is a key input of this game that the game and update formats name in `requires` (the launcher's
  SETUP-INPUTS.md, "Keys, only for XCI/NSP"), not the older shared `switch.prod-keys`; the base game and the update
  are checked by their title IDs (`check.ids`), which the launcher reads from an NSP's ticket or an XCI's file name.
- **Updates**: a new release unpacks over the folder and runs the setup again. `game/` is not a release file, so it
  stays; the setup's keys skip what is current, as an update from the window does. Without the game files picked again
  it works unless the new release has to extract again. A run whose plan holds only the check and the clean-up prints
  `progress 1 Already built` last, the launcher's sign that nothing had to be built.
- **No self-update**: the launcher sets `RECOMPLAUNCHER=1` for the game and its setup step and installs every release
  itself, so the fork's own updates stay off under it: `installer/updatecheck.py` `launcher_managed` keeps the setup
  window from asking GitHub and makes `installer/selfupdate.py` refuse every command, and `runtime/update.c`
  `update_supported` answers 0, so `auto_update` does nothing and the menu's Updates rows say the launcher keeps the
  game current.
- **Language**: the launcher's Language setting writes `lang` into `game/totk.ini`; each setup run passes that language
  on, so the setup keeps it. Before the first install the system's language is used, as in the window. A first install
  accepts a `game/` that holds only `totk.ini` (the check's empty-folder rule).
- **Play**: the launcher starts the program the release ships, as its guide asks: `TotK-Setup.exe --play`
  (`installer/launcher/launcher.c`) or AppRun `--play`, which start `game/totk.exe` (`game/totk`) in its folder with
  the rest of the command line and exit with its exit code (2 when the game is not built). Its settings edit
  `game/totk.ini`; it backs up `game/profile/` and opens `game/logs/` and `game/mods/`. `folders.game` names `game/`,
  so with `keeps_copy` an update rebuilds from what the setup kept there without asking for the game files again.
- `tests/recomplauncher_test.py` checks the file against the setup (paths, input ids, arguments, ini keys, languages)
  and the event translation. The launcher's schema is at https://recomplauncher.com/schema/recomplauncher.json.

## Constraints

- The installer steps contain no Win32 calls; only the window's DPI awareness (`installer/dpi.py`) is Windows-only, and
  it does nothing elsewhere. Linux runs the same steps with its own compiler ("Linux release").
- The keys file path is passed to the tools; key values never appear in the UI, logs or files.
- The window is a front end over the CLI (`python -m installer --base ... --update ... --keys ... --lang ... --dest
  ...`), which prints one JSON progress event per line. Tests and CI use the CLI.
- Paths may hold any Unicode characters (a Cyrillic user name puts the temp and install folders under it). Every exe
  the setup runs or builds reads its arguments and paths as UTF-8 through an `activeCodePage` manifest: hactool
  (our patch, [building.md](building.md)), totk.exe (`runtime/totk.rc`), ninja (upstream). The Python steps write
  their files and logs as UTF-8, and `build_game.py` quotes paths with spaces on its Ninja command lines.
- A game file whose data fails its hash checks or ends early stops the setup with `check.input_damaged`, which names
  the file and asks to copy it again (`extract.DamagedFile`). A failed merge checks the base Program NCA alone to tell
  which file is damaged.
- Unsigned exe: SmartScreen warns on first start, and antivirus heuristics may flag the `totk.exe` the setup builds
  (README, "Antivirus warnings"). Both exes carry version information (`runtime/versioninfo.inc`, version from
  `tools/build_game.py` `version_header`), since an exe without it scores as more suspicious.
- NSZ and XCZ input (game files compressed by the nsz tool: NCAs stored as NCZ, their sections decrypted and
  compressed with zstd): the check step tells them by their content, not their name (an NSP or XCI holding NCZ files),
  so the file dialog has one filter for all four. It unpacks each into `<temp>/unpacked/<base|update>.nsp`
  (`tools/ncz.py`), an NSP of the NSZ's files or of the XCZ's secure partition, and the extraction reads that.
  Unpacking encrypts the sections again, so every NCA comes back byte for byte, and checks each against the hash its
  name carries; a mismatch is `check.input_damaged`. It needs the unpacked size free in the temp folder (checked
  first), runs at about 500 MB/s, and an interrupted setup reuses a finished NSP of the same file. The extract step
  deletes the folder when it is done. An XCZ update is refused like an XCI one.

## Later

- Re-warm the driver cache on start after a move, GPU or driver change.
- Per-monitor DPI in the setup window: Tk 9 has none, so a display whose scale differs from the primary one still gets
  the window stretched.
