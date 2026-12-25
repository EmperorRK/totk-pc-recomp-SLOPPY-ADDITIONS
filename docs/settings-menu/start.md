# Start tab

**F1** opens the menu. A row marked ↳ belongs to the setting above it and shows only while that one is on.

[All tabs](../settings-menu.md) · [next tab →](graphics.md)

## Start

| Row | ini key | Control | Default | What it does | GPU cost |
|---|---|---|---|---|---|
| **Common settings** | | | | | |
| Window mode | [`fullscreen`](../../totk.ini.example#L294) | choice | 0 | Window client area in screen pixels (640x360 to 7680x4320), and fullscreen: 0 a window, 1 borderless over the screen (quick Alt+Tab), exclusive the game takes the screen for itself and gives it back on Alt+Tab; where the driver refuses that, the window stays borderless. | GPU cost: none — change to switch between a window, borderless and exclusive fullscreen. |
| Game resolution | [`output_res`](../../totk.ini.example#L334) | choice | 1920x1080 | Game resolution: the size the game draws its picture and interface in (1280x720 to 7680x4320). | GPU cost: very high (scales with pixel count; 1440p is 0.44x of 4K, 1080p 0.25x) — lower first when GPU-bound. |
| Frame rate limit | [`fps_limit`](../../totk.ini.example#L17) | choice | 60 | Frame rate limit: 30, 40, 45, 60, 72, 80, 90, 120, 144, any integer from 30 to 240, or display (the refresh rate of the window's monitor, at most 240). | GPU cost: scales with the rate (each frame costs the same GPU time, so 120 FPS needs twice the GPU time of 60) — lower it to save power. |
| Upscaler | [`scene_upscaler`](../../totk.ini.example#L591) | choice | off | The temporal upscaler for the 3D scene: off (the game's own scaling and FXAA), dlss (NVIDIA DLSS, on NVIDIA RTX GPUs with the DLSS model from NVIDIA's DLSS SDK next to the executable: Windows nvngx_dlss.dll next to totk.exe; Linux libnvidia-ngx-dlss.so.<version> next to totk, with the NVIDIA driver's libnvidia-ngx.so.1 installed), fsr3 (AMD FSR 3.1 from AMD's FidelityFX SDK, on any GPU) or fsr4 (AMD FSR 4, Windows only, on the Radeon GPUs AMD's FSR SDK libraries offer it for, with amd_fidelityfx_loader_vk.dll and amd_fidelityfx_upscaler_vk.dll next to totk.exe, which the setup downloads; without FSR 4 for the GPU the log says so and the scene upscaler is off). | GPU cost: saves significant GPU time below native (~0.5-1.5 ms overhead) — enable DLSS or FSR 3.1/4 for higher FPS or crisp AA. |
| Cel shading | [`cel_shading`](../../totk.ini.example#L640) | on/off | 1 | Cel shading (1 = on, the game's stylized toon shading; 0 = off, smooth PBR lighting). | GPU cost: none — artistic toggle only; turn Off only if you want smooth non-toon shading. |
| Volume | [`volume`](../settings.md#scheduling-and-host) | slider | 100 | Master volume (0 to 200 percent), applied live. |  |
| Menu language | [`menu_lang`](../../totk.ini.example#L982) | choice | en | Language of the settings menu and the overlay: en, ru, pt-BR, zh-Hans, de, fr, es, it, nl, ja, ko or vi, or the @language of a translation file in the lang folder (docs/translating.md). |  |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
