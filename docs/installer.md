# Setup

A public release that turns the player's own game files into a playable TotK folder. The release carries no game
data and no code made from the game: Setup builds the game on the player's machine. On Windows the game folder also
holds the build kit, the tools the game rebuilds itself with for code mods, so the unpacked release can be deleted after
the install and the game folder moved.

## What the player does

Download the setup for your platform from the [latest release](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/releases/latest).
For [experimental Linux](../README.md#linux-experimental), make the `-linux-x86_64.AppImage` executable and run it
from the desktop. To update, run the new AppImage on the same game folder.

### Windows setup

1. Unpack `SLOPPY-ADDITIONS-<version>-windows.zip` and start `TotK-Setup.exe`.
2. Choose the folder with your game files, or the files: the base game (XCI or NSP), the update (NSP) and `prod.keys`.
   Compressed files (NSZ, XCZ) work as they are. Setup tells the files apart by what is in them, not by their names.
   Game updates **1.2.1** and **1.4.3** are recommended. **1.1.0** is accepted and untested on this fork.
3. Choose the game language and the game folder. Chinese and Korean text needs the console's fonts from a firmware
   folder; Setup looks for one beside the game files and asks for it otherwise ([fonts](#switch-system-fonts)).
4. Wait for it to finish, then start the game from the Start menu, the desktop or `totk.exe` in the game folder. Keep
   your original game files outside the setup and game folders.

Closing the window does not stop the work: starting Setup again shows it. A stopped or failed Setup goes on with the
first part that is not finished.

### Shortcuts

After an install or update from the window, Setup makes Start menu entries for the game
(**TotK Recomp SLOPPY ADDITIONS**) and for the [companion](companion.md) (**TotK Companion**), and with **Desktop
shortcut** ticked one for the game on the desktop (`installer/core/finishparts.py`, `shortcuts`). On Linux these are
`totk-sloppy-additions.desktop` and `totk-companion.desktop` in `~/.local/share/applications` and the desktop folder.
The name differs from the original TotK Recomp's, so its install on the same PC keeps its own.

- Rebuilds for mods and updates from the game leave shortcuts alone: one the player deleted stays away.
- A folder that refuses a shortcut gives a warning; the game is installed all the same.
- RecompLauncher and the command line make none.
- They break when the game folder moves; Setup on the new folder makes new ones.

## The game folder

`runtime/cmdline.c` `cmdline_folders()` reads this layout; it stays portable:

```
<game folder>/
  totk.exe, SDL3.dll, libopus-0.dll, totk_xlate.exe, totk.sym
  nvngx_dlss.dll                 NVIDIA DLSS, when ticked: downloaded from NVIDIA
  amd_fidelityfx_*_vk.dll        AMD FSR 4 (loader and upscaler), when ticked: downloaded from AMD
  totk.ini                       language; the other keys as commented defaults (totk.ini.example)
  exefs/, romfs/                 from the player's files
  romfs-patches*/, mod-patches/  changes to the game data that Setup makes
  shared-fonts/                  the console's fonts, with Chinese or Korean text
  profile/                       saves
  mods/                          the player's mods, one folder or archive per mod
  logs/                          totk.log of the last run, totk.1.log to totk.4.log of the runs before; setup.log
  shader-cache/, shader-prepared.bin   made by Setup; shader-cache.pack holds the translations
  totk-install.json              what built this folder: release, game version, language, the game files' names and sizes
  build-kit/                     Windows: the release without TotK-Setup.exe
  build-cache/                   parts.json (the finished parts), what the mods' code did (cheats.status, exefs.status,
                                 plugins.status), rebuild.txt, the merged mods, and work/: the generated C and objects
```

## How it works

`installer/core/` is Python with nothing but its standard library. `installer/layout.py`, `merge.py`, `romfslite.py`,
`presets.py`, `selfupdate.py` and `updatecheck.py` are shared with the companion.

| File | What it does |
|---|---|
| `engine.py` | makes a folder out of parts |
| `gamefiles.py`, `packed.py`, `aes.py` | read the player's game files, compressed ones too |
| `find.py`, `checks.py` | say what the chosen files are, and what is wrong with the PC |
| `gameparts.py`, `buildparts.py`, `shapes.py`, `modparts.py`, `fontparts.py`, `finishparts.py` | the parts |
| `window.py`, `../companion/web/setup.*` | the window: a page in an app window of the PC's browser, on the companion's local server |
| `command.py` | the same without a window; RecompLauncher uses it |
| `pickers.py` | the system's own file and folder dialogs (Linux: zenity, kdialog or yad) |
| `text/<lang>.json` | every sentence, in twelve languages |
| `start.c`, `AppRun` | what the player starts on Windows and Linux |

**Parts.** A game folder is made of parts, and each names the parts it needs. A part is made when its key, what it is made
from, differs from the one in `build-cache/parts.json`, or when an output is gone. Installing, going on after a stop,
updating and rebuilding for mods are therefore the same call. The record is written after every part. Parts that do not
need each other run side by side, those that use the whole PC one at a time. An optional part that fails is a warning and
is tried again by the next run.

| Part | Makes | From |
|---|---|---|
| `kit` (Windows) | `build-kit/`; files that did not change keep their time, since Ninja compiles by time | the release |
| `code-files`, `data` | `exefs/`, `romfs/` with every checksum tested | base game, update, keys |
| `settings` | `totk.ini`; one that is there keeps everything but the language | `totk.ini.example` |
| `translate` | the game's code as C (`recomp/gen.py`), with the code of the mods | `exefs/`, mods |
| `compile` | `totk.exe` (`tools/build_game.py`), linked with the release's runtime library for the PC's level: x86-64-v3 with AVX2, else v2 | the C, `runtime/` |
| `patches`, `prompts` | `romfs-patches`, and the same with other button pictures (`tools/make_romfs_patches.py`) | `romfs/`, the key bindings of `totk.ini` |
| `shapes` (optional) | menus for screens that are not 16:9: one folder for each shape of the connected screens and of `output_res` | the same, the screens |
| `mods` (optional) | one result from mods that change the same files ([mods.md](mods.md)) | `mods/` |
| `zgw`, `ground` (optional) | [ZGW's Zelda without cel shading](mods.md#recomp-no-cel-shading-changes-for-zgws-zelda), [ground colours of a 4K pack](mods.md#reddish-lines-on-the-ground) | the player's own mod files |
| `coop` (optional) | the mod `CoopPeer` with the other players, and the server program; only in a Setup made with `make_custom_setup.py --online`, for 1.4.3 | the data, the enabled ZGW, `tools/coop` |
| `looks` (optional) | the colour looks of the F1 menu (`tools/color_looks.py`); one the player saved over stays | the release |
| `shaders` (optional) | `shader-cache/`, `shader-prepared.bin` (`tools/prepare_shaders.py`) | the game, the translator, the shader sources of the runtime (`tools/runtime_abi.py`): not the whole program, so a code mod keeps them |
| `fonts` (optional) | `shared-fonts/` | the firmware |
| `dlss`, `fsr` (optional) | the libraries of NVIDIA and AMD from their own GitHub pages, checked against a fixed size and SHA-256; a copy that is there stays | download |
| `verify` | reads the game data once more from the disk | `romfs/` |
| `finish` | `totk-install.json`, `build-cache/rebuild.txt` | everything |

**Before anything is written** Setup checks the processor (SSE4.2), a graphics card with Vulkan 1.3, the folder and the
free space: 36 GiB for a first install, 6 GiB with the game data in place. Every reason has one clear message, `bad_*` in
the text files.

**Mods with code.** All cheats, patches and plugins are built in, on or off, so the switch in the game needs no build. When
the game cannot be translated or compiled with them, Setup builds it without, warns, and tries them again next time.

## Rebuilding for the mods

`build-cache/rebuild.txt` holds the command that opens the window in its rebuild mode, `installer.core.window --rebuild
<game folder>`, one argument a line. On Windows its paths are relative to the game folder, so the folder can move; on
Linux it starts the AppImage file, and a moved or deleted AppImage means running Setup once more. When an enabled mod has
code or files that the build lacks, `totk.exe` starts it and ends (`runtime/mods_rebuild.c`, `mods_rebuild_start`). The window
waits for the game to end, builds, starts the game and closes itself. After a failure it offers to play as it was;
`build-cache/rebuild.skip` then keeps the same files from starting it again until **Rebuild the game now** on the Cheats
page or the Mods tab. `[mods] mods_rebuild = off` turns it off.

Only the C that a mod's change reaches is translated and compiled again. A mod plugin is named by its full path in the
build (`recomp/layout.py`), so after a move the game rebuilds once.

## Updating the port

The player runs a newer Setup on the same folder. The game data, saves, mods and `totk.ini` stay, and only the parts the
release changed are made again. Folders made by the earlier Setup (releases up to 1.9.1) are taken over: their game data is kept after its
checksums are read once. Another game update of the player's (1.2.1, then 1.4.3) builds the game again from it and
keeps `profile/`. Saves carry over both ways between 1.2.1 and 1.4.3.

The window remembers the last folder and the places of the game files (paths only) in
`%LOCALAPPDATA%\TotK Recomp\setup-window\` (`$XDG_STATE_HOME/totk-recomp/setup-window/` on Linux).

**One download:** a release ships one Windows zip, the whole setup folder under one top folder, with
`release-files.json` (`tools/release_manifest.py`) naming every build kit file's size and SHA-256. It installs, and it
updates an install picked in its window. The in-game update fetches only the parts of it that differ (below).

**Update download (releases up to 1.3.7; later releases do not attach it):** RecompLauncher picks a release's download by
the words in its file name, and with this zip beside the full one it installed the update download (1.3.7.1), so a
release carries the full zip alone. The zip carries no `recomplauncher.json` or `recomplauncher.cmd`, and the
`recomplauncher.cmd` of a full release stops with exit code 4 and names the full download when `python\` is missing.
`--update-zip` of both release scripts still writes it, a small zip: the files that change between releases (`runtime/` without `deps/`, the installer,
`recomp/`, `tools/`, the translator, the shader list and the launcher) at the zip's root, plus `update-manifest.json`.
Unpacking it into the setup folder of an earlier full setup (the folder with `TotK-Setup.exe`, `python/`, `llvm/` and
`bin/`) and starting `TotK-Setup.exe` updates the install without downloading the toolchain again. The manifest names
the pinned `python/`, `llvm/`, `runtime/deps/` and `bin/` files the update expects, with their size and SHA-256; a change
to the toolchain pins needs the full download. The update keeps the earlier setup's execution profile
(`data/pgo-*.profdata`); a release that retrains it is best installed from the full download. Windows only.

**Updating from the game:** the settings menu's *System › General* page has an Updates group (`runtime/update.c`) that does the
quick update for the player, with the build kit as the earlier setup folder. The game runs
`installer/selfupdate.py` with the kit's Python (the one `build-cache/rebuild.txt` names) as a detached process and
reads what it writes to `build-cache/update/status.json`; it never waits for it.

- `check` asks GitHub's releases API for the latest tag (`installer/updatecheck.py`, no account and no player data)
  and compares the tag with the kit's `VERSION`. When a newer release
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
  (`installer.core.window --rebuild DIR --self-update`; `installer/gui.py` passes the older releases' call on to it). From
  there it is an ordinary update: the `kit` part copies the staged setup into `build-kit/`, and the window starts the game
  again when all went well. The kit cannot run the update itself, as that part replaces the folder its Python runs from.

**Why an update failed:** every failure is appended to `logs/update-fail.log` in the install folder, beside
`totk.log`, with the time, the step (check, download, staging, install), the installed and the latest release, the
reason and, for an exception, its traceback (`selfupdate.log_failure`, called from `Status.set` whenever a new error
is written; `main` turns an exception nothing expected into an error instead of dying without a word). The game adds
what only it sees (`runtime/update.c update_fail_log`): a command that did not start and why, a command that stopped
writing its status (killed, crashed), and an install that left the game on the old release, each logged once
(`build-cache/update/fail-logged`). The setup window adds the reason a self-update's install failed or was cancelled
and the path of its full install log (`installer/core/window.py`, `Rebuild.ended`). The Updates row's note names the file,
the file keeps its newest 256 KiB, and the problem report (Ctrl+F8) carries it as `update-fail.log`.

`auto_update = 1` (off by default) runs `prepare` in the background at every start that is not a scripted run, and
the start after a download installs it before the window opens, as the rebuild for mods does.
`build-cache/update/apply.skip` holds the version a start tried to install, so a failed or cancelled install is not
started again at every start; Install now tries again. The next check deletes a staged setup the install already
runs. A source build and the Linux AppImage have no build kit, and the rows say so.

## Without the window

```
python -m installer.core.command --dest FOLDER [--base FILE --update FILE --keys FILE] [--firmware FOLDER] [--lang CODE] [--dlss] [--fsr]
```

A first install needs the three game files; a folder with a game in it is brought to this release without them. The lines
on the output are the ones RecompLauncher reads, described at the top of `installer/core/command.py`. The exit code is 0
when the game is there, 1 when something went wrong, 2 for a wrong command line and 3 after a stop. The full log of either
way is `logs/setup.log` in the game folder.

From a checkout, `python -m installer.core.window --new --state <folder>` opens the window, and `--selftest` checks every
language and the local server without one.

## Release layout

`tools/make_release.py` puts the unpacked release together, `tools/make_custom_setup.py` from the pieces of an earlier
one, and `--zip` packs it:

```
TotK-Setup.exe        starts python/pythonw.exe -m installer.core.window (installer/core/start.c)
recomplauncher.cmd, recomplauncher.json   for RecompLauncher
installer/, recomp/, tools/   Setup and the companion, the translator, the tools the parts run
python/               Python 3.14 embeddable and the packages of tools/requirements-installer.txt
llvm/                 llvm-mingw, the x86_64 part
runtime/              libtotkrt.a, libtotkrt-v2.a and the headers and sources the generated code is built with
bin/                  totk_xlate.exe, totk_tkmerge.exe, SDL3.dll, libopus-0.dll, totk_ninja.exe
data/                 shader_list.tsv; pgo-<ver>.profdata and .json, the execution profile (pgo.md)
licenses/, LICENSE, THIRD_PARTY_NOTICES.md
totk.ini.example, VERSION   the default settings; the release (the repository's VERSION and the commit)
release-files.json    every file's size and SHA-256 (tools/release_manifest.py)
```

- SDL3 is the one of its own project, not MSYS2's, which needs the LGPL libiconv.
- Every bundled third-party piece has a row in `THIRD_PARTY_NOTICES.md`. Setup itself is our own code and brings no
  packages, fonts or pictures of others.
- The release holds no code, data, text or pictures of the game; `tools/check_content.py` runs over the folder before it is
  done. The execution profiles name translated functions by address (`f_<address>`) and hold branch counts.

## Switch system fonts

Simplified Chinese, Traditional Chinese and Korean text needs the console's fonts (`0-standard.bfttf` and the other
nn::pl shared fonts), which are not in the game. Without them the game stops before its first frame in those languages
(`rt_fatal` in `runtime/sys_text.c`). They come from your own console's firmware, in either way:

- Give Setup the firmware folder, an unpacked firmware or an emulator's `Contents/registered`: the `fonts` part writes them
  to `shared-fonts/` in the game folder.
- Run `python tools/extract_fonts.py --firmware <dir>` with `.venv-py314` and the keys from `config.local.toml`, or
  point `TOTK_SHARED_FONTS` at a folder that holds the extracted fonts.

## Linux release

`tools/make_release_linux.py` builds the same Setup for Linux and packs it as an AppImage (the static type-2 runtime: no
libfuse2 needed). The player makes it executable and starts it; on a Steam Deck, from Desktop Mode. Without a window it
still needs the desktop's display (`DISPLAY` or `WAYLAND_DISPLAY`), because preparing the shaders opens one. The game is
`totk` in the chosen folder with `libSDL3.so.0` beside it. Inside the AppImage:

```
AppRun                installer/core/AppRun: Setup's window, or with an argument the companion, the build for
                      RecompLauncher, the game, or the layout tool the game itself starts
totk-setup.desktop, totk-setup.png
installer/, recomp/, tools/, data/, licenses/, THIRD_PARTY_NOTICES.md, totk.ini.example, VERSION   as on Windows
python/               python-build-standalone 3.14 without Tcl/Tk; a .pth puts the folder, tools/ and recomp/ on sys.path
llvm/                 LLVM 23 (clang, lld, llvm-ar) and llvm/sysroot: the files of the Steam Runtime 3 "sniper" SDK the
                      game's compile and link read
runtime/              libtotkrt.a, libtotkrt-v2.a, headers, sources, totk.png; deps/ with the Vulkan headers, VMA and zstd
bin/                  totk_xlate, totk_tkmerge, ninja, libSDL3.so.0
tools/astcenc/        astcenc-avx2 and astcenc-sse2, which write the textures of the ZGW skin
```

- What we compile is built against the sniper sysroot (glibc 2.31). The game links Opus, libvpx, zstd and libstdc++
  statically and needs only glibc, the system's Vulkan loader and the SDL3 beside it. Setup itself needs glibc 2.34
  (Ubuntu 22.04, Debian 12, Fedora 35, SteamOS 3), for the official LLVM. `make_release_linux.py` checks every program
  against that (`check_glibc`) and stops when a Windows program is among them (`check_programs`).
- The generated C and the objects go into the game folder, since the AppImage is read-only and a Steam Deck's `/home` is
  often too full for them.
- The game keeps Mesa's shader cache in `mesa-cache` beside `totk` unless `MESA_SHADER_CACHE_DIR` is set, for the same
  reason: RADV fills its default folder in `~/.cache` up to 1 GB.
- Requirements beyond Windows': Linux 6.7 or later (the write watch, [building.md](building.md)) and glibc 2.34.
- Some desktops ask the player to allow a desktop file before it starts anything.
- The build does not link a game, so a release is only proven by a full install from it.

## RecompLauncher

[RecompLauncher](https://recomplauncher.com) installs the release for the player: it downloads the Windows zip or the
AppImage, unpacks it into its game folder (the AppImage too: it starts AppRun from the unpacked folder) and reads
`recomplauncher.json` at its top. `tools/make_release.py` and `tools/make_release_linux.py` copy that file from the
repository's root; the copy in the repository alone does nothing.

- **Setup**: the launcher asks for the base game, the update, `prod.keys` and, optionally, the firmware folder, then runs
  `recomplauncher.cmd` (Windows) or AppRun `--launcher-prepare` (Linux) with no window. The launcher runs the first
  name in `prepare.program` that its folder holds, so only the Windows zip ships `recomplauncher.cmd`: in the unpacked
  AppImage it would win over AppRun and run under Proton. Both run
  `installer/recomplauncher.py`, which runs `installer/core/command.py` on `game/` inside the release folder and prints
  `progress <share> <text>` lines, the warnings and the error, and `wrong-input <input> <reason>` for a file Setup
  cannot use. The ticked options add `--dlss` and `--fsr` (NVIDIA or AMD GPUs on Windows, with their licenses shown);
  the ZGW changes follow `totk.ini` there (on unless `zgw_clean_skin = 0`).
  `prod.keys` is a key input of this game that the game and update formats name in `requires` (the launcher's
  SETUP-INPUTS.md, "Keys, only for XCI/NSP"), not the older shared `switch.prod-keys`; the base game and the update
  are checked by their title IDs (`check.ids`), which the launcher reads from an NSP's ticket or an XCI's file name.
- **Updates**: a new release unpacks over the folder and runs the setup again. `game/` is not a release file, so it
  stays; the setup's keys skip what is current, as an update from the window does. Without the game files picked again
  it works unless the new release has to extract again. A run whose plan holds only the check and the clean-up prints
  `progress 1 Already built` last, the launcher's sign that nothing had to be built.
- **No self-update**: the launcher sets `RECOMPLAUNCHER=1` for the game and its setup step and installs every release
  itself, so the fork's own updates stay off under it: `installer/updatecheck.py` `launcher_managed` makes
  `installer/selfupdate.py` refuse every command, and `runtime/update.c`
  `update_supported` answers 0, so `auto_update` does nothing and the menu's Updates rows say the launcher keeps the
  game current.
- **Language**: the launcher's Language setting writes `lang` into `game/totk.ini`; each setup run passes that language
  on, so the setup keeps it. Before the first install the system's language is used, as in the window. A `game/` that holds only
  `totk.ini` is a first install.
- **Play**: the launcher starts the program the release ships, as its guide asks: `TotK-Setup.exe --play`
  (`installer/core/start.c`) or AppRun `--play`, which start `game/totk.exe` (`game/totk`) in its folder with
  the rest of the command line and exit with its exit code (2 when the game is not built). Its settings edit
  `game/totk.ini`; it backs up `game/profile/` and opens `game/logs/` and `game/mods/`. `folders.game` names `game/`,
  so with `keeps_copy` an update rebuilds from what the setup kept there without asking for the game files again.
- `tests/setup_core_command_test.py` checks the lines and the inputs. The launcher's schema is at https://recomplauncher.com/schema/recomplauncher.json.

## Constraints

- The keys file is passed on by its path; key values never appear in the window, logs or files.
- Paths may hold any Unicode characters. Every program Setup runs or builds reads its arguments as UTF-8 through an
  `activeCodePage` manifest: totk.exe (`runtime/totk.rc`), ninja (upstream).
- A game file whose data fails its checksums or ends early stops Setup with a message that names the file and asks to copy
  it again.
- `TotK-Setup.exe` and `totk.exe` are unsigned: SmartScreen warns at the first start, and antivirus programs may flag the
  `totk.exe` that Setup builds (README, "Antivirus warnings"). Both carry version information, since a program without it
  looks more suspicious.
- NSZ and XCZ files are read as they are, without unpacking them first (`installer/core/packed.py`). One written as a single
  long stream needs its unpacked size as room for a temporary file while Setup works.

## Tests

`tests/setup_core_*_test.py` need no game files: `reader` (made-up packages), `engine`, `build` (the parts), `window`,
`command`. They run in the checks on GitHub with those of the mods and the companion.
