# Sound tab

This tab sits in the **System** group of the left rail; **F1** opens the menu.

[← previous tab](controls.md) · [All tabs](../settings-menu.md) · [next tab →](general.md)

| Row | ini key | Control | Default |
|---|---|---|---|
| Volume | `volume` | slider | 100 |
| Music volume | `volume_music` | slider | 100 |
| SFX volume | `volume_sfx` | slider | 100 |
| Voice volume | `volume_voice` | slider | 100 |
| Speakers | `audio_channels` | choice | stereo |
| Audio Device | `audio_device` | choice | default |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
