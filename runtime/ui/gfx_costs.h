// One-line GPU cost and tuning notes for every row on the five Graphics pages (Display, Performance, Image quality,
// Lighting, Color & HDR).
// Single source of truth: runtime/ui/option_rows.cpp shows these under each row's description, installer/gui.py reads
// the DLSS/FSR lines from this file, tools/menu_map.py renders them into docs/settings-menu/*.md, and
// tests/settings_doc_check.py checks that every Graphics-tab row is listed once with no duplicate note strings.
// Measured GPU times come from docs/frame-times.md (RTX 4090 at 3840x2160; 1440p is ~0.44x, 1080p ~0.25x).
#pragma once

#include <string.h>

// Shared cost notes (one string literal per distinct note so nothing is duplicated).
static const char kGfxCostAction[] =
    "GPU cost: none — menu action or status readout only.";
static const char kGfxCostFpsLimit[] =
    "GPU cost: scales with the rate (each frame costs the same GPU time, so 120 FPS needs twice the GPU time of 60) — lower it to save power.";
static const char kGfxCostFrameGen[] =
    "GPU cost: low (one generated picture per drawn pair; the game runs at half the limit) — for 120 Hz displays with headroom.";
static const char kGfxCostFrameQueue[] =
    "GPU cost: none (overlaps CPU and GPU work; up to one frame more input delay) — on when frames drop at the limit.";
static const char kGfxCostBgFps[] =
    "GPU cost: lower while the window is in the background — cap it to save power when you switch away.";
static const char kGfxCostBench[] =
    "GPU cost: none while it is not running.";
static const char kGfxCostSceneFps[] =
    "GPU cost: lower while a menu or cutscene is shown.";
static const char kGfxCostOperationMode[] =
    "GPU cost: none from the port — the game chooses its own docked or handheld detail from this setting.";
static const char kGfxCostFullscreen[] =
    "GPU cost: none — change to switch between a window, borderless and exclusive fullscreen.";
static const char kGfxCostWindowSize[] =
    "GPU cost: none by itself (present scale only; Output resolution sets 3D cost) — change to resize the window.";
static const char kGfxCostPresent[] =
    "GPU cost: none — VSync prevents tearing; Mailbox lowers latency; Immediate removes sync wait when tearing is OK.";
static const char kGfxCostGpuIndex[] =
    "GPU cost: depends on the chosen adapter — change only on multi-GPU systems to force the discrete GPU.";
static const char kGfxCostPerfOverlay[] =
    "GPU cost: tiny (<0.1 ms; Pipeline adds GPU timer queries) — enable FPS/Full to check headroom or Pipeline to profile.";
static const char kGfxCostProfilerView[] =
    "GPU cost: none — changes how Pipeline overlay rows are grouped while profiling.";
static const char kGfxCostOutputRes[] =
    "GPU cost: very high (scales with pixel count; 1440p is 0.44x of 4K, 1080p 0.25x) — lower first when GPU-bound.";
static const char kGfxCostHudWidth[] =
    "GPU cost: none — constrains HUD width on ultrawide screens without changing 3D rendering.";
static const char kGfxCostRenderScale[] =
    "GPU cost: very high (scales with pixels squared; 83% is 0.69x of 100%) — lower to gain FPS, raise above 100% for SSAA.";
static const char kGfxCostDynamicRes[] =
    "GPU cost: saves GPU time when load spikes — keep On for smoother frames on weaker GPUs, Off for locked crispness.";
static const char kGfxCostUpscaler[] =
    "GPU cost: tiny (<0.2 ms at 4K) — FSR 1 is sharper than Bilinear when rendering below output resolution.";
static const char kGfxCostSharpness[] =
    "GPU cost: free (part of the FSR 1 upscaling pass) — adjust to taste when FSR 1 is active.";
static const char kGfxCostAspect[] =
    "GPU cost: none — presentation framing only; keep Fit unless you want the image stretched to fill the window.";
static const char kGfxCostMovieAspect[] =
    "GPU cost: none — affects pre-rendered cutscene framing only.";
static const char kGfxCostAniso[] =
    "GPU cost: tiny (<0.2 ms even at 16x on modern GPUs) — set 16x on desktop GPUs; lower only on very weak integrated GPUs.";
static const char kGfxCostDrawDistance[] =
    "GPU and CPU cost: low to moderate (more scenery stays drawn; 32-64 MiB more actor heap) — lower first in dense areas.";
static const char kGfxCostGrassRange[] =
    "GPU cost: moderate to high (CPU+GPU foliage draw grows with distance) — keep 1x on handhelds, raise 1.5x-2x on fast PCs.";
static const char kGfxCostLodBias[] =
    "GPU cost: low (slightly more texture bandwidth at negative bias) — use negative values for sharper textures, 0 if shimmering.";
static const char kGfxCostLodSteady[] =
    "GPU cost: none while the GPU keeps up; under load the scene stays at full size — leave it Off if the frame rate drops.";
