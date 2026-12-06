# Compendium Patcher for ZGW

Turns **your own copy** of the ZGW companion app (`Zelda-Gone-Wild-1.0.8-portable-x64.exe`) into its **map edition**:
a map page that follows Link live while you play TotK Recomp, tracks the ZGW chests in your save, and switches
between Sky, Surface and Depths.

**Download:** [ZGW-Compendium-Patcher.zip](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/releases/latest/download/ZGW-Compendium-Patcher.zip)
from the latest release. This is a helper for the ZGW companion app, not for TotK Recomp itself; the ZGW mod
converter is next door in [`../zgw`](../zgw/README.md).

## Quick start: two clicks

You need **Windows 10 or 11**, **[7-Zip](https://www.7-zip.org/)** (if it is missing, the patcher opens its page) and
**`Zelda-Gone-Wild-1.0.8-portable-x64.exe`**, the ZGW companion app as ZGW publishes it, unchanged.

1. Unzip `ZGW-Compendium-Patcher.zip` anywhere and double-click **`Compendium-Patcher.cmd`**.
2. Pick **`Zelda-Gone-Wild-1.0.8-portable-x64.exe`** in the window that opens (it looks in Downloads first).

A question about **Zelda Dungeon map pictures** follows: **No** is fine (see below for Yes). The patcher then needs
under a minute. It installs **ZGW Complete Map**, puts a shortcut on the desktop and in the Start menu, and starts
it. Press Enter to close the patcher's window.

**Live view:** in TotK Recomp, turn on **Link coordinates** (settings menu, General tab). In ZGW Complete Map, open
**Map**, then **Live** on the left, and pick the TotK Recomp window. The map follows Link and switches layer with him.

## Optional: sharper map pictures from Zelda Dungeon

Without them, the map uses the ZGW app's own map pictures. Zelda Dungeon's are sharper. **They are not part of this
patcher and never will be:** you download them yourself, from Zelda Dungeon's own page, and they go only into your
own copy of the app.

1. When the patcher asks *"Add them now?"*, answer **Yes**. Zelda Dungeon's GitHub page,
   [github.com/zeldadungeon/maps](https://github.com/zeldadungeon/maps), opens in your browser.
2. On that page, click the green **Code** button, then **Download ZIP** (`maps-develop.zip`, about 400 MB).
3. Pick that zip in the patcher's window. Adding the pictures takes a minute or two more.

To add them later, run the patcher again: it rebuilds the app from your 1.0.8 exe, with the pictures this time.

## What this patcher contains, and what it does not

| Part | Where it comes from | Shipped here? |
|---|---|---|
| The ZGW companion app: its code, gallery, wiki, ZGW chest list and map pictures | **your** `Zelda-Gone-Wild-1.0.8-portable-x64.exe` | **No** |
| The map edition's changes to 13 of the app's files | [`payload/base.json`](payload/base.json): only the changed text, with the SHA256 of each original file and of the result | Yes |
| The map edition's own code: the map page and the live tracker | [`payload/files/`](payload/files) | Yes |
| [Leaflet](https://leafletjs.com) 1.9.4, the map library | `payload/files/dist/map-app/vendor/` | Yes (BSD-2-Clause, [licence](payload/LICENSE-Leaflet.txt)) |
| Zelda Dungeon's map pictures and icons | **you** download them from [github.com/zeldadungeon/maps](https://github.com/zeldadungeon/maps) | **No, never** |
| Marker data for shrines, koroks, quests, outfits and the Hyrule Compendium | not available | No |

In short: the patcher carries only the map edition's own code and its edits. Everything made by ZGW or by Zelda
Dungeon comes from the copies you download from them, stays on your PC, and is never uploaded, hosted or downloaded by
this project. The patcher downloads nothing by itself. This project is not affiliated with ZGW or Zelda Dungeon;
their work belongs to them.

**Why no shrines, koroks or quests?** The map edition's full marker lists were built from Zelda Dungeon's markers and
data taken from the game's files. Neither may be shipped here, so the map shows the ZGW chests only. Building those
lists on your own PC from your own files is a possible later addition.

## What the patcher does

1. Unpacks the exe you picked with 7-Zip into `%TEMP%\zgw-compendium-patcher`.
2. Checks that its app is exactly the ZGW 1.0.8 one (by the SHA256 of the app archive's index); any other version or
   a changed exe is refused, so the edits always meet the text they were made for.
3. Applies the edits, checks each result against its SHA256, adds the map edition's own files (and the Zelda
   Dungeon pictures, if you picked them) and rebuilds the app archive (`resources\app.asar`).
4. Writes the new archive's hash into the app's exe. The app checks that hash at start and refuses an archive that
   does not match it, so this step is what lets the changed app run.
5. Installs the result to `%LOCALAPPDATA%\Programs\ZGW Complete Map` and adds the shortcuts.

Your original exe is only read, never changed. Your TotK saves are only read by the app, as before.

## Updating and removing

- **Run the patcher again** to reinstall, for example to add the map pictures or after a new patcher release. It
  replaces only the folder it made before (it holds a `zgw-complete-map.install` file); close the app first.
- **To remove it,** delete `%LOCALAPPDATA%\Programs\ZGW Complete Map` and the two shortcuts. The app's settings are
  in `%APPDATA%\Zelda Gone Wild - Complete Map`.

## Troubleshooting

| Message | What to do |
|---|---|
| *This is not the original ZGW 1.0.8 portable exe* | Download `Zelda-Gone-Wild-1.0.8-portable-x64.exe` again from ZGW and pick that file. Other versions (1.0.7 included) are not supported yet. |
| *7-Zip is needed to unpack the exe* | Install 7-Zip from the page that opened, then run the patcher again. |
| *The zip holds no public\totk\tiles* | Pick the zip from [github.com/zeldadungeon/maps](https://github.com/zeldadungeon/maps) (Code, Download ZIP), not another one. |
| *ZGW Complete Map is running* | Close the app, then run the patcher again. |
| *... exists and was not made by this patcher* | Something else is in the install folder: move it, or pass `-InstallDir` with another folder. |

Every message stays on screen until you press Enter. With `-KeepWork` the unpacked files stay in
`%TEMP%\zgw-compendium-patcher` for a closer look.

## Command line

```powershell
.\Compendium-Patcher.ps1 -OldExe "$env:USERPROFILE\Downloads\Zelda-Gone-Wild-1.0.8-portable-x64.exe" `
  [-MapPictures "$env:USERPROFILE\Downloads\maps-develop.zip"] [-NoMapPictures] [-InstallDir DIR] `
  [-NoShortcuts] [-NoStart] [-KeepWork]
```

| Option | Meaning |
|---|---|
| `-OldExe` | The ZGW 1.0.8 portable exe. Without it the patcher asks in a file picker and waits for Enter at the end. |
| `-MapPictures` | The Zelda Dungeon zip you downloaded; its TotK map pictures and icons go into the app. |
| `-NoMapPictures` | Do not ask about the Zelda Dungeon map pictures. |
| `-InstallDir` | Install folder; default `%LOCALAPPDATA%\Programs\ZGW Complete Map`. |
| `-NoShortcuts`, `-NoStart` | Skip the shortcuts; do not start the app at the end. |
| `-KeepWork` | Keep the unpacked files. |

## For the map edition's developer

`payload/` is generated by [`make_payload.py`](make_payload.py) from the stock 1.0.8 `app.asar` and the map edition's
build; its docstring has the commands. Work on the edition in a folder outside this repository and pass it with
`--edition-dir`: the full changed files hold ZGW's code, so only the edits are committed. `make_payload.py` refuses
to classify an edition file it does not know, and never copies Zelda Dungeon's files or data built from game files.
`--check` confirms the committed payload still rebuilds the edition exactly. [`lib/Asar.ps1`](lib/Asar.ps1) reads
and writes the app archive and updates the hash in the exe.
