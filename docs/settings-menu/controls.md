# Controls tab

This tab sits in the **System** group of the left rail; **F1** opens the menu.

[← previous tab](free-camera.md) · [All tabs](../settings-menu.md) · [next tab →](sound.md)

![Controls tab](../images/tabs/controls.png)

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| Button layout | [`pad_layout`](../../totk.ini.example#L610) | choice | auto | Which gamepad button is Switch A: nintendo (by position: east A, south B, west Y, north X), xbox (south A, east B, west X, north Y, as an Xbox pad labels them; cross A on a PlayStation pad) or auto (nintendo for a pad with Nintendo labels, xbox for the others). |
| Button prompts | [`prompts`](../../totk.ini.example#L621) | choice | nintendo | The buttons the game's prompts show: nintendo (the game's own), xbox (LB RB LT RT, Menu, View and a d-pad cross, and A B X Y as labelled on the button pad_layout presses: with nintendo, A shows as B and X as Y), playstation (○ × △ □, L1 R1 L2 R2, Options and Share, on the button pad_layout presses: with nintendo, A shows as ○), or pc (the key or mouse button the keyboard defaults press each button with: E, Shift, Space, left click, Q, R, right click, F, Tab, M, 1 to 4, W A S D, Ctrl, C, and the mouse for the right stick, whatever pad_layout). |
| Motion controls | [`motion`](../../totk.ini.example#L579) | on/off | 1 | Gamepad motion controls (0 = off) and vibration (0 = off). |
| Gyro bias calibration | [`gyro_calibration`](../../totk.ini.example#L585) | on/off | 1 | Gyro bias calibration (1 = on): the Controls tab's "Calibrate gyro" row measures the controller's resting drift over two seconds and subtracts it from the gyro readings, which removes the yaw drift; an attempt where the controller moved is rejected and the row says so. |
| Gyro drift learning at rest | [`gyro_auto_bias`](../../totk.ini.example#L591) | on/off | 0 | Gyro drift at rest (1 = on, off by default): whenever the controller lies still (on a table, not held) for half a second, the game learns the drift left in its gyro, after the calibration above if there is one, and subtracts it, as the Switch's hid service does for its own controllers. |
| Vibration strength | [`rumble_strength`](../../totk.ini.example#L603) | slider | 130 | Rumble strength in percent (0 to 300; 0 = off) and the exponent on the amplitude (0.2 to 1.5; lower = weak pulses stronger, 1 = linear). |
| Vibration curve | [`rumble_curve`](../../totk.ini.example#L604) | slider | 0.6 | Rumble strength in percent (0 to 300; 0 = off) and the exponent on the amplitude (0.2 to 1.5; lower = weak pulses stronger, 1 = linear). |
| Trigger vibration (Xbox) | [`rumble_triggers`](../../totk.ini.example#L605) | on/off | 0 | Rumble strength in percent (0 to 300; 0 = off) and the exponent on the amplitude (0.2 to 1.5; lower = weak pulses stronger, 1 = linear). |
| Mouse camera | [`mouse_mode`](../../totk.ini.example#L636) | choice | direct | Mouse camera mode: direct (default) or stick. |
| Mouse camera sensitivity | [`mouse_sens`](../../totk.ini.example#L678) | slider | 1 | Mouse camera sensitivity (0 to 10; 0 = no mouse camera and no cursor capture). |
| Mouse in the game's menus | [`menu_cursor`](../../totk.ini.example#L641) | on/off | 1 | The mouse in the game's menus, 1.4.3 only (title, inventory, System tab, Options, shops, dialogue choices): while a menu has the game's focus box the pointer shows, the item under it takes the focus, a left click is A on it and a right click is B. |
| Left click on the map | [`map_click`](../../totk.ini.example#L645) | on/off | 0 | The left mouse button on the Purah Pad's map, 1.4.3 only. |
| Clicks in dialogue | [`dialogue_click`](../../totk.ini.example#L652) | on/off | 0 | The mouse buttons in dialogue, 1.4.3 only. |
| Game pointer | [`pointer_image`](../../totk.ini.example#L656) | on/off | 0 | The mouse pointer over the game window while the cursor is not captured (the game's menus, the settings menu, after Esc). |
| Cursor Key | [`cursor_key`](../../totk.ini.example#L661) | row | f9 | The key that frees the mouse cursor while the game keeps the keyboard and the gamepad, without opening the settings menu: press it again, or click in the window, to capture the mouse again. |
| Quick save and load | [`quicksave`](../settings.md#quicksave) | on/off | 0 | Quick save and quick load, 1.4.3 only. |
| Quicksave Keys | [`quicksave_key`](../settings.md#input) | row | f6 | The keys of quick save and quick load: a key name of the bind_ lines below (f2-f7 f9 f12, letters, mouse buttons, ...) or none; the Controls tab sets them by pressing the key. |
| Walk Key | [`walk_key`](../../totk.ini.example#L688) | choice | lshift | The keyboard's sticks are all or nothing, so the game only sees a full tilt from them; while this key is held the keyboard-driven stick values shrink and the keyboard can walk instead of run. |
| Walk scale | [`walk_scale`](../../totk.ini.example#L689) | slider | 0.51 | The keyboard's sticks are all or nothing, so the game only sees a full tilt from them; while this key is held the keyboard-driven stick values shrink and the keyboard can walk instead of run. |
| **Analog sticks** | | | | |
| Left stick dead zone | [`lstick_deadzone`](../../totk.ini.example#L631) | slider | 8 | The dead zone of one stick, in place of stick_deadzone for that stick (0 to 50; unset = stick_deadzone). |
| Right stick dead zone | [`rstick_deadzone`](../../totk.ini.example#L632) | slider | 8 | The dead zone of one stick, in place of stick_deadzone for that stick (0 to 50; unset = stick_deadzone). |
| Stick camera speed | [`stick_sens`](../../totk.ini.example#L628) | slider | 1 | Right-stick camera speed (0.1 to 3): multiplies the game's own camera turn rates, top speed included, at each of the five camera sensitivities in the game's Options. |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
