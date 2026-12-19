# Camera & photo tab

This tab sits in the **Play** group of the left rail; **F1** opens the menu.

[← previous tab](gameplay--saves.md) · [All tabs](../settings-menu.md) · [next tab →](controls.md)

![Camera & photo tab](../images/tabs/camera--photo.png)

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| **Game camera** | | | | |
| Field of view | [`fov`](../../totk.ini.example#L370) | slider | 100 | Field of view, in percent of the game's own: 70 to 140, 100 (the default) leaves the camera as it is. |
| Keep the 16:9 width | [`vert_plus`](../../totk.ini.example#L375) | on/off | 0 | Vert+ at a game resolution narrower than 16:9 (16:10, 3:2, 4:3): 1 widens the camera's vertical view so the picture shows as much of the world at the sides as 16:9 does, and more above and below. |
| Keep your character visible near the camera | [`keep_player_visible`](../../totk.ini.example#L380) | on/off | 0 | Keep your character visible near the camera: 0 (the game fades the character out when the camera comes close) or 1 (it stays visible; the camera may show the inside of the model). |
| **First person** | | | | |
| First-person camera | [`first_person`](../../totk.ini.example#L1313) | on/off | 0 | First-person camera (game 1.2.1 and 1.4.3): mounts the camera on Link's live Head bone while roaming, riding, climbing, swimming, gliding or locking on, and yields automatically for bow aim, scope, dialogue, menus and cutscenes. |
| First-person FOV | [`first_person_fov`](../../totk.ini.example#L1315) | slider | 75 | First-person vertical field of view in degrees (45..115; 0 keeps the game's own FOV). |
| Eye height offset | [`first_person_height`](../../totk.ini.example#L1317) | slider | 8 | First-person eye height offset from Link's Head bone in cm (-40..40). |
| Eye forward offset | [`first_person_forward`](../../totk.ini.example#L1320) | slider | 10 | First-person eye forward offset along the horizontal view direction in cm (-25..40); looking down adds up to 15 cm so the view clears the chest. |
| Hide Link in first person | [`first_person_hide_player`](../../totk.ini.example#L1322) | on/off | 1 | Hide Link via the engine's camera-proximity hide while first person is active. |
| View direction | [`first_person_view`](../../totk.ini.example#L1330) | choice | camera | Where the first-person view points: camera, facing or head. |
| Follow smoothing | [`first_person_follow_ms`](../../totk.ini.example#L1333) | slider | 600 | With first_person_view = facing: how gently the view catches up with Link's facing, in milliseconds (100..3000; lower turns faster). |
| **Inventory camera** | | | | |
| Inventory camera | [`inv_cam`](../../totk.ini.example#L1345) | on/off | 0 | Inventory camera (game 1.2.1 and 1.4.3): frames the inventory's Link by the item under the cursor: the middle of the weapon, bow or shield he holds or carries, or the place of the armour piece (head, upper body or legs). |
| Camera glide time | [`inv_cam_transition_ms`](../../totk.ini.example#L1347) | slider | 350 | Time a change of shot takes, in milliseconds (0 cuts at once). |
| Show item after | [`inv_cam_hover_delay`](../../totk.ini.example#L1351) | slider | 10 | Seconds an item stays under the cursor before the camera shows it (0: only on L3). |
| Show items at once | [`inv_cam_auto`](../../totk.ini.example#L1349) | on/off | 0 | Show the item's shot as soon as the cursor reaches it, without L3 or the delay. |
| **Free camera** | | | | |
| Free camera | [`freecam_patch`](../settings.md#freecam_patch) | on/off | 0 | Free camera (game 1.2.1 and 1.4.3): 1 puts its hook in the game's camera update; 0, the default, runs the game's camera code as shipped and the combo and key below do nothing. |
| **Lens and framing** | | | | |
| Roll / Dutch angle | [`freecam_roll`](../../totk.ini.example#L1035) | slider | 0 | -180 to 180 deg Dutch angle (D-pad L/R live, keys 1/3) |
| Live FOV override | [`freecam_fov`](../../totk.ini.example#L1036) | slider | 0 | 0 = game default, 15 to 120 deg vertical FOV (Mouse Wheel or D-pad U/D live) |
| Hide game HUD | [`freecam_hide_hud`](../../totk.ini.example#L1042) | choice | off | off, freecam, always (F1 menu stays visible) |
| Hide HUD with free camera | [`hud_toggle_auto`](../../totk.ini.example#L1033) | on/off | 1 | Hide the game HUD automatically while the free camera is on, and show it again when it leaves, so a clean shot needs no key at all. |
| **Flight** | | | | |
| Orbit mode | [`freecam_orbit`](../../totk.ini.example#L1041) | on/off | 0 | 0 or 1 (orbit around Link / anchor) |
| Smoothing / inertia | [`freecam_smooth`](../../totk.ini.example#L1037) | slider | 35 | 0 to 95 % exponential smoothing / inertia |
| Move speed scale | [`freecam_move_speed`](../../totk.ini.example#L1038) | slider | 100 | 10 to 500 % flight speed multiplier |
| Turn speed scale | [`freecam_turn_speed`](../../totk.ini.example#L1039) | slider | 100 | 10 to 300 % rotation speed multiplier |
| Invert pitch | [`freecam_invert_y`](../../totk.ini.example#L1040) | on/off | 0 | 0 or 1 |
| **Time scale** | | | | |
| Slow-motion speed | [`freecam_time_scale`](../../totk.ini.example#L1043) | slider | 100 | 15 to 200 % safe slow-mo (clamped >= 1/240 s for Havok safety) |
| Slow-motion scope | [`freecam_time_scope`](../../totk.ini.example#L1044) | choice | freecam | freecam, always |
| **Camera paths** | | | | |
| Spline duration | [`freecam_path_duration`](../../totk.ini.example#L1045) | slider | 10 | 2 to 120 s Catmull-Rom spline duration (freecam-paths/*.path) |
| Loop spline path | [`freecam_path_loop`](../../totk.ini.example#L1046) | on/off | 0 | 0 or 1 |
| Ease in / out | [`freecam_path_ease`](../../totk.ini.example#L1047) | on/off | 1 | 0 or 1 |
| **Depth of field** | | | | |
| Photo-Mode Depth of Field | [`dof_enable`](../../totk.ini.example#L1048) | choice | off | off, freecam, always (pre-tonemap HDR Bokeh Depth of Field) |
| Focus mode | [`dof_focus_mode`](../../totk.ini.example#L1049) | choice | auto | auto (center auto-focus), manual |
| Focus distance | [`dof_focus_dist`](../../totk.ini.example#L1050) | slider | 8 | 0.5 to 200 m |
| Aperture (f-stop) | [`dof_aperture`](../../totk.ini.example#L1051) | slider | 2.8 | 1.4 to 16.0 (f-stop) |
| Max blur radius | [`dof_max_blur`](../../totk.ini.example#L1052) | slider | 16 | 4 to 32 px |
| Near-field blur | [`dof_near_blur`](../../totk.ini.example#L1053) | slider | 100 | 0 to 100 % |
| Bokeh highlight gain | [`dof_bokeh_gain`](../../totk.ini.example#L1054) | slider | 35 | 0 to 100 % |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
