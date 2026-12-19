# Performance tab

This tab sits in the **Graphics** group of the left rail; **F1** opens the menu.

[← previous tab](display.md) · [All tabs](../settings-menu.md) · [next tab →](image-quality.md)

![Performance tab](../images/tabs/performance.png)

| Row | ini key | Control | Default | What it does | GPU cost |
|---|---|---|---|---|---|
| **Frame rate** | | | | | |
| Frame rate limit | [`fps_limit`](../../totk.ini.example#L17) | choice | 60 | Frame rate limit: 30, 40, 45, 60, 72, 80, 90, 120, 144, any integer from 30 to 240, or display (the refresh rate of the window's monitor, at most 240). | GPU cost: scales with the rate (each frame costs the same GPU time, so 120 FPS needs twice the GPU time of 60) — lower it to save power. |
| Frame generation | [`frame_gen`](../settings.md#frame_gen) | choice | off | Frame generation: off, or fsr3 (AMD FSR 3 frame interpolation). | GPU cost: low (one generated picture per drawn pair; the game runs at half the limit) — for 120 Hz displays with headroom. |
| Frame queue | [`frame_queue`](../../totk.ini.example#L28) | on/off | 0 | Frame queue: the game starts a frame while the previous one waits for its display time, so a frame that runs long still makes its turn. | GPU cost: none (overlaps CPU and GPU work; up to one frame more input delay) — on when frames drop at the limit. |
| Low Latency | [`reflex`](../settings.md#reflex) | choice | off | Low latency: off, auto, on or boost. | GPU cost: near-zero (Boost raises GPU clocks slightly) — use Auto/On to cut input lag when GPU-bound. |
| Frame rate in the background | [`bg_fps`](../../totk.ini.example#L25) | choice | 0 | Frame limit while another window is in front or the game is minimised: 0 (off, the default) keeps fps_limit, or 10, 15, 20, 30 (5 to 60 here) to save power and leave the desktop the PC. | GPU cost: lower while the window is in the background — cap it to save power when you switch away. |
| Console mode | [`operation_mode`](../../totk.ini.example#L765) | choice | docked | System mode reported to the game: docked or handheld. | GPU cost: none from the port — the game chooses its own docked or handheld detail from this setting. |
| **Overlay and profiler** | | | | | |
| Performance overlay | [`perf_overlay`](../../totk.ini.example#L283) | choice | off | Performance overlay in the top right corner: off, fps, full (frame rate, mean and longest frame time), or pipeline (real-time hardware GPU + CPU per-option and per-call graphics pipeline breakdown). | GPU cost: tiny (<0.1 ms; Pipeline adds GPU timer queries) — enable FPS/Full to check headroom or Pipeline to profile. |
| Profiler view | [`profiler_view`](../../totk.ini.example#L285) | choice | both | Which tables the Pipeline Profiler overlay displays when perf_overlay = pipeline: options, calls, or both. | GPU cost: none — changes how Pipeline overlay rows are grouped while profiling. |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
