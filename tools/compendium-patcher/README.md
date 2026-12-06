# Compendium Patcher for ZGW

Rebuild the **ZGW desktop companion app** (the showcase, compendium and Complete Map) from an
older portable exe. The old exe supplies the Electron runtime; the current `app.asar` is packed
into a new portable exe.

This is a helper for the companion app, not for TotK Recomp itself. The ZGW mod converter lives
next door in [`../zgw`](../zgw/README.md).

**Download:** [ZGW-Compendium-Patcher.zip](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/releases/latest/download/ZGW-Compendium-Patcher.zip)
from the latest release holds this folder. The companion app itself is a separate download and is not in this
repository.

> [!IMPORTANT]
> **The map edition of the companion app is not published.** The patcher needs that edition's `app.asar`, and this
> fork does not ship it: it is a modified build of the ZGW authors' app, which may not be shared without their
> permission, and most of what it adds is map images of the game. Without that file the patcher has nothing to pack, so
> for most players there is nothing to do here: the stock ZGW companion app works as it always has. The patcher is for
> whoever already has the map edition's build.

**Why rebuild it:** TotK Recomp's **Link coordinates** toggle (menu, General tab, off by default) was made for live
view support in the updated companion app map editions. The updated app's Live tab reads that overlay as well as the
curved minimap ring, prefers the overlay in Auto mode, and switches the map between Sky, Surface and Depths as the
player changes layer. Older portable exes don't have those map features; this tool packs the current app into one.

**Works with:** the ZGW 1.0.7 and 1.0.8 portables. Both ship the same Electron 44.11.5 runtime; 1.0.8 changes only
the version labels and a cache tag, with no new app content, so either one makes the same companion app. The
current companion app's home page lists app and mod versions 1.0.7 / 1.0.8.

## Quick start (double-click)

You need, before you start:

- **The old ZGW portable exe**, 1.0.7 or 1.0.8 (for example `Zelda-Gone-Wild-1.0.8-portable-x64.exe`).
- **The current companion app's `app.asar`** (in the companion app build, `dist-out\win-unpacked\resources\app.asar`).
- **[7-Zip](https://www.7-zip.org/)**, installed normally.
- **Node.js with electron-builder**: the companion app's `build-tools` folder has it.

Then:

1. Unzip `ZGW-Compendium-Patcher.zip` anywhere and double-click **`Compendium-Patcher.cmd`**. A console window opens.
2. **Step 1 of 2:** a file picker opens. Pick the old ZGW portable exe.
3. **Step 2 of 2:** a second picker opens. Pick the `app.asar`.
4. If electron-builder is not on your PATH, a folder picker asks for the companion app's `build-tools` folder (the
   one with `node_modules\.bin\electron-builder.cmd` inside).
5. Wait: unpacking and packing take a few minutes. When it is done, Explorer opens the `out\` folder with the new exe
   selected, named like `Zelda-Gone-Wild-1.0.8-plus-map-features-portable-x64.exe`. Run that exe instead of the old one.
6. Press **Enter** to close the console window.

If something is missing, the window says what in red and stays open until you press Enter. Cancelling a picker stops
the patcher without changing anything. The rest of this page is for running it from a command line.

## What it does

1. Unpacks the old portable exe (NSIS → `app-64.7z`).
2. Keeps its Electron runtime and removes the old `resources\app.asar`.
3. Reads the version and icon from the new `app.asar`.
4. Packs the new `app.asar` with electron-builder into a fresh portable exe named after the old
   exe plus `-plus-map-features`.
5. Verifies the packaged `app.asar` hash against the input.

The result is a complete new portable exe, not a delta patch. The app payload comes from
`app.asar`; the old exe is only the runtime and packaging base.

## Requirements

- Windows PowerShell 5.1 or later.
- [7-Zip](https://www.7-zip.org/) (`7z.exe`) installed or on `PATH`.
- Node.js with electron-builder installed. Pass its folder with `-BuildTools`, or have
  `electron-builder.cmd` on `PATH`. For the companion app build tree, that is the
  `zgw-complete-map\build-tools` folder.
- The current companion app's `app.asar`.

## Usage

```powershell
.\Compendium-Patcher.ps1 `
  -OldExe "C:\path\Zelda-Gone-Wild-1.0.8-portable-x64.exe" `
  -AppAsar "C:\path\zgw-complete-map\dist-out\win-unpacked\resources\app.asar" `
  -BuildTools "C:\path\zgw-complete-map\build-tools" `
  -OutDir ".\out"
```

Or through the command wrapper:

```bat
Compendium-Patcher.cmd -OldExe "C:\path\old.exe" -AppAsar "C:\path\app.asar" -BuildTools "C:\path\build-tools"
```

The output keeps the old exe's base name and appends the suffix, so a
`Zelda-Gone-Wild-1.0.8-portable-x64.exe` input becomes
`Zelda-Gone-Wild-1.0.8-plus-map-features-portable-x64.exe`. It defaults to `out\` next to this script.

## Options

| Option | Default | Meaning |
|---|---|---|
| `-OldExe` | required | ZGW portable exe, 1.0.7 or 1.0.8 |
| `-AppAsar` | required | Current companion `app.asar` |
| `-OutDir` | `out\` | Where the finished portable exe goes |
| `-WorkDir` | `%TEMP%\zgw-compendium-patcher` | Scratch location |
| `-BuildTools` | search `PATH` | Folder with `node_modules\.bin\electron-builder.cmd` |
| `-ProductName` | `Zelda Gone Wild - Complete Map` | Product name in the new exe |
| `-AppId` | `com.zgw.completemap` | Windows application id |
| `-NameSuffix` | `-plus-map-features` | Added to the old exe's base name for the output file |
| `-Icon` | `dist\favicon.ico` in `app.asar` | Icon for the new exe |
| `-ElectronVersion` | `44.11.5` | Electron version of the old runtime |
| `-KeepWork` | off | Keep the extracted runtime and generated config |

## Notes

- The old exe must be an electron-builder portable build that contains `app-64.7z`.
- Use an `app.asar` built for the same Electron line as the old runtime. The 1.0.7 and 1.0.8 ZGW
  portables and the 1.0.11 companion app all use Electron 44.11.5.
- If the runtime is older than the app, the patcher warns only when the packed `app.asar`
  differs; check the app after changing Electron versions.
- No game data is read or written by this tool. The finished exe contains the companion app
  only.
