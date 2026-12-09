# ZGW on TotK Recomp

Run **ZGW** (and the rest of your TKMM mod list) on **TotK Recomp** on Windows. You do **not** need to copy or paste
files by hand — the converter window does everything for you.

## Quick start (the easy way)

1. **Merge your mods in TKMM as usual.**
   Make sure TKMM is set to the same game version your TotK Recomp uses (**1.2.1** or **1.4.3**), then press **Merge**
   in TKMM. You can leave TKMM exporting to your normal emulator folder or any empty folder — you don't need to move or
   copy anything yourself.
2. **Download and open the converter.**
   Download [ZGW-Converter.zip](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/releases/latest/download/ZGW-Converter.zip),
   unzip it anywhere, and double-click **`ZGW-GUI.cmd`**.
3. **Pick the two folders and press Install ZGW.**
   - **1. Your TKMM merge result:** usually filled in automatically. If not, click **Browse...** and pick the folder
     TKMM merged into. A green status line under the box confirms it found your merge.
   - **2. Your TotK Recomp folder:** click **Find game folder** (or **Browse...**) and pick the folder that contains
     `totk.exe`.
   - Click **Install ZGW** and confirm.
4. **Start the game and let it rebuild.**
   Launch `totk.exe` (or tick *Start the game when it's done*). A rebuild window will run for a few minutes — that is
   normal. Once the game opens, press **F1 → Mods** to confirm **ZGW** is **On**, then restart the game once more so
   the UI fixes apply.

![The ZGW for TotK Recomp window: the TKMM merge folder, the TotK Recomp folder, the Install, Remove and Check buttons, and the log](images/window.png)

- **To update ZGW later:** merge again in TKMM, reopen `ZGW-GUI.cmd` (it remembers both folders), and press
  **Install ZGW**.
- **To check if everything is set up right:** press **Check this install** — it checks your game folder without
  changing anything.
- **To undo it:** press **Remove ZGW**. Your saves and other mods are never touched.

> [!NOTE]
> **That's all you need.** Everything below is technical background, command-line options, and troubleshooting. If the
> four steps above worked, you can stop reading here.

---

## Which builds work

Tested on game updates **1.2.1** and **1.4.3**, on stock TotK Recomp **0.5.1** and on the **SLOPPY ADDITIONS** fork
(**1.0 to 1.3.5.6**). This is an unofficial workaround, not part of upstream TotK Recomp or ZGW.

- On the 0.5.1 line (stock 0.5.1 and SLOPPY ADDITIONS 1.0–1.2), the converter adds ZGW plugin support.
- On the SLOPPY ADDITIONS **1.3 line** (the 0.5.2 rebase), ZGW support is already included. Releases **1.3.5.3** and
  **1.3.5.4** refuse ZGW's code on game 1.2.1 (the mod shows *On, not used*): this tool puts the 1.3.5 file back, and
  release **1.3.5.5** ships it again. On older 1.3 releases it upgrades the 1.2.1-era plugin checker so 1.4.3 works too.
- **Stock upstream 0.5.2 and newer are not supported.**

## Why this is needed

TotK Recomp normally refuses ZGW in two places:

1. **The files.** TKMM exports ZGW as `RomfsLiteEX`, split into `TKMM001`, `TKMM002`, … folders. TotK Recomp only
   reads a normal `romfs` folder, so those have to be merged into one.
2. **The code plugin** (`exefs\subsdk*`). ZGW's plugin uses three things the port's plugin check doesn't allow: the
   system's module loader (`nn::ro::LookupSymbol`), a request for the program ID (`GetInfo 18`), and its own way of
   relocating a function call. It also hooks the system library's file functions for RomfsLiteEX, which can't work in
   the port (its file functions run natively), so those hooks have to be skipped. The patch in this folder changes
   the port's plugin check and loader to handle all of that. With it, the port accepts the plugin: **103 hooks** on game 1.2.1, **142 hooks** on 1.4.3 (**146** on 1.3.5.6 and later, the mimics' AI hook included).

UltraCam, if your TKMM profile has it, is left out: TotK Recomp can't run it and has its own resolution, frame-rate
and upscaling options instead. WiiXLaunch is left out too: it is a Switch-only loader the port cannot run.

