# Sound tab

This tab sits in the **System** group of the left rail; **F1** opens the menu.

[← previous tab](keybinds.md) · [All tabs](../settings-menu.md) · [next tab →](general.md)

![Sound tab](../images/tabs/sound.png)

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| Volume | [`volume`](../settings.md#scheduling-and-host) | slider | 100 | Master volume (0 to 200 percent), applied live. |
| Music volume | [`volume_music`](../../totk.ini.example#L614) | slider | 100 | Music, sound effects and voices (characters, creatures, Link) in percent, on top of volume. |
| SFX volume | [`volume_sfx`](../../totk.ini.example#L615) | slider | 100 | Music, sound effects and voices (characters, creatures, Link) in percent, on top of volume. |
| Voice volume | [`volume_voice`](../../totk.ini.example#L616) | slider | 100 | Music, sound effects and voices (characters, creatures, Link) in percent, on top of volume. |
| Mute pickup chime | [`mute_pickup_chime`](../../totk.ini.example#L620) | on/off | 0 | Mute the item pickup chime (1 = muted): weapons, items and small keys. |
| Mute talk cue | [`mute_talk_cue`](../../totk.ini.example#L622) | on/off | 0 | Mute the cue when you press A to talk to someone (1 = muted). |
| Mute action cue | [`mute_action_cue`](../../totk.ini.example#L625) | on/off | 0 | Mute the cue of every other A-button action (1 = muted): open, examine, take, sit, pray and the rest. |
| Mute pouch-full cue | [`mute_pouch_full_cue`](../../totk.ini.example#L628) | on/off | 0 | Mute the refusal sound when an item cannot be picked up because its pouch is full (1 = muted), the weapon, bow and shield pouches included. |
| Mute dialogue clicks | [`mute_dialogue_cue`](../../totk.ini.example#L630) | on/off | 0 | Mute the dialogue clicks (1 = muted): A to go on to the next line of a conversation, and choosing a reply. |
| Speakers | [`audio_channels`](../../totk.ini.example#L633) | choice | stereo | Speakers: stereo, 5.1 or auto (5.1 when the Windows speaker setup has six or more channels, stereo otherwise). |
| Audio Device | [`audio_device`](../../totk.ini.example#L637) | choice | default | Output device: its name as the Sound tab of the menu lists it (SDL's name, e.g. Speakers (Realtek(R) Audio)), or empty / default for the system default device, which follows the Windows default. |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
