# Compendium Patcher for ZGW

Turns **your own copy** of the ZGW companion app (`Zelda-Gone-Wild-1.0.8-portable-x64.exe`) into its **map edition**:
a map page that follows Link live while you play TotK Recomp, tracks your progress from your TotK save, and switches
between Sky, Surface and Depths.

**Download:** [ZGW-Compendium-Patcher.zip](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/releases/latest/download/ZGW-Compendium-Patcher.zip)
from the latest release. This is a helper for the ZGW companion app, not for TotK Recomp itself; the ZGW mod
converter is next door in [`../zgw`](../zgw/README.md).

## Quick start: two clicks

You need **Windows 10 or 11**, **[7-Zip](https://www.7-zip.org/)** (if it is missing, the patcher opens its page) and
**`Zelda-Gone-Wild-1.0.8-portable-x64.exe`**, the ZGW companion app as ZGW publishes it, unchanged.

1. Unzip `ZGW-Compendium-Patcher.zip` anywhere and double-click **`Compendium-Patcher.cmd`**.
2. Pick **`Zelda-Gone-Wild-1.0.8-portable-x64.exe`** in the window that opens (it looks in Downloads first).

A question about **Zelda Dungeon map pictures & full markers** follows:
- **Answer No** for the fast 2-click base install (~3 seconds): ZGW's own map pictures, the 159 ZGW chests, save
  progress on them, and live tracking.
- **Answer Yes** to add sharper Zelda Dungeon map pictures — and optionally build the full marker, quest, outfit and
  Hyrule Compendium data locally from your own TotK Recomp game files (see below).

The patcher installs **ZGW Complete Map**, puts a shortcut on the desktop and in the Start menu, and starts it. Press
Enter to close the patcher's window.

**Live view:** in TotK Recomp, turn on **Coordinates feed** (F1 → General) and open **Map** in ZGW Complete Map: the
Live tab follows Link from TotK Recomp's Coordinates feed without a window capture and switches layer with him. It
still falls back to reading the screen (**Link coordinates** overlay or minimap ring) when you pick the game window
under **Live**.

## Optional: sharper Zelda Dungeon map + full markers, quests, outfits & compendium

Neither Zelda Dungeon's map files nor Nintendo's game data are part of this patcher, and they never will be. Instead,
the patcher builds the full map **locally on your own PC** from files you supply yourself:

1. When the patcher asks *"Add the Zelda Dungeon zip now?"*, answer **Yes**. Zelda Dungeon's GitHub page,
   [github.com/zeldadungeon/maps](https://github.com/zeldadungeon/maps), opens in your browser (unless a `maps-*.zip`
   file is already in Downloads).
2. On that page, click the green **Code** button, then **Download ZIP** (`maps-develop.zip`, about 400 MB), and pick
   that zip in the patcher's window.
3. Next, the patcher asks *"Build the full marker data ... from your own TotK Recomp game files?"*:
   - **Yes:** pick **`totk.exe`** inside your TotK Recomp install folder (it looks for it automatically). The patcher
     uses TotK Recomp's own bundled Python 3.14 (`build-kit\python\python.exe`) and reads your `romfs\romfs.bin` (and
     `mods\ZGW\romfs\Mals\` if ZGW is installed, for ZGW's renamed armor names) to build all 4,708 markers (shrines,
     lightroots, towers, 1,000 koroks with puzzle paths, caves, 147 bubbulfrogs, bosses, chests, schema stones, 354
     discovered locations), 845 place labels, 253 quests with prerequisites, 135 vanilla outfits + shops, 64,000+
     Hyrule Compendium points, and save-file auto-tracking. Takes about 10 seconds extra; no separate Python or Node
     install is needed.
   - **No:** installs the sharper Zelda Dungeon map pictures and ZGW chests only.

To add or rebuild these later (for example after installing the ZGW mod so renamed armor names appear), just run the
patcher again.

## What this patcher contains, and what it does not

| Part | Where it comes from | Shipped here? |
|---|---|---|
| The ZGW companion app: its code, gallery, wiki, ZGW chest list and stock map pictures | **your** `Zelda-Gone-Wild-1.0.8-portable-x64.exe` | **No** |
| The map edition's changes to 13 of the app's files | [`payload/base.json`](payload/base.json): only the changed text, with the SHA256 of each original file and of the result | Yes |
| The map edition's own code: the map page, live tracker and 3 geometric SVG icons | [`payload/files/`](payload/files) | Yes |
| [Leaflet](https://leafletjs.com) 1.9.4, the map library | `payload/files/dist/map-app/vendor/` | Yes (BSD-2-Clause, [licence](payload/LICENSE-Leaflet.txt)) |
| Local marker-data builder script (adapted from MIT-licensed `totk-progress`) | [`lib/build_markers.py`](lib/build_markers.py): code only, reads your files locally | Yes |
| Zelda Dungeon's map pictures, icons, markers and compendium groupings | **you** download them from [github.com/zeldadungeon/maps](https://github.com/zeldadungeon/maps) | **No, never** |
| Shrines, koroks, quests, outfits, ZGW armor renames and save-flag hashes | built on **your PC** from **your** TotK Recomp `romfs\romfs.bin` (+ `mods\ZGW` if installed) and **your** Zelda Dungeon zip | **No, never** |

In short: the patcher carries only code and edits. Everything made by ZGW, by Zelda Dungeon, or extracted from the game
comes from the copies already on your PC, stays on your PC, and is never uploaded, hosted or downloaded by this
project. The patcher downloads nothing by itself. This project is not affiliated with ZGW or Zelda Dungeon; their work
belongs to them.

## What the patcher does

1. Unpacks the exe you picked with 7-Zip into `%TEMP%\zgw-compendium-patcher`.
2. Checks that its app is exactly the ZGW 1.0.8 one (by the SHA256 of the app archive's index); any other version or
   a changed exe is refused, so the edits always meet the text they were made for.
3. Applies the edits, checks each result against its SHA256, and adds the map edition's own files.
4. If you picked a Zelda Dungeon zip, adds its Tears of the Kingdom tiles and icons; if you also picked your TotK
   Recomp folder, runs [`lib/build_markers.py`](lib/build_markers.py) locally to build the six JSON datasets
   (`map-markers.json`, `labels.json`, `objects.json`, `quests.json`, `outfits.json`, `save-index.json`).
5. Rebuilds the app archive (`resources\app.asar`) and writes the new archive's hash into the app's exe. The app checks
   that hash at start and refuses an archive that does not match it.
6. Installs the result to `%LOCALAPPDATA%\Programs\ZGW Complete Map` and adds the shortcuts.

Your original exe, your TotK Recomp install, and your saves are only read, never changed.

## Updating and removing

- **Run the patcher again** to reinstall — for example to add the Zelda Dungeon map and markers, pick up ZGW armor
  renames after installing the ZGW mod, or update after a new patcher release. It replaces only the folder it made
  before (marked by `zgw-complete-map.install`); close the app first.
- **To remove it,** delete `%LOCALAPPDATA%\Programs\ZGW Complete Map` and the two shortcuts. The app's settings are
  in `%APPDATA%\Zelda Gone Wild - Complete Map`.

## Troubleshooting

| Message | What to do |
|---|---|
| *This is not the original ZGW 1.0.8 portable exe* | Download `Zelda-Gone-Wild-1.0.8-portable-x64.exe` again from ZGW and pick that file. Other versions (1.0.7 included) are not supported yet. |
| *7-Zip is needed to unpack the exe* | Install 7-Zip from the page that opened, then run the patcher again. |
| *The zip holds no public\totk\tiles* | Pick the zip from [github.com/zeldadungeon/maps](https://github.com/zeldadungeon/maps) (Code, Download ZIP), not another one. |
| *... has no romfs\romfs.bin and romfs\index.json* | Pick `totk.exe` inside your installed TotK Recomp game folder (not the setup zip folder). |
| *Python 3.14 ... is needed to read romfs.bin* | TotK Recomp installs normally include `build-kit\python\python.exe` (Python 3.14). If yours does not, install Python 3.14 or run `pip install zstandard` on your system Python. |
| *ZGW Complete Map is running* | Close the app, then run the patcher again. |
| *... exists and was not made by this patcher* | Something else is in the install folder: move it, or pass `-InstallDir` with another folder. |

Every message stays on screen until you press Enter. With `-KeepWork` the unpacked files stay in
`%TEMP%\zgw-compendium-patcher` for a closer look.

## Command line

```powershell
.\Compendium-Patcher.ps1 -OldExe "$env:USERPROFILE\Downloads\Zelda-Gone-Wild-1.0.8-portable-x64.exe" `
  [-MapPictures "$env:USERPROFILE\Downloads\maps-develop.zip"] [-NoMapPictures] `
  [-GameDir "D:\Games\TotK"] [-NoMarkers] [-Lang USen] `
  [-InstallDir DIR] [-NoShortcuts] [-NoStart] [-KeepWork]
```

| Option | Meaning |
|---|---|
| `-OldExe` | The ZGW 1.0.8 portable exe. Without it the patcher asks in file pickers and waits for Enter at the end. |
| `-MapPictures` | The Zelda Dungeon zip you downloaded (`maps-develop.zip`); its TotK map pictures and icons go into the app. |
| `-NoMapPictures` | Do not ask about the Zelda Dungeon zip or marker data. |
| `-GameDir` | Your TotK Recomp install folder (holding `romfs\romfs.bin` and `romfs\index.json`). Used with `-MapPictures` to build full markers, quests, outfits, compendium and save tracking locally. Works with game 1.2.1 and 1.4.3. |
| `-NoMarkers` | Skip asking for your TotK Recomp folder when using `-MapPictures` interactively. |
| `-Lang` | Game message language read from `romfs` (default `USen`). |
| `-InstallDir` | Install folder; default `%LOCALAPPDATA%\Programs\ZGW Complete Map`. |
| `-NoShortcuts`, `-NoStart` | Skip the shortcuts; do not start the app at the end. |
| `-KeepWork` | Keep the unpacked files. |

## For the map edition's developer

`payload/` is generated by [`make_payload.py`](make_payload.py) from the stock 1.0.8 `app.asar` and the map edition's
build; its docstring has the commands. Work on the edition in a folder outside this repository and pass it with
`--edition-dir`: the full changed files hold ZGW's code, so only the edits are committed. `make_payload.py` refuses
to classify an edition file it does not know, and never copies Zelda Dungeon's files or data built from game files.
`--check` confirms the committed payload still rebuilds the edition exactly. [`lib/Asar.ps1`](lib/Asar.ps1) reads
and writes the app archive and updates the hash in the exe; [`lib/build_markers.py`](lib/build_markers.py) builds the
six marker/quest/outfit/compendium/save-index datasets locally on the player's PC.
