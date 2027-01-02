# Controls tab

**F1** opens the menu. A row marked ↳ belongs to the setting above it and shows only while that one is on.

[← previous tab](online.md) · [All tabs](../settings-menu.md) · [next tab →](camera.md)

## Controller

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| Button layout | [`pad_layout`](../../totk.ini.example) | choice | auto | Which gamepad button is Switch A: nintendo (by position: east A, south B, west Y, north X), xbox (south A, east B, west X, north Y, as an Xbox pad labels them; cross A on a PlayStation pad), western (south A, east B as with xbox, west Y, north X as on a Switch: attack on the left button, X on Xbox and square on PlayStation) or auto (nintendo for a pad with Nintendo labels, xbox for the others). |
| Button prompts | [`prompts`](../../totk.ini.example) | choice | nintendo | The buttons the game's prompts show: nintendo (the game's own), xbox (LB RB LT RT, Menu, View and a d-pad cross, and A B X Y as labelled on the button pad_layout presses: with nintendo, A shows as B and X as Y; with western, X shows as Y), playstation (○ × △ □, L1 R1 L2 R2, Options and Share, on the button pad_layout presses: with nintendo, A shows as ○; with western, Y shows as □), or pc (the key or mouse button the keyboard defaults press each button with: E, Shift, Space, left click, Q, R, right click, F, Tab, M, 1 to 4, W A S D, Ctrl, C, and the mouse for the right stick, whatever pad_layout). |
| Gamepad only | [`gamepad_only`](../settings.md#input) | on/off | 0 | Ignore physical keyboard and mouse gameplay input while a gamepad is connected. |
| Tap to sprint | [`tap_sprint`](../../totk.ini.example) | on/off | 0 | Tap to sprint (1 = on): a short press of the sprint button keeps Link sprinting until the left stick is let go. |
| Tap to guard | [`tap_guard`](../../totk.ini.example) | on/off | 0 | Tap to guard (1 = on): a short press of ZL keeps the shield up and Link turned to his target until ZL is pressed again. |
| Tap to aim | [`tap_aim`](../../totk.ini.example) | on/off | 0 | Tap to aim (1 = on): a short press of ZR draws the bow and keeps it drawn; the next press shoots. |
| Menu cursor speed | [`menu_cursor_speed`](../../totk.ini.example) | slider | 1 | Menu cursor speed (1 to 2): how fast the cursor moves on through the game's menus while a direction is held. |
| **Sticks** | | | | |
| Left stick dead zone | [`lstick_deadzone`](../../totk.ini.example) | slider | 8 | The dead zone of one stick, in place of stick_deadzone for that stick (0 to 50; unset = stick_deadzone). |
| Right stick dead zone | [`rstick_deadzone`](../../totk.ini.example) | slider | 8 | The dead zone of one stick, in place of stick_deadzone for that stick (0 to 50; unset = stick_deadzone). |
| Stick camera speed | [`stick_sens`](../../totk.ini.example) | slider | 1 | Right-stick camera speed (0.1 to 3): multiplies the game's own camera turn rates, top speed included, at each of the five camera sensitivities in the game's Options. |
| **DualSense (PS5)** | | | | |
| Adaptive triggers | [`dualsense_triggers`](../settings.md#dualsense) | on/off | 0 | DualSense adaptive triggers (PS5 DualSense only; no effect on Xbox, Switch or other controllers). |
| ↳ Adaptive trigger strength | [`dualsense_trigger_strength`](../settings.md#dualsense) | slider | 70 | DualSense adaptive trigger resistance strength in percent (0 to 100; 0 turns off resistance). |
| Lightbar color | [`dualsense_led`](../settings.md#dualsense) | choice | default | DualSense lightbar colour (PS5 DualSense only): default leaves the controller LED untouched; off turns it off; green, blue, gold or crimson sets the lightbar colour. |

## Motion and rumble

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| **Motion** | | | | |
| Motion controls | [`motion`](../../totk.ini.example) | on/off | 1 | Gamepad motion controls (0 = off) and vibration (0 = off). |
| Upright aim on a tilted handheld | [`gyro_roll_free`](../../totk.ini.example) | on/off | 0 | Upright aim on a tilted handheld (1 = on, off by default): the game splits motion aiming into up/down and sideways by gravity, so on a handheld held rolled (one grip lower) tilting the screen up or down also moves the aim sideways. |
| Gyro bias calibration | [`gyro_calibration`](../../totk.ini.example) | on/off | 1 | Gyro bias calibration (1 = on): the Controls tab's "Calibrate gyro" row measures the controller's resting drift over two seconds and subtracts it from the gyro readings, which removes the yaw drift; an attempt where the controller moved is rejected and the row says so. |
| Gyro drift learning at rest | [`gyro_auto_bias`](../../totk.ini.example) | on/off | 0 | Gyro drift at rest (1 = on, off by default): whenever the controller lies still (on a table, not held) for half a second, the game learns the drift left in its gyro, after the calibration above if there is one, and subtracts it, as the Switch's hid service does for its own controllers. |
| **Rumble** | | | | |
| Vibration strength | [`rumble_strength`](../../totk.ini.example) | slider | 130 | Rumble strength in percent (0 to 300; 0 = off) and the exponent on the amplitude (0.2 to 1.5; lower = weak pulses stronger, 1 = linear). |
| Vibration curve | [`rumble_curve`](../../totk.ini.example) | slider | 0.6 | Rumble strength in percent (0 to 300; 0 = off) and the exponent on the amplitude (0.2 to 1.5; lower = weak pulses stronger, 1 = linear). |
| Trigger vibration (Xbox) | [`rumble_triggers`](../../totk.ini.example) | on/off | 0 | Rumble strength in percent (0 to 300; 0 = off) and the exponent on the amplitude (0.2 to 1.5; lower = weak pulses stronger, 1 = linear). |
| HD rumble (Switch controllers) | [`rumble_hd`](../../totk.ini.example) | on/off | 1 | HD rumble: a Switch Pro Controller or a single Joy-Con plays the game's own vibration (both bands, with their frequencies), as on the Switch; rumble_strength scales it, 130 being the Switch's own strength, and rumble_curve does not apply. |

## Mouse

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| **Camera** | | | | |
| Mouse capture | [`mouse_camera`](../../totk.ini.example) | choice | on | Mouse camera: on (the default) turns the camera with the mouse and keeps the cursor inside the window while it is in front; off never captures the cursor and has no mouse camera, whatever mouse_sens and the gameplay tweaks ask, so the pointer stays free for other programs (a companion app beside the game); auto frees the cursor while the gamepad is in use and captures it again on a key press or a click in the window (that click does not reach the game; moving the mouse alone does not capture it). |
| Mouse camera sensitivity | [`mouse_sens`](../../totk.ini.example) | slider | 1 | Mouse camera sensitivity (0 to 10; 0 = no mouse camera and no cursor capture). |
| Mouse camera | [`mouse_mode`](../../totk.ini.example) | choice | direct | Mouse camera mode: direct (default) or stick. |
| Mouse speed with the bow drawn | [`mouse_aim_scale`](../../totk.ini.example) | slider | 1 | The mouse's camera motion times this while the bow is drawn (0.1 to 3; mouse_mode = direct, game 1.4.3), on top of the 0.08 degrees per count every camera turns, the bow's included. |
| **Pointer** | | | | |
| Mouse in the game's menus | [`menu_cursor`](../../totk.ini.example) | on/off | 1 | The mouse in the game's menus, 1.4.3 only (title, inventory, System tab, Options, shops, dialogue choices): while a menu has the game's focus box the pointer shows, the item under it takes the focus, a left click is A on it and a right click is B. |
| Left click on the map | [`map_click`](../../totk.ini.example) | on/off | 0 | The left mouse button on the Purah Pad's map, 1.4.3 only. |
| Clicks in dialogue | [`dialogue_click`](../../totk.ini.example) | on/off | 0 | The mouse buttons in dialogue, 1.4.3 only. |
| Game pointer | [`pointer_image`](../../totk.ini.example) | on/off | 0 | The mouse pointer over the game window while the cursor is not captured (the game's menus, the settings menu, after Esc). |

## Wheels and map

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| Gameplay tweaks | [`gameplay_tweaks_enabled`](../../totk.ini.example) | on/off | 0 |  |
| **Ultrahand** | | | | |
| Ultrahand wheel rotation | [`gameplay_ultrahand_rotate`](../../totk.ini.example) | on/off | 1 |  |
| Ultrahand C rotation axis | [`gameplay_ultrahand_c_axis`](../../totk.ini.example) | on/off | 1 |  |
| Ultrahand rotation sensitivity | [`gameplay_rotation_sensitivity`](../../totk.ini.example) | slider | 1 |  |
| Ultrahand wheel distance | [`gameplay_ultrahand_distance`](../../totk.ini.example) | on/off | 1 |  |
| Ultrahand distance sensitivity | [`gameplay_distance_sensitivity`](../../totk.ini.example) | slider | 1 |  |
| **Weapon and quick menus** | | | | |
| Weapon wheel selection | [`gameplay_weapon_wheel`](../../totk.ini.example) | on/off | 1 |  |
| Weapon wheel sensitivity | [`gameplay_weapon_sensitivity`](../../totk.ini.example) | slider | 1 |  |
| Quick menu wheel selection | [`gameplay_item_wheel`](../../totk.ini.example) | on/off | 1 |  |
| Quick menu wheel sensitivity | [`gameplay_item_sensitivity`](../../totk.ini.example) | slider | 1 |  |
| Quick menu A / D navigation | [`gameplay_item_ad`](../../totk.ini.example) | on/off | 1 |  |
| **Map** | | | | |
| Map cursor speed | [`map_cursor_speed`](../settings.md#input) | slider | 1 | How fast the stick moves the cursor over the Purah Pad map (0.25 to 4). |
| Smooth map zoom | [`gameplay_map_zoom`](../../totk.ini.example) | on/off | 1 |  |
| Map zoom sensitivity | [`gameplay_map_zoom_sensitivity`](../../totk.ini.example) | slider | 1 |  |

## Keybinds

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| **Port hotkeys** | | | | |
| Screenshot button | [`screenshot_pad`](../../totk.ini.example) | choice | guide | A press saves a PNG in screenshots/ beside totk.exe (window picture, HDR tonemapped). |
| Screenshot key | [`screenshot_key`](../../totk.ini.example) | key | none | A key or mouse button that takes the same picture: a key name of the bind_ lines below, or none; while it is set it presses no button. |
| Free camera combo | [`freecam_pad`](../../totk.ini.example) | choice | capture | The gamepad combo for it, buttons by position joined with +, the pad: names of the bind_ lines. |
| Free camera key | [`freecam_key`](../../totk.ini.example) | key | none | A key that does the same, by its name in the bind_ lines; on the keyboard the keys bound to the sticks fly and turn, the keys of ZR and ZL go up and down, those of R and L change the speed, and the mouse turns. |
| Free camera button also leaves | [`freecam_cycle`](../../totk.ini.example) | on/off | 0 | 1: a tap of that combo or key on a locked view leaves the free camera, so one button goes through fly, lock and off. |
| Teleport to camera combo | [`freecam_warp_pad`](../../totk.ini.example) | choice | zl+zr+south | Teleport Link to the free camera: while the view flies, a press of this combo or key puts Link where the camera is and gives him back the controls (the free camera switches off). |
| Teleport to camera key | [`freecam_warp_key`](../../totk.ini.example) | key | t | Teleport Link to the free camera: while the view flies, a press of this combo or key puts Link where the camera is and gives him back the controls (the free camera switches off). |
| Slow camera button | [`freecam_slow_pad`](../../totk.ini.example) | choice | lstick | Slow the flying free camera down while this button or key is held: it moves, turns, rolls and zooms at a fifth of the speed, for exact framing. |
| Slow camera key | [`freecam_slow_key`](../../totk.ini.example) | key | lshift | Slow the flying free camera down while this button or key is held: it moves, turns, rolls and zooms at a fifth of the speed, for exact framing. |
| Leave free camera combo | [`freecam_exit_pad`](../../totk.ini.example) | choice | none | A combo and a key that only leave the free camera, flying or locked, for a button that cannot be held (docs/controls.md). |
| Leave free camera key | [`freecam_exit_key`](../../totk.ini.example) | key | none | A combo and a key that only leave the free camera, flying or locked, for a button that cannot be held (docs/controls.md). |
| Camera back to Link combo | [`freecam_back_pad`](../../totk.ini.example) | choice | zl+zr+west | More hotkeys for the flying free camera, written as the two above (combo and key); none turns one off, and all change while the game runs. |
| Camera back to Link key | [`freecam_back_key`](../../totk.ini.example) | key | h | the same on the keyboard |
| Undo teleport combo | [`freecam_undo_pad`](../../totk.ini.example) | choice | zl+zr+east | in flight: Link goes back to where he was before the last teleport |
| Undo teleport key | [`freecam_undo_key`](../../totk.ini.example) | key | u | the same on the keyboard, with the free camera on or off |
| Add path keyframe combo | [`freecam_path_add_pad`](../../totk.ini.example) | choice | zl+zr+dpad_up | in flight: adds the view to the camera path |
| Add path keyframe key | [`freecam_path_add_key`](../../totk.ini.example) | key | k | the same on the keyboard |
| Play / stop path combo | [`freecam_path_play_pad`](../../totk.ini.example) | choice | zl+zr+north | in flight: plays the camera path, or stops it |
| Play / stop path key | [`freecam_path_play_key`](../../totk.ini.example) | key | p | the same on the keyboard |
| Next saved view combo | [`freecam_view_next_pad`](../../totk.ini.example) | choice | zl+zr+dpad_right | in flight: goes to the next saved view |
| Next saved view key | [`freecam_view_next_key`](../../totk.ini.example) | key | v | the same on the keyboard |
| Save view combo | [`freecam_view_save_pad`](../../totk.ini.example) | choice | zl+zr+dpad_down | in flight: saves the view in the first empty slot, never over another one |
| Save view key | [`freecam_view_save_key`](../../totk.ini.example) | key | b | the same on the keyboard |
| Lock on to a character combo | [`freecam_lock_pad`](../../totk.ini.example) | choice | zl+zr+dpad_left | in flight: locks on to the character in the middle, or back to Link |
| Lock on to a character key | [`freecam_lock_key`](../../totk.ini.example) | key | l | the same on the keyboard |
| Record flight combo | [`freecam_flight_rec_pad`](../../totk.ini.example) | choice | zl+zr+rstick | in flight: starts or ends recording the flight |
| Record flight key | [`freecam_flight_rec_key`](../../totk.ini.example) | key | o | the same on the keyboard |
| Replay flight combo | [`freecam_flight_play_pad`](../../totk.ini.example) | choice | zl+zr+lstick | in flight: plays the recorded flight, or stops it |
| Replay flight key | [`freecam_flight_play_key`](../../totk.ini.example) | key | i | the same on the keyboard |
| Hide / show HUD button | [`hud_toggle_pad`](../../totk.ini.example) | choice | none | Hide / show the game HUD (hearts, minimap, icons, text) for clean screenshots: a press of the key or the gamepad combo below flips it, in play and in the free camera, with or without the free camera itself. |
| Hide / show HUD key | [`hud_toggle_key`](../../totk.ini.example) | key | f12 | Hide / show the game HUD (hearts, minimap, icons, text) for clean screenshots: a press of the key or the gamepad combo below flips it, in play and in the free camera, with or without the free camera itself. |
| Lock focus button | [`dof_measure_pad`](../../totk.ini.example) | choice | none | Lock the depth of field focus on the centre of the frame (Manual focus, the distance measured): a key and a gamepad combo, as for the HUD toggle above. |
| Lock focus key | [`dof_measure_key`](../../totk.ini.example) | key | f5 | Lock the depth of field focus on the centre of the frame (Manual focus, the distance measured): a key and a gamepad combo, as for the HUD toggle above. |
| Gloss button | [`gloss_pick_pad`](../../totk.ini.example) | choice | none | Make the surface in the middle of the picture glossy: each press goes from satin to polished to wet and back to the game's look (the Cel shading page lists the picked surfaces, glossy-surfaces.txt keeps them): a key and a gamepad combo, as above. |
| Gloss key | [`gloss_pick_key`](../../totk.ini.example) | key | none | Make the surface in the middle of the picture glossy: each press goes from satin to polished to wet and back to the game's look (the Cel shading page lists the picked surfaces, glossy-surfaces.txt keeps them): a key and a gamepad combo, as above. |
| Place light button | [`world_light_pad`](../../totk.ini.example) | choice | none | Set down a placed light above the character, or take away the one the character stands at (world_lights above): a key and a gamepad combo, as for the HUD toggle above. |
| Place light key | [`world_light_key`](../../totk.ini.example) | key | f3 | Set down a placed light above the character, or take away the one the character stands at (world_lights above): a key and a gamepad combo, as for the HUD toggle above. |
| Place particles button | [`emitter_pad`](../../totk.ini.example) | choice | none | Set down a spot that gives off particles at Link's feet, or take away the one he stands at (emitters above): a key and a gamepad combo, as for the HUD toggle above. |
| Place particles key | [`emitter_key`](../../totk.ini.example) | key | none | Set down a spot that gives off particles at Link's feet, or take away the one he stands at (emitters above): a key and a gamepad combo, as for the HUD toggle above. |
| Next armor set (controller) | [`armor_next_pad`](../../totk.ini.example) | choice | none | Armor sets (armor_sets below): put the next or the previous saved set on, and put back the outfit worn before the last change (pressed again, it swaps back). |
| Next armor set | [`armor_next_key`](../../totk.ini.example) | key | f4 | Armor sets (armor_sets below): put the next or the previous saved set on, and put back the outfit worn before the last change (pressed again, it swaps back). |
| Previous armor set (controller) | [`armor_prev_pad`](../../totk.ini.example) | choice | none | Armor sets (armor_sets below): put the next or the previous saved set on, and put back the outfit worn before the last change (pressed again, it swaps back). |
| Previous armor set | [`armor_prev_key`](../../totk.ini.example) | key | none | Armor sets (armor_sets below): put the next or the previous saved set on, and put back the outfit worn before the last change (pressed again, it swaps back). |
| Previous outfit (controller) | [`armor_back_pad`](../../totk.ini.example) | choice | none | Armor sets (armor_sets below): put the next or the previous saved set on, and put back the outfit worn before the last change (pressed again, it swaps back). |
| Previous outfit | [`armor_back_key`](../../totk.ini.example) | key | f2 | Armor sets (armor_sets below): put the next or the previous saved set on, and put back the outfit worn before the last change (pressed again, it swaps back). |
| First-person camera button | [`first_person_pad`](../../totk.ini.example) | choice | none | Turn the first-person camera on or off with a key or a gamepad combo, in play (the setting above flips and is saved, with a short note at the top of the picture). |
| First-person camera key | [`first_person_key`](../../totk.ini.example) | key | none | Turn the first-person camera on or off with a key or a gamepad combo, in play (the setting above flips and is saved, with a short note at the top of the picture). |
| Ragdoll button | [`ragdoll_pad`](../../totk.ini.example) | choice | none | Ragdoll button (game 1.2.1 and 1.4.3): makes Link go limp and tumble the way he was moving, with a key or a gamepad combo. |
| Ragdoll key | [`ragdoll_key`](../../totk.ini.example) | key | none | Ragdoll button (game 1.2.1 and 1.4.3): makes Link go limp and tumble the way he was moving, with a key or a gamepad combo. |
| Type a message | [`coop_chat_key`](../settings.md#online-co-op) | key | enter | See the linked settings reference. |
| Local chat on/off | [`coop_local_key`](../settings.md#online-co-op) | key | k | See the linked settings reference. |
| Private chat on/off | [`coop_private_key`](../settings.md#online-co-op) | key | p | See the linked settings reference. |
| Team chat on/off | [`coop_team_key`](../settings.md#online-co-op) | key | o | See the linked settings reference. |
| Hood up / down button | [`hood_pad`](../../totk.ini.example) | choice | none | Hood up / down (game 1.2.1 and 1.4.3): lowers or raises the Hylian Hood with a key or a gamepad combo, in play, as Cece in Hateno Village does. |
| Hood up / down key | [`hood_key`](../../totk.ini.example) | key | none | Hood up / down (game 1.2.1 and 1.4.3): lowers or raises the Hylian Hood with a key or a gamepad combo, in play, as Cece in Hateno Village does. |
| Pause the world button | [`pause_pad`](../../totk.ini.example) | choice | none | True pause: a press of this combo or key stops Link, enemies, physics, weather, effects and sound where they are, and the next press lets them go on. |
| Pause the world key | [`pause_key`](../../totk.ini.example) | key | none | True pause: a press of this combo or key stops Link, enemies, physics, weather, effects and sound where they are, and the next press lets them go on. |
| Favorite animation button | [`anim_pad`](../settings.md#native-cheats) | choice | none | A key or a gamepad combo that plays the favorite, or stops the animation that plays. |
| Favorite animation key | [`anim_key`](../settings.md#native-cheats) | key | none | A key or a gamepad combo that plays the favorite, or stops the animation that plays. |
| Next ZGW pose button | [`zgw_pose_pad`](../../totk.ini.example) | choice | none | ZGW's poses in play (game 1.2.1 and 1.4.3, with ZGW): a key or a gamepad combo that steps through them. |
| Next ZGW pose key | [`zgw_pose_key`](../../totk.ini.example) | key | none | ZGW's poses in play (game 1.2.1 and 1.4.3, with ZGW): a key or a gamepad combo that steps through them. |
| Spawn again | [`spawn_again_pad`](../settings.md#native-cheats) | choice | none | See the linked settings reference. |
| Spawn again | [`spawn_again_key`](../settings.md#native-cheats) | key | insert | See the linked settings reference. |
| Bypass grade button | [`color_bypass_pad`](../../totk.ini.example) | choice | none | Gamepad button or + combo that toggles color_bypass live (buttons by position plus guide, as freecam_pad), or none. |
| Bypass grade key | [`color_bypass_key`](../../totk.ini.example) | key | none | Key or mouse button that toggles color_bypass live (A/B compare against vanilla without opening the menu): a key name of the bind_ lines below, or none; while it is set it presses no button. |
| Compare without effects button | [`effects_bypass_pad`](../../totk.ini.example) | choice | none | Key or mouse button (a key name of the bind_ lines below, or none) and gamepad button or + combo that switch every picture effect of the port off, and at the next press back on with the settings as they were: a before/after look at colour, anti-aliasing, lighting, shadows, reflections, ray tracing, blur and the no-cel look together. |
| Compare without effects key | [`effects_bypass_key`](../../totk.ini.example) | key | none | Key or mouse button (a key name of the bind_ lines below, or none) and gamepad button or + combo that switch every picture effect of the port off, and at the next press back on with the settings as they were: a before/after look at colour, anti-aliasing, lighting, shadows, reflections, ray tracing, blur and the no-cel look together. |
| 30 FPS panic cap button | [`fps_panic_pad`](../../totk.ini.example) | choice | none | 30 FPS panic cap hotkey and gamepad combo: temporarily caps the frame rate to 30 fps for finicky physics moments and restores the previous cap on a second press. |
| 30 FPS panic cap key | [`fps_panic_key`](../../totk.ini.example) | key | none | 30 FPS panic cap hotkey and gamepad combo: temporarily caps the frame rate to 30 fps for finicky physics moments and restores the previous cap on a second press. |
| Quick save key | [`quicksave_key`](../settings.md#input) | key | f6 | The keys of quick save and quick load: a key name of the bind_ lines below (f2-f7 f9 f12, letters, mouse buttons, ...) or none; the Keybinds tab sets them by pressing the key. |
| Quick load key | [`quickload_key`](../settings.md#input) | key | f7 | The keys of quick save and quick load: a key name of the bind_ lines below (f2-f7 f9 f12, letters, mouse buttons, ...) or none; the Keybinds tab sets them by pressing the key. |
| Cursor key | [`cursor_key`](../../totk.ini.example) | key | f9 | The key that frees the mouse cursor while the game keeps the keyboard and the gamepad, without opening the settings menu: press it again, or click in the window, to capture the mouse again. |
| Walk key | [`walk_key`](../../totk.ini.example) | choice | none | The keyboard's sticks are all or nothing, so the game only sees a full tilt from them; while this key is held the keyboard-driven stick values shrink and the keyboard can walk instead of run. |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
