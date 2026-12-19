# Lighting tab

This tab sits in the **Graphics** group of the left rail; **F1** opens the menu.

[← previous tab](image-quality.md) · [All tabs](../settings-menu.md) · [next tab →](color--hdr.md)

![Lighting tab](../images/tabs/lighting.png)

| Row | ini key | Control | Default | What it does | GPU cost |
|---|---|---|---|---|---|
| **Shadows** | | | | | |
| Shadow Resolution | [`shadow_res`](../../totk.ini.example#L461) | choice | game | Sun shadow map size: game (the game's own, which changes with the view and drops to about 400 near the ground, so leaf shadows look blocky and jump) or a fixed 256, 512, 768, 1024, 1536 or 2048. | GPU cost: moderate (higher fixed map sizes cost more shadow fill and VRAM) — 1024-2048 fixes blocky close shadows on mid/high GPUs. |
| Shadow resolution | [`shadow_scale`](../../totk.ini.example#L467) | choice | 1 | Shadow map resolution: the game's sun cascades are 960x960 (and its static shadow maps 1440 and 720) whatever the game resolution; 2 to 4 draws them that many times larger on each side, for sharper shadows. | GPU cost: moderate to high (2x is 4x shadow pixels, 4x is 16x) — 2x is the sweet spot; avoid 3x-4x on handhelds or 8 GB GPUs. |
| Shadow cascade range | [`shadow_range`](../../totk.ini.example#L470) | choice | 100 | Sun shadow cascade range in percent of the game's (its cascades end at 20, 40, 80 and 160 m), 50 to 400: higher moves the steps where shadows turn softer further away, and spreads the shadow map over more ground. | GPU cost: low (same shadow map stretched further, slightly more caster draws) — raise to push cascade seams further out. |
| Soft shadows | [`pcss`](../../totk.ini.example#L499) | slider | 0 | Soft sun shadows (PCSS), percent of the default penumbra width (0 to 200; 0 = the game's own four-tap filter): sharp where an object meets the ground and softer the further its shadow falls. | GPU cost: moderate (~0.5-1.5 ms at 4K) — adds distance-soft sun shadows; leave 0 on handhelds or if GPU-bound. |
| Contact shadows | [`contact_shadows`](../../totk.ini.example#L494) | slider | 0 | Screen-space contact shadows, strength in percent (0 = off): after the game lights its scene, each pixel traces a short way toward the sun through the depth buffer and darkens where something close blocks it, adding the small shadows at feet, under stones and in grass that the shadow maps miss. | GPU cost: low to moderate (~0.3-0.8 ms at 4K) — adds fine foot/grass shadows; keep Off on low-power GPUs. |
| **Ambient occlusion** | | | | | |
| Ambient occlusion (XeGTAO) | [`gtao_quality`](../../totk.ini.example#L571) | choice | off | off, low, medium, high, ultra | GPU cost: ~1.0 ms at 4K full-res (RTX 4090) — leave Off on handhelds; Medium/High adds depth in corners and foliage. |
| GTAO strength | [`gtao_strength`](../../totk.ini.example#L572) | slider | 100 | 0 to 200 % | GPU cost: none (tunes the active XeGTAO pass) — adjust strength or radius to taste once XeGTAO is enabled. |
| GTAO world radius | [`gtao_radius`](../../totk.ini.example#L573) | slider | 1.0 | 0.2 to 3.0 m | GPU cost: none (tunes the active XeGTAO pass) — adjust strength or radius to taste once XeGTAO is enabled. |
| **Screen-space reflections** | | | | | |
| Screen-space reflections (SSR) | [`ssr_quality`](../../totk.ini.example#L583) | choice | off | off, low, medium, high | GPU cost: heavy (~3.7 ms at 4K together with SSGI on RTX 4090) — keep Off on handhelds/mid GPUs; lower first if FPS drops. |
| SSR strength | [`ssr_strength`](../../totk.ini.example#L584) | slider | 65 | 0 to 100 % | GPU cost: none (tunes the active SSR pass) — adjust reflection intensity once SSR is enabled. |
| **Screen-space global illumination** | | | | | |
| Screen-space GI (SSGI) | [`ssgi_quality`](../../totk.ini.example#L585) | choice | off | off, low, medium, high | GPU cost: heavy (~3.7 ms at 4K together with SSR on RTX 4090) — high GPU hit; keep Off unless you have strong GPU headroom. |
| SSGI bounce intensity | [`ssgi_bounce`](../../totk.ini.example#L586) | slider | 100 | 0 to 200 % | GPU cost: none (tunes the active SSGI pass) — adjust bounce intensity once SSGI is enabled. |
| **Atmosphere** | | | | | |
| Sun rays | [`sun_shafts`](../../totk.ini.example#L592) | slider | 0 | Sun shafts, strength in percent (0 = off): beams of light and shade in the air where trees, cliffs and clouds stand in front of the sun. | GPU cost: tiny (~0.05 ms on a fast GPU) — worked out at a quarter of the game's resolution. |
| Light beams | [`light_beams`](../../totk.ini.example#L597) | slider | 0 | Light beams, strength in percent (0 = off): sunlight made visible in the air where trees, cliffs and roofs shade part of it, worked out from the game's own shadow maps at a quarter of the scene's size. | GPU cost: low — worked out at a quarter of the game's resolution. |
| Motion blur | [`motion_blur`](../../totk.ini.example#L614) | slider | 0 | Camera motion blur, in percent of the way the picture moved between two frames (0 = off, 50 = a film camera's half-open shutter): the world blurs along the camera's movement in turns and fast runs. | GPU cost: tiny (~0.07 ms on a fast GPU) — two passes at the game's resolution. |
| **Placed lights** | | | | | |
| Placed lights | [`world_lights`](../../totk.ini.example#L604) | on/off | 1 | Placed lights: up to four lights set down in the world with world_light_key (F3) or world_light_pad, each above the character at the moment of the press (at the free camera while that is on). | GPU cost: none until a light is placed, then tiny — one pass at the game's resolution. |
| New light: color | [`world_light_color`](../../totk.ini.example#L605) | choice | warm | warm, white, cool, red, green, blue or purple | GPU cost: none (sets up the next light you place). |
| New light: brightness | [`world_light_brightness`](../../totk.ini.example#L606) | slider | 100 | percent, 10 to 400; at 100 the ground under the light is about sunlit | GPU cost: none (sets up the next light you place). |
| New light: reach | [`world_light_radius`](../../totk.ini.example#L607) | slider | 10 | how far it shines, in metres, 2 to 30 | GPU cost: none (sets up the next light you place). |
| New light: shadows | [`world_light_shadows`](../../totk.ini.example#L608) | on/off | 1 | short shadows behind what is on screen; with hardware ray tracing on (hwrt), | GPU cost: tiny — a light with shadows walks 24 steps through the depth on screen for each pixel it reaches. |
| **Fog, light and bloom** | | | | | |
| Fog | [`fog`](../../totk.ini.example#L619) | slider | 100 | Fog (Lighting tab, "Fog, light and bloom"): the game's own fog, percent of the game's value. | GPU cost: none — the game draws its own fog with other numbers. |
| Fog seen from the sky | [`scenery_sky_fog`](../../totk.ini.example#L624) | slider | 100 | Scenery (Lighting tab, "Fog, light and bloom" and "Clouds"): the game's own environment tables (fog, bloom, light, clouds) changed when the game starts, the way palette mods change them. | GPU cost: none to tiny (heavier fog or more clouds draw what the game would draw anyway) — restart to apply. |
| Cave fog | [`scenery_cave_fog`](../../totk.ini.example#L625) | slider | 100 | 0 to 300: cave fog; 0 removes it | GPU cost: none to tiny (heavier fog or more clouds draw what the game would draw anyway) — restart to apply. |
| Indoor fog | [`scenery_indoor_fog`](../../totk.ini.example#L626) | on/off | 1 | 0 clears the haze inside houses and rooms | GPU cost: none to tiny (heavier fog or more clouds draw what the game would draw anyway) — restart to apply. |
| Bloom | [`scenery_bloom`](../../totk.ini.example#L627) | slider | 100 | 0 to 300: glow around bright light; 0 off | GPU cost: none to tiny (heavier fog or more clouds draw what the game would draw anyway) — restart to apply. |
| Daylight | [`scenery_day_light`](../../totk.ini.example#L628) | slider | 100 | 50 to 200: sun and sky light from sunrise to sunset | GPU cost: none to tiny (heavier fog or more clouds draw what the game would draw anyway) — restart to apply. |
| Night light | [`scenery_night_light`](../../totk.ini.example#L629) | slider | 100 | 10 to 200: moon and sky light at night; the night fog darkens with it | GPU cost: none to tiny (heavier fog or more clouds draw what the game would draw anyway) — restart to apply. |
| Cave light | [`scenery_cave_light`](../../totk.ini.example#L630) | slider | 100 | 10 to 200: cave light; the cave fog darkens with it | GPU cost: none to tiny (heavier fog or more clouds draw what the game would draw anyway) — restart to apply. |
| Radiant armor glow | [`scenery_glow`](../../totk.ini.example#L631) | slider | 100 | 25 to 300: the Radiant set's glow | GPU cost: none to tiny (heavier fog or more clouds draw what the game would draw anyway) — restart to apply. |
| Radiant armor reach | [`scenery_glow_reach`](../../totk.ini.example#L632) | slider | 100 | 50 to 400: how far the Radiant set's glow reaches | GPU cost: none to tiny (heavier fog or more clouds draw what the game would draw anyway) — restart to apply. |
| **Clouds** | | | | | |
| Cloud cover | [`scenery_cloud_density`](../../totk.ini.example#L633) | slider | 100 | 25 to 400: how much of the sky the clouds cover | GPU cost: none to tiny (heavier fog or more clouds draw what the game would draw anyway) — restart to apply. |
| Cloud opacity | [`scenery_cloud_opacity`](../../totk.ini.example#L634) | slider | 100 | 0 to 350: how solid clouds look; 0 no clouds | GPU cost: none to tiny (heavier fog or more clouds draw what the game would draw anyway) — restart to apply. |
| Cloud size | [`scenery_cloud_size`](../../totk.ini.example#L635) | slider | 100 | 25 to 400: above 100 bigger clouds | GPU cost: none to tiny (heavier fog or more clouds draw what the game would draw anyway) — restart to apply. |
| Cloud speed | [`scenery_cloud_speed`](../../totk.ini.example#L636) | slider | 100 | 0 to 400: 0 stops the clouds | GPU cost: none to tiny (heavier fog or more clouds draw what the game would draw anyway) — restart to apply. |
| Clouds among the sky islands | [`scenery_cloud_high`](../../totk.ini.example#L637) | on/off | 0 | 1 raises the cloud layer so clouds drift past the sky islands | GPU cost: none to tiny (heavier fog or more clouds draw what the game would draw anyway) — restart to apply. |
| Sky biomes | [`scenery_sky_biomes`](../../totk.ini.example#L638) | on/off | 0 | 1 gives each sky island the climate (weather, light) of the land below it | GPU cost: none to tiny (heavier fog or more clouds draw what the game would draw anyway) — restart to apply. |
| **Hardware ray tracing** | | | | | |
| Hardware ray tracing (experimental) | [`rt_preset`](../../totk.ini.example#L648) | choice | off | The level the menu's "Hardware ray tracing" row shows. | GPU cost: Low ~1.2 ms, Medium ~2.3 ms, High ~2.5 ms at 1080p (RTX 4090) — experimental, Off by default; turning it on needs a restart. |
| Shadows and occlusion | [`hwrt`](../../totk.ini.example#L649) | choice | off | off, rtao, shadows, both. | GPU cost: ~1 ms to capture the scene for either part, plus ~0.3 ms each for the shadows and the occlusion (RTX 4090, 1080p). |
| Hardware RT strength | [`hwrt_strength`](../../totk.ini.example#L652) | slider | 100 | 0 to 150 % (live) | GPU cost: none (tunes the active hardware RT pass) — applies only while Hardware ray tracing is enabled. |
| RT shadow softness | [`hwrt_softness`](../../totk.ini.example#L653) | slider | 35 | 0 to 100 % sun penumbra softness (live) | GPU cost: none (tunes the active hardware RT pass) — applies only while Hardware ray tracing is enabled. |
| Sky light shadowing | [`hwrt_sky`](../../totk.ini.example#L695) | slider | 60 | Hardware RT sky visibility: the game lights every surface near you with the same ambient light, whatever stands over it. | GPU cost: ~0.5 to 0.9 ms while above 0 % (RTX 4090, 1080p) — the strength itself costs nothing. |
| Bounce light | [`rtgi`](../../totk.ini.example#L703) | slider | 0 | Hardware RT bounce light (ray-traced global illumination): sunlight that lands on the ground, a wall or a rock lights what stands next to it, in the colour of the surface it came from. | GPU cost: ~0.3 ms and 27 MB of VRAM while above 0 % (RTX 4090) — the strength itself costs nothing. |
| Placed light shadows | [`hwrt_lights`](../../totk.ini.example#L689) | on/off | 1 | Hardware RT shadows for placed lights (world_lights above): 1 (default) sends one ray from each surface point to every placed light that casts shadows, so characters, pillars and walls shade the light as far as it reaches, in the picture or not. | GPU cost: none until a light is placed, then light (one ray per pixel for each placed light). |
| RT world static cache | [`rt_static_cache`](../../totk.ini.example#L718) | on/off | 0 | 1=ray tracing remembers the solid scenery the camera has looked at (twelve 64 m | GPU cost: light (0.1 to 0.5 ms on RTX 4090, up to 0.9 ms while moving) plus 140 MB of VRAM — Off by default; outdoors the difference is too small to see. |
| **Style** | | | | | |
| Cel shading | [`cel_shading`](../../totk.ini.example#L561) | on/off | 1 | Cel shading (1 = on, the game's stylized toon shading; 0 = off, smooth PBR lighting). | GPU cost: none — artistic toggle only; turn Off only if you want smooth non-toon shading. |
| Eye highlights | [`eye_light`](../../totk.ini.example#L566) | slider | 0 | Eye highlights, strength in percent (0 = off): gives the eyes of characters a round highlight and a small second one, and keeps the eyes from going darker than the face around them. | GPU cost: none to measure — one small pass that only works on eye pixels. |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
