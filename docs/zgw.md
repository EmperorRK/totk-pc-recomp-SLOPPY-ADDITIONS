# ZGW on TotK Recomp

> [!IMPORTANT]
> **0.5.2 and newer are not supported.** ZGW support patches two of the port's build files, and 0.5.2 changed both. It works
> on the **0.5.1 line only**: stock `0.5.1+889da4e7` and the SLOPPY ADDITIONS `1.x-custom` builds made from it, with game
> updates 1.2.1 and 1.4.3. On 0.5.2 or newer the patch refuses and changes nothing.
ZGW is the large Tears of the Kingdom mod (outfits, models, UI, gameplay features). The port refuses it in two places,
and this fork carries the change that fixes the second one. The tools that do the first live in
[`tools/zgw`](../tools/zgw/README.md).

## Why the port refuses ZGW

1. **The files.** TKMM exports ZGW as `RomfsLiteEX`, split into `TKMM001`, `TKMM002`, … The port reads a normal `romfs`
   folder, so the parts have to be merged and the Switch-only plugins left out. `tools/zgw` does that.
2. **The code plugin** (`exefs\subsdk2`). ZGW's plugin uses three things the port's plugin check did not allow: the
   system's module loader (`nn::ro::LookupSymbol`), a request for the program id (`GetInfo 18`), and its own way of
   relocating a function call. It also hooks the system library's file functions for RomfsLiteEX, which cannot work in
   the port because its file functions run natively, so those hooks are skipped.

## What this fork changes

Two build files, both patched by `tools/zgw` or already patched here:

| File | Change |
|---|---|
| `runtime/plugin_init.c` | `GetInfo 18` is answered with TotK's program id; `nn::ro::LookupSymbol` is resolved from the port's own symbol table; a plugin's writes into the system library's code are undone and left out of the check. |
| `tools/exefs_plugins.py` | The plugin checker accepts the above, and knows the relocation forms ZGW's relocator emits. |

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
with the svc number in `logs\totk.log` — a visible failure, not silent corruption. Delete the `REACH_SVCS |= {0x40}`
line in `tools/exefs_plugins.py` to refuse the plugin instead.

## Results

| Game update | Plugin verdict | `plugins.status` |
|---|---|---|
| 1.2.1 | accepted | `plugin - plugin0, 103 hooks` |
| 1.4.3 | accepted | `plugin - plugin0, 142 hooks` |

With the plugin in, the mod's romfs mounts as well: `RomFS ready: 304243 files, 37191 overlays, 24691 added`.

**Content alone is not enough.** ZGW's romfs expects its plugin: loading it with the code refused (`mods_without_code = 1`)
mounts the same 37,191 files and then crashes the game at `main+0x1d4200` during boot. Either both parts are in, or the
mod stays off.

## After a TotK Recomp update

`runtime/plugin_init.c` and `tools/exefs_plugins.py` are fork files. When the port is updated past the release this
patch was made for, apply `tools/zgw/zgw-port.diff` by hand (or copy the two files from `tools/zgw/patch/` over
`build-kit\`), then start the game so it rebuilds. The plugin checker is the part most likely to need work: a new ZGW or
game update can relocate an instruction in a shape it has not seen, and `build-cache\plugins.status` names the site and
the words it found.
