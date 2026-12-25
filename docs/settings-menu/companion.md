# Companion tab

**F1** opens the menu. A row marked ↳ belongs to the setting above it and shows only while that one is on.

[← previous tab](mods.md) · [All tabs](../settings-menu.md) · [next tab →](system.md)

## Companion app

_This page's rows are actions or are built at run time, so there are no ini keys to list._

## Live map

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| Link coordinates | [`coords`](../../totk.ini.example#L308) | on/off | off | Live player position (x, y, z) in the top left corner, refreshed five times a second; made for live view support in the updated ZGW companion app map editions. |
| Coordinates feed | [`coords_feed`](../../totk.ini.example#L312) | on/off | 0 | Writes the live player position (x, y, z) five times a second to live-position.json in the port's local app data folder (%LOCALAPPDATA%\TotK Recomp on Windows), for the updated ZGW companion app map editions' Live tab; nothing is drawn on screen. |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
