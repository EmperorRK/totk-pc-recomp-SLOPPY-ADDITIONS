# Free camera tab

This tab sits in the **Camera** group of the left rail; **F1** opens the menu.

[← previous tab](camera.md) · [All tabs](../settings-menu.md) · [next tab →](controls.md)

![Free camera tab](../images/tabs/free-camera.png)

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| Roll / Dutch angle | [`freecam_roll`](../../totk.ini.example#L708) | slider |  | -180 to 180 deg Dutch angle (Q/E or D-pad L/R live) |
| Live FOV override | [`freecam_fov`](../../totk.ini.example#L709) | slider |  | 0 = game default, 15 to 120 deg vertical FOV (Mouse Wheel or D-pad U/D live) |
| Hide game HUD | [`freecam_hide_hud`](../../totk.ini.example#L715) | choice |  | off, freecam, always (F1 menu stays visible) |
| Orbit mode | [`freecam_orbit`](../../totk.ini.example#L714) | on/off |  | 0 or 1 (orbit around Link / anchor) |
| Smoothing / inertia | [`freecam_smooth`](../../totk.ini.example#L710) | slider |  | 0 to 95 % exponential smoothing / inertia |
| Move speed scale | [`freecam_move_speed`](../../totk.ini.example#L711) | slider |  | 10 to 500 % flight speed multiplier |
| Turn speed scale | [`freecam_turn_speed`](../../totk.ini.example#L712) | slider |  | 10 to 300 % rotation speed multiplier |
| Invert pitch | [`freecam_invert_y`](../../totk.ini.example#L713) | on/off |  | 0 or 1 |
| Slow-motion speed | [`freecam_time_scale`](../../totk.ini.example#L716) | slider |  | 15 to 200 % safe slow-mo (clamped >= 1/240 s for Havok safety) |
| Slow-motion scope | [`freecam_time_scope`](../../totk.ini.example#L717) | choice |  | freecam, always |
| Spline duration | [`freecam_path_duration`](../../totk.ini.example#L718) | slider |  | 2 to 120 s Catmull-Rom spline duration (freecam-paths/*.path) |
| Loop spline path | [`freecam_path_loop`](../../totk.ini.example#L719) | on/off |  | 0 or 1 |
| Ease in / out | [`freecam_path_ease`](../../totk.ini.example#L720) | on/off |  | 0 or 1 |
| Photo-Mode Depth of Field | [`dof_enable`](../../totk.ini.example#L721) | choice |  | off, freecam, always (pre-tonemap HDR Bokeh Depth of Field) |
| Focus mode | [`dof_focus_mode`](../../totk.ini.example#L722) | choice |  | auto (center auto-focus), manual |
| Focus distance | [`dof_focus_dist`](../../totk.ini.example#L723) | slider |  | 0.5 to 200 m |
| Aperture (f-stop) | [`dof_aperture`](../../totk.ini.example#L724) | slider |  | 1.4 to 16.0 (f-stop) |
| Max blur radius | [`dof_max_blur`](../../totk.ini.example#L725) | slider |  | 4 to 32 px |
| Near-field blur | [`dof_near_blur`](../../totk.ini.example#L726) | slider |  | 0 to 100 % |
| Bokeh highlight gain | [`dof_bokeh_gain`](../../totk.ini.example#L727) | slider |  | 0 to 100 % |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
