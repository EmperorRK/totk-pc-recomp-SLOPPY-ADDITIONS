# Screen tab

This tab sits in the **Graphics** group of the left rail; **F1** opens the menu.

[All tabs](../settings-menu.md) · [next tab →](lighting.md)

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
| Hud Width | [`hud_width`](../settings.md#hud_width) | choice | full |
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
| Low Latency | [`reflex`](../settings.md#reflex) | choice | off |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
