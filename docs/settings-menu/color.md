# Color tab

This tab sits in the **Graphics** group of the left rail; **F1** opens the menu.

[← previous tab](anti-aliasing.md) · [All tabs](../settings-menu.md) · [next tab →](camera.md)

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

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
