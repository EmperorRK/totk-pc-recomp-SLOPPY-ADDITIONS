# Camera tab

This tab sits in the **Camera** group of the left rail; **F1** opens the menu.

[← previous tab](color.md) · [All tabs](../settings-menu.md) · [next tab →](free-camera.md)

![Camera tab](../images/tabs/camera.png)

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| **Game camera** | | | | |
| Field of view | [`fov`](../../totk.ini.example#L324) | slider | 100 | Field of view, in percent of the game's own: 70 to 140, 100 (the default) leaves the camera as it is. |
| Keep the 16:9 width | [`vert_plus`](../../totk.ini.example#L329) | on/off | 0 | Vert+ at a game resolution narrower than 16:9 (16:10, 3:2, 4:3): 1 widens the camera's vertical view so the picture shows as much of the world at the sides as 16:9 does, and more above and below. |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