## What's in this folder

| File | What it is |
|---|---|
| `ZGW-GUI.cmd`, `ZGW-GUI.ps1`, `ZGW-Core.ps1` | **The window**: point at TKMM's merge result, press Install, and **Check this install** to see whether it can run ZGW (also has a small console mode) |
| `1-Build-ZGW-Mod.ps1` | The one-action install: makes `mods\ZGW`, patches the build files, clears the rebuild gate only when the code changed, then reports what is left. `-Check "<game>"` checks an install without changing anything. `-DetectOnly` says which game update a merge is for |
| `2-Patch-Recomp.ps1` | Patches two of TotK Recomp's build files on their own (upgrades the older ZGW patch) and makes the game rebuild itself (`-Restore` undoes it) |
| `patch\runtime\plugin_init.c`, `patch\tools\exefs_plugins.py` | The patched build files the scripts install |
| `zgw-port.diff` | The same changes as a diff, to review them or apply them to a newer TotK Recomp by hand |
| `tests\Test-ZgwCore.ps1` | Tests for the install, patch and check logic, run on fake folders |

## You need

- TotK Recomp **0.5.1**, or any SLOPPY ADDITIONS **1.x-custom** build (1.0 to 1.3.x), on Windows, installed and
  working. **Not stock upstream 0.5.2 or newer.** The patch script checks the version and won't touch any other.
  Other mods can stay: ZGW installs as its own `mods\ZGW` folder beside them.
- **TKMM** with ZGW in a profile.
- Your game update. The ZGW export carries a code patch (`.ips`) for the update it was made for; TotK Recomp loads
  only the one matching your installed update.

## What the window does behind the scenes

When you press **Install ZGW** in `ZGW-GUI.cmd`, the window runs the command-line steps below for you: it merges the `RomfsLiteEX` parts into `mods\ZGW\romfs`, copies `exefs` without UltraCam and WiiXLaunch, copies `cheats` if the export has them, patches the two build files (the files the install had are kept as `.orig`), and clears `build-cache\plugins.status` and `build-cache\rebuild.skip` when the code the build reads actually changed. It builds the new mod folder next to the old one and swaps it in only when the copy is complete, so a failure leaves the copy you already had alone.

**Check this install** answers "can this install run ZGW right now?" without changing anything: the TotK Recomp release, the game update, whether the build files are the patched ones, what `mods\ZGW` holds and which game update it was merged for, the plugin verdict from `build-cache\plugins.status` (and its hook count), and the next step. It works after the install and at any later time; the same report is what the install prints when it finishes.

**Remove ZGW** is the undo button: it deletes `mods\ZGW` and puts TotK Recomp's original build files back. Your saves and other mods are not touched.

The window does not start the game (unless you tick the box), choose your resolution, or touch `mods\Cheats`, `totk.ini`, `dlss` or `fsr`. After installing, start `totk.exe` yourself and follow steps 4–6 below.

**When you update ZGW:** merge again in TKMM, open the window again and press **Install ZGW**. It replaces the old `mods\ZGW`; if the plugin code changed it also clears the rebuild cache so the game rebuilds for it, and if only romfs changed the last verdict stands and the game starts without a rebuild.

The two paths are remembered, so the next update is just: merge, open the window, Install, Check.

## The command-line way

The window above does these steps for you. The scripts are still here if you prefer them, or if you need to see every step.

### 1. Export ZGW from TKMM

TotK Recomp doesn't care which emulator you use, because the scripts only read **TKMM's export**. This step gets a
clean copy of that export into a folder of its own.

**a. Match TKMM's game version to TotK Recomp's.** TKMM builds its output for the game version of the dump it was
given, and with several dumps you choose which one under its **Settings** tab. Pick the same update your TotK Recomp
was installed with: the first line of TotK Recomp's `logs\totk.log` names it (`game 1.2.1`, for example). ZGW's code
patch (`.ips`) and some of its files are made for one update, and TotK Recomp uses only the ones for its own.

**b. Check the profile.** Open the TKMM profile you play ZGW with. ZGW and the mods it needs must be ticked; TKMM
leaves unticked mods out of the merge. UltraCam and WiiXLaunch can stay in: the window and the build script leave their
plugins out. Other mods in the profile come along too, and their files are merged by TKMM as usual. Their code plugins,
if any, are judged by TotK Recomp on their own.

