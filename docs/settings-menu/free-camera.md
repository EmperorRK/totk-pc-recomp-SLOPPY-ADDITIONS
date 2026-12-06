# Free camera tab

This tab sits in the **Camera** group of the left rail; **F1** opens the menu.

[← previous tab](camera.md) · [All tabs](../settings-menu.md) · [next tab →](controls.md)

| Row | ini key | Control | Default |
|---|---|---|---|
| Roll / Dutch angle | `freecam_roll` | slider |  |
| Live FOV override | `freecam_fov` | slider |  |
| Hide game HUD | `freecam_hide_hud` | choice |  |
| Orbit mode | `freecam_orbit` | on/off |  |
| Smoothing / inertia | `freecam_smooth` | slider |  |
| Move speed scale | `freecam_move_speed` | slider |  |
| Turn speed scale | `freecam_turn_speed` | slider |  |
| Invert pitch | `freecam_invert_y` | on/off |  |
| Slow-motion speed | `freecam_time_scale` | slider |  |
| Slow-motion scope | `freecam_time_scope` | choice |  |
| Spline duration | `freecam_path_duration` | slider |  |
| Loop spline path | `freecam_path_loop` | on/off |  |
| Ease in / out | `freecam_path_ease` | on/off |  |
| Photo-Mode Depth of Field | `dof_enable` | choice |  |
| Focus mode | `dof_focus_mode` | choice |  |
| Focus distance | `dof_focus_dist` | slider |  |
| Aperture (f-stop) | `dof_aperture` | slider |  |
| Max blur radius | `dof_max_blur` | slider |  |
| Near-field blur | `dof_near_blur` | slider |  |
| Bokeh highlight gain | `dof_bokeh_gain` | slider |  |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
