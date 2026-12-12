# Lighting tab

This tab sits in the **Graphics** group of the left rail; **F1** opens the menu.

[← previous tab](screen.md) · [All tabs](../settings-menu.md) · [next tab →](anti-aliasing.md)

![Lighting tab](../images/tabs/lighting.png)

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| **Shadows** | | | | |
| Shadow Resolution | [`shadow_res`](../../totk.ini.example#L407) | choice | game | Sun shadow map size: game (the game's own, which changes with the view and drops to about 400 near the ground, so leaf shadows look blocky and jump) or a fixed 256, 512, 768, 1024, 1536 or 2048. |
| Shadow Scale | [`shadow_scale`](../../totk.ini.example#L413) | choice | 1 | Shadow map resolution: the game's sun cascades are 960x960 (and its static shadow maps 1440 and 720) whatever the game resolution; 2 to 4 draws them that many times larger on each side, for sharper shadows. |
| Shadow Range | [`shadow_range`](../../totk.ini.example#L416) | choice | 100 | Sun shadow cascade range in percent of the game's (its cascades end at 20, 40, 80 and 160 m), 50 to 400: higher moves the steps where shadows turn softer further away, and spreads the shadow map over more ground. |
| Soft shadows | [`pcss`](../../totk.ini.example#L439) | slider | 0 | Soft sun shadows (PCSS), percent of the default penumbra width (0 to 200; 0 = the game's own four-tap filter): sharp where an object meets the ground and softer the further its shadow falls. |
| Contact shadows | [`contact_shadows`](../../totk.ini.example#L434) | slider | 0 | Screen-space contact shadows, strength in percent (0 = off): after the game lights its scene, each pixel traces a short way toward the sun through the depth buffer and darkens where something close blocks it, adding the small shadows at feet, under stones and in grass that the shadow maps miss. |
| **Ambient occlusion** | | | | |
| Ambient occlusion (XeGTAO) | [`gtao_quality`](../../totk.ini.example#L503) | choice | off | off, low, medium, high, ultra |
| GTAO strength | [`gtao_strength`](../../totk.ini.example#L504) | slider | 100 | 0 to 200 % |
| GTAO world radius | [`gtao_radius`](../../totk.ini.example#L505) | slider | 1.0 | 0.2 to 3.0 m |
| **Screen-space reflections** | | | | |
| Screen-space reflections (SSR) | [`ssr_quality`](../../totk.ini.example#L515) | choice | off | off, low, medium, high |
| SSR strength | [`ssr_strength`](../../totk.ini.example#L516) | slider | 65 | 0 to 100 % |
| **Screen-space global illumination** | | | | |
| Screen-space GI (SSGI) | [`ssgi_quality`](../../totk.ini.example#L517) | choice | off | off, low, medium, high |
| SSGI bounce intensity | [`ssgi_bounce`](../../totk.ini.example#L518) | slider | 100 | 0 to 200 % |
| **Hardware ray tracing** | | | | |
| Hardware ray tracing (Exp.) | [`hwrt`](../../totk.ini.example#L522) | choice | off | off, rtao, shadows, both (requires restart; zero overhead when off) |
| Hardware RT strength | [`hwrt_strength`](../../totk.ini.example#L523) | slider | 100 | 0 to 150 % (live) |
| RT shadow softness | [`hwrt_softness`](../../totk.ini.example#L524) | slider | 35 | 0 to 100 % sun penumbra softness (live) |
| RT world static cache | [`rt_static_cache`](../../totk.ini.example#L552) | on/off | 1 | 1=persistent 64 m world-space static BLAS cell cache for behind-camera RT geometry (live) |
| Hardware ray tracing (Exp.) | [`hwrt`](../../totk.ini.example#L522) | choice | off | off, rtao, shadows, both (requires restart; zero overhead when off) |
| **Style** | | | | |
| Cel shading | [`cel_shading`](../../totk.ini.example#L501) | on/off | 1 | Cel shading (1 = on, the game's stylized toon shading; 0 = off, smooth PBR lighting). |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
