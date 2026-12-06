# Controls tab

This tab sits in the **System** group of the left rail; **F1** opens the menu.

[← previous tab](free-camera.md) · [All tabs](../settings-menu.md) · [next tab →](sound.md)

| Row | ini key | Control | Default |
|---|---|---|---|
| Button layout | `pad_layout` | choice | auto |
| Button prompts | `prompts` | choice | nintendo |
| Motion controls | `motion` | on/off | 1 |
| Gyro bias calibration | `gyro_calibration` | on/off | 1 |
| Gyro drift learning at rest | `gyro_auto_bias` | on/off | 0 |
| Vibration strength | `rumble_strength` | slider | 130 |
| Vibration curve | `rumble_curve` | slider | 0.6 |
| Trigger vibration (Xbox) | `rumble_triggers` | on/off | 0 |
| Mouse camera | `mouse_mode` | choice | direct |
| Mouse camera sensitivity | `mouse_sens` | slider | 1 |
| Mouse in the game's menus | `menu_cursor` | on/off | 1 |
| Left click on the map | `map_click` | on/off | 0 |
| Clicks in dialogue | `dialogue_click` | on/off | 0 |
| Game pointer | `pointer_image` | on/off | 0 |
| Quick save and load | [`quicksave`](../settings.md#quicksave) | on/off | 0 |
| Quicksave Keys | [`quicksave_key`](../settings.md#input) | row | f6 |
| Walk Key | `walk_key` | choice | lshift |
| Walk scale | `walk_scale` | slider | 0.51 |
| **Analog sticks** | | | |
| Left stick dead zone | `lstick_deadzone` | slider | 8 |
| Right stick dead zone | `rstick_deadzone` | slider | 8 |
| Stick camera speed | `stick_sens` | slider | 1 |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
