# Anti-aliasing tab

This tab sits in the **Graphics** group of the left rail; **F1** opens the menu.

[← previous tab](lighting.md) · [All tabs](../settings-menu.md) · [next tab →](color.md)

![Anti-aliasing tab](../images/tabs/anti-aliasing.png)

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| **Anti-aliasing** | | | | |
| Game anti-aliasing (FXAA) | [`fxaa`](../../totk.ini.example#L499) | on/off | 1 | The game's own FXAA after the post effects; with DLAA on it is not needed. |
| Anti-aliasing (SMAA) | [`smaa`](../../totk.ini.example#L508) | choice | off | off, low, medium, high, ultra (runs before HUD) |
| Hardware MSAA | [`msaa`](../../totk.ini.example#L510) | choice | off | off, 2x, 4x, 8x (clamped to GPU max samples) |
| Hardware MSAA | [`msaa`](../../totk.ini.example#L510) | choice | off | off, 2x, 4x, 8x (clamped to GPU max samples) |
| MSAA shading mode | [`msaa_shading`](../../totk.ini.example#L511) | choice | standard | standard (fast geometric MSAA) or supersample (per-sample SSAA shading) |
| **Supersampling** | | | | |
| Downscale filter (SSAA) | [`downscaler`](../../totk.ini.example#L513) | choice | lanczos3 | bilinear, catmull_rom, lanczos3 (active when game res > window size) |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
