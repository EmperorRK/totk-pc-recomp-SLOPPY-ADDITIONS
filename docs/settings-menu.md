# The settings menu, as text

The port's settings live in an in-game menu (**F1**). This page is that menu written out: the same tabs and pages, the
same rows in the same order, and the ini key each row writes. `tools/menu_map.py` generates it from the source that
builds the menu: `runtime/ui/menu_dock.inc` for the pages, `runtime/ui/menu.cpp` for the rows, `runtime/ui_text.c` for
the labels, `totk.ini.example` and `settings.md` for the recorded defaults.

A change applies at once; some rows only take effect after a restart, which the row's description says. Every key is
documented, in `totk.ini.example` for player settings and in [`settings.md`](settings.md) for the rest, including the
ones this menu does not show.

See the [settings gallery](settings-gallery.md) for examples of exact values, camera paths and presets.

## The window

```
+--------------------------------------------------------------------------------------+
| Q  Start  Graphics  Game  Controls  Camera  Mods  Companion  System  E   [ search ]  |
+------------------------------------------+-------------------------------------------+
| Screen           | Shadows               |                                           |
| Frame rate       |   Shadow map size   < |                                           |
| Image quality    |   Shadow resolution < |                                           |
| Cel shading      |   Soft shadows    Off |                                           |
| > Lighting       | Depth and bounce      |        the game, in view while            |
| Ray tracing      |   Ambient occlusion   |        a setting changes                  |
| Sky and weather  |     Strength          |                                           |
| Effects          |-----------------------|                                           |
| Color            | What the row under    |                                           |
|                  | the cursor does.      |                                           |
+------------------------------------------+-------------------------------------------+
| PgUp PgDn page   X default   Y more   [ Back to the game ] [ Restart ] [ Quit game ] |
+--------------------------------------------------------------------------------------+
```

The tabs are along the top, the tab's pages down the left, and the page's rows beside them with the description of the
row under the cursor below. `Q`/`E` or `LB`/`RB` change tab, `PgUp`/`PgDn` or `LT`/`RT` change page, the arrows and the
stick move between rows, left and right step a value (hold to speed up), and `Esc` or `F1` closes.

## Tabs

| Tab | Pages |
|---|---|
| [Start](settings-menu/start.md) | [Start](settings-menu/start.md#start) |
| [Graphics](settings-menu/graphics.md) | [Screen](settings-menu/graphics.md#screen) · [Frame rate](settings-menu/graphics.md#frame-rate) · [Image quality](settings-menu/graphics.md#image-quality) · [Cel shading](settings-menu/graphics.md#cel-shading) · [Lighting](settings-menu/graphics.md#lighting) · [Placed lights](settings-menu/graphics.md#placed-lights) · [Ray tracing](settings-menu/graphics.md#ray-tracing) · [Sky and weather](settings-menu/graphics.md#sky-and-weather) · [Particles](settings-menu/graphics.md#particles) · [Effects](settings-menu/graphics.md#effects) · [Color](settings-menu/graphics.md#color) · [Look presets](settings-menu/graphics.md#look-presets) · [Shader manager](settings-menu/graphics.md#shader-manager) |
| [Game](settings-menu/game.md) | [Quality of life](settings-menu/game.md#quality-of-life) · [Teleport](settings-menu/game.md#teleport) · [Gear](settings-menu/game.md#gear) · [Inventory](settings-menu/game.md#inventory) · [Outfits](settings-menu/game.md#outfits) · [HUD](settings-menu/game.md#hud) · [Saves](settings-menu/game.md#saves) · [Cheats](settings-menu/game.md#cheats) · [Amiibo](settings-menu/game.md#amiibo) · [Autobuild](settings-menu/game.md#autobuild) · [Actors](settings-menu/game.md#actors) |
| [Controls](settings-menu/controls.md) | [Controller](settings-menu/controls.md#controller) · [Motion and rumble](settings-menu/controls.md#motion-and-rumble) · [Mouse](settings-menu/controls.md#mouse) · [Wheels and map](settings-menu/controls.md#wheels-and-map) · [Keybinds](settings-menu/controls.md#keybinds) |
| [Camera](settings-menu/camera.md) | [Game camera](settings-menu/camera.md#game-camera) · [Free camera](settings-menu/camera.md#free-camera) · [Camera paths](settings-menu/camera.md#camera-paths) · [Photos](settings-menu/camera.md#photos) · [Poses](settings-menu/camera.md#poses) |
| [Mods](settings-menu/mods.md) | [Installed mods](settings-menu/mods.md#installed-mods) · [Texture packs](settings-menu/mods.md#texture-packs) |
| [Companion](settings-menu/companion.md) | [Companion app](settings-menu/companion.md#companion-app) · [Live map](settings-menu/companion.md#live-map) |
| [System](settings-menu/system.md) | [Sound](settings-menu/system.md#sound) · [Language](settings-menu/system.md#language) · [Menu look](settings-menu/system.md#menu-look) · [General](settings-menu/system.md#general) · [Problem reports](settings-menu/system.md#problem-reports) · [Advanced](settings-menu/system.md#advanced) |

8 tabs, 45 pages, 545 settings. Cheats shows the cheats of the installed cheat file and Installed mods the installed
mods, so both depend on what is installed rather than on the source. Rows that only do something (a button, a list to
load from) have no ini key and are not listed here.

Each tab has a page of its own here, with its rows in menu order and the first sentence of each key's comment in
`totk.ini.example`; there each ini key links to its full explanation in [`settings.md`](settings.md) where one is
written, or else to its line in `totk.ini.example`.

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
