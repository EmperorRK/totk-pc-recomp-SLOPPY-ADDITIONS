# The settings menu, as text

The port's settings live in an in-game menu (**F1**). This page is that menu written out: the same tabs, the same
rows in the same order, and the ini key each row writes. It is generated from the source that builds the menu —
`runtime/ui/menu.cpp` for the order, `runtime/ui_text.c` for the labels, `totk.ini.example` for the recorded
defaults — by `tools/menu_map.py`. Each tab page below carries a menu-only screenshot (`images/tabs/<tab>.png`)
shot with `menu_test` on black before the game drew its first frame, so no game picture is in it; the README also
uses [`images/menu-lighting.png`](images/menu-lighting.png) and [`images/menu-cheats.png`](images/menu-cheats.png).

A row changes nothing until the menu closes; some rows only take effect after a restart, which the row itself says.
Every key is documented, in `totk.ini.example` for player settings and in [`settings.md`](settings.md) for the
rest, including the ones this menu does not show.

## The window

```
+--------------------------------------------------------------------------------------+
|  Settings                                                       [ language v ]        |
|                                                                                      |
|  +--------------------+  +-----------------------------------------+  +-----------+  |
|  | Graphics           |  | Installed mods                          |  | The row   |  |
|  |  Screen            |  |  <mod name>                     On/Off  |  | under the |  |
|  |  Lighting          |  |  Rebuild the game now                   |  | cursor,   |  |
|  |  Anti-aliasing     |  |  Open mods folder                       |  | in full.  |  |
|  |  Color             |  |                                         |  |           |  |
|  | Camera             |  | Built into the port                     |  |           |  |
|  |  Camera            |  |  60 FPS patch                     60 FPS |  |           |  |
|  |  Free camera       |  |  Resolution patch             1920x1080 |  |           |  |
|  | System             |  |  ...                                    |  |           |  |
|  |  Controls          |  +-----------------------------------------+  +-----------+  |
|  |  Sound             |                                                              |
|  |  General           |                                                              |
|  |  Advanced          |                                                              |
|  | Extras             |                                                              |
|  |  Amiibo            |                                                              |
|  |  Mods              |                                                              |
|  |  Texture packs     |                                                              |
|  |  Cheats            |                                                              |
|  |  Quality of life   |                                     [ Quit game ] [ Continue ]|
|  +--------------------+                                                             |
+--------------------------------------------------------------------------------------+
```

The left rail is the tab list, the middle the tab's rows, the right pane the description of the row under the
cursor. `L`/`R` or `Q`/`E` change tab, the arrows and the stick move between rows, left/right steps a value, hold to
speed up, `Esc` or `F1` closes.

## Tabs

| Group | Tabs |
|---|---|
| Graphics | [Screen](settings-menu/screen.md) · [Lighting](settings-menu/lighting.md) · [Anti-aliasing](settings-menu/anti-aliasing.md) · [Color](settings-menu/color.md) |
| Camera | [Camera](settings-menu/camera.md) · [Free camera](settings-menu/free-camera.md) |
| System | [Controls](settings-menu/controls.md) · [Keybinds](settings-menu/keybinds.md) · [Sound](settings-menu/sound.md) · [General](settings-menu/general.md) · [Advanced](settings-menu/advanced.md) |
| Extras | [Amiibo](settings-menu/amiibo.md) · [Mods](settings-menu/mods.md) · [Texture packs](settings-menu/texture-packs.md) · [Cheats](settings-menu/cheats.md) · [Quality of life](settings-menu/quality-of-life.md) |

16 tabs, 218 setting rows. The Cheats tab shows the cheats of the installed cheat file and the Mods tab the installed
mods, so both depend on what is installed rather than on the source.

Each tab has a page of its own, with its rows in menu order and the first sentence of each key's comment in
`totk.ini.example`; there each ini key links to its full explanation in [`settings.md`](settings.md) where one is
written, or else to its line in `totk.ini.example`.

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
