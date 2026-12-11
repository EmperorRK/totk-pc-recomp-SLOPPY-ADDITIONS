# Free camera tab

This tab sits in the **Camera** group of the left rail; **F1** opens the menu.

[← previous tab](camera.md) · [All tabs](../settings-menu.md) · [next tab →](controls.md)

![Free camera tab](../images/tabs/free-camera.png)

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| Free camera | [`freecam_patch`](../settings.md#freecam_patch) | on/off | 0 | Free camera (game 1.2.1 and 1.4.3): 1 puts its hook in the game's camera update; 0, the default, runs the game's camera code as shipped and the combo and key below do nothing. |
| First person | [`first_person`](../../totk.ini.example#L752) | on/off | 0 | First person (1 = on, live; game 1.2.1 and 1.4.3): the game's camera moves to Link's head and keeps its own controls, so the stick and the mouse look around and Link walks where you look. |
| First-person eye height | [`first_person_height`](../../totk.ini.example#L754) | slider | 10 | First-person eye height: cm above the point the game's camera circles on Link (-100 to 100). |
| First-person eye forward | [`first_person_forward`](../../totk.ini.example#L756) | slider | 15 | First-person eye forward: cm ahead of that point, toward where the camera looks (-100 to 100). |
| Roll / Dutch angle | [`freecam_roll`](../../totk.ini.example#L780) | slider |  | -180 to 180 deg Dutch angle (Q/E or D-pad L/R live) |
| Live FOV override | [`freecam_fov`](../../totk.ini.example#L781) | slider |  | 0 = game default, 15 to 120 deg vertical FOV (Mouse Wheel or D-pad U/D live) |
| Hide game HUD | [`freecam_hide_hud`](../../totk.ini.example#L787) | choice |  | off, freecam, always (F1 menu stays visible) |
| Hide HUD with free camera | [`hud_toggle_auto`](../../totk.ini.example#L778) | on/off | 1 | Hide the game HUD automatically while the free camera is on, and show it again when it leaves, so a clean shot needs no key at all. |
| Orbit mode | [`freecam_orbit`](../../totk.ini.example#L786) | on/off |  | 0 or 1 (orbit around Link / anchor) |
| Smoothing / inertia | [`freecam_smooth`](../../totk.ini.example#L782) | slider |  | 0 to 95 % exponential smoothing / inertia |
| Move speed scale | [`freecam_move_speed`](../../totk.ini.example#L783) | slider |  | 10 to 500 % flight speed multiplier |
| Turn speed scale | [`freecam_turn_speed`](../../totk.ini.example#L784) | slider |  | 10 to 300 % rotation speed multiplier |
| Invert pitch | [`freecam_invert_y`](../../totk.ini.example#L785) | on/off |  | 0 or 1 |
| Slow-motion speed | [`freecam_time_scale`](../../totk.ini.example#L788) | slider |  | 15 to 200 % safe slow-mo (clamped >= 1/240 s for Havok safety) |
| Slow-motion scope | [`freecam_time_scope`](../../totk.ini.example#L789) | choice |  | freecam, always |
| Spline duration | [`freecam_path_duration`](../../totk.ini.example#L790) | slider |  | 2 to 120 s Catmull-Rom spline duration (freecam-paths/*.path) |
| Loop spline path | [`freecam_path_loop`](../../totk.ini.example#L791) | on/off |  | 0 or 1 |
| Ease in / out | [`freecam_path_ease`](../../totk.ini.example#L792) | on/off |  | 0 or 1 |
| Photo-Mode Depth of Field | [`dof_enable`](../../totk.ini.example#L793) | choice |  | off, freecam, always (pre-tonemap HDR Bokeh Depth of Field) |
| Focus mode | [`dof_focus_mode`](../../totk.ini.example#L794) | choice |  | auto (center auto-focus), manual |
| Focus distance | [`dof_focus_dist`](../../totk.ini.example#L795) | slider |  | 0.5 to 200 m |
| Aperture (f-stop) | [`dof_aperture`](../../totk.ini.example#L796) | slider |  | 1.4 to 16.0 (f-stop) |
| Max blur radius | [`dof_max_blur`](../../totk.ini.example#L797) | slider |  | 4 to 32 px |
| Near-field blur | [`dof_near_blur`](../../totk.ini.example#L798) | slider |  | 0 to 100 % |
| Bokeh highlight gain | [`dof_bokeh_gain`](../../totk.ini.example#L799) | slider |  | 0 to 100 % |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
