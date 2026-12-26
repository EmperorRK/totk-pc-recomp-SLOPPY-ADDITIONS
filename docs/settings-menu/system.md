# System tab

**F1** opens the menu. A row marked ↳ belongs to the setting above it and shows only while that one is on.

[← previous tab](companion.md) · [All tabs](../settings-menu.md)

## Sound

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| **Volume** | | | | |
| Volume | [`volume`](../settings.md#scheduling-and-host) | slider | 100 | Master volume (0 to 200 percent), applied live. |
| Music volume | [`volume_music`](../../totk.ini.example#L1028) | slider | 100 | Music, sound effects and voices (characters, creatures, Link) in percent, on top of volume. |
| SFX volume | [`volume_sfx`](../../totk.ini.example#L1029) | slider | 100 | Music, sound effects and voices (characters, creatures, Link) in percent, on top of volume. |
| Voice volume | [`volume_voice`](../../totk.ini.example#L1030) | slider | 100 | Music, sound effects and voices (characters, creatures, Link) in percent, on top of volume. |
| Mute in the background | [`bg_mute`](../../totk.ini.example#L1033) | on/off | 1 | Fade the sound out while another window is in front or the game is minimised (1, the default), and back in when you return. |
| **Device** | | | | |
| Output device | [`audio_device`](../../totk.ini.example#L1060) | choice | default | Output device: its name as the Sound tab of the menu lists it (SDL's name, e.g. Speakers (Realtek(R) Audio)), or empty / default for the system default device, which follows the Windows default. |
| Speakers | [`audio_channels`](../../totk.ini.example#L1056) | choice | stereo | Speakers: stereo, 5.1 or auto (5.1 when the Windows speaker setup has six or more channels, stereo otherwise). |
| **Turn off a sound** | | | | |
| Mute pickup chime | [`mute_pickup_chime`](../../totk.ini.example#L1037) | on/off | 0 | Mute the item pickup chime (1 = muted): weapons, items and small keys. |
| Mute talk cue | [`mute_talk_cue`](../../totk.ini.example#L1039) | on/off | 0 | Mute the cue when you press A to talk to someone (1 = muted). |
| Mute action cue | [`mute_action_cue`](../../totk.ini.example#L1042) | on/off | 0 | Mute the cue of every other A-button action (1 = muted): open, examine, take, sit, pray and the rest. |
| Mute dialogue clicks | [`mute_dialogue_cue`](../../totk.ini.example#L1047) | on/off | 0 | Mute the dialogue clicks (1 = muted): A to go on to the next line of a conversation, and choosing a reply. |
| Mute pouch-full cue | [`mute_pouch_full_cue`](../../totk.ini.example#L1045) | on/off | 0 | Mute the refusal sound when an item cannot be picked up because its pouch is full (1 = muted), the weapon, bow and shield pouches included. |
| Mute heart refill sounds | [`mute_heart_refill`](../../totk.ini.example#L1050) | on/off | 0 | Mute the sound of hearts filling up (1 = muted), extra hearts and broken hearts coming back included. |
| Mute heart loss sounds | [`mute_heart_loss`](../../totk.ini.example#L1053) | on/off | 0 | Mute the sound of hearts broken by gloom (1 = muted). |

## Language

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| Menu language | [`menu_lang`](../../totk.ini.example#L994) | choice | en | Language of the settings menu and the overlay: en, ru, pt-BR, zh-Hans, de, fr, es, it, nl, ja, ko or vi, or the @language of a translation file in the lang folder (docs/translating.md). |
| Game language | [`lang`](../../totk.ini.example#L988) | choice | en-US | Language: a Windows locale such as de-DE, or a Switch code (en-US, ja, zh-Hant, ...). |

## Menu look

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| Menu theme | [`menu_theme`](../../totk.ini.example#L974) | choice | default | Settings menu colour palette: default (black pyramid: charcoal stone on royal blue with gold accents), zonai (deep slate with emerald and gold), sheikah (midnight navy with cyan and amber), blood_moon (obsidian with crimson and warm ivory), light (warm parchment with dark ink), rk (the Ryan Keijzer channel logo: outline black and hair brown with the logo's teal), or custom (your own colours from menu_colors). |
| Menu font | [`menu_font`](../settings.md#paths-and-files) | choice |  | The font that draws the menu: a .ttf or .otf file from the fonts folder next to totk.exe, by file name (or pick it on the General tab). |
| **Background picture** | | | | |
| Background image | [`menu_bg`](../../totk.ini.example#L966) | choice | off | Settings menu background: a picture of your own behind the menu (F1 / Esc) while it is open. |
| ↳ Fit | [`menu_bg_fit`](../../totk.ini.example#L967) | choice | cover | Settings menu background: a picture of your own behind the menu (F1 / Esc) while it is open. |
| ↳ Darken | [`menu_bg_dim`](../../totk.ini.example#L968) | slider | 40 | Settings menu background: a picture of your own behind the menu (F1 / Esc) while it is open. |
| ↳ Blur | [`menu_bg_blur`](../../totk.ini.example#L969) | slider | 0 | Settings menu background: a picture of your own behind the menu (F1 / Esc) while it is open. |

## General

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| **Updates** | | | | |
| Automatic updates | [`auto_update`](../../totk.ini.example#L1016) | on/off | 0 | 1: each start asks GitHub for a newer release of this port and downloads its small update in the background; the start after that installs it (the setup window rebuilds the game, then starts it again). |
| Discord Rich Presence | [`discord_rpc`](../../totk.ini.example#L1000) | on/off | 0 | Rich Presence: "Playing TotK Recomp" with the play time in your Discord status while the game runs, through the local IPC of a running Discord client. |
| Keep running out of focus | [`assume_focus`](../../totk.ini.example#L298) | on/off | 1 | 1, the default: the game keeps running while you are in another window; the keyboard stays quiet until the window is in front again. |

## Problem reports

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| Problem recorder | [`problem_rec`](../../totk.ini.example#L1720) | on/off | 0 | Problem recorder: keeps the last 20 seconds of picture (854x480, 15 frames a second) and sound in memory, so a problem report (Ctrl+F8, or F1 > Advanced > Save problem report) holds a video of what went wrong. |

## Advanced

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| **Scheduling** (closed until opened) | | | | |
| Virtual core preemption | [`async_preempt`](../../totk.ini.example#L85) | choice | 1 | Scheduling. |
| Quick core hand-over | [`host_checkpoint`](../../totk.ini.example#L90) | on/off | 1 | With async_preempt on, a thread asked to give its virtual core to a better one gives it up as soon as it returns from a port function (graphics, memory, files) to game code, instead of at its next system call or interrupt; an interrupt that lands inside a port function is refused. |
| One frame ahead of the GPU | [`sync_ahead`](../../totk.ini.example#L133) | on/off | 1 | One frame ahead of the GPU. |
| GPU frame prep on its own thread | [`replay_async`](../../totk.ini.example#L98) | on/off | 0 | Replay NVN submissions on their own thread, at most one frame behind the game, 0 or 1. |
| GPU frame prep threads | [`replay_workers`](../../totk.ini.example#L110) | choice | 0 | Record each large submission in chunks on this many threads (0 to 16; 0 = one thread, the default). |
| 1 ms Windows timer | [`timer_1ms`](../../totk.ini.example#L121) | on/off | 1 | Windows timer resolution of 1 ms for steadier frame pacing (0 = the Windows default). |
| **Shaders and pipelines** (closed until opened) | | | | |
| Waiting draw handling | [`pipe_wait`](../../totk.ini.example#L145) | choice | default | Shaders and pipelines. |
| Draws skipped while a pipeline builds | [`pipe_skip`](../../totk.ini.example#L148) | choice | fullscreen | Which draws are dropped instead of waiting for their pipeline: strict (only draws into per-frame passes), any (also draws into passes whose target the previous frame rendered) or fullscreen (those and full-screen draws). |
| Stage library prebuild | [`lib_prebuild`](../../totk.ini.example#L153) | on/off | 1 | Build shader stage libraries in the background ahead of time, and the threads for it (1 to 16; default: a quarter of the CPU threads). |
| Lib prebuild threads | [`lib_prebuild_threads`](../../totk.ini.example#L154) | row | 4 | Build shader stage libraries in the background ahead of time, and the threads for it (1 to 16; default: a quarter of the CPU threads). |
| Pipeline prebuild | [`pipe_prebuild`](../../totk.ini.example#L166) | on/off | 1 | Build known pipelines ahead of time. |
| Prewarm xlate | [`prewarm_xlate`](../../totk.ini.example#L168) | row | 8 | Threads that translate known shaders at start (1 to 64; default: half the CPU threads, at most 16). |
| Graphics pipeline library | [`gpl`](../../totk.ini.example#L174) | on/off | 1 | Vulkan graphics pipeline library, 0 or 1. |
| **Textures and memory** (closed until opened) | | | | |
| ASTC texture decoding | [`astc`](../../totk.ini.example#L179) | choice | auto | Textures and memory. |
| GPU memory mode | [`memory`](../../totk.ini.example#L189) | choice | auto | Game memory shared with the GPU: auto (mirror on a discrete GPU, import on an integrated one), import (host memory imported into Vulkan), mirror (pools used as buffers get a copy in video memory) or verify (mirror plus a check of every copy; slow). |
| Texture aliasing | [`tex_alias`](../../totk.ini.example#L191) | on/off | 1 | A new texture created over a live texture's memory starts with that content instead of empty. |
| Texture memory limit | [`tex_vram_pressure`](../settings.md#tex_vram_pressure) | slider | 90 | See the linked settings reference. |
| **Render fixes** (closed until opened) | | | | |
| LOD guard | [`lod_guard`](../../totk.ini.example#L210) | on/off | 1 | Render fixes. |
| Constant buffer fix | [`fix_c0`](../../totk.ini.example#L212) | on/off | 1 | Fill the driver-reserved constant bank c0 (storage sizes, dispatch size, point size, base instance) instead of zeros. |
| Zero new GPU memory | [`fix_zero`](../../totk.ini.example#L214) | on/off | 1 | New GPU memory pools start zero-filled, as Switch memory does. |
| Skip repeated binds | [`bind_skip`](../../totk.ini.example#L225) | on/off | 1 | Optimisations, 0 turns each off: skip bindings that did not change, remember shader lookups, reuse the previous draw's pipeline when its state repeats, remember texture descriptors between draws, update descriptors in bulk, skip push constants that did not change, bind only the vertex buffers a draw reads, compare and copy each draw's state inline, and rebuild only the parts of a draw's bindings, shaders and pipeline whose inputs changed since the draw before (check: build everything and log any difference from what would have been kept). |
| Shader memo | [`shader_memo`](../../totk.ini.example#L226) | on/off | 1 | Optimisations, 0 turns each off: skip bindings that did not change, remember shader lookups, reuse the previous draw's pipeline when its state repeats, remember texture descriptors between draws, update descriptors in bulk, skip push constants that did not change, bind only the vertex buffers a draw reads, compare and copy each draw's state inline, and rebuild only the parts of a draw's bindings, shaders and pipeline whose inputs changed since the draw before (check: build everything and log any difference from what would have been kept). |
| Pipeline memo | [`pipe_memo`](../../totk.ini.example#L227) | on/off | 1 | Optimisations, 0 turns each off: skip bindings that did not change, remember shader lookups, reuse the previous draw's pipeline when its state repeats, remember texture descriptors between draws, update descriptors in bulk, skip push constants that did not change, bind only the vertex buffers a draw reads, compare and copy each draw's state inline, and rebuild only the parts of a draw's bindings, shaders and pipeline whose inputs changed since the draw before (check: build everything and log any difference from what would have been kept). |
| Texture binding memo | [`tex_memo`](../../totk.ini.example#L228) | on/off | 1 | Optimisations, 0 turns each off: skip bindings that did not change, remember shader lookups, reuse the previous draw's pipeline when its state repeats, remember texture descriptors between draws, update descriptors in bulk, skip push constants that did not change, bind only the vertex buffers a draw reads, compare and copy each draw's state inline, and rebuild only the parts of a draw's bindings, shaders and pipeline whose inputs changed since the draw before (check: build everything and log any difference from what would have been kept). |
| Descriptor templates | [`desc_template`](../../totk.ini.example#L229) | on/off | 1 | Optimisations, 0 turns each off: skip bindings that did not change, remember shader lookups, reuse the previous draw's pipeline when its state repeats, remember texture descriptors between draws, update descriptors in bulk, skip push constants that did not change, bind only the vertex buffers a draw reads, compare and copy each draw's state inline, and rebuild only the parts of a draw's bindings, shaders and pipeline whose inputs changed since the draw before (check: build everything and log any difference from what would have been kept). |
| Skip repeated push descriptors | [`push_skip`](../../totk.ini.example#L230) | on/off | 1 | Optimisations, 0 turns each off: skip bindings that did not change, remember shader lookups, reuse the previous draw's pipeline when its state repeats, remember texture descriptors between draws, update descriptors in bulk, skip push constants that did not change, bind only the vertex buffers a draw reads, compare and copy each draw's state inline, and rebuild only the parts of a draw's bindings, shaders and pipeline whose inputs changed since the draw before (check: build everything and log any difference from what would have been kept). |
| Early GPU submission | [`split_draws`](../../totk.ini.example#L247) | slider | 64 | Submit GPU work in parts every N draws between passes so the GPU starts earlier (0 to 1000; 0 = off), each part at least split_us microseconds long (0 to 20000). |
| **Vulkan** (closed until opened) | | | | |
| Validation layer | [`vk_validation`](../../totk.ini.example#L252) | on/off | 0 | Vulkan. |
| Dynamic vertex state | [`vk_dyn_vertex`](../../totk.ini.example#L258) | choice | 1 | Dynamic vertex input, 0 or 1. |
| Dynamic alpha to coverage | [`vk_dyn_a2c`](../../totk.ini.example#L262) | choice | 1 | Dynamic alpha to coverage, 0 or 1. |
| Pin subgroup size | [`vk_subgroup_pin`](../../totk.ini.example#L267) | on/off | 1 | Pin the shader subgroup size to 32 when the GPU allows it. |
| **Diagnostics** (closed until opened) | | | | |
| Trace | [`trace`](../../totk.ini.example#L1712) | row | perf | Extra lines in the log, comma separated: svc, host, ipc, fs, gfx, perf, sched, audio, present or all. |
| Flight recorder | [`flight`](../../totk.ini.example#L1715) | on/off | 0 | Flight recorder: keeps the last frames and saves them to a flight folder next to the folder of totk.exe when a frame takes longer than flight_spike_ms (0 to 60000). |
| Freeze threshold (ms) | [`flight_spike_ms`](../../totk.ini.example#L1716) | slider | 100 | Flight recorder: keeps the last frames and saves them to a flight folder next to the folder of totk.exe when a frame takes longer than flight_spike_ms (0 to 60000). |
| GPU pass marks | [`pass_crumbs`](../../totk.ini.example#L1724) | choice | 1 | GPU pass marks: after a GPU crash (device lost) the log names the render pass or dispatch the GPU had started and the last one it finished. |
| Input record | [`input_record`](../../totk.ini.example#L1385) | row | input.txt | Write the input of this run to a file that replays as a script (docs/controls.md, "Scripted input"). |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
