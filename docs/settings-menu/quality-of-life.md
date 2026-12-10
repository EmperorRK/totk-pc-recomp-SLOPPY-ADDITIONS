# Quality of life tab

This tab sits in the **Extras** group of the left rail; **F1** opens the menu.

[← previous tab](cheats.md) · [All tabs](../settings-menu.md)

![Quality of life tab](../images/tabs/quality-of-life.png)

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| Ultrahand part unlimited | [`ultrahand_parts`](../../totk.ini.example#L927) | on/off | 1 | Ultrahand part unlimited: keeps taking parts past 21 (the cap is 128). |
| Durability numbers | [`durability_numbers`](../settings.md#durability_numbers) | on/off | 0 | Durability numbers: while the weapon, bow or shield quick-select is open, the hovered item's remaining uses are drawn above the selection frame (hidden while the strip slides). |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
