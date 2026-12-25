# Camera tab

**F1** opens the menu. A row marked ↳ belongs to the setting above it and shows only while that one is on.

[← previous tab](controls.md) · [All tabs](../settings-menu.md) · [next tab →](mods.md)

## Game camera

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| Field of view | [`fov`](../../totk.ini.example#L400) | slider | 100 | Field of view, in percent of the game's own: 70 to 140, 100 (the default) leaves the camera as it is. |
| Keep the 16:9 width | [`vert_plus`](../../totk.ini.example#L405) | on/off | 0 | Vert+ at a game resolution narrower than 16:9 (16:10, 3:2, 4:3): 1 widens the camera's vertical view so the picture shows as much of the world at the sides as 16:9 does, and more above and below. |
| Keep your character visible near the camera | [`keep_player_visible`](../../totk.ini.example#L410) | on/off | 0 | Keep your character visible near the camera: 0 (the game fades the character out when the camera comes close) or 1 (it stays visible; the camera may show the inside of the model). |
| Camera speed left and right | [`cam_speed_x`](../../totk.ini.example#L1132) | slider | 1 | Camera speed of one axis (0.1 to 3), for the stick and the mouse, on top of stick_sens and mouse_sens: left and right, up and down. |
| Camera speed up and down | [`cam_speed_y`](../../totk.ini.example#L1133) | slider | 1 | Camera speed of one axis (0.1 to 3), for the stick and the mouse, on top of stick_sens and mouse_sens: left and right, up and down. |
| **Camera while this menu is open** | | | | |
| Show Link beside the menu | [`menu_cam`](../../totk.ini.example#L415) | on/off | 0 | Settings menu camera: while the F1 menu is open in play, the camera moves in front of Link and shows him beside the menu, and goes back when the menu closes. |
| ↳ Sideways | [`menu_cam_side`](../../totk.ini.example#L416) | slider | 0.5 | Settings menu camera: while the F1 menu is open in play, the camera moves in front of Link and shows him beside the menu, and goes back when the menu closes. |
| ↳ Camera height | [`menu_cam_height`](../../totk.ini.example#L417) | slider | 0 | Settings menu camera: while the F1 menu is open in play, the camera moves in front of Link and shows him beside the menu, and goes back when the menu closes. |
| ↳ Distance | [`menu_cam_distance`](../../totk.ini.example#L418) | slider | 2.3 | Settings menu camera: while the F1 menu is open in play, the camera moves in front of Link and shows him beside the menu, and goes back when the menu closes. |
| ↳ Field of view | [`menu_cam_fov`](../../totk.ini.example#L419) | slider | 30 | Settings menu camera: while the F1 menu is open in play, the camera moves in front of Link and shows him beside the menu, and goes back when the menu closes. |
| ↳ Background blur | [`menu_cam_blur`](../../totk.ini.example#L420) | slider | 0 | Settings menu camera: while the F1 menu is open in play, the camera moves in front of Link and shows him beside the menu, and goes back when the menu closes. |
| ↳ Hide the game's HUD | [`menu_cam_hide_hud`](../../totk.ini.example#L421) | on/off | 1 | Settings menu camera: while the F1 menu is open in play, the camera moves in front of Link and shows him beside the menu, and goes back when the menu closes. |
| **First person** | | | | |
| First-person camera | [`first_person`](../../totk.ini.example#L1725) | on/off | 0 | First-person camera (game 1.2.1 and 1.4.3): mounts the camera on Link's live Head bone while roaming, riding, climbing, swimming, gliding or locking on, and yields automatically for bow aim, scope, dialogue, menus and cutscenes. |
| ↳ First-person FOV | [`first_person_fov`](../../totk.ini.example#L1727) | slider | 75 | First-person vertical field of view in degrees (45..115; 0 keeps the game's own FOV). |
| ↳ Eye height offset | [`first_person_height`](../../totk.ini.example#L1729) | slider | 8 | First-person eye height offset from Link's Head bone in cm (-40..40). |
| ↳ Eye forward offset | [`first_person_forward`](../../totk.ini.example#L1732) | slider | 10 | First-person eye forward offset along the horizontal view direction in cm (-25..40); looking down adds up to 15 cm so the view clears the chest. |
| ↳ Hide Link in first person | [`first_person_hide_player`](../../totk.ini.example#L1734) | on/off | 1 | Hide Link via the engine's camera-proximity hide while first person is active. |
| ↳ View direction | [`first_person_view`](../../totk.ini.example#L1742) | choice | camera | Where the first-person view points: camera, facing or head. |
| ↳ Follow smoothing | [`first_person_follow_ms`](../../totk.ini.example#L1745) | slider | 600 | With first_person_view = facing: how gently the view catches up with Link's facing, in milliseconds (100..3000; lower turns faster). |

## Free camera

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| Free camera | [`freecam_patch`](../settings.md#freecam_patch) | on/off | 0 | Free camera (game 1.2.1 and 1.4.3): 1 puts its hook in the game's camera update; 0, the default, runs the game's camera code as shipped and the combo and key below do nothing. |
| Pause the world with free camera | [`freecam_pause`](../../totk.ini.example#L1328) | on/off | 0 | 1: the world pauses by itself when the free camera starts to fly, and goes on when the view is locked or the free camera is left. |
| Hide game HUD | [`freecam_hide_hud`](../../totk.ini.example#L1346) | choice | off | off, freecam, always (F1 menu stays visible) |
| Hide HUD with free camera | [`hud_toggle_auto`](../../totk.ini.example#L1324) | on/off | 1 | Hide the game HUD automatically while the free camera is on, and show it again when it leaves, so a clean shot needs no key at all. |
| Framing guides | [`freecam_guides`](../../totk.ini.example#L1344) | choice | off | off, thirds, golden, cross: framing lines in flight, never in the photo |
| Flight readout | [`freecam_readout`](../../totk.ini.example#L1359) | on/off | 0 | 1 = speed, zoom, tilt, height and distance in flight, never in the photo |
| **Lens** | | | | |
| Field of view | [`freecam_fov`](../../totk.ini.example#L1331) | slider | 0 | 0 = game default, 15 to 120 deg vertical FOV (Mouse Wheel or D-pad U/D live) |
| Roll | [`freecam_roll`](../../totk.ini.example#L1330) | slider | 0 | -180 to 180 deg Dutch angle (D-pad L/R live, keys 1/3) |
| Dolly zoom | [`freecam_dolly_zoom`](../../totk.ini.example#L1342) | on/off | 0 | 1 = zooming in flight moves the camera so Link keeps his size |
| Hand-held sway | [`freecam_sway`](../../totk.ini.example#L1343) | slider | 0 | 0 to 100 %: hand-held sway |
| **Flying** | | | | |
| Move speed scale | [`freecam_move_speed`](../../totk.ini.example#L1333) | slider | 100 | 10 to 500 % flight speed multiplier |
| Turn speed scale | [`freecam_turn_speed`](../../totk.ini.example#L1334) | slider | 100 | 10 to 300 % rotation speed multiplier |
| Smoothing / inertia | [`freecam_smooth`](../../totk.ini.example#L1332) | slider | 35 | 0 to 95 % exponential smoothing / inertia |
| Level flight | [`freecam_level_flight`](../../totk.ini.example#L1341) | on/off | 0 | 1 = forward and back keep the camera's height |
| Stop at walls and ground | [`freecam_walls`](../../totk.ini.example#L1358) | on/off | 0 | 1 = the camera slides along walls and ground, where the game has them loaded |
| Invert pitch | [`freecam_invert_y`](../../totk.ini.example#L1335) | on/off | 0 | 0 or 1 |
| **Follow Link** | | | | |
| Orbit mode | [`freecam_orbit`](../../totk.ini.example#L1336) | on/off | 0 | 0 or 1 (orbit around Link / anchor) |
| ↳ Turntable speed | [`freecam_orbit_speed`](../../totk.ini.example#L1337) | slider | 0 | -90 to 90 deg/s: in orbit mode the camera circles Link by itself (0 off) |
| Travel with Link | [`freecam_follow`](../../totk.ini.example#L1338) | on/off | 0 | 1 = the camera travels with Link and keeps its distance and angle |
| Keep aiming at Link | [`freecam_look_at`](../../totk.ini.example#L1339) | on/off | 0 | 1 = the camera keeps turning toward Link |
| Freecam aim height | [`freecam_aim_height`](../../totk.ini.example#L1357) | row | 0 | -2 to 5 m added to the point follow, aim, orbit and focus work on |
| Look at the camera | [`freecam_player_look`](../../totk.ini.example#L1340) | choice | off | off, eyes, head: the player looks at the free camera with the eyes, or turns the head too |
| **Slow motion** (closed until opened) | | | | |
| Slow-motion speed | [`freecam_time_scale`](../../totk.ini.example#L1347) | slider | 100 | 15 to 200 % safe slow-mo (clamped >= 1/240 s for Havok safety) |
| Slow-motion scope | [`freecam_time_scope`](../../totk.ini.example#L1348) | choice | freecam | freecam, always |

## Camera paths

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| Freecam path duration | [`freecam_path_duration`](../../totk.ini.example#L1349) | row | 10 | 2 to 120 s Catmull-Rom spline duration (freecam-paths/*.path) |
| Freecam path even | [`freecam_path_even`](../../totk.ini.example#L1352) | row | 1 | 1 = one speed along the whole path; 0 = the same time between any two keyframes |
| Freecam path loop | [`freecam_path_loop`](../../totk.ini.example#L1350) | row | 0 | 0 or 1 |
| Freecam path ease | [`freecam_path_ease`](../../totk.ini.example#L1351) | row | 1 | 0 or 1 |
| Freecam path end | [`freecam_path_end`](../../totk.ini.example#L1353) | row | fly | after the last keyframe: fly (yours to fly again), hold (the last frame stays), game (free camera off) |
| Freecam path lock | [`freecam_path_lock`](../../totk.ini.example#L1354) | row | off | while the path plays the camera looks at: off (as recorded), root (its root point), link |
| Freecam path draw | [`freecam_path_draw`](../../totk.ini.example#L1355) | row | 0 | 1 = the path as a line in the world while the free camera is on, never in the photo |
| Freecam path bar | [`freecam_path_bar`](../../totk.ini.example#L1356) | row | 0 | 1 = a time bar with the keyframes at the bottom of the picture |
| **Recorded flight** | | | | |
| Freecam flight smooth | [`freecam_flight_smooth`](../../totk.ini.example#L1360) | row | 0 | 0 to 2 s: evens out the replay of a recorded flight |

## Photos

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| Photo size | [`screenshot_size`](../../totk.ini.example#L1194) | choice | window | What a screenshot is: window saves the window's picture; game saves the game's own before it is fitted to the window, so an output_res above the screen's gives a photo larger than the screen. |
| Photo shape | [`screenshot_crop`](../../totk.ini.example#L1196) | choice | off | Cuts screenshots to a shape from the middle of the picture: off, square, 4x5, 9x16, 4x3 or 21x9. |
| Self-timer | [`screenshot_timer`](../../totk.ini.example#L1198) | slider | 0 | Self-timer in seconds, 0 to 10, with a countdown on screen. |
| Hide HUD for the photo | [`screenshot_hide_hud`](../../totk.ini.example#L1203) | on/off | 0 | 1 hides the game's HUD for the moment a screenshot is taken. |
| Clean photos | [`screenshot_clean`](../../totk.ini.example#L1201) | on/off | 1 | 1 leaves the port's own overlays (FPS counter, messages, the mods list) out of screenshots, except the Inventory+ screens. |
| Full-size Purah Pad photos | [`pad_photo_full`](../../totk.ini.example#L1205) | on/off | 0 | 1 also saves each photo kept in the Purah Pad's album at the game's resolution, as screenshots/<time>_pad.png. |
| Photo buttons | [`freecam_photo_buttons`](../../totk.ini.example#L1345) | on/off | 1 | in flight A takes a screenshot, Y the next LUT of color-luts/, X the next guide |
| **Depth of field** | | | | |
| Photo-Mode Depth of Field | [`dof_enable`](../../totk.ini.example#L1361) | choice | off | off, freecam, always (pre-tonemap HDR Bokeh Depth of Field) |
| ↳ Focus mode | [`dof_focus_mode`](../../totk.ini.example#L1363) | choice | auto | auto (center auto-focus), manual, link (Link, while the free camera is on) |
| ↳ Focus distance | [`dof_focus_dist`](../../totk.ini.example#L1364) | slider | 8 | 0.5 to 200 m |
| ↳ Aperture (f-stop) | [`dof_aperture`](../../totk.ini.example#L1365) | slider | 2.8 | 1.4 to 16.0 (f-stop) |
| ↳ Blur style | [`dof_style`](../../totk.ini.example#L1362) | choice | disc | disc, gaussian, hex, anamorphic, ring (bokeh blur style) |
| ↳ Max blur radius | [`dof_max_blur`](../../totk.ini.example#L1366) | slider | 16 | 4 to 32 px |
| ↳ Near-field blur | [`dof_near_blur`](../../totk.ini.example#L1367) | slider | 100 | 0 to 100 % |
| ↳ Bokeh highlight gain | [`dof_bokeh_gain`](../../totk.ini.example#L1368) | slider | 35 | 0 to 100 % |

## Poses

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| **Animation** | | | | |
| Anim loop | [`anim_loop`](../settings.md#gameplay-and-inventory) | row | 1 | Animation player (Camera tab, page Poses; game 1.2.1 and 1.4.3; docs/poses.md): Link plays one of his own animations or holds an expression, chosen on that page. |
| Anim speed | [`anim_speed`](../settings.md#gameplay-and-inventory) | row | 100 | How fast it plays, in percent of the game's own speed (10..300). |
| Anim no idle | [`anim_no_idle`](../settings.md#gameplay-and-inventory) | row | 0 | 1: Link stands still instead of yawning, stretching or shaking his hand when left alone. |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