static const char kGfxCostSceneUpscaler[] =
    "GPU cost: saves significant GPU time below native (~0.5-1.5 ms overhead) — enable DLSS or FSR 3.1/4 for higher FPS or crisp AA.";
static const char kGfxCostDlssMode[] =
    "GPU cost: DLAA adds ~0.8-1.5 ms at native; Quality/Balanced/Performance cut 3D pixels to boost FPS — pick based on GPU headroom.";
static const char kGfxCostFsrSharpness[] =
    "GPU cost: free (runs inside the FSR 3.1/4 pass) — raise for a crisper image or lower to reduce ringing.";
static const char kGfxCostDlssPreset[] =
    "GPU cost: similar across presets (transformer presets J/K can be slightly heavier) — leave Default unless tuning ghosting/sharpness.";
static const char kGfxCostDlssCharMask[] =
    "GPU cost: tiny (<0.1 ms) — raise if Link or NPCs shimmer under DLSS; keep Off if motion looks clean.";
static const char kGfxCostDlssFixedExposure[] =
    "GPU cost: none — toggle only if DLSS brightness flickers during dark/bright transitions.";
static const char kGfxCostDlaaEffectsAfter[] =
    "GPU cost: none — changes pass ordering; toggle if transparent effects blur or alias under DLSS/DLAA.";
static const char kGfxCostReflex[] =
    "GPU cost: near-zero (Boost raises GPU clocks slightly) — use Auto/On to cut input lag when GPU-bound.";
static const char kGfxCostShadowRes[] =
    "GPU cost: moderate (higher fixed map sizes cost more shadow fill and VRAM) — 1024-2048 fixes blocky close shadows on mid/high GPUs.";
static const char kGfxCostShadowScale[] =
    "GPU cost: moderate to high (2x is 4x shadow pixels, 4x is 16x) — 2x is the sweet spot; avoid 3x-4x on handhelds or 8 GB GPUs.";
static const char kGfxCostShadowRange[] =
    "GPU cost: low (same shadow map stretched further, slightly more caster draws) — raise to push cascade seams further out.";
static const char kGfxCostPcss[] =
    "GPU cost: moderate (~0.5-1.5 ms at 4K) — adds distance-soft sun shadows; leave 0 on handhelds or if GPU-bound.";
static const char kGfxCostContactShadows[] =
    "GPU cost: low to moderate (~0.3-0.8 ms at 4K) — adds fine foot/grass shadows; keep Off on low-power GPUs.";
static const char kGfxCostGtaoQuality[] =
    "GPU cost: ~1.0 ms at 4K full-res (RTX 4090) — leave Off on handhelds; Medium/High adds depth in corners and foliage.";
static const char kGfxCostGtaoParam[] =
    "GPU cost: none (tunes the active XeGTAO pass) — adjust strength or radius to taste once XeGTAO is enabled.";
static const char kGfxCostGameAo[] =
    "GPU cost: none (one half-size pass below 100 %) — lower it if far buildings show dark edges or flicker; XeGTAO can take its place.";
static const char kGfxCostSsrQuality[] =
    "GPU cost: heavy (~3.7 ms at 4K together with SSGI on RTX 4090) — keep Off on handhelds/mid GPUs; lower first if FPS drops.";
static const char kGfxCostSsrParam[] =
    "GPU cost: none (tunes the active SSR pass) — adjust reflection intensity once SSR is enabled.";
static const char kGfxCostSunShafts[] =
    "GPU cost: tiny (~0.05 ms on a fast GPU) — worked out at a quarter of the game's resolution.";
static const char kGfxCostLensFlare[] =
    "GPU cost: none (switches the game's own lens flare off; on saves its few draws).";
static const char kGfxCostLensFlareStrength[] =
    "GPU cost: none (the same draws, brighter or fainter).";
static const char kGfxCostLightBeams[] =
    "GPU cost: low — worked out at a quarter of the game's resolution.";
static const char kGfxCostWet[] =
    "GPU cost: low while it is wet, none while it is dry.";
static const char kGfxCostWetParam[] =
    "GPU cost: none (tunes the wet surfaces).";
static const char kGfxCostWater[] =
    "GPU cost: low, and only with water in view.";
static const char kGfxCostWaterParam[] =
    "GPU cost: none (picks the color).";
static const char kGfxCostParticles[] =
    "GPU cost: none at 0, else tiny (~0.04 ms with all kinds on a fast GPU) — one draw per kind, at the game's resolution.";
static const char kGfxCostRainWater[] =
    "GPU cost: none at 0 or in dry weather, else tiny (up to ~0.2 ms on a fast GPU).";
static const char kGfxCostEmitters[] =
    "GPU cost: none until a spot is placed, then tiny — one draw per spot near the camera.";
static const char kGfxCostWorldLights[] =
    "GPU cost: none until a light is placed, then small — one pass at the game's resolution, whose cost grows with the lights that overlap in the picture.";
static const char kGfxCostWorldLightParam[] =
    "GPU cost: none (a look of the placed light).";
