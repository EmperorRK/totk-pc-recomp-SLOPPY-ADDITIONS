# Color tab

This tab sits in the **Graphics** group of the left rail; **F1** opens the menu.

[← previous tab](anti-aliasing.md) · [All tabs](../settings-menu.md) · [next tab →](camera.md)

![Color tab](../images/tabs/color.png)

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| **Status** | | | | |
| Bypass grade (A/B) | [`color_bypass`](../../totk.ini.example#L351) | on/off | 0 | legacy: migrated to color_sdr_gamma |
| **Presets** | | | | |
| Color profile | [`color_preset`](../../totk.ini.example#L350) | choice | default | legacy: migrated to color_sdr_gamma |
| **Tone curve** | | | | |
| Tonemap curve | [`color_curve`](../../totk.ini.example#L357) | choice | game | game, filmic, agx |
| Use game's built-in color grade | [`color_game_grade`](../../totk.ini.example#L358) | on/off | 1 | 1 = apply the game's built-in saturation grade, 0 = bypass |
| Exposure (scene) | [`color_sdr_exposure`](../../totk.ini.example#L361) | slider | 0 | -2.0 to 2.0 EV (scene-linear) |
| Temperature (scene) | [`color_sdr_scene_temp`](../../totk.ini.example#L362) | slider | 0 | -50 to 50 (scene-linear white balance) |
| Tint (scene) | [`color_sdr_scene_tint`](../../totk.ini.example#L363) | slider | 0 | -50 to 50 (scene-linear green/magenta tint) |
| Exposure (scene) | [`color_hdr_exposure`](../../totk.ini.example#L389) | slider | 0 | HDR profile parity (-2.0 to 2.0 EV) |
| Temperature (scene) | [`color_hdr_temp`](../../totk.ini.example#L390) | slider | 0 | -50 to 50 |
| Tint (scene) | [`color_hdr_tint`](../../totk.ini.example#L391) | slider | 0 | -50 to 50 |
| **Tone** | | | | |
| Black point | [`color_sdr_black`](../../totk.ini.example#L364) | slider | 0 | -10 to 20 % |
| White point | [`color_sdr_white`](../../totk.ini.example#L365) | slider | 100 | 80 to 110 % |
| Contrast | [`color_sdr_contrast`](../../totk.ini.example#L366) | slider | 100 | 50 to 200 % |
| Contrast pivot | [`color_sdr_pivot`](../../totk.ini.example#L367) | slider | 0.50 | 0.30 to 0.70 |
| Shadows | [`color_sdr_shadows`](../../totk.ini.example#L368) | slider | 0 | -50 to 50 % |
| Highlights | [`color_sdr_highlights`](../../totk.ini.example#L369) | slider | 0 | -50 to 50 % |
| S-curve | [`color_sdr_scurve`](../../totk.ini.example#L370) | slider | 0 | 0 to 100 % |
| Gamma | [`color_sdr_gamma`](../../totk.ini.example#L371) | slider | 1.00 | 0.50 to 2.00 |
| Brightness | [`color_sdr_brightness`](../../totk.ini.example#L372) | slider | 0 | -30 to 30 % |
| Contrast | [`color_hdr_contrast`](../../totk.ini.example#L392) | slider | 100 | 50 to 200 % |
| Contrast pivot | [`color_hdr_pivot`](../../totk.ini.example#L393) | slider | 0.50 | 0.30 to 0.70 |
| Gamma | [`color_hdr_gamma`](../../totk.ini.example#L394) | slider | 1.00 | 0.50 to 2.00 |
| **Color** | | | | |
| Saturation | [`color_sdr_saturation`](../../totk.ini.example#L375) | slider | 100 | 0 to 200 % |
| Vibrance | [`color_sdr_vibrance`](../../totk.ini.example#L376) | slider | 0 | -100 to 100 % |
| Chroma | [`color_sdr_chroma`](../../totk.ini.example#L377) | slider | 100 | 0 to 200 %: OkLab chroma, same hue and lightness, eased into the gamut |
| Hue shift | [`color_sdr_hue`](../../totk.ini.example#L378) | slider | 0 | -30 to 30 deg |
| Temperature (trim) | [`color_sdr_temp`](../../totk.ini.example#L373) | slider | 0 | -50 to 50 |
| Tint (trim) | [`color_sdr_tint`](../../totk.ini.example#L374) | slider | 0 | -50 to 50 |
| Red gain | [`color_sdr_gain_r`](../../totk.ini.example#L379) | slider | 1.00 | 0.80 to 1.20 |
| Green gain | [`color_sdr_gain_g`](../../totk.ini.example#L380) | slider | 1.00 | 0.80 to 1.20 |
| Blue gain | [`color_sdr_gain_b`](../../totk.ini.example#L381) | slider | 1.00 | 0.80 to 1.20 |
| Monochrome | [`color_sdr_mono`](../../totk.ini.example#L382) | on/off | 0 | 0 or 1 |
| Saturation | [`color_hdr_saturation`](../../totk.ini.example#L395) | slider | 100 | 0 to 200 % |
| Vibrance | [`color_hdr_vibrance`](../../totk.ini.example#L396) | slider | 0 | -100 to 100 % |
| Chroma | [`color_hdr_chroma`](../../totk.ini.example#L397) | slider | 100 | 0 to 200 %: OkLab chroma, same hue and lightness |
| Hue shift | [`color_hdr_hue`](../../totk.ini.example#L398) | slider | 0 | -30 to 30 deg |
| Red gain | [`color_hdr_gain_r`](../../totk.ini.example#L399) | slider | 1.00 | 0.80 to 1.20 |
| Green gain | [`color_hdr_gain_g`](../../totk.ini.example#L400) | slider | 1.00 | 0.80 to 1.20 |
| Blue gain | [`color_hdr_gain_b`](../../totk.ini.example#L401) | slider | 1.00 | 0.80 to 1.20 |
| Monochrome | [`color_hdr_mono`](../../totk.ini.example#L402) | on/off | 0 | 0 or 1 |
| **3D LUT (.cube)** | | | | |
| 3D LUT (.cube) | [`color_lut`](../../totk.ini.example#L383) | choice | none | filename inside color-luts/ (.cube 33^3 or 65^3) |
| LUT strength | [`color_lut_strength`](../../totk.ini.example#L384) | slider | 100 | 0 to 100 % |
| LUT interpolation | [`color_lut_interp`](../../totk.ini.example#L385) | choice | tetrahedral | tetrahedral or trilinear |
| **Clarity** | | | | |
| Clarity | [`color_clarity`](../../totk.ini.example#L386) | slider | 0 | 0 to 100 % |
| Clarity radius | [`color_clarity_radius`](../../totk.ini.example#L387) | slider | 2.0 | 1.0 to 8.0 px |
| Clarity threshold | [`color_clarity_thresh`](../../totk.ini.example#L388) | slider | 5 | 0 to 20 % |
| **Output and HDR** | | | | |
| SDR output depth | [`color_output_depth`](../../totk.ini.example#L359) | choice | auto | auto (10-bit SDR when available), 8bit, 10bit |
| Output dither | [`color_dither`](../../totk.ini.example#L360) | choice | ordered | off, ordered, triangular |
| HDR output | [`hdr`](../../totk.ini.example#L567) | on/off | 0 | HDR output: hdr = 1 sends the picture as HDR10 (needs HDR on in Windows, "Use HDR", or a Wayland compositor with colour management; without it the picture stays SDR). |
| Peak brightness | [`hdr_peak_nits`](../../totk.ini.example#L568) | slider | 1000 | HDR output: hdr = 1 sends the picture as HDR10 (needs HDR on in Windows, "Use HDR", or a Wayland compositor with colour management; without it the picture stays SDR). |
| Game brightness | [`hdr_game_nits`](../../totk.ini.example#L569) | slider | 203 | HDR output: hdr = 1 sends the picture as HDR10 (needs HDR on in Windows, "Use HDR", or a Wayland compositor with colour management; without it the picture stays SDR). |
| HUD and menu brightness | [`hdr_ui_nits`](../../totk.ini.example#L570) | slider | 203 | HDR output: hdr = 1 sends the picture as HDR10 (needs HDR on in Windows, "Use HDR", or a Wayland compositor with colour management; without it the picture stays SDR). |
| Highlight hue correction | [`hdr_hue`](../../totk.ini.example#L573) | slider | 70 | Highlight hue correction in percent (0 to 100): bright colours such as fire turn towards white as in the game's SDR picture, matching the light they cast; 0 keeps them fully saturated. |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