**c. Add an export location for TotK Recomp.**

1. Make a new, **empty** folder, for example `C:\ZGW-export`. TKMM refuses a folder with anything in it, and it can't
   be the *Merge Output Folder* set under TKMM's **Merging** settings. Don't use TotK Recomp's `mods` folder either:
   step 2 builds `mods\ZGW` itself.
2. In TKMM, open **Mod > Edit Export Locations** (Ctrl+L).
3. Press **+**, then click the folder icon and pick `C:\ZGW-export`, or paste its path into the box.
4. Press **Close**.

TKMM can keep several export locations, so the one your emulator uses can stay.

**d. Merge.** Press **Merge** (Ctrl+M) and wait for the green banner. `C:\ZGW-export` should now hold a `RomfsLiteEX`
folder (with `TKMM001`, `TKMM002`, …) and an `exefs` folder, possibly inside `atmosphere\contents\0100F2C0115B6000`.
The build script finds them either way.

**If you change the profile later** (add a mod, update ZGW), merge again in TKMM and run step 2 again. It replaces
`mods\ZGW` and clears the rebuild cache by itself when the plugin code changed; there is no need to delete anything by
hand.

**Without a new export location:** you can point step 2 at the folder TKMM already exports to for your emulator, such
as an SD-card-style `...\atmosphere\contents\0100F2C0115B6000` or a `...\load\0100F2C0115B6000\...` mod folder. The
script finds the title folder inside it. A separate folder is safer, though: an emulator folder can hold other mods
that TKMM didn't put there.

### 2. Install: one command

Open PowerShell in this folder and run (use your own two paths):

```powershell
powershell -ExecutionPolicy Bypass -File .\1-Build-ZGW-Mod.ps1 -Source "C:\ZGW-export" -Game "D:\Games\TotK"
```

`-Game` is your TotK Recomp folder (the one with `totk.exe`). That one run does the whole job:

- merges the split `RomfsLiteEX` parts into `mods\ZGW\romfs` and copies `exefs` without UltraCam and WiiXLaunch. 0
  conflicts is normal: TKMM's split folders don't overlap.
- replaces `mods\ZGW` in one step - the new copy is built next to the old one and swapped in when it is complete - so a
  failed run leaves the copy you already had working.
- patches `build-kit\runtime\plugin_init.c` and `build-kit\tools\exefs_plugins.py`, keeping the files your install had
  as `.orig`. An older ZGW patch (the checker the 1.3 line ships, which refuses the 1.4.3 plugin) is upgraded rather
  than mistaken for the current one.
- deletes `build-cache\plugins.status` and `build-cache\rebuild.skip` **only when the code the build reads actually
  changed**. A romfs-only update keeps the last verdict and needs no rebuild, and a run that changes nothing cannot
  disable a working mod.
- prints the check report from step 3, ending in the next step to take.

What update a merge is for, without installing anything (`build id '…', product number '…'`, both printed):

```powershell
powershell -ExecutionPolicy Bypass -File .\1-Build-ZGW-Mod.ps1 -Source "C:\ZGW-export" -DetectOnly
```

`2-Patch-Recomp.ps1 -Game "D:\Games\TotK"` still exists for patching the build files without touching the mod folder
(`-Restore` puts the files your install had back, and clears the cache files, e.g. before removing the mod by hand).

### 3. Check the install

```powershell
powershell -ExecutionPolicy Bypass -File .\1-Build-ZGW-Mod.ps1 -Check "D:\Games\TotK"
```

Nothing is changed. One line per check - folder, release, game update, the game's own `exefs`, the build files,
`mods\ZGW` and which game update it was merged for, its plugin, the plugin verdict and its hook count, the rebuild gate -
then `Next:`. Exit code 0 means that install can run ZGW (the verdict is `plugin`); 1 means something is left to do, and
`Next:` says what (start the game so it rebuilds and records the verdict, upgrade the build files, merge again for the
other game update, and so on).

### 4. Set the game to 1080p for the first run

ZGW and a high resolution together can run the game out of memory while it loads. Start at 1920x1080 with the default
shadow resolution, and raise them later if you like.