static const char kGfxCostWorldLightShadows[] =
    "GPU cost: tiny — a light with shadows walks 24 steps through the depth on screen for each pixel it reaches.";
static const char kGfxCostSharpen[] =
    "GPU cost: tiny (about 0.07 ms at 4K) — one pass at the output resolution.";
static const char kGfxCostWatercolor[] =
    "GPU cost: high (about 4.3 ms at 4K, 1 ms at 1080p) — one pass at the output resolution, about the same for every brush size.";
static const char kGfxCostWatercolorParam[] =
    "GPU cost: none on top of Watercolor.";
static const char kGfxCostDepth[] =
    "GPU cost: tiny (about 0.11 ms at 4K) — one pass that color in focus, distance fog and the depth view share.";
static const char kGfxCostDepthParam[] =
    "GPU cost: none on top of the depth effect it belongs to.";
static const char kGfxCostAutoExposure[] =
    "GPU cost: tiny (about 0.14 ms at 4K) — a small measurement and one pass at the game's resolution.";
static const char kGfxCostAutoExposureParam[] =
    "GPU cost: none on top of Adaptive exposure.";
static const char kGfxCostMotionBlurObjects[] =
    "GPU cost: small (about 0.6 ms at 4K) — less with DLSS, FSR or TAA on, which need the same motion anyway.";
static const char kGfxCostMotionBlur[] =
    "GPU cost: tiny (~0.07 ms on a fast GPU) — two passes at the game's resolution.";
static const char kGfxCostCloudShadows[] =
    "GPU cost: none to tiny — the game already draws its lighting through the cloud map.";
static const char kGfxCostSkyColor[] =
    "GPU cost: tiny — recolors one or a few small pictures a frame.";
static const char kGfxCostVfog[] =
    "GPU cost: low — walked at a quarter of the game's resolution.";
static const char kGfxCostVfogParam[] =
    "GPU cost: none on top of the fog itself.";
static const char kGfxCostVfogLamps[] =
    "GPU cost: low — grows with the lamps near the camera, 12 at most.";
static const char kGfxCostFog[] =
    "GPU cost: none — the game draws its own fog with other numbers.";
static const char kGfxCostScenery[] =
    "GPU cost: none to tiny (heavier fog or more clouds draw what the game would draw anyway) — restart to apply.";
static const char kGfxCostSsgiQuality[] =
    "GPU cost: heavy (~3.7 ms at 4K together with SSR on RTX 4090) — high GPU hit; keep Off unless you have strong GPU headroom.";
static const char kGfxCostSsgiParam[] =
    "GPU cost: none (tunes the active SSGI pass) — adjust bounce intensity once SSGI is enabled.";
static const char kGfxCostHwrt[] =
    "GPU cost: Low ~1.2 ms, Medium ~2.3 ms, High ~2.5 ms at 1080p (RTX 4090) — experimental, Off by default; turning it on needs a restart.";
static const char kGfxCostHwrtParts[] =
    "GPU cost: ~1 ms to capture the scene for either part, plus ~0.3 ms each for the shadows and the occlusion (RTX 4090, 1080p).";
static const char kGfxCostRtSky[] =
    "GPU cost: ~0.5 to 0.9 ms while above 0 % (RTX 4090, 1080p) — the strength itself costs nothing.";
static const char kGfxCostRtGi[] =
    "GPU cost: ~0.3 ms and 46 MB of VRAM while above 0 % (RTX 4090) — the strength itself costs nothing.";
static const char kGfxCostRtAmbient[] =
    "GPU cost: next to nothing on top of Bounce light; with that off, its ~0.3 ms (RTX 4090) and 46 MB of VRAM, plus the static cells' cost.";
static const char kGfxCostRtChars[] =
    "GPU cost: ~1.4 ms with a character filling the picture, ~0.2 to 0.6 ms at the usual distance (4K, RTX 4090), plus 95 MB of VRAM.";
static const char kGfxCostRtLights[] =
    "GPU cost: none until a light is placed, then light (one ray per pixel for each placed light).";
static const char kGfxCostHwrtParam[] =
    "GPU cost: none (tunes the active hardware RT pass) — applies only while Hardware ray tracing is enabled.";
static const char kGfxCostRtStaticCache[] =
    "GPU cost: light (0.1 to 0.5 ms on RTX 4090, up to 0.9 ms while moving) plus 140 MB of VRAM — Off by default; outdoors the difference is too small to see.";
static const char kGfxCostCelShading[] =
    "GPU cost: none — artistic toggle only; turn Off only if you want smooth non-toon shading.";
static const char kGfxCostEyeLight[] =
    "GPU cost: none to measure — one small pass that only works on eye pixels.";
static const char kGfxCostAaSummary[] =
    "GPU cost: summary of measured 4K RTX 4090 AA costs (SMAA <0.6 ms vs MSAA 4x ~8.5 ms) — use this to pick an AA path.";
static const char kGfxCostFxaa[] =
    "GPU cost: very low (~0.1-0.2 ms) — turn Off when using DLAA, SMAA or MSAA to avoid extra blur.";
