# Texture packs tab

This tab sits in the **Content** group of the left rail; **F1** opens the menu.

[← previous tab](mods.md) · [All tabs](../settings-menu.md) · [next tab →](cheats.md)

![Texture packs tab](../images/tabs/texture-packs.png)

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| **Installed texture packs** | | | | |
| **4K Texture Pack (HDPacks)** | | | | |
| **Installed texture packs** | | | | |
| **Memory** | | | | |
| Extra texture heap | [`tex_heap_extra_mb`](../../totk.ini.example#L1142) | slider | 0 | Extra room in MiB (0 to 6400) for the heap the world's textures stream into, for HD texture packs. |
| Compress ASTC to BC3 | [`astc_bc`](../../totk.ini.example#L165) | choice | 1 | With astc = gpu: re-encode the decoded ASTC textures to BC3, a quarter of the video memory, textures slightly blockier, 0 or 1. |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
