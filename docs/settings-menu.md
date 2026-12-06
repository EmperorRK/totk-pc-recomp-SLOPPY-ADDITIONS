# The settings menu, as text

The port's settings live in an in-game menu (**F1**). This page is that menu written out: the same tabs, the same
rows in the same order, and the ini key each row writes. It is generated from the source that builds the menu —
`runtime/ui/menu.cpp` for the order, `runtime/ui_text.c` for the labels, `totk.ini.example` for the recorded
defaults — by `tools/menu_map.py`. The only pictures of it are [`images/menu-lighting.png`](images/menu-lighting.png)
and [`images/menu-cheats.png`](images/menu-cheats.png): the overlay alone, shot with `menu_test` before the game
drew its first frame, so no game picture is in them.

A row changes nothing until the menu closes; some rows only take effect after a restart, which the row itself says.
Every key is documented in [`settings.md`](settings.md), including the ones this menu does not show.

## The window

```
+--------------------------------------------------------------------------------------+
|  Settings                                                       [ language v ]        |
|                                                                                      |
|  +--------------------+  +-----------------------------------------+  +-----------+  |
|  | Graphics           |  | Installed mods                          |  | The row   |  |
|  |  Screen            |  |  <mod name>                     On/Off  |  | under the |  |
|  |  Lighting          |  |  Rebuild the game now                   |  | cursor,   |  |
|  |  Anti-aliasing     |  |  Open mods folder                       |  | in full.  |  |
|  |  Color             |  |                                         |  |           |  |
|  | Camera             |  | Built into the port                     |  |           |  |
|  |  Camera            |  |  60 FPS patch                     60 FPS |  |           |  |
|  |  Free camera       |  |  Resolution patch             1920x1080 |  |           |  |
|  | System             |  |  ...                                    |  |           |  |
|  |  Controls          |  +-----------------------------------------+  +-----------+  |
|  |  Sound             |                                                              |
|  |  General           |                                                              |
|  |  Advanced          |                                                              |
|  | Extras             |                                                              |
|  |  Amiibo            |                                                              |
|  |  Mods              |                                                              |
|  |  Cheats            |                                                              |
|  |  Quality of life   |                                     [ Quit game ] [ Continue ]|
|  +--------------------+                                                             |
+--------------------------------------------------------------------------------------+
```

The left rail is the tab list, the middle the tab's rows, the right pane the description of the row under the
cursor. `L`/`R` or `Q`/`E` change tab, the arrows and the stick move between rows, left/right steps a value, hold to
speed up, `Esc` or `F1` closes.

## Tabs

| Group | Tabs |
|---|---|
| Graphics | Screen · Lighting · Anti-aliasing · Color |
| Camera | Camera · Free camera |
| System | Controls · Sound · General · Advanced |
| Extras | Amiibo · Mods · Cheats · Quality of life |

14 tabs, 193 setting rows. The Cheats tab shows the cheats of the installed cheat file and the Mods tab the installed
mods, so both depend on what is installed rather than on the source.

## Screen

| Row | ini key | Control | Default |
|---|---|---|---|
| Fullscreen | `fullscreen` | on/off | 0 |
| Window Size | `window_size` | choice | 1920x1080 |
| Presentation | `vk_present` | choice | mailbox |
| Graphics Card | `gpu_index` | choice | 0 |
| Performance overlay | `perf_overlay` | choice | off |
| Profiler view | `profiler_view` | choice | both |
| **Picture** | | | |
| Output Resolution | `output_res` | choice | 1920x1080 |
| Hud Width | `hud_width` | choice | full |
| Render Scale | `render_scale` | choice | game |
| Dynamic resolution | `dynamic_res` | on/off | 1 |
| Scaling to the window | `upscaler` | choice | fsr |
| FSR sharpness | `sharpness` | slider | 80 |
| Picture shape | `aspect` | choice | fit |
| Movie shape | `movie_aspect` | choice | keep |
| Texture filtering | `aniso` | choice | game |
| Grass Range | `grass_range` | choice | 100 |
| Texture LOD bias | `lod_bias` | choice | 0 |
| Steady detail under load | `lod_steady` | on/off | 0 |
| Upscaling mode | `dlss` | choice | dlaa |
| FSR sharpness | `fsr_sharpness` | slider | 80 |
| DLSS model | `dlss_preset` | choice | default |
| DLSS character trails | `dlss_char_mask` | choice | 65 |
| Fixed DLSS exposure | `dlss_fixed_exposure` | on/off | 0 |
| Particles after DLAA | `dlaa_effects_after` | on/off | 0 |
| Low Latency | `reflex` | choice | off |

## Lighting

