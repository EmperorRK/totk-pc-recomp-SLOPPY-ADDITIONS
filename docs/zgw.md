# ZGW on TotK Recomp

> [!TIP]
> **Just want to install ZGW?** Follow the simple 4-step [Quick start](../tools/zgw/README.md#quick-start-the-easy-way)
> or use the archive instructions below.

## Player guide

The large **ZGW** mod runs on the port. Its `.tkcl` archive can go straight into `mods\`, where the setup merges it
itself: the port reads TKMM's archive format, leaves out the Switch-only plugins (UltraCam, WiiXLaunch) and builds
ZGW's code plugin in. The converter in this repo still installs a TKMM export as its own `mods\ZGW` folder, and that
path is tested on game **1.2.1** (103 hooks, played) and **1.4.3** (146 hooks, played).

- **With HDPacks:** keep **Extra texture heap** at **0** on game 1.2.1 or 1.4.3. Use
  [Texture packs](settings-gallery.md#texture-packs) to import the archive. ZGW and other mods take priority over
  matching textures. Check the overridden file count after restarting.
- **Install (archive):** put `ZGW-1.0.8.tkcl` in `mods\` and start the game. The setup merges it (about a minute for
  2.7 GB) and starts the game again; see [mods.md#tkmm-archives-tkcl](mods.md#tkmm-archives-tkcl).
- **Install (TKMM merge):** put TKMM's export, the folder with `RomfsLiteEX` and `exefs`, into `mods\ZGW` and start the
  game. The setup joins the parts; see [mods.md](mods.md#tkmm-merges-in-parts-romfsliteex).
- **Install (no manual copying):** merge your mods in TKMM as usual, unzip the [converter zip][converter-zip],
  double-click `ZGW-GUI.cmd`, pick your TKMM merge folder and your TotK Recomp folder, and press *Install ZGW*. Simple
  4-step guide with pictures: [tools/zgw/README.md](../tools/zgw/README.md). On Linux, start the
  [converter AppImage][converter-appimage] instead
  ([Linux steps](../tools/zgw/README.md#on-linux-the-appimage)).
- **A merge is made for one game update:** a 1.2.1 merge will not load on 1.4.3. The converter tells you which update a
  merge is for and warns when it doesn't match the install.
- **Brazilian Portuguese:** on game **1.4.3**, the setup's `.tkcl` merger merges all 15 shipped languages including
  `USpt`, so vanilla dialogue stays in Portuguese and ZGW's new or changed lines appear in English. On game **1.2.1**,
  use **F1 → System → Language → Import 1.4.3 Portuguese (Brazil)** (or `tools/import_ptbr.py`; see
  [mods.md](mods.md#tkmm-archives-tkcl)) with your own 1.4.3 files for the same Portuguese base with English ZGW
  overrides.
- **Your other mods stay:** ZGW installs as its own `mods\ZGW` folder, and each code plugin is judged on its own
  ([mods.md](mods.md#code-plugins-exefs-subsdk)).
- **The ZGW companion app** (showcase, compendium and Complete Map): the menu's **Link coordinates** toggle (General
  tab, off by default) was made for live view support in the updated companion app map editions, letting the map
  follow the player from the overlay. The [Compendium Patcher][patcher-zip] turns **your own**
  ZGW 1.0.8 portable exe into that map edition in two clicks (base map + live view + ZGW chests),
  and can optionally build the full map (sharper Zelda Dungeon map pictures plus shrines, koroks, 253 quests, 135
  outfits, Hyrule Compendium and save tracking) locally from a Zelda Dungeon zip you download yourself and your own
  TotK Recomp folder. It ships only code and edits — never ZGW's app, Zelda Dungeon's files, or game data
  ([what is shipped and what is not](../tools/compendium-patcher/README.md#what-this-patcher-contains-and-what-it-does-not)).
- Which port builds it works on, and what the build-file patch changes: [supported builds](#which-builds-work).

[converter-zip]: https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/releases/latest/download/ZGW-Converter.zip
[converter-appimage]: https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/releases/latest/download/ZGW-Converter-x86_64.AppImage
[patcher-zip]: https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/releases/latest/download/ZGW-Compendium-Patcher.zip

## It is one mod among several

The two build-file changes are generic: one answers `GetInfo 18` and `LookupSymbol` for a plugin, the other accepts the
relocation forms a plugin's own code uses. Neither is specific to ZGW, and neither removes anything.

- ZGW installs as a normal `mods\ZGW` folder; the port loads it beside the other mods.
- Content-only mods (RomFS/TKMM merges, ExeFS patches, HD texture packs, cheats) are untouched by it.
- Each code plugin is judged on its own: one that is refused, crashes or hangs stays off with its reason, and the others
  are built in ([mods.md](mods.md#code-plugins-exefs-subsdk)).
- Switch-only plugins cannot run in the port at all. The converter leaves UltraCam and WiiXLaunch out of ZGW's export for
  that reason, and the same rule applies to any other mod's plugin.
## Which builds work

| Port build | Game 1.2.1 | Game 1.4.3 |
|---|---|---|
| stock **0.5.1+889da4e7** | works, with this patch | works, with this patch |
| SLOPPY ADDITIONS **1.0-1.2** (0.5.1 line) | works, with this patch | works, with this patch |
| SLOPPY ADDITIONS **1.3** (the 0.5.2 rebase) | **works, played** - 1.3 ships the older ZGW checker, which handles 1.2.1 | **works once the tool upgrades its checker** - 1.3's checker predates the 1.4.3 relocation forms, so `tools/zgw` recognises it as an older ZGW patch and replaces it with the checker this branch carries (verified by re-checking a recorded 1.4.3 run; a played install is still to confirm) |
| SLOPPY ADDITIONS **1.3.5.3, 1.3.5.4** | **refused** (*On, not used*): their cache-sync change makes the 1.2.1 plugin fail the checker; `tools/zgw` puts the 1.3.5 file back, and 1.3.5.5 takes the change out | runs (146 hooks): the mimic chest opens, but its ambush crashes the game |
| SLOPPY ADDITIONS **1.3.5.5** | works, as 1.3.5 (103 hooks) | works, as 1.3.5 (142 hooks; the mimics stay closed) |
| SLOPPY ADDITIONS **1.3.5.6** | works, as 1.3.5.5 (103 hooks) | **works, mimics included** (146 hooks; the ambush crash is fixed) |
| stock upstream **0.5.2** and newer | not supported | not supported |

The plugin verdict to look for in `build-cache\plugins.status` is `plugin - plugin0, <N> hooks` (**103** on game 1.2.1,
**142** on 1.4.3 before 1.3.5.6, **146** on 1.3.5.6 and later, where the mimics' AI hook installs). `1-Build-ZGW-Mod.ps1`,
`2-Patch-Recomp.ps1` and the window tell four build-file states apart - the
release's own file, an older ZGW patch (the 1.3 line's `b5971a3e…` checker), this tool's file, and anything else - and
upgrade the older patch in place instead of mistaking it for the current one. The file the install had is kept as `.orig`.

## Installing and checking

`tools/zgw/1-Build-ZGW-Mod.ps1 -Source "<TKMM merge>" -Game "<install>"` is the whole install: it builds `mods\ZGW` (in one
step, next to the old copy), patches or upgrades the two build files, and clears `build-cache\plugins.status` and
`build-cache\rebuild.skip` only when the code the build reads actually changed - so a romfs-only update keeps the last
verdict and does not cost a rebuild, and a run that changes nothing cannot disable a working mod. It then prints the check
report below.

`1-Build-ZGW-Mod.ps1 -Check "<install>"` reports without changing a thing, and exits 0 when that install can run ZGW:
the release, the game update, the build-file state, `mods\ZGW` and which game update it was merged for, the plugin verdict
with its hook count, the rebuild gate, and the next step. Use it after a port update, after a game update, or whenever the
plugin is refused.

## Why the port refuses ZGW

1. **The files.** TKMM exports ZGW as `RomfsLiteEX`, split into `TKMM001`, `TKMM002`, … The port reads a normal `romfs`
   folder, so the parts have to be merged and the Switch-only plugins left out. The setup does that
   (`installer/romfslite.py`), and `tools/zgw` for older releases.
2. **The code plugin** (`exefs\subsdk2`). ZGW's plugin uses three things the port's plugin check did not allow: the
   system's module loader (`nn::ro::LookupSymbol`), a request for the program id (`GetInfo 18`), and its own way of
   relocating a function call. It also hooks the system library's file functions for RomfsLiteEX, which cannot work in
   the port because its file functions run natively, so those hooks are skipped.

## What this fork changes

Two build files, both patched by `tools/zgw` or already patched here:

| File | Change |
|---|---|
| `runtime/plugin_env.c`, `runtime/plugin_init.c` | `GetInfo 18` is answered with TotK's program id; `nn::ro::LookupSymbol` is resolved from the port's own symbol table; a plugin's writes into the system library's code are undone and left out of the check. |
| `tools/exefs_plugins.py`, `plugin_hooks.py` | The plugin checker accepts the above, and knows the relocation forms ZGW's relocator emits. |

## The relocation forms, and why 1.4.3 needed more

ZGW does not relocate hooked instructions the way exlaunch does, and the second game update changed it again. The checker
recognises each form exactly — a wrong target or a wrong page is still refused:

| Form | Shape | Needed by |
|---|---|---|
| relocated call | `movz x30 / movk ×3` (the return address), then `b <target>` | ZGW 1.2.1 and 1.4.3 |
| relocated `adrp` | `movz xd / movk ×3` (the **absolute page**), then `b <site+4>` | ZGW 1.4.3 only |
| relocated conditional branch | `<same test → +8>; b <site+4>; b <original target>` | ZGW 1.4.3 only |
| no return needed | `<original>; brk #0`, when the original never returns (`b`, `br`, `blr`, `ret`) | ZGW 1.4.3 only |

The 1.4.3 plugin also reaches more of the kernel than the 1.2.1 one did. Its hooked code makes `QueryMemory`,
`CreateThread`, `StartThread`, `CloseHandle`, `WaitSynchronization`, `SendSyncRequest`, `GetInfo`, `MapProcessMemory` and
`UnmapProcessMemory`, and calls `nn::oe::GetDisplayVersion`. Every one of those is already served to the game itself on
every thread, and `GetDisplayVersion` is answered with the installed build's version — which is how the plugin picks its
own offsets table (`ZGW [Boot] I: game version detected version=1.4.3 versionIndex=9`).

One limit: `svcCreateSession` (0x40) is **not** implemented by the port. The checker allows it because the 1.4.3 plugin
only takes that path when the version lookup above fails, which it does not. If that path ever runs, the runtime aborts
with the svc number in `logs\totk.log` — a visible failure, not silent corruption. Delete the `HOOK_SVCS |= {0x40}`
line in `tools/exefs_plugins.py` to refuse the plugin instead.

## Results

| Game update | Plugin verdict | `plugins.status` |
|---|---|---|
| 1.2.1 | accepted | `plugin - plugin0, 103 hooks` |
| 1.4.3 | accepted | `plugin - plugin0, 142 hooks` (1.3.5.6 and later: **146 hooks**, with the mimics' AI hook) |

With the plugin in, the mod's romfs mounts as well: `RomFS ready: 304243 files, 37191 overlays, 24691 added`.

**Content alone is not enough.** ZGW's romfs expects its plugin: loading it with the code refused (`mods_without_code = 1`)
mounts the same 37,191 files and then crashes the game at `main+0x1d4200` during boot. Either both parts are in, or the
mod stays off.

## After a TotK Recomp update

`runtime/plugin_env.c`, `plugin_init.c`, `plugin_record.c` and `tools/exefs_plugins.py` are fork files. Run `tools/zgw/1-Build-ZGW-Mod.ps1 -Check "<install>"`:
the build-files line says which of the four states the install is in, and the `Next:` line says what to do. When the port
is updated past the release this patch was made for, apply `tools/zgw/zgw-port.diff` by hand (or copy the two files from
`tools/zgw/patch/` over `build-kit\`), then start the game so it rebuilds. The plugin checker is the part most likely to
need work: a new ZGW or game update can relocate an instruction in a shape it has not seen, and `build-cache\plugins.status`
names the site and the words it found.
