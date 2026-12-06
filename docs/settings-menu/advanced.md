# Advanced tab

This tab sits in the **System** group of the left rail; **F1** opens the menu.

[← previous tab](general.md) · [All tabs](../settings-menu.md) · [next tab →](amiibo.md)

| Row | ini key | Control | Default |
|---|---|---|---|
| **Scheduling** | | | |
| Virtual core preemption | `async_preempt` | choice | 1 |
| Quick core hand-over | `host_checkpoint` | on/off | 1 |
| One frame ahead of the GPU | `sync_ahead` | on/off | 1 |
| GPU frame prep on its own thread | `replay_async` | on/off | 0 |
| Replay Workers | `replay_workers` | choice | 0 |
| 1 ms Windows timer | `timer_1ms` | on/off | 1 |
| **Shaders and pipelines** | | | |
| Waiting draw handling | `pipe_wait` | choice | default |
| Draws skipped while a pipeline builds | `pipe_skip` | choice | fullscreen |
| Stage library prebuild | `lib_prebuild` | on/off | 1 |
| Pipeline prebuild | `pipe_prebuild` | on/off | 1 |
| Graphics pipeline library | `gpl` | on/off | 1 |
| **Textures and memory** | | | |
| ASTC texture decoding | `astc` | choice | auto |
| GPU memory mode | `memory` | choice | auto |
| Texture aliasing | `tex_alias` | on/off | 1 |
| Texture memory limit | [`tex_vram_pressure`](../settings.md#tex_vram_pressure) | slider |  |
| Compress ASTC to BC3 | `astc_bc` | choice | 1 |
| **Render fixes** | | | |
| LOD guard | `lod_guard` | on/off | 1 |
| Constant buffer fix | `fix_c0` | on/off | 1 |
| Zero new GPU memory | `fix_zero` | on/off | 1 |
| Skip repeated binds | `bind_skip` | on/off | 1 |
| Shader memo | `shader_memo` | on/off | 1 |
| Pipeline memo | `pipe_memo` | on/off | 1 |
| Texture binding memo | `tex_memo` | on/off | 1 |
| Descriptor templates | `desc_template` | on/off | 1 |
| Skip repeated push constants | `push_skip` | on/off | 1 |
| Early GPU submission | `split_draws` | slider | 64 |
| **Vulkan** | | | |
| Validation layer | `vk_validation` | on/off | 0 |
| Dynamic vertex state | `vk_dyn_vertex` | choice | 1 |
| Dynamic alpha to coverage | `vk_dyn_a2c` | choice | 1 |
| Pin subgroup size | `vk_subgroup_pin` | on/off | 1 |
| **Diagnostics** | | | |
| Flight recorder | `flight` | on/off | 0 |
| Freeze threshold (ms) | `flight_spike_ms` | slider | 100 |
| GPU pass marks | `pass_crumbs` | choice | 1 |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