| Row | ini key | Control | Default |
|---|---|---|---|
| Shadow Resolution | `shadow_res` | choice | game |
| Shadow Scale | `shadow_scale` | choice | 1 |
| Shadow Range | `shadow_range` | choice | 100 |
| Soft shadows | `pcss` | slider | 0 |
| Contact shadows | `contact_shadows` | slider | 0 |
| Ambient occlusion (XeGTAO) | `gtao_quality` | choice |  |
| GTAO strength | `gtao_strength` | slider |  |
| GTAO world radius | `gtao_radius` | slider |  |
| Screen-space reflections (SSR) | `ssr_quality` | choice |  |
| SSR strength | `ssr_strength` | slider |  |
| Screen-space GI (SSGI) | `ssgi_quality` | choice |  |
| SSGI bounce intensity | `ssgi_bounce` | slider |  |
| Hardware ray tracing (Exp.) | `hwrt` | choice |  |
| Hardware RT strength | `hwrt_strength` | slider |  |
| RT shadow softness | `hwrt_softness` | slider |  |
| RT world static cache | `rt_static_cache` | on/off |  |
| Hardware ray tracing (Exp.) | `hwrt` | choice |  |
| Cel shading | `cel_shading` | on/off | 1 |

## Anti-aliasing

| Row | ini key | Control | Default |
|---|---|---|---|
| Game anti-aliasing (FXAA) | `fxaa` | on/off | 1 |
| Anti-aliasing (SMAA) | `smaa` | choice |  |
| Hardware MSAA | `msaa` | choice |  |
| Hardware MSAA | `msaa` | choice |  |
| MSAA shading mode | `msaa_shading` | choice |  |
| Downscale filter (SSAA) | `downscaler` | choice |  |

## Color

| Row | ini key | Control | Default |
|---|---|---|---|
| Bypass grade (A/B) | `color_bypass` | on/off | 0 |
| Color profile | `color_preset` | choice | default |
| Tonemap curve | `color_curve` | choice |  |
| Use game's built-in color grade | `color_game_grade` | on/off |  |
| Exposure (scene) | `color_sdr_exposure` | slider |  |
| Temperature (scene) | `color_sdr_scene_temp` | slider |  |
| Tint (scene) | `color_sdr_scene_tint` | slider |  |
| Exposure (scene) | `color_hdr_exposure` | slider |  |
| Temperature (scene) | `color_hdr_temp` | slider |  |
| Tint (scene) | `color_hdr_tint` | slider |  |
| Black point | `color_sdr_black` | slider |  |
| White point | `color_sdr_white` | slider |  |
| Contrast | `color_sdr_contrast` | slider |  |
| Contrast pivot | `color_sdr_pivot` | slider |  |
| Shadows | `color_sdr_shadows` | slider |  |
| Highlights | `color_sdr_highlights` | slider |  |
| S-curve | `color_sdr_scurve` | slider |  |
| Gamma | `color_sdr_gamma` | slider |  |
| Brightness | `color_sdr_brightness` | slider |  |
| Contrast | `color_hdr_contrast` | slider |  |
| Contrast pivot | `color_hdr_pivot` | slider |  |
| Gamma | `color_hdr_gamma` | slider |  |
| Saturation | `color_sdr_saturation` | slider |  |
| Vibrance | `color_sdr_vibrance` | slider |  |
| Hue shift | `color_sdr_hue` | slider |  |
| Temperature (trim) | `color_sdr_temp` | slider |  |
| Tint (trim) | `color_sdr_tint` | slider |  |
| Red gain | `color_sdr_gain_r` | slider |  |
| Green gain | `color_sdr_gain_g` | slider |  |
| Blue gain | `color_sdr_gain_b` | slider |  |
| Monochrome | `color_sdr_mono` | on/off |  |
| Saturation | `color_hdr_saturation` | slider |  |
| Vibrance | `color_hdr_vibrance` | slider |  |
| Hue shift | `color_hdr_hue` | slider |  |
| Red gain | `color_hdr_gain_r` | slider |  |
| Green gain | `color_hdr_gain_g` | slider |  |
| Blue gain | `color_hdr_gain_b` | slider |  |
| Monochrome | `color_hdr_mono` | on/off |  |
| 3D LUT (.cube) | `color_lut` | choice |  |
| LUT strength | `color_lut_strength` | slider |  |
| LUT interpolation | `color_lut_interp` | choice |  |
| Clarity | `color_clarity` | slider |  |
| Clarity radius | `color_clarity_radius` | slider |  |
| Clarity threshold | `color_clarity_thresh` | slider |  |
| SDR output depth | `color_output_depth` | choice |  |
| Output dither | `color_dither` | choice |  |
| HDR output | `hdr` | on/off | 0 |
| Peak brightness | `hdr_peak_nits` | slider | 1000 |
| Game brightness | `hdr_game_nits` | slider | 203 |
| HUD and menu brightness | `hdr_ui_nits` | slider | 203 |
| Highlight hue correction | `hdr_hue` | slider | 70 |

