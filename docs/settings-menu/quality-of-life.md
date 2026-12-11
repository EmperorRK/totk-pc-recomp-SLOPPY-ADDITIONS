# Quality of life tab

This tab sits in the **Extras** group of the left rail; **F1** opens the menu.

[← previous tab](cheats.md) · [All tabs](../settings-menu.md)

![Quality of life tab](../images/tabs/quality-of-life.png)

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| Ultrahand part unlimited | [`ultrahand_parts`](../../totk.ini.example#L966) | on/off | 1 | Ultrahand part unlimited: keeps taking parts past 21 (the cap is 128). |
| Durability numbers | [`durability_numbers`](../settings.md#durability_numbers) | on/off | 0 | Durability numbers: while the weapon, bow or shield quick-select is open, the hovered item's remaining uses are drawn above the selection frame (hidden while the strip slides). |
| Descend | [`descend`](../settings.md#descend) | on/off | 1 | Descend: while aiming Ascend, a click of the left stick aims down instead, through the roof, floor or ground under Link to the open space below it (Depths over a route down to the Depths). |
| Hide item sparkle | [`hide_item_sparkle`](../../totk.ini.example#L980) | on/off | 0 | Hide item sparkle: the glint on items lying on the ground goes (1 = hidden); the items stay and can still be picked up. |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