### 5. Start the game and let it rebuild

Start `totk.exe`. It closes and opens the rebuild window. The rebuild should take several minutes; a run of half a
minute means it skipped the plugin (see *Troubleshooting*). The game then starts on its own.

### 6. Check the Mods tab

Open the menu (F1) and go to **Mods**. ZGW should be on with no warning under it, and **Use ZGW without its code**
should be **off**. With ZGW selected, the right-hand pane says how many game files it replaces and adds and how many
hooks its plugin runs. `build-cache\plugins.status` in the game folder should read `plugin ... plugin0, <N> hooks`
(**103** on game 1.2.1, **142** on 1.4.3 on releases before 1.3.5.6, **146** on 1.3.5.6 and later, where the mimics'
AI hook installs).

![The Mods tab with ZGW on: the pane says it replaces 12,500 game files, adds 24,691, and its plugin runs 142 hooks into the game code](images/mods-tab.png)

*A working install on game 1.4.3 (SLOPPY ADDITIONS 1.3.2): ZGW on, its plugin running 142 hooks.*

Restart the game once more. ZGW replaces the game's UI layout file, and the port reapplies its own 60 fps fixes to it
in the background for the next start.

## Troubleshooting

| What you see | What to do |
|---|---|
| The window says it cannot find a TKMM merge result | Pick the folder TKMM actually wrote to: it holds `RomfsLiteEX` or `romfs`, and `exefs`. TKMM's saved merge folder can differ from where you merged by hand. |
| The window says TotK Recomp is running | Close the game and its rebuild window, then press Install again. |
| The window says the game's own `exefs` has mod files | Move those `subsdk*` / `.ips` files out of `exefs`. Mod plugins belong in `mods\ZGW\exefs`. |
| The window says Windows refused the write | If TotK Recomp is in Program Files, right-click `ZGW-GUI.cmd` and choose **Run as administrator**. |
| The rebuild ends in about 30 seconds with every step "skipped (current)" | The build files in `build-kit` weren't the patched ones when it ran. Run `2-Patch-Recomp.ps1` again; it reports "already patched" when they are. |
| `-Check` says **TODO Build files the older ZGW patch** | That install's build files are the 1.3 line's, which know ZGW on 1.2.1 but refuse the 1.4.3 plugin. Patch them (`2-Patch-Recomp.ps1`, or Install again): they are upgraded in place, and the files the install had are kept as `.orig`. On game 1.2.1 it is only a note - ZGW works as it is - and it turns into a job the moment that install runs 1.4.3. |
| `-Check` says **TODO Plugin no verdict yet** | Nothing is wrong: the build has not recorded a verdict since the mod or the build files changed. Start `totk.exe` once; it rebuilds and writes `build-cache\plugins.status`, then check again. |
| `-Check` says **FAIL Mod folder ... but this install runs ...** | `mods\ZGW` was merged for the other game update. Merge ZGW again in TKMM with that install's update selected, then install that merge. |
| The log says `no rebuild: the last rebuild for them failed or was cancelled` | Delete `build-cache\rebuild.skip` and start again (`2-Patch-Recomp.ps1` does this; `-Check` names it first). |
| The Mods tab says ZGW's plugin "cannot run in the port" | `build-cache\plugins.status` gives the reason. The patch covers ZGW on 1.2.1 (**103 hooks**) and on 1.4.3 (**142 hooks**, **146** on 1.3.5.6 and later, the mimics' AI hook included): the 1.4.3 plugin relocates `adrp` and conditional branches its own way and reaches more of the kernel, and both are handled. A future ZGW or game update can still hit a new reason, which the status file names. |
| ZGW is on but "used without its code" | Switch **Use ZGW without its code** off on the Mods tab, delete `build-cache\plugins.status`, and restart. |
| Crash while loading, especially at high resolution | Go back to 1080p and default shadows. |
| Outfits or armor are invisible | ZGW's `Shader` folder is missing from `mods\ZGW\romfs`. Run step 2 again from a full TKMM export. |
| `2-Patch-Recomp.ps1` says the install is another version | This patch covers 0.5.1+889da4e7 and any SLOPPY ADDITIONS build. See *After a TotK Recomp update*. |

