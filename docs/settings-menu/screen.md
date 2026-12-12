# Screen tab

This tab sits in the **Graphics** group of the left rail; **F1** opens the menu.

[All tabs](../settings-menu.md) · [next tab →](lighting.md)

![Screen tab](../images/tabs/screen.png)

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| Fullscreen | [`fullscreen`](../../totk.ini.example#L251) | on/off | 0 | Window client area in screen pixels (640x360 to 7680x4320), and borderless fullscreen. |
| Window Size | [`window_size`](../../totk.ini.example#L250) | choice | 1920x1080 | Window client area in screen pixels (640x360 to 7680x4320), and borderless fullscreen. |
| Presentation | [`vk_present`](../../totk.ini.example#L241) | choice | mailbox | Presentation mode: mailbox (default when the driver offers it, vsync otherwise), fifo (vsync), adaptive (vsync that tears the late frame instead of waiting a whole refresh - FIFO_RELAXED, the usual choice with a FreeSync/G-Sync display) or immediate (no vsync at all). |
| Graphics Card | [`gpu_index`](../../totk.ini.example#L275) | choice | 0 | Which GPU to use: its index in the log, or part of its name. |
| Performance overlay | [`perf_overlay`](../../totk.ini.example#L260) | choice | off | Performance overlay in the top right corner: off, fps, full (frame rate, mean and longest frame time), or pipeline (real-time hardware GPU + CPU per-option and per-call graphics pipeline breakdown). |
| Profiler view | [`profiler_view`](../../totk.ini.example#L262) | choice | both | Which tables the Pipeline Profiler overlay displays when perf_overlay = pipeline: options, calls, or both. |
| **Picture** | | | | |
| Output Resolution | [`output_res`](../../totk.ini.example#L291) | choice | 1920x1080 | Game resolution: the size the game draws its picture and interface in (1280x720 to 7680x4320). |
| Hud Width | [`hud_width`](../settings.md#hud_width) | choice | full | HUD width on a game resolution wider than 16:9: full, the default, puts the HUD at the screen's left and right edges; 21:9 keeps it within the middle 21:9 of the screen and 16:9 within the middle 16:9 (the game's own HUD), so the corners of a 32:9 screen stay clear. |
| Render Scale | [`render_scale`](../../totk.ini.example#L303) | choice | game | 3D render scale: the scene's size relative to the game resolution, game (5/6, the game's own 1600x900 at 1080p) or a percentage (25 to 400); above 100 supersamples the scene (anti-aliasing). |
| Dynamic resolution | [`dynamic_res`](../../totk.ini.example#L308) | on/off | 1 | Dynamic resolution: 1 lets the game lower the scene to 90 or 80 % of that size, 0 keeps it at 100 %. |
| Scaling to the window | [`upscaler`](../../totk.ini.example#L311) | choice | fsr | Scaling to the window when it is larger than the game resolution: fsr (AMD FSR 1) or bilinear, and FSR's sharpening from 0 (off) to 100. |
| FSR 1 sharpness | [`sharpness`](../../totk.ini.example#L312) | slider | 80 | Scaling to the window when it is larger than the game resolution: fsr (AMD FSR 1) or bilinear, and FSR's sharpening from 0 (off) to 100. |
| Picture shape | [`aspect`](../../totk.ini.example#L317) | choice | fit | Picture shape when the window's shape differs from the game resolution's (a 16:9 picture in a 21:9 fullscreen window): fit, the default, keeps the shape, with black bars at the sides or above and below, so a 16:9 game in a wider window is no longer stretched as it used to be; stretch fills the window. |
| Movie shape | [`movie_aspect`](../../totk.ini.example#L321) | choice | keep | Shape of the pre-rendered movies (16:9) when the game resolution (output_res) is not 16:9: keep, the default, draws them in their own shape with black bars at the sides or above and below; stretch fills the whole picture, as the game does. |
| Texture filtering | [`aniso`](../../totk.ini.example#L333) | choice | game | Anisotropic filtering of surface textures: game (the level the game asks for, as on the Switch) or 2, 4, 8, 16. |
| Grass Range | [`grass_range`](../../totk.ini.example#L426) | choice | 100 | How far around the camera grass grows, in percent of the game's (its near grass map covers 62.5 m), 50 to 400. |
| Texture LOD bias | [`lod_bias`](../../totk.ini.example#L272) | choice | 0 | Global texture LOD bias added to every sampler: -1 sharpens .. |
| Steady detail under load | [`lod_steady`](../../totk.ini.example#L430) | on/off | 0 | Steady detail under load: 1 skips the game's setup for lowering model and texture detail when the frame rate drops, as the emulator mod "Disable LOD Quality Reduction" does (set steady); 0 (the default) leaves it. |
| Upscaling mode | [`dlss`](../../totk.ini.example#L460) | choice | dlaa | The upscaling mode of the scene upscaler, DLSS or FSR: dlaa (native: the 3D scene at full size, anti-aliased only), quality, balanced, performance or ultra_performance (the scene at 67, 58, 50 or 33 % of the output, scaled up by the upscaler; these replace render_scale and sharpen texture filtering to match). |
| FSR sharpness | [`fsr_sharpness`](../../totk.ini.example#L464) | slider | 80 | FSR's own sharpening of the 3D scene, from 0 (off) to 100. |
| DLSS model | [`dlss_preset`](../../totk.ini.example#L470) | choice | default | The DLSS model: default (NVIDIA's advice per mode: K for dlaa, quality and balanced, M for performance, L for ultra_performance), k (K in every mode), j (the other transformer model: slightly less ghosting behind moving characters, a little more flicker), m (M in every mode: the steadiest picture, slower) or l (L in every mode, made for ultra_performance). |
| DLSS character trails | [`dlss_char_mask`](../../totk.ini.example#L479) | choice | 65 | frame before, DLSS is told to favour the current frame by this percentage (0, 35, 65 or 100; 0 off). |
| Fixed DLSS exposure | [`dlss_fixed_exposure`](../../totk.ini.example#L484) | on/off | 0 | 1: DLSS takes the brightness of the game's picture as it is (exposure 1) instead of estimating the exposure from each frame. |
| Particles after DLAA | [`dlaa_effects_after`](../../totk.ini.example#L491) | on/off | 0 | With DLAA (dlaa = 1, dlss = dlaa), dust and other particles are drawn over the picture DLSS has already smoothed, as the game draws them without DLSS, so small particles in fog (shrines) no longer vanish or leave trails. |
| Low Latency | [`reflex`](../settings.md#reflex) | choice | off | Low latency: off, auto, on or boost. |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
