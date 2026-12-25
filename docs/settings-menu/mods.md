# Mods tab

**F1** opens the menu. A row marked ↳ belongs to the setting above it and shows only while that one is on.

[← previous tab](camera.md) · [All tabs](../settings-menu.md) · [next tab →](companion.md)

## Installed mods

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| **Installed mods** | | | | |
| Mods list at start | [`mods_overlay`](../../totk.ini.example#L1431) | on/off | 1 | 1, the default: from the start through the title screen until 10 seconds into the game, the top right corner lists the switched-on mods in load order with the files each one serves, and in amber the ones the game could not use (the Mods tab says why). |
| Chest mimics | [`zgw_mimics`](../../totk.ini.example#L1446) | choice | normal | ZGW's treasure chests that turn out to be monsters: normal (as in ZGW), fewer (about half are taken out), more (some plain crates and barrels in the same areas become mimics too; real chests are never touched) or off (none). |
| **Built-in fixes** (closed until opened) | | | | |
| Game speed follows the clock | [`realtime`](../../totk.ini.example#L45) | on/off | 1 | Real-time frame step: game speed follows the clock instead of the frame count. |
| Flowing garments | [`garment_motion`](../settings.md#clothing) | on/off | 0 | Flowing garments (game 1.4.3). |
| Loose cloth | [`cloth_loose`](../settings.md#clothing) | slider | 0 | Loose cloth, 0 to 100 (percent): capes, hoods, scarves and skirts swing more from less movement, much like in the Switch 2 version. |
| High frame rate fixes | [`highfps_fix`](../../totk.ini.example#L53) | on/off | 1 | Fix for physics that bounce at high frame rates. |
| Climbing speed fix | [`climb_fix`](../../totk.ini.example#L59) | on/off | 1 | Climbing walls and ladders at full speed above 60 fps; 30 and 60 fps are unchanged. |

## Texture packs

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| **Memory** | | | | |
| Extra texture heap | [`tex_heap_extra_mb`](../../totk.ini.example#L1470) | slider | 0 | Extra room in MiB (0 to 16384) for the heap the world's textures stream into, for HD texture packs. |
| Compress ASTC to BC3 | [`astc_bc`](../../totk.ini.example#L182) | choice | 1 | With astc = gpu: re-encode the decoded ASTC textures to BC3, a quarter of the video memory, textures slightly blockier, 0 or 1. |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
