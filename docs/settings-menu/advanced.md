# Advanced tab

This tab sits in the **System** group of the left rail; **F1** opens the menu.

[← previous tab](general.md) · [All tabs](../settings-menu.md) · [next tab →](amiibo.md)

![Advanced tab](../images/tabs/advanced.png)

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| **Scheduling** | | | | |
| Virtual core preemption | [`async_preempt`](../../totk.ini.example#L59) | choice | 1 | Scheduling. |
| Quick core hand-over | [`host_checkpoint`](../../totk.ini.example#L64) | on/off | 1 | With async_preempt on, a thread asked to give its virtual core to a better one gives it up as soon as it returns from a port function (graphics, memory, files) to game code, instead of at its next system call or interrupt; an interrupt that lands inside a port function is refused. |
| One frame ahead of the GPU | [`sync_ahead`](../../totk.ini.example#L102) | on/off | 1 | One frame ahead of the GPU. |
| GPU frame prep on its own thread | [`replay_async`](../../totk.ini.example#L72) | on/off | 0 | Replay NVN submissions on their own thread, at most one frame behind the game, 0 or 1. |
| Replay Workers | [`replay_workers`](../../totk.ini.example#L84) | choice | 0 | Record each large submission in chunks on this many threads (0 to 16; 0 = one thread, the default). |
| 1 ms Windows timer | [`timer_1ms`](../../totk.ini.example#L90) | on/off | 1 | Windows timer resolution of 1 ms for steadier frame pacing (0 = the Windows default). |
| **Shaders and pipelines** | | | | |
| Waiting draw handling | [`pipe_wait`](../../totk.ini.example#L114) | choice | default | Shaders and pipelines. |
| Draws skipped while a pipeline builds | [`pipe_skip`](../../totk.ini.example#L117) | choice | fullscreen | Which draws are dropped instead of waiting for their pipeline: strict (only draws into per-frame passes), any (also draws into passes whose target the previous frame rendered) or fullscreen (those and full-screen draws). |
| Stage library prebuild | [`lib_prebuild`](../../totk.ini.example#L120) | on/off | 1 | Build shader stage libraries in the background ahead of time, and the threads for it (1 to 16; default: a quarter of the CPU threads). |
| Pipeline prebuild | [`pipe_prebuild`](../../totk.ini.example#L133) | on/off | 1 | Build known pipelines ahead of time. |
| Graphics pipeline library | [`gpl`](../../totk.ini.example#L137) | on/off | 1 | Vulkan graphics pipeline library, 0 or 1. |
| **Textures and memory** | | | | |
| ASTC texture decoding | [`astc`](../../totk.ini.example#L142) | choice | auto | Textures and memory. |
| GPU memory mode | [`memory`](../../totk.ini.example#L152) | choice | auto | Game memory shared with the GPU: auto (mirror on a discrete GPU, import on an integrated one), import (host memory imported into Vulkan), mirror (pools used as buffers get a copy in video memory) or verify (mirror plus a check of every copy; slow). |
| Texture aliasing | [`tex_alias`](../../totk.ini.example#L154) | on/off | 1 | A new texture created over a live texture's memory starts with that content instead of empty. |
| Texture memory limit | [`tex_vram_pressure`](../settings.md#tex_vram_pressure) | slider | 90 | See the linked settings reference. |
| Compress ASTC to BC3 | [`astc_bc`](../../totk.ini.example#L145) | choice | 1 | With astc = gpu: re-encode the decoded ASTC textures to BC3, a quarter of the video memory, textures slightly blockier, 0 or 1. |
| **Render fixes** | | | | |
| LOD guard | [`lod_guard`](../../totk.ini.example#L173) | on/off | 1 | Render fixes. |
| Constant buffer fix | [`fix_c0`](../../totk.ini.example#L175) | on/off | 1 | Fill the driver-reserved constant bank c0 (storage sizes, dispatch size, point size, base instance) instead of zeros. |
| Zero new GPU memory | [`fix_zero`](../../totk.ini.example#L177) | on/off | 1 | New GPU memory pools start zero-filled, as Switch memory does. |
| Skip repeated binds | [`bind_skip`](../../totk.ini.example#L188) | on/off | 1 | Optimisations, 0 turns each off: skip bindings that did not change, remember shader lookups, reuse the previous draw's pipeline when its state repeats, remember texture descriptors between draws, update descriptors in bulk, skip push constants that did not change, bind only the vertex buffers a draw reads, compare and copy each draw's state inline, and rebuild only the parts of a draw's bindings, shaders and pipeline whose inputs changed since the draw before (check: build everything and log any difference from what would have been kept). |
| Shader memo | [`shader_memo`](../../totk.ini.example#L189) | on/off | 1 | Optimisations, 0 turns each off: skip bindings that did not change, remember shader lookups, reuse the previous draw's pipeline when its state repeats, remember texture descriptors between draws, update descriptors in bulk, skip push constants that did not change, bind only the vertex buffers a draw reads, compare and copy each draw's state inline, and rebuild only the parts of a draw's bindings, shaders and pipeline whose inputs changed since the draw before (check: build everything and log any difference from what would have been kept). |
| Pipeline memo | [`pipe_memo`](../../totk.ini.example#L190) | on/off | 1 | Optimisations, 0 turns each off: skip bindings that did not change, remember shader lookups, reuse the previous draw's pipeline when its state repeats, remember texture descriptors between draws, update descriptors in bulk, skip push constants that did not change, bind only the vertex buffers a draw reads, compare and copy each draw's state inline, and rebuild only the parts of a draw's bindings, shaders and pipeline whose inputs changed since the draw before (check: build everything and log any difference from what would have been kept). |
| Texture binding memo | [`tex_memo`](../../totk.ini.example#L191) | on/off | 1 | Optimisations, 0 turns each off: skip bindings that did not change, remember shader lookups, reuse the previous draw's pipeline when its state repeats, remember texture descriptors between draws, update descriptors in bulk, skip push constants that did not change, bind only the vertex buffers a draw reads, compare and copy each draw's state inline, and rebuild only the parts of a draw's bindings, shaders and pipeline whose inputs changed since the draw before (check: build everything and log any difference from what would have been kept). |
| Descriptor templates | [`desc_template`](../../totk.ini.example#L192) | on/off | 1 | Optimisations, 0 turns each off: skip bindings that did not change, remember shader lookups, reuse the previous draw's pipeline when its state repeats, remember texture descriptors between draws, update descriptors in bulk, skip push constants that did not change, bind only the vertex buffers a draw reads, compare and copy each draw's state inline, and rebuild only the parts of a draw's bindings, shaders and pipeline whose inputs changed since the draw before (check: build everything and log any difference from what would have been kept). |
| Skip repeated push descriptors | [`push_skip`](../../totk.ini.example#L193) | on/off | 1 | Optimisations, 0 turns each off: skip bindings that did not change, remember shader lookups, reuse the previous draw's pipeline when its state repeats, remember texture descriptors between draws, update descriptors in bulk, skip push constants that did not change, bind only the vertex buffers a draw reads, compare and copy each draw's state inline, and rebuild only the parts of a draw's bindings, shaders and pipeline whose inputs changed since the draw before (check: build everything and log any difference from what would have been kept). |
| Early GPU submission | [`split_draws`](../../totk.ini.example#L210) | slider | 64 | Submit GPU work in parts every N draws between passes so the GPU starts earlier (0 to 1000; 0 = off), each part at least split_us microseconds long (0 to 20000). |
| **Vulkan** | | | | |
| Validation layer | [`vk_validation`](../../totk.ini.example#L215) | on/off | 0 | Vulkan. |
| Dynamic vertex state | [`vk_dyn_vertex`](../../totk.ini.example#L221) | choice | 1 | Dynamic vertex input, 0 or 1. |
| Dynamic alpha to coverage | [`vk_dyn_a2c`](../../totk.ini.example#L225) | choice | 1 | Dynamic alpha to coverage, 0 or 1. |
| Pin subgroup size | [`vk_subgroup_pin`](../../totk.ini.example#L227) | on/off | 1 | Pin the shader subgroup size to 32 when the GPU allows it. |
| **Diagnostics** | | | | |
| Flight recorder | [`flight`](../../totk.ini.example#L945) | on/off | 0 | Flight recorder: keeps the last frames and saves them to a flight folder next to the folder of totk.exe when a frame takes longer than flight_spike_ms (0 to 60000). |
| Freeze threshold (ms) | [`flight_spike_ms`](../../totk.ini.example#L946) | slider | 100 | Flight recorder: keeps the last frames and saves them to a flight folder next to the folder of totk.exe when a frame takes longer than flight_spike_ms (0 to 60000). |
| GPU pass marks | [`pass_crumbs`](../../totk.ini.example#L950) | choice | 1 | GPU pass marks: after a GPU crash (device lost) the log names the render pass or dispatch the GPU had started and the last one it finished. |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
