# General tab

This tab sits in the **System** group of the left rail; **F1** opens the menu.

[← previous tab](sound.md) · [All tabs](../settings-menu.md) · [next tab →](advanced.md)

| Row | ini key | Control | Default |
|---|---|---|---|
| Fps Limit | `fps_limit` | choice | 60 |
| Frame generation | [`frame_gen`](../settings.md#frame_gen) | choice | off |
| Frame queue | `frame_queue` | on/off | 0 |
| Console mode | `operation_mode` | choice | docked |
| Keep running out of focus | `assume_focus` | on/off | 1 |
| Link coordinates | `coords` | on/off | off |
| Game Lang | `lang` | choice | en-US |
| Menu language | `menu_lang` | choice | en |
| Discord Rich Presence | `discord_rpc` | on/off | 0 |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
