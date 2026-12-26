# Graphics tab

**F1** opens the menu. A row marked ↳ belongs to the setting above it and shows only while that one is on.

[← previous tab](start.md) · [All tabs](../settings-menu.md) · [next tab →](game.md)

## Screen

| Row | ini key | Control | Default | What it does | GPU cost |
|---|---|---|---|---|---|
| **Window** | | | | | |
| Window mode | [`fullscreen`](../../totk.ini.example#L283) | choice | 0 | Window client area in screen pixels (640x360 to 7680x4320), and fullscreen: 0 a window, 1 borderless over the screen (quick Alt+Tab), exclusive the game takes the screen for itself and gives it back on Alt+Tab; where the driver refuses that, the window stays borderless. | GPU cost: none — change to switch between a window, borderless and exclusive fullscreen. |
| Window size | [`window_size`](../../totk.ini.example#L282) | choice | 1920x1080 | Window client area in screen pixels (640x360 to 7680x4320), and fullscreen: 0 a window, 1 borderless over the screen (quick Alt+Tab), exclusive the game takes the screen for itself and gives it back on Alt+Tab; where the driver refuses that, the window stays borderless. | GPU cost: none by itself (present scale only; Output resolution sets 3D cost) — change to resize the window. |
| V-Sync | [`vk_present`](../../totk.ini.example#L270) | choice | mailbox | Presentation mode: mailbox (default when the driver offers it, vsync otherwise), fifo (vsync), adaptive (vsync that tears the late frame instead of waiting a whole refresh - FIFO_RELAXED, the usual choice with a FreeSync/G-Sync display) or immediate (no vsync at all). | GPU cost: none — VSync prevents tearing; Mailbox lowers latency; Immediate removes sync wait when tearing is OK. |
| Graphics card | [`gpu_index`](../../totk.ini.example#L307) | row | 0 | Which GPU to use: its index in the log, or part of its name. | GPU cost: depends on the chosen adapter — change only on multi-GPU systems to force the discrete GPU. |
| **Picture** | | | | | |
| Game resolution | [`output_res`](../../totk.ini.example#L323) | choice | 1920x1080 | Game resolution: the size the game draws its picture and interface in (1280x720 to 7680x4320). | GPU cost: very high (scales with pixel count; 1440p is 0.44x of 4K, 1080p 0.25x) — lower first when GPU-bound. |
| Picture shape | [`aspect`](../../totk.ini.example#L382) | choice | fit | Picture shape when the window's shape differs from the game resolution's (a 16:9 picture in a 21:9 fullscreen window): fit, the default, keeps the shape, with black bars at the sides or above and below, so a 16:9 game in a wider window is no longer stretched as it used to be; stretch fills the window. | GPU cost: none — presentation framing only; keep Fit unless you want the image stretched to fill the window. |
| Movie shape | [`movie_aspect`](../../totk.ini.example#L386) | choice | keep | Shape of the pre-rendered movies (16:9) when the game resolution (output_res) is not 16:9: keep, the default, draws them in their own shape with black bars at the sides or above and below; stretch fills the whole picture, as the game does. | GPU cost: none — affects pre-rendered cutscene framing only. |
| Scaling to the window | [`upscaler`](../../totk.ini.example#L376) | choice | fsr | Scaling to the window when it is larger than the game resolution: fsr (AMD FSR 1) or bilinear, and FSR's sharpening from 0 (off) to 100. | GPU cost: tiny (<0.2 ms at 4K) — FSR 1 is sharper than Bilinear when rendering below output resolution. |
| FSR 1 sharpness | [`sharpness`](../../totk.ini.example#L377) | slider | 80 | Scaling to the window when it is larger than the game resolution: fsr (AMD FSR 1) or bilinear, and FSR's sharpening from 0 (off) to 100. | GPU cost: free (part of the FSR 1 upscaling pass) — adjust to taste when FSR 1 is active. |
| **HDR** | | | | | |
| HDR output | [`hdr`](../../totk.ini.example#L951) | on/off | 0 | HDR output: hdr = 1 sends the picture as HDR10 (needs HDR on in Windows, "Use HDR", or a Wayland compositor with colour management; without it the picture stays SDR). | GPU cost: near-zero (uses a 10-bit PQ swapchain) — enable only on an HDR display; tune peak/paper-white nits to match your screen. |
| ↳ Peak brightness | [`hdr_peak_nits`](../../totk.ini.example#L952) | slider | 1000 | HDR output: hdr = 1 sends the picture as HDR10 (needs HDR on in Windows, "Use HDR", or a Wayland compositor with colour management; without it the picture stays SDR). | GPU cost: near-zero (uses a 10-bit PQ swapchain) — enable only on an HDR display; tune peak/paper-white nits to match your screen. |
| ↳ Game brightness | [`hdr_game_nits`](../../totk.ini.example#L953) | slider | 203 | HDR output: hdr = 1 sends the picture as HDR10 (needs HDR on in Windows, "Use HDR", or a Wayland compositor with colour management; without it the picture stays SDR). | GPU cost: near-zero (uses a 10-bit PQ swapchain) — enable only on an HDR display; tune peak/paper-white nits to match your screen. |
| ↳ HUD and menu brightness | [`hdr_ui_nits`](../../totk.ini.example#L954) | slider | 203 | HDR output: hdr = 1 sends the picture as HDR10 (needs HDR on in Windows, "Use HDR", or a Wayland compositor with colour management; without it the picture stays SDR). | GPU cost: near-zero (uses a 10-bit PQ swapchain) — enable only on an HDR display; tune peak/paper-white nits to match your screen. |
| ↳ Highlight hue correction | [`hdr_hue`](../../totk.ini.example#L957) | slider | 70 | Highlight hue correction in percent (0 to 100): bright colours such as fire turn towards white as in the game's SDR picture, matching the light they cast; 0 keeps them fully saturated. | GPU cost: near-zero (uses a 10-bit PQ swapchain) — enable only on an HDR display; tune peak/paper-white nits to match your screen. |

## Frame rate

| Row | ini key | Control | Default | What it does | GPU cost |
|---|---|---|---|---|---|
| Frame rate limit | [`fps_limit`](../../totk.ini.example#L17) | choice | 60 | Frame rate limit: 30, 40, 45, 60, 72, 80, 90, 120, 144, any integer from 30 to 240, or display (the refresh rate of the window's monitor, at most 240). | GPU cost: scales with the rate (each frame costs the same GPU time, so 120 FPS needs twice the GPU time of 60) — lower it to save power. |
| Frame generation | [`frame_gen`](../settings.md#frame_gen) | choice | off | Frame generation: off, or fsr3 (AMD FSR 3 frame interpolation). | GPU cost: low (one generated picture per drawn pair; the game runs at half the limit) — for 120 Hz displays with headroom. |
| Frame queue | [`frame_queue`](../../totk.ini.example#L37) | on/off | 0 | Frame queue: the game starts a frame while the previous one waits for its display time, so a frame that runs long still makes its turn. | GPU cost: none (overlaps CPU and GPU work; up to one frame more input delay) — on when frames drop at the limit. |
| Low Latency | [`reflex`](../settings.md#reflex) | choice | off | Low latency: off, auto, on or boost. | GPU cost: near-zero (Boost raises GPU clocks slightly) — use Auto/On to cut input lag when GPU-bound. |
| Frame limit in menus | [`menu_fps`](../../totk.ini.example#L29) | choice | 0 | Frame limits of their own for the game's menus (inventory, map, system) and for its cutscenes: 0 (the default) keeps fps_limit, or 30, 45, 60, 90, 120. | GPU cost: lower while a menu or cutscene is shown. |
| Frame limit in cutscenes | [`cutscene_fps`](../../totk.ini.example#L30) | choice | 0 | Frame limits of their own for the game's menus (inventory, map, system) and for its cutscenes: 0 (the default) keeps fps_limit, or 30, 45, 60, 90, 120. | GPU cost: lower while a menu or cutscene is shown. |
| Frame rate in the background | [`bg_fps`](../../totk.ini.example#L25) | choice | 0 | Frame limit while another window is in front or the game is minimised: 0 (off, the default) keeps fps_limit, or 10, 15, 20, 30 (5 to 60 here) to save power and leave the desktop the PC. | GPU cost: lower while the window is in the background — cap it to save power when you switch away. |
| **On-screen counter** | | | | | |
| Performance overlay | [`perf_overlay`](../../totk.ini.example#L292) | choice | off | Performance overlay in the top right corner: off, fps, full (frame rate, mean and longest frame time), or pipeline (real-time hardware GPU + CPU per-option and per-call graphics pipeline breakdown). | GPU cost: tiny (<0.1 ms; Pipeline adds GPU timer queries) — enable FPS/Full to check headroom or Pipeline to profile. |
| ↳ Profiler view | [`profiler_view`](../../totk.ini.example#L294) | choice | both | Which tables the Pipeline Profiler overlay displays when perf_overlay = pipeline: options, calls, or both. | GPU cost: none — changes how Pipeline overlay rows are grouped while profiling. |
| **Benchmark** | | | | | |
| Flight over | [`bench_flight`](../settings.md#profiling-and-measurement) | choice | all | Benchmark flight (Frame rate page): the place to fly over, all, kakariko, lookout-landing or faron-forest, and 1 to start over until stopped. | GPU cost: none while it is not running. |
| Repeat the flight | [`bench_loop`](../settings.md#profiling-and-measurement) | on/off | 0 | Benchmark flight (Frame rate page): the place to fly over, all, kakariko, lookout-landing or faron-forest, and 1 to start over until stopped. | GPU cost: none while it is not running. |

## Image quality

| Row | ini key | Control | Default | What it does | GPU cost |
|---|---|---|---|---|---|
| **Upscaling** | | | | | |
| Upscaler | [`scene_upscaler`](../../totk.ini.example#L580) | choice | off | The temporal upscaler for the 3D scene: off (the game's own scaling and FXAA), dlss (NVIDIA DLSS, on NVIDIA RTX GPUs with the DLSS model from NVIDIA's DLSS SDK next to the executable: Windows nvngx_dlss.dll next to totk.exe; Linux libnvidia-ngx-dlss.so.<version> next to totk, with the NVIDIA driver's libnvidia-ngx.so.1 installed), fsr3 (AMD FSR 3.1 from AMD's FidelityFX SDK, on any GPU) or fsr4 (AMD FSR 4, Windows only, on the Radeon GPUs AMD's FSR SDK libraries offer it for, with amd_fidelityfx_loader_vk.dll and amd_fidelityfx_upscaler_vk.dll next to totk.exe, which the setup downloads; without FSR 4 for the GPU the log says so and the scene upscaler is off). | GPU cost: saves significant GPU time below native (~0.5-1.5 ms overhead) — enable DLSS or FSR 3.1/4 for higher FPS or crisp AA. |
| ↳ Upscaling mode | [`dlss`](../../totk.ini.example#L588) | choice | dlaa | The upscaling mode of the scene upscaler, DLSS or FSR: dlaa (native: the 3D scene at full size, anti-aliased only), quality, balanced, performance or ultra_performance (the scene at 67, 58, 50 or 33 % of the output, scaled up by the upscaler; these replace render_scale and sharpen texture filtering to match). | GPU cost: DLAA adds ~0.8-1.5 ms at native; Quality/Balanced/Performance cut 3D pixels to boost FPS — pick based on GPU headroom. |
| ↳ DLSS model | [`dlss_preset`](../../totk.ini.example#L598) | choice | default | The DLSS model: default (NVIDIA's advice per mode: K for dlaa, quality and balanced, M for performance, L for ultra_performance), k (K in every mode), j (the other transformer model: slightly less ghosting behind moving characters, a little more flicker), m (M in every mode: the steadiest picture, slower) or l (L in every mode, made for ultra_performance). | GPU cost: similar across presets (transformer presets J/K can be slightly heavier) — leave Default unless tuning ghosting/sharpness. |
| ↳ Less smear on characters | [`dlss_char_mask`](../../totk.ini.example#L607) | choice | 65 | frame before, DLSS is told to favour the current frame by this percentage (0, 35, 65 or 100; 0 off). | GPU cost: tiny (<0.1 ms) — raise if Link or NPCs shimmer under DLSS; keep Off if motion looks clean. |
| ↳ FSR sharpness | [`fsr_sharpness`](../../totk.ini.example#L592) | slider | 80 | FSR's own sharpening of the 3D scene, from 0 (off) to 100. | GPU cost: free (runs inside the FSR 3.1/4 pass) — raise for a crisper image or lower to reduce ringing. |
| Render scale | [`render_scale`](../../totk.ini.example#L367) | choice | game | 3D render scale: the scene's size relative to the game resolution, game (5/6, the game's own 1600x900 at 1080p) or a percentage (25 to 400); above 100 supersamples the scene (anti-aliasing). | GPU cost: very high (scales with pixels squared; 83% is 0.69x of 100%) — lower to gain FPS, raise above 100% for SSAA. |
| Dynamic resolution | [`dynamic_res`](../../totk.ini.example#L373) | on/off | 1 | Dynamic resolution: 1 lets the game lower the scene to 90 or 80 % of that size, 0 keeps it at 100 %. | GPU cost: saves GPU time when load spikes — keep On for smoother frames on weaker GPUs, Off for locked crispness. |
| Steady resolution under load | [`lod_steady`](../../totk.ini.example#L558) | on/off | 0 | Steady resolution under load: 1 keeps the game's list of dynamic resolution steps empty, so the scene stays at 100 % as with dynamic_res = 0 (set steady, after the emulator mod "Disable LOD Quality Reduction"); 0 (the default) fills it. | GPU cost: none while the GPU keeps up; under load the scene stays at full size — leave it Off if the frame rate drops. |
| **Smooth edges** | | | | | |
| SMAA | [`smaa`](../../totk.ini.example#L648) | choice | off | off, low, medium, high, ultra (runs before HUD) | GPU cost: low (<0.6 ms at 4K with color grading and present on RTX 4090) — best lightweight AA on its own; on top of DLAA it smooths moving edges, for a slightly softer picture. |
| MSAA | [`msaa`](../../totk.ini.example#L650) | choice | off | off, 2x, 4x, 8x (clamped to GPU max samples) | GPU cost: very high (~8.5 ms at 4K 4x on RTX 4090, largest hit in the fork) — prefer DLAA or SMAA unless you have huge headroom. |
| ↳ MSAA shading | [`msaa_shading`](../../totk.ini.example#L651) | choice | standard | standard (fast geometric MSAA) or supersample (per-sample SSAA shading) | GPU cost: extreme in Supersample mode (runs fragment shading per sample; 8x SSAA drops 4K RTX 4090 to ~34 fps) — keep Standard. |
| Game's own (FXAA) | [`fxaa`](../../totk.ini.example#L627) | on/off | 1 | The game's own FXAA after the post effects; with DLAA on it is not needed. | GPU cost: very low (~0.1-0.2 ms) — turn Off when using DLAA, SMAA or MSAA to avoid extra blur. |
| Sharpening | [`scene_sharpen`](../../totk.ini.example#L739) | slider | 0 | Sharpening of the 3D picture before the HUD, in percent (0 = off), at every resolution and with DLSS, FSR or TAA (Image quality page, live). | GPU cost: tiny (about 0.07 ms at 4K) — one pass at the output resolution. |
| Downscale filter | [`downscaler`](../../totk.ini.example#L653) | choice | lanczos3 | bilinear, catmull_rom, lanczos3 (active when game res > window size) | GPU cost: low (~0.2-0.4 ms when supersampling) — active only when Output resolution exceeds window size; Lanczos3 is sharpest. |
| **Textures and distance** | | | | | |
| Texture filtering | [`aniso`](../../totk.ini.example#L414) | choice | game | Anisotropic filtering of surface textures: game (the level the game asks for, as on the Switch) or 2, 4, 8, 16. | GPU cost: tiny (<0.2 ms even at 16x on modern GPUs) — set 16x on desktop GPUs; lower only on very weak integrated GPUs. |
| Draw distance | [`draw_distance`](../settings.md#graphics-experiments) | choice | off | Draw distance for static scenery (terrain props, trees, rocks, ruins, caves): scales the display and load radii (1.20x, 1.35x, 1.50x) and widens the LOD middle band (50 -> 60, 70, 80 m). | GPU and CPU cost: low to moderate (more scenery stays drawn; 32-64 MiB more actor heap) — lower first in dense areas. |
| Grass range | [`grass_range`](../../totk.ini.example#L548) | choice | 100 | How far around the camera grass grows, in percent of the game's (its near grass map covers 62.5 m), 50 to 400. | GPU cost: moderate to high (CPU+GPU foliage draw grows with distance) — keep 1x on handhelds, raise 1.5x-2x on fast PCs. |
| Texture LOD bias | [`lod_bias`](../../totk.ini.example#L304) | choice | 0 | Global texture LOD bias added to every sampler: -1 sharpens .. | GPU cost: low (slightly more texture bandwidth at negative bias) — use negative values for sharper textures, 0 if shimmering. |
| Console mode | [`operation_mode`](../../totk.ini.example#L988) | choice | docked | System mode reported to the game: docked or handheld. | GPU cost: none from the port — the game chooses its own docked or handheld detail from this setting. |
| **DLSS fixes** (closed until opened) | | | | | |
| Fixed DLSS exposure | [`dlss_fixed_exposure`](../../totk.ini.example#L612) | on/off | 0 | 1: DLSS takes the brightness of the game's picture as it is (exposure 1) instead of estimating the exposure from each frame. | GPU cost: none — toggle only if DLSS brightness flickers during dark/bright transitions. |
| Particles after DLAA | [`dlaa_effects_after`](../../totk.ini.example#L619) | on/off | 0 | With DLAA (dlaa = 1, dlss = dlaa), dust and other particles are drawn over the picture DLSS has already smoothed, as the game draws them without DLSS, so small particles in fog (shrines) no longer vanish or leave trails. | GPU cost: none — changes pass ordering; toggle if transparent effects blur or alias under DLSS/DLAA. |

## Cel shading

| Row | ini key | Control | Default | What it does | GPU cost |
|---|---|---|---|---|---|
| Cel shading | [`cel_shading`](../../totk.ini.example#L629) | on/off | 1 | Cel shading (1 = on, the game's stylized toon shading; 0 = off, smooth PBR lighting). | GPU cost: none — artistic toggle only; turn Off only if you want smooth non-toon shading. |
| Eye highlights | [`eye_light`](../../totk.ini.example#L634) | slider | 0 | Eye highlights, strength in percent (0 = off): gives the eyes of characters a round highlight and a small second one, and keeps the eyes from going darker than the face around them. | GPU cost: none to measure — one small pass that only works on eye pixels. |

## Lighting

| Row | ini key | Control | Default | What it does | GPU cost |
|---|---|---|---|---|---|
| **Shadows** | | | | | |
| Shadow map size | [`shadow_res`](../../totk.ini.example#L529) | choice | game | Sun shadow map size: game (the game's own, which changes with the view and drops to about 400 near the ground, so leaf shadows look blocky and jump) or a fixed 256, 512, 768, 1024, 1536 or 2048. | GPU cost: moderate (higher fixed map sizes cost more shadow fill and VRAM) — 1024-2048 fixes blocky close shadows on mid/high GPUs. |
| Shadow resolution | [`shadow_scale`](../../totk.ini.example#L535) | choice | 1 | Shadow map resolution: the game's sun cascades are 960x960 (and its static shadow maps 1440 and 720) whatever the game resolution; 2 to 4 draws them that many times larger on each side, for sharper shadows. | GPU cost: moderate to high (2x is 4x shadow pixels, 4x is 16x) — 2x is the sweet spot; avoid 3x-4x on handhelds or 8 GB GPUs. |
| Shadow distance | [`shadow_range`](../../totk.ini.example#L538) | choice | 100 | Sun shadow cascade range in percent of the game's (its cascades end at 20, 40, 80 and 160 m), 50 to 400: higher moves the steps where shadows turn softer further away, and spreads the shadow map over more ground. | GPU cost: low (same shadow map stretched further, slightly more caster draws) — raise to push cascade seams further out. |
| Soft shadows | [`pcss`](../../totk.ini.example#L567) | slider | 0 | Soft sun shadows (PCSS), percent of the default penumbra width (0 to 200; 0 = the game's own four-tap filter): sharp where an object meets the ground and softer the further its shadow falls. | GPU cost: moderate (~0.5-1.5 ms at 4K) — adds distance-soft sun shadows; leave 0 on handhelds or if GPU-bound. |
| Contact shadows | [`contact_shadows`](../../totk.ini.example#L562) | slider | 0 | Screen-space contact shadows, strength in percent (0 = off): after the game lights its scene, each pixel traces a short way toward the sun through the depth buffer and darkens where something close blocks it, adding the small shadows at feet, under stones and in grass that the shadow maps miss. | GPU cost: low to moderate (~0.3-0.8 ms at 4K) — adds fine foot/grass shadows; keep Off on low-power GPUs. |
| **Depth and bounce** | | | | | |
| Ambient occlusion | [`gtao_quality`](../../totk.ini.example#L639) | choice | off | off, low, medium, high, ultra | GPU cost: ~1.0 ms at 4K full-res (RTX 4090) — leave Off on handhelds; Medium/High adds depth in corners and foliage. |
| ↳ Strength | [`gtao_strength`](../../totk.ini.example#L640) | slider | 100 | 0 to 200 % | GPU cost: none (tunes the active XeGTAO pass) — adjust strength or radius to taste once XeGTAO is enabled. |
| ↳ Reach | [`gtao_radius`](../../totk.ini.example#L641) | slider | 1.5 | 0.2 to 4.0 m | GPU cost: none (tunes the active XeGTAO pass) — adjust strength or radius to taste once XeGTAO is enabled. |
| Game's own ambient occlusion | [`game_ao`](../../totk.ini.example#L646) | slider | 100 | The game's own ambient occlusion, percent of it kept (Lighting tab, live): the game works it out at quarter size, and at high resolutions it can leave dark edges and flicker on far buildings. | GPU cost: none (one half-size pass below 100 %) — lower it if far buildings show dark edges or flicker; XeGTAO can take its place. |
| Bounce light | [`ssgi_quality`](../../totk.ini.example#L657) | choice | off | off, low, medium, high | GPU cost: heavy (~3.7 ms at 4K together with SSR on RTX 4090) — high GPU hit; keep Off unless you have strong GPU headroom. |
| ↳ Strength | [`ssgi_bounce`](../../totk.ini.example#L658) | slider | 100 | 0 to 200 % | GPU cost: none (tunes the active SSGI pass) — adjust bounce intensity once SSGI is enabled. |
| **Reflections** | | | | | |
| Reflections | [`ssr_quality`](../../totk.ini.example#L655) | choice | off | off, low, medium, high | GPU cost: heavy (~3.7 ms at 4K together with SSGI on RTX 4090) — keep Off on handhelds/mid GPUs; lower first if FPS drops. |
| ↳ Strength | [`ssr_strength`](../../totk.ini.example#L656) | slider | 65 | 0 to 100 % | GPU cost: none (tunes the active SSR pass) — adjust reflection intensity once SSR is enabled. |
| **Radiant armor** | | | | | |
| Radiant armor glow | [`scenery_glow`](../../totk.ini.example#L838) | slider | 100 | 25 to 300: the Radiant set's glow | GPU cost: none to tiny (heavier fog or more clouds draw what the game would draw anyway) — restart to apply. |
| Radiant armor reach | [`scenery_glow_reach`](../../totk.ini.example#L839) | slider | 100 | 50 to 400: how far the Radiant set's glow reaches | GPU cost: none to tiny (heavier fog or more clouds draw what the game would draw anyway) — restart to apply. |

## Placed lights

| Row | ini key | Control | Default | What it does | GPU cost |
|---|---|---|---|---|---|
| Placed lights | [`world_lights`](../../totk.ini.example#L693) | on/off | 1 | Placed lights: up to 32 lights set down in the world with world_light_key (F3), world_light_pad or the menu, each above the character at the moment of the press (at the free camera while that is on). | GPU cost: none until a light is placed, then small — one pass at the game's resolution, whose cost grows with the lights that overlap in the picture. |
| Light shape | [`world_light_shape`](../../totk.ini.example#L694) | choice | lamp | lamp shines all around, spot in a beam | GPU cost: none (a look of the placed light). |
| Brightness | [`world_light_brightness`](../../totk.ini.example#L697) | slider | 100 | percent, 5 to 1000; at 100 the ground under the light is about sunlit | GPU cost: none (a look of the placed light). |
| Reach | [`world_light_radius`](../../totk.ini.example#L698) | slider | 10 | how far it shines, in metres, 1 to 100 | GPU cost: none (a look of the placed light). |
| Shadows | [`world_light_shadows`](../../totk.ini.example#L699) | on/off | 1 | short shadows behind what is on screen; with hardware ray tracing on (hwrt), | GPU cost: tiny — a light with shadows walks 24 steps through the depth on screen for each pixel it reaches. |
| Show the light itself | [`world_light_glow`](../../totk.ini.example#L701) | on/off | 1 | 1 = a small glowing ball shows where the light is | GPU cost: none (a look of the placed light). |
| **Color** | | | | | |
| Color | [`world_light_color`](../../totk.ini.example#L696) | row | #FFE5BF | Any color as "#RRGGBB"; warm, white, cool, red, green, blue and purple work too. | GPU cost: none (a look of the placed light). |
| **Direction** | | | | | |
| Beam width | [`world_light_cone`](../../totk.ini.example#L702) | slider | 60 | a spotlight's beam from edge to edge, in degrees, 5 to 170 | GPU cost: none (a look of the placed light). |
| Beam edge softness | [`world_light_softness`](../../totk.ini.example#L703) | slider | 40 | how soft the beam's edge is, percent: 0 sharp, 100 fades from the middle out | GPU cost: none (a look of the placed light). |
| Follow the character | [`world_light_follow`](../../totk.ini.example#L704) | on/off | 0 | 1 = the beam stays on the character | GPU cost: none (a look of the placed light). |
| Compass direction | [`world_light_heading`](../../totk.ini.example#L705) | slider | 0 | where the beam points on the map: 0 north, 90 east, 180 south, 270 west | GPU cost: none (a look of the placed light). |
| Light tilt | [`world_light_tilt`](../../totk.ini.example#L706) | slider | -90 | -90 straight down, 0 level, 90 straight up | GPU cost: none (a look of the placed light). |
| New spotlights point | [`world_light_aim`](../../totk.ini.example#L707) | choice | camera | where a new spotlight points: camera (where it looks), down, character or keep | GPU cost: none (a look of the placed light). |

## Ray tracing

| Row | ini key | Control | Default | What it does | GPU cost |
|---|---|---|---|---|---|
| Ray tracing level | [`rt_preset`](../../totk.ini.example#L855) | choice | off | The level the menu's "Hardware ray tracing" row shows. | GPU cost: Low ~1.2 ms, Medium ~2.3 ms, High ~2.5 ms at 1080p (RTX 4090) — experimental, Off by default; turning it on needs a restart. |
| Shadows and occlusion | [`hwrt`](../../totk.ini.example#L856) | choice | off | off, rtao, shadows, both. | GPU cost: ~1 ms to capture the scene for either part, plus ~0.3 ms each for the shadows and the occlusion (RTX 4090, 1080p). |
| Hardware RT strength | [`hwrt_strength`](../../totk.ini.example#L859) | slider | 100 | 0 to 150 % (live) | GPU cost: none (tunes the active hardware RT pass) — applies only while Hardware ray tracing is enabled. |
| RT shadow softness | [`hwrt_softness`](../../totk.ini.example#L860) | slider | 35 | 0 to 100 % sun penumbra softness (live) | GPU cost: none (tunes the active hardware RT pass) — applies only while Hardware ray tracing is enabled. |
| Ray-traced shadow distance | [`hwrt_shadow_dist`](../../totk.ini.example#L861) | slider | 60 | how far, in metres along the sun direction, a shadow ray looks for a caster | GPU cost: none (tunes the active hardware RT pass) — applies only while Hardware ray tracing is enabled. |
| Sky light shadowing | [`hwrt_sky`](../../totk.ini.example#L910) | slider | 60 | Hardware RT sky visibility: the game lights every surface near you with the same ambient light, whatever stands over it. | GPU cost: ~0.5 to 0.9 ms while above 0 % (RTX 4090, 1080p) — the strength itself costs nothing. |
| Bounce light | [`rtgi`](../../totk.ini.example#L918) | slider | 0 | Hardware RT bounce light (ray-traced global illumination): sunlight that lands on the ground, a wall or a rock lights what stands next to it, in the colour of the surface it came from. | GPU cost: ~0.3 ms and 46 MB of VRAM while above 0 % (RTX 4090) — the strength itself costs nothing. |
| Ray-traced ambient light | [`rt_ambient`](../../totk.ini.example#L926) | slider | 0 | Hardware RT ambient light: the light probes of rtgi take the place of the game's ambient light instead of adding to it. | GPU cost: next to nothing on top of Bounce light; with that off, its ~0.3 ms (RTX 4090) and 46 MB of VRAM, plus the static cells' cost. |
| Detailed character shadows | [`hwrt_chars`](../../totk.ini.example#L904) | on/off | 0 | Detailed character shadows: every pixel of a character within 28 m gets its own rays at full resolution, from about a centimetre off the skin or cloth, so an arm, the hair or a fold of clothing shades what lies right under it. | GPU cost: ~1.4 ms with a character filling the picture, ~0.2 to 0.6 ms at the usual distance (4K, RTX 4090), plus 95 MB of VRAM. |
| Placed light shadows | [`hwrt_lights`](../../totk.ini.example#L898) | on/off | 1 | Hardware RT shadows for placed lights (world_lights above): 1 (default) sends one ray from each surface point to every placed light that casts shadows, so characters, pillars and walls shade the light as far as it reaches, in the picture or not. | GPU cost: none until a light is placed, then light (one ray per pixel for each placed light). |
| RT world static cache | [`rt_static_cache`](../../totk.ini.example#L941) | on/off | 0 | 1=ray tracing remembers the solid scenery the camera has looked at (twelve 64 m | GPU cost: light (0.1 to 0.5 ms on RTX 4090, up to 0.9 ms while moving) plus 140 MB of VRAM — Off by default; outdoors the difference is too small to see. |

## Sky and weather

| Row | ini key | Control | Default | What it does | GPU cost |
|---|---|---|---|---|---|
| **Brightness** | | | | | |
| Daylight | [`scenery_day_light`](../../totk.ini.example#L835) | slider | 100 | 50 to 200: sun and sky light from sunrise to sunset | GPU cost: none to tiny (heavier fog or more clouds draw what the game would draw anyway) — restart to apply. |
| Night light | [`scenery_night_light`](../../totk.ini.example#L836) | slider | 100 | 10 to 200: moon and sky light at night; the night fog darkens with it | GPU cost: none to tiny (heavier fog or more clouds draw what the game would draw anyway) — restart to apply. |
| Cave light | [`scenery_cave_light`](../../totk.ini.example#L837) | slider | 100 | 10 to 200: cave light; the cave fog darkens with it | GPU cost: none to tiny (heavier fog or more clouds draw what the game would draw anyway) — restart to apply. |
| **Sun** | | | | | |
| Sun rays | [`sun_shafts`](../../totk.ini.example#L664) | slider | 0 | Sun shafts, strength in percent (0 = off): beams of light and shade in the air where trees, cliffs and clouds stand in front of the sun. | GPU cost: tiny (~0.05 ms on a fast GPU) — worked out at a quarter of the game's resolution. |
| Light beams | [`light_beams`](../../totk.ini.example#L669) | slider | 0 | Light beams, strength in percent (0 = off): sunlight made visible in the air where trees, cliffs and roofs shade part of it, worked out from the game's own shadow maps at a quarter of the scene's size. | GPU cost: low — worked out at a quarter of the game's resolution. |
| **Rain on surfaces** | | | | | |
| Wet surfaces | [`wet_surfaces`](../../totk.ini.example#L674) | slider | 0 | Wet surfaces, strength in percent (0 = off): in the rain ground, stone and grass turn darker and glossier, with puddles on level ground that mirror their surroundings. | GPU cost: low while it is wet, none while it is dry. |
| Puddles | [`wet_puddles`](../../totk.ini.example#L675) | slider | 60 | how much of the level ground turns into puddles, percent; 0 = none | GPU cost: none (tunes the wet surfaces). |
| Always wet | [`wet_always`](../../totk.ini.example#L676) | slider | 0 | keeps the world at least this wet in any weather (percent), for photos | GPU cost: none (tunes the wet surfaces). |
| **Water** | | | | | |
| Finer waves | [`water_waves`](../../totk.ini.example#L679) | slider | 0 | Realistic water: the sea, lakes and rivers, each part with its own strength in percent (0 = the game's own water) | GPU cost: low, and only with water in view. |
| Clear water | [`water_clarity`](../../totk.ini.example#L680) | slider | 0 | how much deeper one sees down to the bed | GPU cost: low, and only with water in view. |
| Water tint | [`water_tint`](../../totk.ini.example#L681) | slider | 0 | how strongly water_tint_color colors the water | GPU cost: low, and only with water in view. |
| Water tint: color | [`water_tint_color`](../../totk.ini.example#L682) | choice | turquoise | turquoise, blue, green, brown, violet or red | GPU cost: none (picks the color). |
| Light on the bed | [`water_caustics`](../../totk.ini.example#L683) | slider | 0 | bands of sunlight on the bed of shallow water | GPU cost: low, and only with water in view. |
| Shore foam | [`water_foam`](../../totk.ini.example#L685) | slider | 0 | foam along the shore and around what stands in the water | GPU cost: low, and only with water in view. |
| Light through waves | [`water_glow`](../../totk.ini.example#L686) | slider | 0 | sunlight through the waves between you and the sun | GPU cost: low, and only with water in view. |
| Raindrops on water | [`water_rain`](../../totk.ini.example#L684) | slider | 0 | rings around raindrops while it rains | GPU cost: low, and only with water in view. |
| **Fog** | | | | | |
| Fog | [`fog`](../../totk.ini.example#L797) | slider | 100 | Fog (Lighting tab, "Fog, light and bloom"): the game's own fog, percent of the game's value. | GPU cost: none — the game draws its own fog with other numbers. |
| Fog seen from the sky | [`scenery_sky_fog`](../../totk.ini.example#L831) | slider | 100 | Scenery (Lighting tab, "Fog, light and bloom" and "Clouds"): the game's own environment tables (fog, bloom, light, clouds) changed when the game starts, the way palette mods change them. | GPU cost: none to tiny (heavier fog or more clouds draw what the game would draw anyway) — restart to apply. |
| Cave fog | [`scenery_cave_fog`](../../totk.ini.example#L832) | slider | 100 | 0 to 300: cave fog; 0 removes it | GPU cost: none to tiny (heavier fog or more clouds draw what the game would draw anyway) — restart to apply. |
| Indoor fog | [`scenery_indoor_fog`](../../totk.ini.example#L833) | on/off | 1 | 0 clears the haze inside houses and rooms | GPU cost: none to tiny (heavier fog or more clouds draw what the game would draw anyway) — restart to apply. |
| **Volumetric fog** | | | | | |
| Volumetric fog | [`vfog`](../../totk.ini.example#L802) | slider | 0 | Volumetric fog (Sky and weather), strength in percent (0 = off): fog that lies over the ground and that light shines into, apart from the game's own fog above. | GPU cost: low — walked at a quarter of the game's resolution. |
| Fog height | [`vfog_height`](../../totk.ini.example#L803) | slider | 30 | how far up it reaches above the ground the character stands on, metres, 2 to 300 | GPU cost: none on top of the fog itself. |
| Clear distance | [`vfog_start`](../../totk.ini.example#L804) | slider | 0 | how far from the camera it begins, metres, 0 to 200 | GPU cost: none on top of the fog itself. |
| Sunlight in the fog | [`vfog_sun`](../../totk.ini.example#L805) | slider | 100 | how strongly sun and moon light it, percent, 0 to 300 | GPU cost: none on top of the fog itself. |
| Lamps in the fog | [`vfog_lamps`](../../totk.ini.example#L806) | slider | 100 | how strongly the game's own torches, lanterns and fires glow in it, percent, 0 to 300 | GPU cost: low — grows with the lamps near the camera, 12 at most. |
| Fog tint | [`vfog_tint`](../../totk.ini.example#L807) | slider | 0 | how strongly it takes the hue below, percent | GPU cost: none on top of the fog itself. |
| Fog tint: hue | [`vfog_hue`](../../totk.ini.example#L808) | slider | 210 | 0 red, 60 yellow, 120 green, 180 cyan, 240 blue, 300 magenta | GPU cost: none on top of the fog itself. |
| **Sky color** | | | | | |
| Sky brightness | [`sky_brightness`](../../totk.ini.example#L819) | slider | 100 | Sky color and environment color (Sky and weather). | GPU cost: tiny — recolors one or a few small pictures a frame. |
| Sky saturation | [`sky_saturation`](../../totk.ini.example#L820) | slider | 100 | Sky color and environment color (Sky and weather). | GPU cost: tiny — recolors one or a few small pictures a frame. |
| Sky tint | [`sky_tint`](../../totk.ini.example#L821) | slider | 0 | percent | GPU cost: tiny — recolors one or a few small pictures a frame. |
| Sky tint: hue | [`sky_hue`](../../totk.ini.example#L822) | slider | 210 | 0 red, 60 yellow, 120 green, 180 cyan, 240 blue, 300 magenta | GPU cost: tiny — recolors one or a few small pictures a frame. |
| **Environment color** | | | | | |
| Environment brightness | [`env_brightness`](../../totk.ini.example#L823) | slider | 100 | 0 red, 60 yellow, 120 green, 180 cyan, 240 blue, 300 magenta | GPU cost: tiny — recolors one or a few small pictures a frame. |
| Environment saturation | [`env_saturation`](../../totk.ini.example#L824) | slider | 100 | 0 red, 60 yellow, 120 green, 180 cyan, 240 blue, 300 magenta | GPU cost: tiny — recolors one or a few small pictures a frame. |
| Environment tint | [`env_tint`](../../totk.ini.example#L825) | slider | 0 | 0 red, 60 yellow, 120 green, 180 cyan, 240 blue, 300 magenta | GPU cost: tiny — recolors one or a few small pictures a frame. |
| Environment tint: hue | [`env_hue`](../../totk.ini.example#L826) | slider | 30 | 0 red, 60 yellow, 120 green, 180 cyan, 240 blue, 300 magenta | GPU cost: tiny — recolors one or a few small pictures a frame. |
| **Clouds** | | | | | |
| Cloud shadows | [`cloud_shadows`](../../totk.ini.example#L814) | slider | 0 | Cloud shadows (Sky and weather, Clouds), percent: shadows of drifting clouds on the land. | GPU cost: none to tiny — the game already draws its lighting through the cloud map. |
| Cloud cover | [`scenery_cloud_density`](../../totk.ini.example#L840) | slider | 100 | 25 to 400: how much of the sky the clouds cover | GPU cost: none to tiny (heavier fog or more clouds draw what the game would draw anyway) — restart to apply. |
| Cloud opacity | [`scenery_cloud_opacity`](../../totk.ini.example#L841) | slider | 100 | 0 to 350: how solid clouds look; 0 no clouds | GPU cost: none to tiny (heavier fog or more clouds draw what the game would draw anyway) — restart to apply. |
| Cloud size | [`scenery_cloud_size`](../../totk.ini.example#L842) | slider | 100 | 25 to 400: above 100 bigger clouds | GPU cost: none to tiny (heavier fog or more clouds draw what the game would draw anyway) — restart to apply. |
| Cloud speed | [`scenery_cloud_speed`](../../totk.ini.example#L843) | slider | 100 | 0 to 400: 0 stops the clouds | GPU cost: none to tiny (heavier fog or more clouds draw what the game would draw anyway) — restart to apply. |
| Higher clouds | [`scenery_cloud_high`](../../totk.ini.example#L844) | on/off | 0 | 1 raises the cloud layer higher above the land | GPU cost: none to tiny (heavier fog or more clouds draw what the game would draw anyway) — restart to apply. |
| Sky biomes | [`scenery_sky_biomes`](../../totk.ini.example#L845) | on/off | 0 | 1 gives each sky island the climate (weather, light) of the land below it | GPU cost: none to tiny (heavier fog or more clouds draw what the game would draw anyway) — restart to apply. |

## Particles

| Row | ini key | Control | Default | What it does | GPU cost |
|---|---|---|---|---|---|
| **In the air** | | | | | |
| When they show | [`particles_when`](../../totk.ini.example#L714) | choice | auto | Particles in the air around the camera, each an amount in percent (0 = off, up to 200). | GPU cost: none at 0, else tiny (~0.04 ms with all kinds on a fast GPU) — one draw per kind, at the game's resolution. |
| Fireflies | [`particles_fireflies`](../../totk.ini.example#L715) | slider | 0 | Particles in the air around the camera, each an amount in percent (0 = off, up to 200). | GPU cost: none at 0, else tiny (~0.04 ms with all kinds on a fast GPU) — one draw per kind, at the game's resolution. |
| Butterflies | [`particles_butterflies`](../../totk.ini.example#L716) | slider | 0 | Particles in the air around the camera, each an amount in percent (0 = off, up to 200). | GPU cost: none at 0, else tiny (~0.04 ms with all kinds on a fast GPU) — one draw per kind, at the game's resolution. |
| Falling leaves | [`particles_leaves`](../../totk.ini.example#L717) | slider | 0 | Particles in the air around the camera, each an amount in percent (0 = off, up to 200). | GPU cost: none at 0, else tiny (~0.04 ms with all kinds on a fast GPU) — one draw per kind, at the game's resolution. |
| Ash and embers | [`particles_ash`](../../totk.ini.example#L718) | slider | 0 | Particles in the air around the camera, each an amount in percent (0 = off, up to 200). | GPU cost: none at 0, else tiny (~0.04 ms with all kinds on a fast GPU) — one draw per kind, at the game's resolution. |
| Snowflakes | [`particles_snow`](../../totk.ini.example#L719) | slider | 0 | on top of the snow the game draws | GPU cost: none at 0, else tiny (~0.04 ms with all kinds on a fast GPU) — one draw per kind, at the game's resolution. |
| **In the rain** | | | | | |
| Drops on the lens | [`rain_lens`](../../totk.ini.example#L722) | slider | 0 | Rain, amounts in percent as above: drops on the camera lens, and water dripping from edges (roofs, rocks, branches, characters) while it rains and for a while after. | GPU cost: none at 0 or in dry weather, else tiny (up to ~0.2 ms on a fast GPU). |
| Dripping edges | [`rain_drips`](../../totk.ini.example#L723) | slider | 0 | Rain, amounts in percent as above: drops on the camera lens, and water dripping from edges (roofs, rocks, branches, characters) while it rains and for a while after. | GPU cost: none at 0 or in dry weather, else tiny (up to ~0.2 ms on a fast GPU). |
| **Placed particles** | | | | | |
| Placed particles | [`emitters`](../../totk.ini.example#L728) | on/off | 0 | Placed particles: up to 32 spots in the world that give off particles, set down with emitter_key, emitter_pad or the menu's button at Link's feet (at the free camera while that is on). | GPU cost: none until a spot is placed, then tiny — one draw per spot near the camera. |
| ↳ New spot: particles | [`emitter_kind`](../../totk.ini.example#L729) | choice | fireflies | fireflies, butterflies, leaves, embers, snow or sparkles | GPU cost: none until a spot is placed, then tiny — one draw per spot near the camera. |
| ↳ New spot: amount | [`emitter_amount`](../../totk.ini.example#L730) | slider | 100 | percent, 10 to 300 | GPU cost: none until a spot is placed, then tiny — one draw per spot near the camera. |
| ↳ New spot: reach | [`emitter_radius`](../../totk.ini.example#L731) | slider | 4 | how far the particles spread, in metres, 1 to 20 | GPU cost: none until a spot is placed, then tiny — one draw per spot near the camera. |

## Effects

| Row | ini key | Control | Default | What it does | GPU cost |
|---|---|---|---|---|---|
| **Glow** | | | | | |
| Bloom | [`scenery_bloom`](../../totk.ini.example#L834) | slider | 100 | 0 to 300: glow around bright light; 0 off | GPU cost: none to tiny (heavier fog or more clouds draw what the game would draw anyway) — restart to apply. |
| Extra bloom | [`color_bloom`](../../totk.ini.example#L475) | slider | 0 | Bloom (SDR only): a glow around bright parts, before the HUD, on top of the game's own bloom (scenery_bloom). | GPU cost: low (~0.1-0.3 ms at 1080p, more at 4K and with a wider glow) — fine on most GPUs. |
| ↳ Threshold | [`color_bloom_threshold`](../../totk.ini.example#L476) | slider | 33 | 0 to 100 %: brightness above which the picture glows | GPU cost: low (~0.1-0.3 ms at 1080p, more at 4K and with a wider glow) — fine on most GPUs. |
| ↳ Width | [`color_bloom_width`](../../totk.ini.example#L477) | slider | 30 | 5 to 60: spread in pixels of a 1080p picture | GPU cost: low (~0.1-0.3 ms at 1080p, more at 4K and with a wider glow) — fine on most GPUs. |
| **Lens and film** | | | | | |
| Hide lens flare | [`hide_lens_flare`](../../totk.ini.example#L771) | on/off | 0 | Hide lens flare (Lighting tab, Atmosphere): 1 = no coloured spots, rings and glare from the sun when the camera faces it. | GPU cost: none (switches the game's own lens flare off; on saves its few draws). |
| Lens flare strength | [`lens_flare`](../../totk.ini.example#L773) | slider | 100 | Lens flare strength in percent of the game's own (0 to 300), while hide_lens_flare is 0. | GPU cost: none (the same draws, brighter or fainter). |
| Motion blur | [`motion_blur`](../../totk.ini.example#L735) | slider | 0 | Camera motion blur, in percent of the way the picture moved between two frames (0 = off, 50 = a film camera's half-open shutter): the world blurs along the camera's movement in turns and fast runs. | GPU cost: tiny (~0.07 ms on a fast GPU) — two passes at the game's resolution. |
| ↳ Blur moving objects | [`motion_blur_objects`](../../totk.ini.example#L768) | on/off | 0 | 1 = motion_blur also blurs what moves by itself, along its own path: enemies, Link's arms, a rolling boulder. | GPU cost: small (about 0.6 ms at 4K) — less with DLSS, FSR or TAA on, which need the same motion anyway. |
| Vignette | [`color_vignette`](../../totk.ini.example#L478) | slider | 0 | 0 to 100 %: darker corners, as through a lens (SDR only) | GPU cost: tiny (a few more lines in the existing color pass) — safe on any GPU. |
| Film grain | [`color_grain`](../../totk.ini.example#L479) | slider | 0 | 0 to 100 %: moving film grain (SDR only) | GPU cost: tiny (a few more lines in the existing color pass) — safe on any GPU. |
| Chromatic aberration | [`color_chromatic`](../../totk.ini.example#L480) | slider | 0 | 0 to 100 %: colour fringes toward the corners (SDR only) | GPU cost: tiny (a few more lines in the existing color pass) — safe on any GPU. |
| **Paint** | | | | | |
| Watercolor | [`watercolor`](../../totk.ini.example#L742) | slider | 0 | Watercolor look (Effects page, live): the brush size in pixels of a 1080-line picture, 0 = off, up to 16. | GPU cost: high (about 4.3 ms at 4K, 1 ms at 1080p) — one pass at the output resolution, about the same for every brush size. |
| ↳ Edge sharpness | [`watercolor_edges`](../../totk.ini.example#L743) | slider | 50 | Watercolor look (Effects page, live): the brush size in pixels of a 1080-line picture, 0 = off, up to 16. | GPU cost: none on top of Watercolor. |
| **Depth** | | | | | |
| Color only in focus | [`depth_color`](../../totk.ini.example#L747) | slider | 0 | Depth effects (Effects page, live). | GPU cost: tiny (about 0.11 ms at 4K) — one pass that color in focus, distance fog and the depth view share. |
| ↳ Kept range | [`depth_color_range`](../../totk.ini.example#L748) | slider | 5 | Depth effects (Effects page, live). | GPU cost: none on top of the depth effect it belongs to. |
| ↳ Soft edge | [`depth_color_blend`](../../totk.ini.example#L749) | slider | 5 | Depth effects (Effects page, live). | GPU cost: none on top of the depth effect it belongs to. |
| ↳ Darken the rest | [`depth_color_darken`](../../totk.ini.example#L750) | slider | 0 | Depth effects (Effects page, live). | GPU cost: none on top of the depth effect it belongs to. |
| Distance fog | [`depth_fog`](../../totk.ini.example#L754) | slider | 0 | A colour over the finished picture from depth_fog_start to depth_fog_end metres. | GPU cost: tiny (about 0.11 ms at 4K) — one pass that color in focus, distance fog and the depth view share. |
| ↳ Fog starts at | [`depth_fog_start`](../../totk.ini.example#L755) | slider | 20 | A colour over the finished picture from depth_fog_start to depth_fog_end metres. | GPU cost: none on top of the depth effect it belongs to. |
| ↳ Full fog at | [`depth_fog_end`](../../totk.ini.example#L756) | slider | 200 | A colour over the finished picture from depth_fog_start to depth_fog_end metres. | GPU cost: none on top of the depth effect it belongs to. |
| ↳ Hard cutoff | [`depth_fog_cutoff`](../../totk.ini.example#L757) | on/off | 0 | A colour over the finished picture from depth_fog_start to depth_fog_end metres. | GPU cost: none on top of the depth effect it belongs to. |
| ↳ Count from the focus | [`depth_fog_focus`](../../totk.ini.example#L753) | on/off | 1 counts the metres from the focus instead of the camera. | A colour over the finished picture from depth_fog_start to depth_fog_end metres. | GPU cost: none on top of the depth effect it belongs to. |
| Depth view | [`depth_view`](../../totk.ini.example#L760) | choice | off | distance (near white, far black) or ranges (green kept, red fogged), for tuning | GPU cost: none on top of the depth effect it belongs to. |
| **Exposure** | | | | | |
| Adaptive exposure | [`auto_exposure`](../../totk.ini.example#L763) | slider | 0 | Adaptive exposure (Effects page, live), SDR and HDR: how far the picture adapts to the scene's light, in percent (0 = off), over how many seconds, and the most it may darken or brighten, in stops (1 = half or twice the light). | GPU cost: tiny (about 0.14 ms at 4K) — a small measurement and one pass at the game's resolution. |
| ↳ Time to adapt | [`auto_exposure_time`](../../totk.ini.example#L764) | slider | 1.5 | Adaptive exposure (Effects page, live), SDR and HDR: how far the picture adapts to the scene's light, in percent (0 = off), over how many seconds, and the most it may darken or brighten, in stops (1 = half or twice the light). | GPU cost: none on top of Adaptive exposure. |
| ↳ Darkest | [`auto_exposure_darken`](../../totk.ini.example#L765) | slider | 2 | Adaptive exposure (Effects page, live), SDR and HDR: how far the picture adapts to the scene's light, in percent (0 = off), over how many seconds, and the most it may darken or brighten, in stops (1 = half or twice the light). | GPU cost: none on top of Adaptive exposure. |
| ↳ Brightest | [`auto_exposure_brighten`](../../totk.ini.example#L766) | slider | 1.5 | Adaptive exposure (Effects page, live), SDR and HDR: how far the picture adapts to the scene's light, in percent (0 = off), over how many seconds, and the most it may darken or brighten, in stops (1 = half or twice the light). | GPU cost: none on top of Adaptive exposure. |

## Color

| Row | ini key | Control | Default | What it does | GPU cost |
|---|---|---|---|---|---|
| Color profile | [`color_preset`](../../totk.ini.example#L422) | choice | default | Last selected color profile: default, neutral, punchy, filmic, lulu, daydream, | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| 3D LUT (.cube) | [`color_lut`](../../totk.ini.example#L462) | choice | none | filename inside color-luts/ (.cube 33^3 or 65^3) | GPU cost: tiny (one 3D texture lookup in the existing color pass) — Tetrahedral is slightly smoother than Trilinear at near-zero cost. |
| ↳ LUT strength | [`color_lut_strength`](../../totk.ini.example#L463) | slider | 100 | 0 to 100 % | GPU cost: tiny (one 3D texture lookup in the existing color pass) — Tetrahedral is slightly smoother than Trilinear at near-zero cost. |
| Compare with the game's colors | [`color_bypass`](../../totk.ini.example#L424) | on/off | 0 | custom or a file of color-presets/ (Name.ini). | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| **Basics** | | | | | |
| Exposure | [`color_sdr_exposure`](../../totk.ini.example#L440) | slider | 0 | -2.0 to 2.0 EV (scene-linear) | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Exposure (scene) | [`color_hdr_exposure`](../../totk.ini.example#L503) | slider | 0 | HDR profile parity (-2.0 to 2.0 EV) | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Contrast | [`color_sdr_contrast`](../../totk.ini.example#L445) | slider | 100 | 50 to 200 % | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Contrast | [`color_hdr_contrast`](../../totk.ini.example#L506) | slider | 100 | 50 to 200 % | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Saturation | [`color_sdr_saturation`](../../totk.ini.example#L454) | slider | 100 | 0 to 200 % | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Saturation | [`color_hdr_saturation`](../../totk.ini.example#L509) | slider | 100 | 0 to 200 % | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Brightness | [`color_sdr_brightness`](../../totk.ini.example#L451) | slider | 0 | -30 to 30 % | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Temperature | [`color_sdr_scene_temp`](../../totk.ini.example#L441) | slider | 0 | -50 to 50 (scene-linear white balance) | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Temperature (scene) | [`color_hdr_temp`](../../totk.ini.example#L504) | slider | 0 | -50 to 50 | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| **Tone** (closed until opened) | | | | | |
| Tone curve | [`color_curve`](../../totk.ini.example#L436) | choice | game | game, filmic, agx | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Use game's built-in color grade | [`color_game_grade`](../../totk.ini.example#L437) | on/off | 1 | 1 = apply the game's built-in saturation grade, 0 = bypass | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Black point | [`color_sdr_black`](../../totk.ini.example#L443) | slider | 0 | -10 to 20 % | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| White point | [`color_sdr_white`](../../totk.ini.example#L444) | slider | 100 | 80 to 110 % | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Contrast pivot | [`color_sdr_pivot`](../../totk.ini.example#L446) | slider | 0.50 | 0.30 to 0.70 | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Contrast pivot | [`color_hdr_pivot`](../../totk.ini.example#L507) | slider | 0.50 | 0.30 to 0.70 | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Shadows | [`color_sdr_shadows`](../../totk.ini.example#L447) | slider | 0 | -50 to 50 % | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Highlights | [`color_sdr_highlights`](../../totk.ini.example#L448) | slider | 0 | -50 to 50 % | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| S-curve | [`color_sdr_scurve`](../../totk.ini.example#L449) | slider | 0 | 0 to 100 % | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Gamma | [`color_sdr_gamma`](../../totk.ini.example#L450) | slider | 1.00 | 0.50 to 2.00 | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Gamma | [`color_hdr_gamma`](../../totk.ini.example#L508) | slider | 1.00 | 0.50 to 2.00 | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Tint (scene) | [`color_sdr_scene_tint`](../../totk.ini.example#L442) | slider | 0 | -50 to 50 (scene-linear green/magenta tint) | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Tint (scene) | [`color_hdr_tint`](../../totk.ini.example#L505) | slider | 0 | -50 to 50 | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| **Color balance** (closed until opened) | | | | | |
| Vibrance | [`color_sdr_vibrance`](../../totk.ini.example#L455) | slider | 0 | -100 to 100 % | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Vibrance | [`color_hdr_vibrance`](../../totk.ini.example#L510) | slider | 0 | -100 to 100 % | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Chroma | [`color_sdr_chroma`](../../totk.ini.example#L456) | slider | 100 | 0 to 200 %: OkLab chroma, same hue and lightness, eased into the gamut | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Chroma | [`color_hdr_chroma`](../../totk.ini.example#L511) | slider | 100 | 0 to 200 %: OkLab chroma, same hue and lightness | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Hue shift | [`color_sdr_hue`](../../totk.ini.example#L457) | slider | 0 | -30 to 30 deg | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Hue shift | [`color_hdr_hue`](../../totk.ini.example#L512) | slider | 0 | -30 to 30 deg | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Temperature (trim) | [`color_sdr_temp`](../../totk.ini.example#L452) | slider | 0 | -50 to 50 | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Tint (trim) | [`color_sdr_tint`](../../totk.ini.example#L453) | slider | 0 | -50 to 50 | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Red gain | [`color_sdr_gain_r`](../../totk.ini.example#L458) | slider | 1.00 | 0.80 to 1.20 | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Green gain | [`color_sdr_gain_g`](../../totk.ini.example#L459) | slider | 1.00 | 0.80 to 1.20 | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Blue gain | [`color_sdr_gain_b`](../../totk.ini.example#L460) | slider | 1.00 | 0.80 to 1.20 | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Red gain | [`color_hdr_gain_r`](../../totk.ini.example#L513) | slider | 1.00 | 0.80 to 1.20 | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Green gain | [`color_hdr_gain_g`](../../totk.ini.example#L514) | slider | 1.00 | 0.80 to 1.20 | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Blue gain | [`color_hdr_gain_b`](../../totk.ini.example#L515) | slider | 1.00 | 0.80 to 1.20 | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Monochrome | [`color_sdr_mono`](../../totk.ini.example#L461) | on/off | 0 | 0 or 1 | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Monochrome | [`color_hdr_mono`](../../totk.ini.example#L516) | on/off | 0 | 0 or 1 | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| **One color at a time** (closed until opened) | | | | | |
| Red hue | [`color_red_hue`](../../totk.ini.example#L483) | slider | 0 | Colour ranges (SDR only): the hue and strength of one colour at a time, blended into its neighbours; brightness and greys stay. | GPU cost: tiny (one step in the existing color pass, skipped while every range is neutral) — safe on any GPU. |
| Red saturation | [`color_red_sat`](../../totk.ini.example#L484) | slider | 100 | 0 to 200 %: 0 removes this colour | GPU cost: tiny (one step in the existing color pass, skipped while every range is neutral) — safe on any GPU. |
| Yellow hue | [`color_yellow_hue`](../../totk.ini.example#L485) | slider | 0 | -45 to 45 deg | GPU cost: tiny (one step in the existing color pass, skipped while every range is neutral) — safe on any GPU. |
| Yellow saturation | [`color_yellow_sat`](../../totk.ini.example#L486) | slider | 100 | 0 to 200 % | GPU cost: tiny (one step in the existing color pass, skipped while every range is neutral) — safe on any GPU. |
| Green hue | [`color_green_hue`](../../totk.ini.example#L487) | slider | 0 | -45 to 45 deg | GPU cost: tiny (one step in the existing color pass, skipped while every range is neutral) — safe on any GPU. |
| Green saturation | [`color_green_sat`](../../totk.ini.example#L488) | slider | 100 | 0 to 200 % | GPU cost: tiny (one step in the existing color pass, skipped while every range is neutral) — safe on any GPU. |
| Cyan hue | [`color_cyan_hue`](../../totk.ini.example#L489) | slider | 0 | -45 to 45 deg | GPU cost: tiny (one step in the existing color pass, skipped while every range is neutral) — safe on any GPU. |
| Cyan saturation | [`color_cyan_sat`](../../totk.ini.example#L490) | slider | 100 | 0 to 200 % | GPU cost: tiny (one step in the existing color pass, skipped while every range is neutral) — safe on any GPU. |
| Blue hue | [`color_blue_hue`](../../totk.ini.example#L491) | slider | 0 | -45 to 45 deg | GPU cost: tiny (one step in the existing color pass, skipped while every range is neutral) — safe on any GPU. |
| Blue saturation | [`color_blue_sat`](../../totk.ini.example#L492) | slider | 100 | 0 to 200 % | GPU cost: tiny (one step in the existing color pass, skipped while every range is neutral) — safe on any GPU. |
| Magenta hue | [`color_magenta_hue`](../../totk.ini.example#L493) | slider | 0 | -45 to 45 deg | GPU cost: tiny (one step in the existing color pass, skipped while every range is neutral) — safe on any GPU. |
| Magenta saturation | [`color_magenta_sat`](../../totk.ini.example#L494) | slider | 100 | 0 to 200 % | GPU cost: tiny (one step in the existing color pass, skipped while every range is neutral) — safe on any GPU. |
| **Split toning and fade** (closed until opened) | | | | | |
| Shadow tint | [`color_split_shadows`](../../totk.ini.example#L497) | slider | 0 | Split toning (SDR only): one tint for the dark parts of the picture, one for the bright ones. | GPU cost: tiny (a few more lines in the existing color pass) — safe on any GPU. |
| Shadow color | [`color_split_shadow_hue`](../../totk.ini.example#L498) | slider | 220 | 0 to 360 deg: its colour | GPU cost: tiny (a few more lines in the existing color pass) — safe on any GPU. |
| Highlight tint | [`color_split_highlights`](../../totk.ini.example#L499) | slider | 0 | 0 to 100 %: strength of the highlight tint; 0 off | GPU cost: tiny (a few more lines in the existing color pass) — safe on any GPU. |
| Highlight color | [`color_split_highlight_hue`](../../totk.ini.example#L500) | slider | 40 | 0 to 360 deg: its colour | GPU cost: tiny (a few more lines in the existing color pass) — safe on any GPU. |
| Tint balance | [`color_split_balance`](../../totk.ini.example#L501) | slider | 0 | -100 to 100: below 0 the midtones take the shadow tint, above 0 the highlight one | GPU cost: tiny (a few more lines in the existing color pass) — safe on any GPU. |
| Fade | [`color_fade`](../../totk.ini.example#L502) | slider | 0 | 0 to 100 %: lifts black to grey like an old print (SDR only) | GPU cost: tiny (a few more lines in the existing color pass) — safe on any GPU. |
| **Clarity** (closed until opened) | | | | | |
| Clarity | [`color_clarity`](../../totk.ini.example#L465) | slider | 0 | 0 to 100 % | GPU cost: low (~0.2-0.4 ms when above 0%; larger radius samples more pixels) — leave 0% on weak GPUs if you want max FPS. |
| Clarity radius | [`color_clarity_radius`](../../totk.ini.example#L466) | slider | 3 | 1.0 to 8.0 px | GPU cost: low (~0.2-0.4 ms when above 0%; larger radius samples more pixels) — leave 0% on weak GPUs if you want max FPS. |
| Clarity threshold | [`color_clarity_thresh`](../../totk.ini.example#L467) | slider | 5 | 0 to 20 % | GPU cost: low (~0.2-0.4 ms when above 0%; larger radius samples more pixels) — leave 0% on weak GPUs if you want max FPS. |
| Clarity limit | [`color_clarity_limit`](../../totk.ini.example#L468) | slider | 18 | 1 to 18 %: the most clarity changes a pixel; lower avoids halos on strong edges | GPU cost: low (~0.2-0.4 ms when above 0%; larger radius samples more pixels) — leave 0% on weak GPUs if you want max FPS. |
| **Automatic correction** (closed until opened) | | | | | |
| Auto black point | [`color_auto_black`](../../totk.ini.example#L470) | slider | 0 | Automatic colour correction (SDR only): measured each frame and eased over color_auto_time seconds. | GPU cost: tiny (one small measuring pass of ~9,000 samples a frame) — safe on any GPU. |
| Auto white balance | [`color_auto_white`](../../totk.ini.example#L471) | slider | 0 | 0 to 100 %: makes the brightest colour neutral (white balance) | GPU cost: tiny (one small measuring pass of ~9,000 samples a frame) — safe on any GPU. |
| Auto midtones | [`color_auto_mid`](../../totk.ini.example#L472) | slider | 0 | 0 to 100 %: removes the colour cast left in the midtones | GPU cost: tiny (one small measuring pass of ~9,000 samples a frame) — safe on any GPU. |
| Adapt time | [`color_auto_time`](../../totk.ini.example#L473) | slider | 0.5 | 0.1 to 5 s: how long the correction takes to follow a change of scene | GPU cost: tiny (one small measuring pass of ~9,000 samples a frame) — safe on any GPU. |
| **Output** (closed until opened) | | | | | |
| SDR output depth | [`color_output_depth`](../../totk.ini.example#L438) | choice | auto | auto (10-bit SDR when available), 8bit, 10bit | GPU cost: none (10-bit output and dithering are virtually free) — keep Auto/Ordered to reduce sky banding. |
| Output dither | [`color_dither`](../../totk.ini.example#L439) | choice | ordered | off, ordered, triangular | GPU cost: none (10-bit output and dithering are virtually free) — keep Auto/Ordered to reduce sky banding. |
| LUT interpolation | [`color_lut_interp`](../../totk.ini.example#L464) | choice | tetrahedral | tetrahedral or trilinear | GPU cost: tiny (one 3D texture lookup in the existing color pass) — Tetrahedral is slightly smoother than Trilinear at near-zero cost. |

## Look presets

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| **Preset files** | | | | |
| Include the weather | [`look_weather`](../../totk.ini.example#L793) | on/off | 0 | Presets also save and set world_weather and world_blood_sky. |
| **Switch by itself** | | | | |
| Switch presets by themselves | [`look_auto`](../../totk.ini.example#L778) | on/off | 0 | Look presets (F1 > Graphics > Look presets): the picture settings (color, light, fog, depth of field, effects) as text files in the look-presets folder next to totk.exe. |
| **Day and night on the surface** | | | | |
| Day starts | [`look_day_start`](../../totk.ini.example#L788) | choice | 06:00 | the game's own time: when the day preset starts to fade in |
| Night starts | [`look_night_start`](../../totk.ini.example#L789) | choice | 19:00 | when the night preset starts to fade in |
| Day and night fade | [`look_fade`](../../totk.ini.example#L790) | slider | 30 | game minutes the change between day and night takes (0 to 180); about a second each |
| **Other places** | | | | |
| Fade between places | [`look_area_fade`](../../totk.ini.example#L791) | slider | 2 | seconds the change to another part of the world takes (0 to 10) |

## Shader manager

_This page's rows are actions or are built at run time, so there are no ini keys to list._

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
