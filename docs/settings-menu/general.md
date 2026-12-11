# General tab

This tab sits in the **System** group of the left rail; **F1** opens the menu.

[← previous tab](sound.md) · [All tabs](../settings-menu.md) · [next tab →](advanced.md)

![General tab](../images/tabs/general.png)

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| **Running** | | | | |
| Fps Limit | [`fps_limit`](../../totk.ini.example#L17) | choice | 60 | Frame rate limit: 30, 40, 45, 60, 90, 120, 144, any whole rate from 30 to 240, or display (the refresh rate of the window's monitor, at most 240). |
| Frame generation | [`frame_gen`](../settings.md#frame_gen) | choice | off | Frame generation: off, or fsr3 (AMD FSR 3 frame interpolation). |
| Frame queue | [`frame_queue`](../../totk.ini.example#L22) | on/off | 0 | Frame queue: the game starts a frame while the previous one waits for its display time, so a frame that runs long still makes its turn. |
| Console mode | [`operation_mode`](../../totk.ini.example#L564) | choice | docked | System mode reported to the game: docked or handheld. |
| Keep running out of focus | [`assume_focus`](../../totk.ini.example#L255) | on/off | 1 | 1, the default: the game keeps running while you are in another window; the keyboard stays quiet until the window is in front again. |
| Link coordinates | [`coords`](../../totk.ini.example#L265) | on/off | off | Live player position (x, y, z) in the top left corner, refreshed five times a second; made for live view support in the updated ZGW companion app map editions. |
| Coordinates feed | [`coords_feed`](../../totk.ini.example#L269) | on/off | 0 | Writes the live player position (x, y, z) five times a second to live-position.json in the port's local app data folder (%LOCALAPPDATA%\TotK Recomp on Windows), for the updated ZGW companion app map editions' Live tab; nothing is drawn on screen. |
| **Language** | | | | |
| Game Lang | [`lang`](../../totk.ini.example#L562) | choice | en-US | Language: a Windows locale such as de-DE, or a Switch code (en-US, ja, zh-Hant, ...). |
| Menu language | [`menu_lang`](../../totk.ini.example#L567) | choice | en | Language of the settings menu and the overlay: en, ru, pt-BR, zh-Hans, de, fr, es, it, nl, ja, ko or vi. |
| **Presence** | | | | |
| Discord Rich Presence | [`discord_rpc`](../../totk.ini.example#L573) | on/off | 0 | Rich Presence: "Playing TotK Recomp" with the play time in your Discord status while the game runs, through the local IPC of a running Discord client. |
| **Updates** | | | | |
| Automatic updates | [`auto_update`](../../totk.ini.example#L586) | on/off | 0 | 1: each start asks GitHub for a newer release of this port and downloads its small update in the background; the start after that installs it (the setup window rebuilds the game, then starts it again). |
| **Build** | | | | |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