static const char kGfxCostSmaa[] =
    "GPU cost: low (<0.6 ms at 4K with color grading and present on RTX 4090) — best lightweight AA on its own; on top of DLAA it smooths moving edges, for a slightly softer picture.";
static const char kGfxCostMsaa[] =
    "GPU cost: very high (~8.5 ms at 4K 4x on RTX 4090, largest hit in the fork) — prefer DLAA or SMAA unless you have huge headroom.";
static const char kGfxCostMsaaShading[] =
    "GPU cost: extreme in Supersample mode (runs fragment shading per sample; 8x SSAA drops 4K RTX 4090 to ~34 fps) — keep Standard.";
static const char kGfxCostDownscaler[] =
    "GPU cost: low (~0.2-0.4 ms when supersampling) — active only when Output resolution exceeds window size; Lanczos3 is sharpest.";
static const char kGfxCostColorPass[] =
    "GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely.";
static const char kGfxCostColorLut[] =
    "GPU cost: tiny (one 3D texture lookup in the existing color pass) — Tetrahedral is slightly smoother than Trilinear at near-zero cost.";
static const char kGfxCostColorClarity[] =
    "GPU cost: low (~0.2-0.4 ms when above 0%; larger radius samples more pixels) — leave 0% on weak GPUs if you want max FPS.";
static const char kGfxCostColorAuto[] =
    "GPU cost: tiny (one small measuring pass of ~9,000 samples a frame) — safe on any GPU.";
static const char kGfxCostColorBloom[] =
    "GPU cost: low (~0.1-0.3 ms at 1080p, more at 4K and with a wider glow) — fine on most GPUs.";
static const char kGfxCostColorFilm[] =
    "GPU cost: tiny (a few more lines in the existing color pass) — safe on any GPU.";
static const char kGfxCostColorRanges[] =
    "GPU cost: tiny (one step in the existing color pass, skipped while every range is neutral) — safe on any GPU.";
static const char kGfxCostColorOutput[] =
    "GPU cost: none (10-bit output and dithering are virtually free) — keep Auto/Ordered to reduce sky banding.";
static const char kGfxCostHdr[] =
    "GPU cost: near-zero (uses a 10-bit PQ swapchain) — enable only on an HDR display; tune peak/paper-white nits to match your screen.";

typedef struct {
    const char *key;
    const char *note;
} GfxCostEntry;