`logs\totk.log` in the game folder has the details: `plugin-init: LookupSymbol ...` lines show the loader answering ZGW,
and `mods: ZGW: ...` lines show what the port did with the mod.

## After a TotK Recomp update

An update or reinstall puts back the original build files, so ZGW's plugin is refused again. `-Check` shows it at once:
the build-files line reads **the release's own files**. The patch is tied to 0.5.1, so on a newer version:

- Check the new release's notes first; it may support ZGW without a patch.
- Run `-Check`: if the release is one this tool patches, run `2-Patch-Recomp.ps1` (or Install again) and it is done.
- Otherwise, apply `zgw-port.diff` by hand to the new `build-kit\runtime\plugin_init.c` and
  `build-kit\tools\exefs_plugins.py`, then delete `build-cache\plugins.status` and `build-cache\rebuild.skip`.
  If the files changed too much for the diff to apply, the changes need redoing for that version.

## Undoing it

```powershell
powershell -ExecutionPolicy Bypass -File .\2-Patch-Recomp.ps1 -Game "D:\Games\TotK" -Restore
```

This puts back the build files your install had before the patch (the release's own, or the older ZGW patch a 1.3 install
ships) and clears the cache files. Then delete `mods\ZGW`, or switch it off on the Mods tab, so the next rebuild builds
the game without the plugin. **Remove ZGW** in the window does both in one step.

## Known limits

- **Tested on game updates 1.2.1 and 1.4.3.** ZGW names game updates 1.0.0 to 1.4.3; the ones in between haven't been tried with the port.
- **Game 1.4.3 on a 1.3-line install boots with the plugin in, but has had little play.** With the upgraded checker the
  1.4.3 plugin is accepted (142 hooks) and the game booted with ZGW's 37,191 files mounted on a 1.3 install; a 1.3.2
  install records the same verdict. SLOPPY ADDITIONS **1.3.5.6** plays the 1.4.3 mimics through (the ambush crash is
  fixed, 146 hooks); a long play-through on a 1.3 install with the upgraded checker has not been done yet.
- **ZGW's SD card settings don't load.** ZGW reads `ZGW\TOTK\Config\Heap.ini` from inside a hook on the system's SD card
  mount, which never runs in the port, so it uses its built-in heap sizes.
- **Not every feature has been played through.** If one breaks or crashes, `logs\totk.log` from that run names the code
  involved. Back up `profile\save` before long sessions.
- **Windows only.** The scripts are PowerShell, and TotK Recomp only puts a `build-kit` in the game folder on
  Windows. On Linux the same two files would have to be patched wherever the setup rebuilds from (untested).
- **Don't share the built game.** This folder contains only TotK Recomp's own source files and scripts, no game files.
  The game you build from your own dump stays yours.

## Checking the window's logic

The install, patch and check logic has tests that build fake game and fake TKMM folders in your temp folder, so they never touch your real game:

```powershell
powershell -ExecutionPolicy Bypass -File .\tests\Test-ZgwCore.ps1
```

All 61 should pass. They cover the release matrix (every release this tool patches, and the ones it refuses), the four
build-file states and the upgrade of the older ZGW patch, the plugin verdict, every state the check report can be in, and
the command line's exit codes. The window itself has a layout check too:

```powershell
powershell -STA -ExecutionPolicy Bypass -File .\ZGW-GUI.ps1 -SelfTest
```

## The changes in brief

`runtime/plugin_init.c`:
- `GetInfo 18` (program ID) is let through to the port's normal handler, which answers with TotK's ID.
- `nn::ro::LookupSymbol` is answered from the port's own symbol table instead of the system's module loader, which the
  port doesn't have. Each lookup is logged.
- At start, a plugin's writes into the system library's code are left out of the check and undone. The hooked
  functions run natively in the port, so those hooks could never fire.

`tools/exefs_plugins.py`:
- Allows `GetInfo 18` and `nn::ro::LookupSymbol`.
- Skips a plugin's hooks into the system library's code instead of refusing the plugin.
- Accepts ZGW's form of a relocated call: the return address built in `x30` (`movz`/`movk`), then `b` to the original
  target. It's checked exactly, so a wrong return address or target is still refused.