## Camera

| Row | ini key | Control | Default |
|---|---|---|---|
| Field of view | `fov` | slider | 100 |
| Keep the 16:9 width | `vert_plus` | on/off | 0 |

## Free camera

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

## Controls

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
| Quick save and load | `quicksave` | on/off | 0 |
| Quicksave Keys | `quicksave_key` | row | f6 |
| Walk Key | `walk_key` | choice | lshift |
| Walk scale | `walk_scale` | slider | 0.51 |
| **Analog sticks** | | | |
| Left stick dead zone | `lstick_deadzone` | slider | 8 |
| Right stick dead zone | `rstick_deadzone` | slider | 8 |
| Stick camera speed | `stick_sens` | slider | 1 |

## Sound

| Row | ini key | Control | Default |
|---|---|---|---|
| Volume | `volume` | slider | 100 |
| Music volume | `volume_music` | slider | 100 |
| SFX volume | `volume_sfx` | slider | 100 |
| Voice volume | `volume_voice` | slider | 100 |
| Speakers | `audio_channels` | choice | stereo |
| Audio Device | `audio_device` | choice | default |

## General

| Row | ini key | Control | Default |
|---|---|---|---|
| Fps Limit | `fps_limit` | choice | 60 |
| Frame generation | `frame_gen` | choice | off |
| Frame queue | `frame_queue` | on/off | 0 |
| Console mode | `operation_mode` | choice | docked |
| Keep running out of focus | `assume_focus` | on/off | 1 |
| Link coordinates | `coords` | on/off | off |
| Game Lang | `lang` | choice | en-US |
| Menu language | `menu_lang` | choice | en |
| Discord Rich Presence | `discord_rpc` | on/off | 0 |

## Advanced

| Row | ini key | Control | Default |
|---|---|---|---|
| **Scheduling** | | | |
| Virtual core preemption | `async_preempt` | choice | 1 |
| Quick core hand-over | `host_checkpoint` | on/off | 1 |
| One frame ahead of the GPU | `sync_ahead` | on/off | 1 |
| GPU frame prep on its own thread | `replay_async` | on/off | 0 |
| Replay Workers | `replay_workers` | choice | 0 |
| 1 ms Windows timer | `timer_1ms` | on/off | 1 |
| **Shaders and pipelines** | | | |
| Waiting draw handling | `pipe_wait` | choice | default |
| Draws skipped while a pipeline builds | `pipe_skip` | choice | fullscreen |
| Stage library prebuild | `lib_prebuild` | on/off | 1 |
| Pipeline prebuild | `pipe_prebuild` | on/off | 1 |
| Graphics pipeline library | `gpl` | on/off | 1 |
| **Textures and memory** | | | |
| ASTC texture decoding | `astc` | choice | auto |
| GPU memory mode | `memory` | choice | auto |
| Texture aliasing | `tex_alias` | on/off | 1 |
| Texture memory limit | `tex_vram_pressure` | slider |  |
| Compress ASTC to BC3 | `astc_bc` | choice | 1 |
| **Render fixes** | | | |
| LOD guard | `lod_guard` | on/off | 1 |
| Constant buffer fix | `fix_c0` | on/off | 1 |
| Zero new GPU memory | `fix_zero` | on/off | 1 |
| Skip repeated binds | `bind_skip` | on/off | 1 |
| Shader memo | `shader_memo` | on/off | 1 |
| Pipeline memo | `pipe_memo` | on/off | 1 |
| Texture binding memo | `tex_memo` | on/off | 1 |
| Descriptor templates | `desc_template` | on/off | 1 |
| Skip repeated push constants | `push_skip` | on/off | 1 |
| Early GPU submission | `split_draws` | slider | 64 |
| **Vulkan** | | | |
| Validation layer | `vk_validation` | on/off | 0 |
| Dynamic vertex state | `vk_dyn_vertex` | choice | 1 |
| Dynamic alpha to coverage | `vk_dyn_a2c` | choice | 1 |
| Pin subgroup size | `vk_subgroup_pin` | on/off | 1 |
| **Diagnostics** | | | |
| Flight recorder | `flight` | on/off | 0 |
| Freeze threshold (ms) | `flight_spike_ms` | slider | 100 |
| GPU pass marks | `pass_crumbs` | choice | 1 |

## Amiibo

_This tab's rows are built at run time (a list of mods or cheats), so there are none in the source._

## Mods

| Row | ini key | Control | Default |
|---|---|---|---|
| **Installed mods** | | | |

## Cheats

_This tab's rows are built at run time (a list of mods or cheats), so there are none in the source._

## Quality of life

| Row | ini key | Control | Default |
|---|---|---|---|
| Ultrahand part unlimited | `ultrahand_parts` | on/off | 1 |
| Durability numbers | `durability_numbers` | on/off | 0 |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails if this page is stale.