static const GfxCostEntry kGfxCosts[] = {
    // Screen tab
    {"TOTK_FULLSCREEN", kGfxCostFullscreen},
    {"TOTK_WINDOW_SIZE", kGfxCostWindowSize},
    {"##window_size_typed", kGfxCostWindowSize},
    {"TOTK_VK_PRESENT", kGfxCostPresent},
    {"TOTK_GPU_INDEX", kGfxCostGpuIndex},
    {"TOTK_PERF_OVERLAY", kGfxCostPerfOverlay},
    {"TOTK_PROFILER_VIEW", kGfxCostProfilerView},
    {"##prof_pin", kGfxCostAction},
    {"##prof_csv", kGfxCostAction},
    {"##bench_run", kGfxCostAction},
    {"##device_preset", kGfxCostAction},
    {"TOTK_OUTPUT_RES", kGfxCostOutputRes},
    {"##output_res_typed", kGfxCostOutputRes},
    {"##shape_prepare", kGfxCostAction},
    {"TOTK_HUD_WIDTH", kGfxCostHudWidth},
    {"TOTK_RENDER_SCALE", kGfxCostRenderScale},
    {"##render_scale_exact", kGfxCostRenderScale},
    {"TOTK_DYNAMIC_RES", kGfxCostDynamicRes},
    {"TOTK_UPSCALER", kGfxCostUpscaler},
    {"TOTK_SHARPNESS", kGfxCostSharpness},
    {"TOTK_ASPECT", kGfxCostAspect},
    {"TOTK_MOVIE_ASPECT", kGfxCostMovieAspect},
    {"TOTK_ANISO", kGfxCostAniso},
    {"TOTK_GRASS_RANGE", kGfxCostGrassRange},
    {"TOTK_LOD_BIAS", kGfxCostLodBias},
    {"TOTK_DRAW_DISTANCE", kGfxCostDrawDistance},
    {"TOTK_LOD_STEADY", kGfxCostLodSteady},
    {"TOTK_SCENE_UPSCALER", kGfxCostSceneUpscaler},
    {"TOTK_DLSS", kGfxCostDlssMode},
    {"TOTK_FSR_SHARPNESS", kGfxCostFsrSharpness},
    {"TOTK_DLSS_PRESET", kGfxCostDlssPreset},
    {"TOTK_DLSS_CHAR_MASK", kGfxCostDlssCharMask},
    {"TOTK_DLSS_FIXED_EXPOSURE", kGfxCostDlssFixedExposure},
    {"TOTK_DLAA_EFFECTS_AFTER", kGfxCostDlaaEffectsAfter},
    {"TOTK_REFLEX", kGfxCostReflex},

    // Performance page
    {"TOTK_FPS_LIMIT", kGfxCostFpsLimit},
    {"##fps_limit_exact", kGfxCostFpsLimit},
    {"TOTK_FRAME_GEN", kGfxCostFrameGen},
    {"TOTK_FRAME_QUEUE", kGfxCostFrameQueue},
    {"TOTK_BG_FPS", kGfxCostBgFps},
    {"##bench_flight", kGfxCostBench},
    {"TOTK_BENCH_FLIGHT", kGfxCostBench},
    {"TOTK_BENCH_LOOP", kGfxCostBench},
    {"TOTK_MENU_FPS", kGfxCostSceneFps},
    {"TOTK_CUTSCENE_FPS", kGfxCostSceneFps},
    {"TOTK_OPERATION_MODE", kGfxCostOperationMode},

    // Lighting tab
    {"TOTK_SHADOW_RES", kGfxCostShadowRes},
    {"TOTK_SHADOW_SCALE", kGfxCostShadowScale},
    {"TOTK_SHADOW_RANGE", kGfxCostShadowRange},
    {"TOTK_PCSS", kGfxCostPcss},
    {"TOTK_CONTACT_SHADOWS", kGfxCostContactShadows},
    {"TOTK_GTAO_QUALITY", kGfxCostGtaoQuality},
    {"TOTK_GTAO_STRENGTH", kGfxCostGtaoParam},
    {"TOTK_GTAO_RADIUS", kGfxCostGtaoParam},
    {"TOTK_GAME_AO", kGfxCostGameAo},
    {"TOTK_SSR_QUALITY", kGfxCostSsrQuality},
    {"TOTK_SSR_STRENGTH", kGfxCostSsrParam},
    {"TOTK_SSGI_QUALITY", kGfxCostSsgiQuality},
    {"TOTK_SSGI_BOUNCE", kGfxCostSsgiParam},
    {"TOTK_SUN_SHAFTS", kGfxCostSunShafts},
    {"TOTK_MOTION_BLUR", kGfxCostMotionBlur},
    {"##fx_bypass", kGfxCostAction},
    {"TOTK_MOTION_BLUR_OBJECTS", kGfxCostMotionBlurObjects},
    {"TOTK_AUTO_EXPOSURE", kGfxCostAutoExposure},
    {"TOTK_AUTO_EXPOSURE_TIME", kGfxCostAutoExposureParam},
    {"TOTK_AUTO_EXPOSURE_DARKEN", kGfxCostAutoExposureParam},
    {"TOTK_AUTO_EXPOSURE_BRIGHTEN", kGfxCostAutoExposureParam},
    {"TOTK_DEPTH_COLOR", kGfxCostDepth},
    {"TOTK_DEPTH_FOG", kGfxCostDepth},
    {"TOTK_DEPTH_COLOR_RANGE", kGfxCostDepthParam},
    {"TOTK_DEPTH_COLOR_BLEND", kGfxCostDepthParam},
    {"TOTK_DEPTH_COLOR_DARKEN", kGfxCostDepthParam},
    {"TOTK_DEPTH_FOG_START", kGfxCostDepthParam},
    {"TOTK_DEPTH_FOG_END", kGfxCostDepthParam},
    {"TOTK_DEPTH_FOG_CUTOFF", kGfxCostDepthParam},
    {"TOTK_DEPTH_FOG_FOCUS", kGfxCostDepthParam},
    {"##depth_fog_color", kGfxCostDepthParam},
    {"TOTK_DEPTH_VIEW", kGfxCostDepthParam},
    {"##depth_fog_green", kGfxCostAction},
    {"TOTK_WATERCOLOR", kGfxCostWatercolor},
    {"TOTK_WATERCOLOR_EDGES", kGfxCostWatercolorParam},
    {"TOTK_SCENE_SHARPEN", kGfxCostSharpen},
    {"TOTK_HIDE_LENS_FLARE", kGfxCostLensFlare},
    {"TOTK_LENS_FLARE", kGfxCostLensFlareStrength},
    {"TOTK_LIGHT_BEAMS", kGfxCostLightBeams},
    {"TOTK_WET_SURFACES", kGfxCostWet},
    {"TOTK_WET_PUDDLES", kGfxCostWetParam},
    {"TOTK_WET_ALWAYS", kGfxCostWetParam},
    {"TOTK_WATER_WAVES", kGfxCostWater},
    {"TOTK_WATER_CLARITY", kGfxCostWater},
    {"TOTK_WATER_TINT", kGfxCostWater},
    {"TOTK_WATER_CAUSTICS", kGfxCostWater},
    {"TOTK_WATER_FOAM", kGfxCostWater},
    {"TOTK_WATER_GLOW", kGfxCostWater},
    {"TOTK_WATER_RAIN", kGfxCostWater},
    {"TOTK_WATER_TINT_COLOR", kGfxCostWaterParam},
    {"TOTK_WORLD_LIGHTS", kGfxCostWorldLights},
    {"TOTK_WORLD_LIGHT_COLOR", kGfxCostWorldLightParam},
    {"TOTK_WORLD_LIGHT_BRIGHTNESS", kGfxCostWorldLightParam},
    {"TOTK_WORLD_LIGHT_RADIUS", kGfxCostWorldLightParam},
    {"TOTK_WORLD_LIGHT_SHADOWS", kGfxCostWorldLightShadows},
    {"TOTK_WORLD_LIGHT_SHAPE", kGfxCostWorldLightParam},
    {"TOTK_WORLD_LIGHT_AIM", kGfxCostWorldLightParam},
    {"TOTK_WORLD_LIGHT_HEADING", kGfxCostWorldLightParam},
    {"TOTK_WORLD_LIGHT_TILT", kGfxCostWorldLightParam},
    {"TOTK_WORLD_LIGHT_CONE", kGfxCostWorldLightParam},
    {"TOTK_WORLD_LIGHT_SOFTNESS", kGfxCostWorldLightParam},
    {"TOTK_WORLD_LIGHT_FOLLOW", kGfxCostWorldLightParam},
    {"TOTK_WORLD_LIGHT_GLOW", kGfxCostWorldLightParam},
    {"##wlight_pick", kGfxCostWorldLightParam},
    {"##wlight_side", kGfxCostWorldLightParam},
    {"##wlight_height", kGfxCostWorldLightParam},
    {"##wlight_ahead", kGfxCostWorldLightParam},
    {"##wlight_point_camera", kGfxCostAction},
    {"##wlight_point_character", kGfxCostAction},
    {"##wlight_here", kGfxCostAction},
    {"##wlight_copy", kGfxCostAction},
    {"##wlight_remove", kGfxCostAction},
    {"##wlight_place", kGfxCostAction},
    {"##wlight_clear", kGfxCostAction},
    {"TOTK_PARTICLES_WHEN", kGfxCostParticles},
    {"TOTK_PARTICLES_FIREFLIES", kGfxCostParticles},
    {"TOTK_PARTICLES_BUTTERFLIES", kGfxCostParticles},
    {"TOTK_PARTICLES_LEAVES", kGfxCostParticles},
    {"TOTK_PARTICLES_ASH", kGfxCostParticles},
    {"TOTK_PARTICLES_SNOW", kGfxCostParticles},
    {"TOTK_RAIN_LENS", kGfxCostRainWater},
    {"TOTK_RAIN_DRIPS", kGfxCostRainWater},
    {"TOTK_EMITTERS", kGfxCostEmitters},
    {"TOTK_EMITTER_KIND", kGfxCostEmitters},
    {"TOTK_EMITTER_AMOUNT", kGfxCostEmitters},
    {"TOTK_EMITTER_RADIUS", kGfxCostEmitters},
    {"##emitter_place", kGfxCostAction},
    {"##emitter_clear", kGfxCostAction},
    {"TOTK_FOG", kGfxCostFog},
    {"TOTK_CLOUD_SHADOWS", kGfxCostCloudShadows},
    {"TOTK_SKY_BRIGHTNESS", kGfxCostSkyColor},
    {"TOTK_SKY_SATURATION", kGfxCostSkyColor},
    {"TOTK_SKY_TINT", kGfxCostSkyColor},
    {"TOTK_SKY_HUE", kGfxCostSkyColor},
    {"TOTK_ENV_BRIGHTNESS", kGfxCostSkyColor},
    {"TOTK_ENV_SATURATION", kGfxCostSkyColor},
    {"TOTK_ENV_TINT", kGfxCostSkyColor},
    {"TOTK_ENV_HUE", kGfxCostSkyColor},
    {"TOTK_VFOG", kGfxCostVfog},
    {"TOTK_VFOG_HEIGHT", kGfxCostVfogParam},
    {"TOTK_VFOG_START", kGfxCostVfogParam},
    {"TOTK_VFOG_SUN", kGfxCostVfogParam},
    {"TOTK_VFOG_LAMPS", kGfxCostVfogLamps},
    {"TOTK_VFOG_TINT", kGfxCostVfogParam},
    {"TOTK_VFOG_HUE", kGfxCostVfogParam},
    {"TOTK_SCENERY_SKY_FOG", kGfxCostScenery},
    {"TOTK_SCENERY_CAVE_FOG", kGfxCostScenery},
    {"TOTK_SCENERY_INDOOR_FOG", kGfxCostScenery},
    {"TOTK_SCENERY_BLOOM", kGfxCostScenery},
    {"TOTK_SCENERY_DAY_LIGHT", kGfxCostScenery},
    {"TOTK_SCENERY_NIGHT_LIGHT", kGfxCostScenery},
    {"TOTK_SCENERY_CAVE_LIGHT", kGfxCostScenery},
    {"TOTK_SCENERY_GLOW", kGfxCostScenery},
    {"TOTK_SCENERY_GLOW_REACH", kGfxCostScenery},
    {"TOTK_SCENERY_CLOUD_DENSITY", kGfxCostScenery},
    {"TOTK_SCENERY_CLOUD_OPACITY", kGfxCostScenery},
    {"TOTK_SCENERY_CLOUD_SIZE", kGfxCostScenery},
    {"TOTK_SCENERY_CLOUD_SPEED", kGfxCostScenery},
    {"TOTK_SCENERY_CLOUD_HIGH", kGfxCostScenery},
    {"TOTK_SCENERY_SKY_BIOMES", kGfxCostScenery},
    {"TOTK_RT_PRESET", kGfxCostHwrt},
    {"TOTK_HWRT", kGfxCostHwrtParts},
    {"TOTK_HWRT_STRENGTH", kGfxCostHwrtParam},
    {"TOTK_HWRT_SOFTNESS", kGfxCostHwrtParam},
    {"TOTK_HWRT_SHADOW_DIST", kGfxCostHwrtParam},
    {"TOTK_HWRT_SKY", kGfxCostRtSky},
    {"TOTK_RTGI", kGfxCostRtGi},
    {"TOTK_RT_AMBIENT", kGfxCostRtAmbient},
    {"TOTK_HWRT_CHARS", kGfxCostRtChars},
    {"TOTK_HWRT_LIGHTS", kGfxCostRtLights},
    {"TOTK_RT_STATIC_CACHE", kGfxCostRtStaticCache},
    {"TOTK_CEL_SHADING", kGfxCostCelShading},
    {"TOTK_EYE_LIGHT", kGfxCostEyeLight},

    // Anti-aliasing tab
    {"##aa_cost", kGfxCostAaSummary},
    {"TOTK_FXAA", kGfxCostFxaa},
    {"TOTK_SMAA", kGfxCostSmaa},
    {"TOTK_MSAA", kGfxCostMsaa},
    {"TOTK_MSAA_SHADING", kGfxCostMsaaShading},
    {"TOTK_DOWNSCALER", kGfxCostDownscaler},

    // Color tab
    {"##cg_st_grade", kGfxCostAction},
    {"##cg_st_out", kGfxCostAction},
    {"TOTK_COLOR_BYPASS", kGfxCostColorPass},
    {"##cg_reset", kGfxCostAction},
    {"TOTK_COLOR_PRESET", kGfxCostColorPass},
    {"##cg_save_preset", kGfxCostAction},
    {"##cg_copy_hdr", kGfxCostAction},
    {"TOTK_COLOR_CURVE", kGfxCostColorPass},
    {"TOTK_COLOR_GAME_GRADE", kGfxCostColorPass},
    {"TOTK_COLOR_SDR_EXPOSURE", kGfxCostColorPass},
    {"TOTK_COLOR_SDR_SCENE_TEMP", kGfxCostColorPass},
    {"TOTK_COLOR_SDR_SCENE_TINT", kGfxCostColorPass},
    {"TOTK_COLOR_HDR_EXPOSURE", kGfxCostColorPass},
    {"TOTK_COLOR_HDR_TEMP", kGfxCostColorPass},
    {"TOTK_COLOR_HDR_TINT", kGfxCostColorPass},
    {"TOTK_COLOR_SDR_BLACK", kGfxCostColorPass},
    {"TOTK_COLOR_SDR_WHITE", kGfxCostColorPass},
    {"TOTK_COLOR_SDR_CONTRAST", kGfxCostColorPass},
    {"TOTK_COLOR_SDR_PIVOT", kGfxCostColorPass},
    {"TOTK_COLOR_SDR_SHADOWS", kGfxCostColorPass},
    {"TOTK_COLOR_SDR_HIGHLIGHTS", kGfxCostColorPass},
    {"TOTK_COLOR_SDR_SCURVE", kGfxCostColorPass},
    {"TOTK_COLOR_SDR_GAMMA", kGfxCostColorPass},
    {"TOTK_COLOR_SDR_BRIGHTNESS", kGfxCostColorPass},
    {"TOTK_COLOR_HDR_CONTRAST", kGfxCostColorPass},
    {"TOTK_COLOR_HDR_PIVOT", kGfxCostColorPass},
    {"TOTK_COLOR_HDR_GAMMA", kGfxCostColorPass},
    {"TOTK_COLOR_SDR_SATURATION", kGfxCostColorPass},
    {"TOTK_COLOR_SDR_VIBRANCE", kGfxCostColorPass},
    {"TOTK_COLOR_SDR_CHROMA", kGfxCostColorPass},
    {"TOTK_COLOR_SDR_HUE", kGfxCostColorPass},
    {"TOTK_COLOR_SDR_TEMP", kGfxCostColorPass},
    {"TOTK_COLOR_SDR_TINT", kGfxCostColorPass},
    {"TOTK_COLOR_SDR_GAIN_R", kGfxCostColorPass},
    {"TOTK_COLOR_SDR_GAIN_G", kGfxCostColorPass},
    {"TOTK_COLOR_SDR_GAIN_B", kGfxCostColorPass},
    {"TOTK_COLOR_SDR_MONO", kGfxCostColorPass},
    {"TOTK_COLOR_HDR_SATURATION", kGfxCostColorPass},
    {"TOTK_COLOR_HDR_VIBRANCE", kGfxCostColorPass},
    {"TOTK_COLOR_HDR_CHROMA", kGfxCostColorPass},
    {"TOTK_COLOR_HDR_HUE", kGfxCostColorPass},
    {"TOTK_COLOR_HDR_GAIN_R", kGfxCostColorPass},
    {"TOTK_COLOR_HDR_GAIN_G", kGfxCostColorPass},
    {"TOTK_COLOR_HDR_GAIN_B", kGfxCostColorPass},
    {"TOTK_COLOR_HDR_MONO", kGfxCostColorPass},
    {"TOTK_COLOR_LUT", kGfxCostColorLut},
    {"TOTK_COLOR_LUT_STRENGTH", kGfxCostColorLut},
    {"TOTK_COLOR_LUT_INTERP", kGfxCostColorLut},
    {"##cg_lut_info", kGfxCostAction},
    {"##cg_lut_reload", kGfxCostAction},
    {"TOTK_COLOR_CLARITY", kGfxCostColorClarity},
    {"TOTK_COLOR_CLARITY_RADIUS", kGfxCostColorClarity},
    {"TOTK_COLOR_CLARITY_THRESH", kGfxCostColorClarity},
    {"TOTK_COLOR_CLARITY_LIMIT", kGfxCostColorClarity},
    {"TOTK_COLOR_AUTO_BLACK", kGfxCostColorAuto},
    {"TOTK_COLOR_AUTO_WHITE", kGfxCostColorAuto},
    {"TOTK_COLOR_AUTO_MID", kGfxCostColorAuto},
    {"TOTK_COLOR_AUTO_TIME", kGfxCostColorAuto},
    {"TOTK_COLOR_BLOOM", kGfxCostColorBloom},
    {"TOTK_COLOR_BLOOM_THRESHOLD", kGfxCostColorBloom},
    {"TOTK_COLOR_BLOOM_WIDTH", kGfxCostColorBloom},
    {"TOTK_COLOR_VIGNETTE", kGfxCostColorFilm},
    {"TOTK_COLOR_GRAIN", kGfxCostColorFilm},
    {"TOTK_COLOR_CHROMATIC", kGfxCostColorFilm},
    {"TOTK_COLOR_RED_HUE", kGfxCostColorRanges},
    {"TOTK_COLOR_RED_SAT", kGfxCostColorRanges},
    {"TOTK_COLOR_YELLOW_HUE", kGfxCostColorRanges},
    {"TOTK_COLOR_YELLOW_SAT", kGfxCostColorRanges},
    {"TOTK_COLOR_GREEN_HUE", kGfxCostColorRanges},
    {"TOTK_COLOR_GREEN_SAT", kGfxCostColorRanges},
    {"TOTK_COLOR_CYAN_HUE", kGfxCostColorRanges},
    {"TOTK_COLOR_CYAN_SAT", kGfxCostColorRanges},
    {"TOTK_COLOR_BLUE_HUE", kGfxCostColorRanges},
    {"TOTK_COLOR_BLUE_SAT", kGfxCostColorRanges},
    {"TOTK_COLOR_MAGENTA_HUE", kGfxCostColorRanges},
    {"TOTK_COLOR_MAGENTA_SAT", kGfxCostColorRanges},
    {"TOTK_COLOR_SPLIT_SHADOWS", kGfxCostColorFilm},
    {"TOTK_COLOR_SPLIT_SHADOW_HUE", kGfxCostColorFilm},
    {"TOTK_COLOR_SPLIT_HIGHLIGHTS", kGfxCostColorFilm},
    {"TOTK_COLOR_SPLIT_HIGHLIGHT_HUE", kGfxCostColorFilm},
    {"TOTK_COLOR_SPLIT_BALANCE", kGfxCostColorFilm},
    {"TOTK_COLOR_FADE", kGfxCostColorFilm},
    {"TOTK_COLOR_OUTPUT_DEPTH", kGfxCostColorOutput},
    {"TOTK_COLOR_DITHER", kGfxCostColorOutput},
    {"TOTK_HDR", kGfxCostHdr},
    {"TOTK_HDR_PEAK_NITS", kGfxCostHdr},
    {"TOTK_HDR_GAME_NITS", kGfxCostHdr},
    {"TOTK_HDR_UI_NITS", kGfxCostHdr},
    {"TOTK_HDR_HUE", kGfxCostHdr},
};

static inline const char *gfx_cost_note(const char *key) {
    if (!key || !*key) return NULL;
    for (size_t i = 0; i < sizeof kGfxCosts / sizeof kGfxCosts[0]; i++) {
        if (!strcmp(kGfxCosts[i].key, key)) return kGfxCosts[i].note;
    }
    return NULL;
}
