# Lighting tab

This tab sits in the **Graphics** group of the left rail; **F1** opens the menu.

[← previous tab](screen.md) · [All tabs](../settings-menu.md) · [next tab →](anti-aliasing.md)

| Row | ini key | Control | Default |
|---|---|---|---|
| Shadow Resolution | `shadow_res` | choice | game |
| Shadow Scale | `shadow_scale` | choice | 1 |
| Shadow Range | `shadow_range` | choice | 100 |
| Soft shadows | `pcss` | slider | 0 |
| Contact shadows | `contact_shadows` | slider | 0 |
| Ambient occlusion (XeGTAO) | `gtao_quality` | choice |  |
| GTAO strength | `gtao_strength` | slider |  |
| GTAO world radius | `gtao_radius` | slider |  |
| Screen-space reflections (SSR) | `ssr_quality` | choice |  |
| SSR strength | `ssr_strength` | slider |  |
| Screen-space GI (SSGI) | `ssgi_quality` | choice |  |
| SSGI bounce intensity | `ssgi_bounce` | slider |  |
| Hardware ray tracing (Exp.) | `hwrt` | choice |  |
| Hardware RT strength | `hwrt_strength` | slider |  |
| RT shadow softness | `hwrt_softness` | slider |  |
| RT world static cache | `rt_static_cache` | on/off |  |
| Hardware ray tracing (Exp.) | `hwrt` | choice |  |
| Cel shading | `cel_shading` | on/off | 1 |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
