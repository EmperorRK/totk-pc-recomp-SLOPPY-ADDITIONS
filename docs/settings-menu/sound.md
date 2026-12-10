# Sound tab

This tab sits in the **System** group of the left rail; **F1** opens the menu.

[← previous tab](keybinds.md) · [All tabs](../settings-menu.md) · [next tab →](general.md)

![Sound tab](../images/tabs/sound.png)

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| Volume | [`volume`](../../totk.ini.example#L594) | slider | 100 | Volume in percent (0 to 100), on top of the game's own. |
| Music volume | [`volume_music`](../../totk.ini.example#L598) | slider | 100 | Music, sound effects and voices (characters, creatures, Link) in percent, on top of volume. |
| SFX volume | [`volume_sfx`](../../totk.ini.example#L599) | slider | 100 | Music, sound effects and voices (characters, creatures, Link) in percent, on top of volume. |
| Voice volume | [`volume_voice`](../../totk.ini.example#L600) | slider | 100 | Music, sound effects and voices (characters, creatures, Link) in percent, on top of volume. |
| Mute pickup chime | [`mute_pickup_chime`](../../totk.ini.example#L604) | on/off | 0 | Sound mutes, each 1 = muted, live (the next cue follows the switch). |
| Mute talk cue | [`mute_talk_cue`](../../totk.ini.example#L606) | on/off | 0 | The cue when you press A to talk to someone (the click when you choose a reply stays): |
| Mute action cue | [`mute_action_cue`](../../totk.ini.example#L608) | on/off | 0 | The cue of every other A-button action: open, examine, take, sit, pray and the rest (a door's own sound stays): |
| Mute pouch-full cue | [`mute_pouch_full_cue`](../../totk.ini.example#L610) | on/off | 0 | The refusal sound when an item cannot be picked up because its pouch is full: |
| Speakers | [`audio_channels`](../../totk.ini.example#L613) | choice | stereo | Speakers: stereo, 5.1 or auto (5.1 when the Windows speaker setup has six or more channels, stereo otherwise). |
| Audio Device | [`audio_device`](../../totk.ini.example#L617) | choice | default | Output device: its name as the Sound tab of the menu lists it (SDL's name, e.g. Speakers (Realtek(R) Audio)), or empty / default for the system default device, which follows the Windows default. |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
