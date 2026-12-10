# Keybinds tab

This tab sits in the **System** group of the left rail; **F1** opens the menu.

[← previous tab](controls.md) · [All tabs](../settings-menu.md) · [next tab →](sound.md)

![Keybinds tab](../images/tabs/keybinds.png)

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| **Port hotkeys** | | | | |
| Screenshot button | [`screenshot_pad`](../../totk.ini.example#L713) | choice | guide | The screenshot button and key: a press of either saves the next presented picture into the screenshots folder next to totk.exe as a PNG (the window's picture, HDR tonemapped). |
| Screenshot Key | [`screenshot_key`](../../totk.ini.example#L716) | row | none | A key or mouse button that takes the same picture: a key name of the bind_ lines below, or none; while it is set it presses no button. |
| Free camera combo | [`freecam_pad`](../../totk.ini.example#L741) | choice | capture | The gamepad combo that steps it through move, lock and off, buttons by position joined with +, the pad: names of the bind_ lines. |
| Freecam Key | [`freecam_key`](../../totk.ini.example#L745) | row | none | A key that does the same, by its name in the bind_ lines; on the keyboard the keys bound to the sticks fly and turn, the keys of ZR and ZL go up and down, those of R and L change the speed, and the mouse turns. |
| Hide / show HUD button | [`hud_toggle_pad`](../../totk.ini.example#L752) | choice | none | Hide / show the game HUD (hearts, minimap, icons, text) for clean screenshots: a press of the key or the gamepad combo below flips it, in play and in the free camera, with or without the free camera itself. |
| Hud Toggle Key | [`hud_toggle_key`](../../totk.ini.example#L751) | row | f12 | Hide / show the game HUD (hearts, minimap, icons, text) for clean screenshots: a press of the key or the gamepad combo below flips it, in play and in the free camera, with or without the free camera itself. |
| Bypass grade button | [`color_bypass_pad`](../../totk.ini.example#L347) | choice | none | Gamepad button or + combo that toggles color_bypass live (buttons by position plus guide, as freecam_pad), or none. |
| Color Bypass Key | [`color_bypass_key`](../../totk.ini.example#L345) | row | none | Key or mouse button that toggles color_bypass live (A/B compare against vanilla without opening the menu): a key name of the bind_ lines below, or none; while it is set it presses no button. |
| Quicksave Key | [`quicksave_key`](../settings.md#input) | row | f6 | The keys of quick save and quick load: a key name of the bind_ lines below (f2-f7 f9 f12, letters, mouse buttons, ...) or none; the Keybinds tab sets them by pressing the key. |
| Quickload Key | [`quickload_key`](../settings.md#input) | row | f7 | The keys of quick save and quick load: a key name of the bind_ lines below (f2-f7 f9 f12, letters, mouse buttons, ...) or none; the Keybinds tab sets them by pressing the key. |
| Cursor Key | [`cursor_key`](../../totk.ini.example#L693) | row | f9 | The key that frees the mouse cursor while the game keeps the keyboard and the gamepad, without opening the settings menu: press it again, or click in the window, to capture the mouse again. |
| Walk Key | [`walk_key`](../../totk.ini.example#L729) | choice | lshift | The keyboard's sticks are all or nothing, so the game only sees a full tilt from them; while this key is held the keyboard-driven stick values shrink and the keyboard can walk instead of run. |
| **Fixed shortcuts** | | | | |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
