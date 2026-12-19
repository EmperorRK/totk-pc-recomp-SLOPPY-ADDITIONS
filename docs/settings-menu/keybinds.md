# Keybinds tab

This tab sits in the **Play** group of the left rail; **F1** opens the menu.

[← previous tab](controls.md) · [All tabs](../settings-menu.md) · [next tab →](mods.md)

![Keybinds tab](../images/tabs/keybinds.png)

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| **Port hotkeys** | | | | |
| Screenshot button | [`screenshot_pad`](../../totk.ini.example#L956) | choice | guide | The screenshot button and key: a press of either saves the next presented picture into the screenshots folder next to totk.exe as a PNG (the window's picture, HDR tonemapped). |
| Screenshot key | [`screenshot_key`](../../totk.ini.example#L959) | key | none | A key or mouse button that takes the same picture: a key name of the bind_ lines below, or none; while it is set it presses no button. |
| Free camera combo | [`freecam_pad`](../../totk.ini.example#L995) | choice | capture | The gamepad combo that steps it through move, lock and off, buttons by position joined with +, the pad: names of the bind_ lines. |
| Free camera key | [`freecam_key`](../../totk.ini.example#L999) | key | none | A key that does the same, by its name in the bind_ lines; on the keyboard the keys bound to the sticks fly and turn, the keys of ZR and ZL go up and down, those of R and L change the speed, and the mouse turns. |
| Teleport to camera combo | [`freecam_warp_pad`](../../totk.ini.example#L1006) | choice | zl+zr+south | Teleport Link to the free camera: while the view flies, a press of this combo or key puts Link where the camera is and gives him back the controls (the free camera switches off). |
| Teleport to camera key | [`freecam_warp_key`](../../totk.ini.example#L1007) | key | t | Teleport Link to the free camera: while the view flies, a press of this combo or key puts Link where the camera is and gives him back the controls (the free camera switches off). |
| Hide / show HUD button | [`hud_toggle_pad`](../../totk.ini.example#L1014) | choice | none | Hide / show the game HUD (hearts, minimap, icons, text) for clean screenshots: a press of the key or the gamepad combo below flips it, in play and in the free camera, with or without the free camera itself. |
| Hide / show HUD key | [`hud_toggle_key`](../../totk.ini.example#L1013) | key | f12 | Hide / show the game HUD (hearts, minimap, icons, text) for clean screenshots: a press of the key or the gamepad combo below flips it, in play and in the free camera, with or without the free camera itself. |
| Lock focus button | [`dof_measure_pad`](../../totk.ini.example#L1018) | choice | none | Lock the depth of field focus on the centre of the frame (Manual focus, the distance measured): a key and a gamepad combo, as for the HUD toggle above. |
| Lock focus key | [`dof_measure_key`](../../totk.ini.example#L1017) | key | f5 | Lock the depth of field focus on the centre of the frame (Manual focus, the distance measured): a key and a gamepad combo, as for the HUD toggle above. |
| Place light button | [`world_light_pad`](../../totk.ini.example#L1022) | choice | none | Set down a placed light above the character, or take away the one the character stands at (world_lights above): a key and a gamepad combo, as for the HUD toggle above. |
| Place light key | [`world_light_key`](../../totk.ini.example#L1021) | key | f3 | Set down a placed light above the character, or take away the one the character stands at (world_lights above): a key and a gamepad combo, as for the HUD toggle above. |
| Next armor set (controller) | [`armor_next_pad`](../../totk.ini.example#L1029) | choice | none | Armor sets (armor_sets below): put the next saved set on, and put back the outfit worn before the last change (pressed again, it swaps back). |
| Next armor set | [`armor_next_key`](../../totk.ini.example#L1027) | key | f4 | Armor sets (armor_sets below): put the next saved set on, and put back the outfit worn before the last change (pressed again, it swaps back). |
| Previous outfit (controller) | [`armor_back_pad`](../../totk.ini.example#L1030) | choice | none | Armor sets (armor_sets below): put the next saved set on, and put back the outfit worn before the last change (pressed again, it swaps back). |
| Previous outfit | [`armor_back_key`](../../totk.ini.example#L1028) | key | f2 | Armor sets (armor_sets below): put the next saved set on, and put back the outfit worn before the last change (pressed again, it swaps back). |
| First-person camera button | [`first_person_pad`](../../totk.ini.example#L1339) | choice | none | Turn the first-person camera on or off with a key or a gamepad combo, in play (the setting above flips and is saved, with a short note at the top of the picture). |
| First-person camera key | [`first_person_key`](../../totk.ini.example#L1338) | key | none | Turn the first-person camera on or off with a key or a gamepad combo, in play (the setting above flips and is saved, with a short note at the top of the picture). |
| Bypass grade button | [`color_bypass_pad`](../../totk.ini.example#L398) | choice | none | Gamepad button or + combo that toggles color_bypass live (buttons by position plus guide, as freecam_pad), or none. |
| Bypass grade key | [`color_bypass_key`](../../totk.ini.example#L396) | key | none | Key or mouse button that toggles color_bypass live (A/B compare against vanilla without opening the menu): a key name of the bind_ lines below, or none; while it is set it presses no button. |
| Quick save key | [`quicksave_key`](../settings.md#input) | key | f6 | The keys of quick save and quick load: a key name of the bind_ lines below (f2-f7 f9 f12, letters, mouse buttons, ...) or none; the Keybinds tab sets them by pressing the key. |
| Quick load key | [`quickload_key`](../settings.md#input) | key | f7 | The keys of quick save and quick load: a key name of the bind_ lines below (f2-f7 f9 f12, letters, mouse buttons, ...) or none; the Keybinds tab sets them by pressing the key. |
| Cursor key | [`cursor_key`](../../totk.ini.example#L936) | key | f9 | The key that frees the mouse cursor while the game keeps the keyboard and the gamepad, without opening the settings menu: press it again, or click in the window, to capture the mouse again. |
| Walk key | [`walk_key`](../../totk.ini.example#L983) | choice | lshift | The keyboard's sticks are all or nothing, so the game only sees a full tilt from them; while this key is held the keyboard-driven stick values shrink and the keyboard can walk instead of run. |
| **Fixed shortcuts** | | | | |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
