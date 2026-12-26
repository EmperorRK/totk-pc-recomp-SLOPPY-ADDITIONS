# Settings reference

`totk.ini.example` describes the settings for players. This page lists the rest: diagnostics, test hooks, paths and experiments. Set one as `name = value` in `totk.ini`, or as the environment variable `TOTK_NAME`, which wins over the file. Remove the line to go back to the default.

## Safety

- **Safe**: changes only what the row says, with no effect on stability or saves.
- **Caution**: can slow the game, grow files, or change the picture, and undoes cleanly when removed.
- **Risky**: can crash or hang the game, or break the picture or game logic, while it is set.
- **Save risk**: can damage or lose saves, or point the game at other game or save files.
- **Unknown**: the code did not settle it.

Many rows below are developer tools that only act together with another setting or a command-line mode (for example a trace mode or the DLSS path). The row says so where the code does. The rows come from reading the code, and most effects have not been checked in a run.

`tests/settings_doc_check.py` fails when a name in `known[]` (`runtime/cfg.c`) is described neither here nor in `totk.ini.example`, or when a default here differs from the code.

## Clothing

| Setting | What it does | Effect of changing it | Safety |
|---|---|---|---|
| `garment_motion` (default `0`) | `1` enables flowing garments for supported panels on 1.4.3. | Changes folds, contacts and wet fabric while playing. Extra CPU work depends on the equipped outfit. | Caution |
| `cloth_loose` (default `0`) | `0` to `100` percent: loose cloth. Capes, hoods, scarves, skirts and other loose panels resist folding less, and every start, stop and turn of the body throws them further. Small movements gain the most. Game 1.2.1 and 1.4.3, also with ZGW's outfits. | Applies while playing. `0` is the game's cloth; at high values cloth can pass through the body. Hair, ZGW's body, belts and jewelry stay as they are. No effect while `garment_motion` is on. | Safe |

## HUD placement

| Setting | What it does | Effect of changing it | Safety |
| --- | --- | --- | --- |
| `hud_width` (default `full`) | `full` places the HUD at the screen's edges; `21:9` or `16:9` constrains it to that centered area on a wider game resolution. [More](#hud_width) | Read at start. The Shapes installer step builds the selected cap only for needed screen shapes and button prompts. | Safe |

#### `hud_width`

`full` places the HUD at the screen's edges; `21:9` or `16:9` constrains it to that centered area on a wider game resolution. A cap that is not narrower than the screen, and 16:9 or taller output, keep the full layout.

**Effect of changing it.** Read at start. The Shapes installer step builds the selected cap only for needed screen shapes and button prompts. After a change on Display an install makes a missing layout in the background; it loads at the next start. If a capped folder is missing the full layout loads with a log message. Explicit overlay overrides and player UI mods keep their precedence.

## Diagnostics and logging

| Setting | What it does | Effect of changing it | Safety |
| --- | --- | --- | --- |
| `astc_time` | `1` times the GPU dispatches of each ASTC texture decode and logs the time per block footprint and the largest call. | Adds GPU timestamp queries around every decode; if the queue has no timestamps or no `hostQueryReset`, the log says the decodes are not timed and nothing is measured. | Caution |
| `bind_stats` | `1` counts bindings and descriptors per draw of each stage and how much of the bound state changes between draws; with `trace = perf` also the merged uniform copies per submission (sizes, sources, repeats). | Adds per-draw bookkeeping to the render thread and extra log output; frames get slower. | Caution |
| `bind_why` (default `0`) | `1` with `bind_inc` on counts every descriptor a graphics draw keeps or the first reason it is built again, by kind, and how often whole descriptor sets are reused; logs them every 300 frames. Off by default. | Adds per-descriptor bookkeeping to the render thread and log lines; no effect while `bind_inc` is off. | Caution |
| `contact_debug` | `1` draws the contact-shadow factor in grey in place of the picture; `2` draws the sun visibility the shadows are scaled by (white in the sun, black in shade and underground). | The frame shows a grey debug image while it is set; has no effect when contact shadows are off. | Caution |
| `water_debug` (default `0`) | `1` shows, on water, how much light the game's water let through (red), how much passes now (green) and the depth of the water (blue, 10 m); `2` shows the caustics alone; `3` shows the foam (red), the light through waves (green) and the roughness (blue). | The water shows a debug picture while it is set; no effect with every `water_*` strength at 0. | Caution |
| `wet_debug` (default `0`) | `1` shows the film of water (red), the puddles (green) and the open sky (blue); `2` shows the reflections alone. | The frame shows a debug picture while it is set; no effect with `wet_surfaces` at 0. | Caution |
| `core_diag` | `1` records why ready guest threads wait for a virtual core and for how long, with a histogram every 60 presents. | Turns on host-call and SVC depth tracking and writes many log lines (one per present over 25 ms); frames get slower. | Caution |
| `barrier_merge` (default `1`) | `1` keeps a render pass open through the game's Barrier calls that ask only for fragment ordering and texture invalidation, when no draw of the pass can write a storage buffer or image; the next draw that samples a target it also writes gets a by-region barrier in the pass (the feedback layout), and a draw that samples a written target without writing it ends the pass. [More](#barrier_merge) | The game's barrier orders every pixel, the in-pass by-region barrier only the pixel a draw writes: a driver that runs it per screen tile could show flicker or squares at the edges of water, decals or particles; `0` rules that out. | Caution |
| `heap_watch` (default `1`) | `1` names a game heap that runs out of memory: each failed allocation in the game's heap allocator (patch set `heapwatch`) logs the heap's name from its HeapDef, the size asked for and the caller, and the crash report lists the heaps that ran out. | One check on the allocator's out-of-memory path only; nothing runs while allocations succeed. `0` leaves the set off. | Safe |
| `menu_cursor_log` | `1` logs what the menu cursor code reads at every screen change. | Only adds log lines. | Safe |
| `plugin_tick_offset` (default `0`) | Added to every GetSystemTick in the plugin service run (`totk.exe --plugin-init DIR`), so `tools/exefs_plugins.py` can run a plugin's init twice with other ticks and compare the records. | Has no effect outside `--plugin-init`; a plugin's init at the start of the game gets the plain ticks. | Safe |
| `plugin_trace` (default `0`) | `1` logs the first call of each entry of a mod plugin's hooks (its callbacks, replace and call targets) as `plugins: hook entry ... reached`. | Each such call goes through a counting step; nothing changes without a mod plugin. | Safe |
| `perf_census` (default `1`) | With `TOTK_TRACE=perf` and the import memory mode (`TOTK_MEMORY=import`, the automatic mode on an integrated GPU; the mirror mode of a discrete GPU has its own `mem:` lines instead of the census), `0` turns off the dirty census: the `mem: dirty` lines that count, at every submit, the pages the CPU wrote in the pools the replay binds as buffers. [More](#perf_census) | The census queries the write watch at every submit, 3.5-5 ms of the replay thread a frame on a Steam Deck; with `0` a perf trace measures the frame without that cost, and `tools/perf_summary.py` prints no dirty lines. | Safe |
| `perf_slow_ms` (default `50`) | Frames at least this many milliseconds long get a `perf: slow frame` log line with the time blocked per cause. | Changes how many frames are logged; a small value fills the log. | Safe |
| `replay_check` | `1` reads every texture read-back a second time after a full drain of the replay queue and compares the two. | Stalls the replay queue at every read-back, so frames get much slower; mismatches are only counted and logged. | Caution |
| `resolve_check` | `1` compares every cached pool lookup with the locked lookup and stops on a difference. | Slows every pool lookup; the game stops if the two ever differ. | Caution |
| `skip_cs` | Leaves out every dispatch of the compute shaders it names: up to 16 ids, separated by commas or spaces, each the 16 hex digits after `cs` in a `vk:   last started ...: dispatch ...` pass-mark line of a lost device (fewer digits match every id that starts with them). [More](#skip_cs) | Whatever the skipped shader writes is missing, so parts of the picture can be wrong or black, and a shader whose results the game reads back can change what it does; remove the line once the test is done. | Risky |
| `skip_fs` | Leaves out every draw whose fragment shader it names, in the form `skip_cs` takes: the 16 hex digits after `fs` in the `first draw vs ... fs ...` or `first vs ... fs ..., last vs ... fs ...` part of a pass-mark line of a lost device (fewer digits match every id that starts with them). [More](#skip_fs) | Whatever the skipped draws write is missing, so objects, effects or whole passes can be gone or black; remove the line once the test is done. | Risky |
| `skip_vs` | As `skip_fs`, for the vertex shader: the 16 hex digits after `vs` in a pass-mark line. | As `skip_fs`. | Risky |
| `speed_probe` | `1` adds the player's position and ground speed to the frame-rate line that `TOTK_TRACE=perf` prints every 120 presents. | Only adds log text; has no effect without `TOTK_TRACE=perf`. | Safe |
| `world_state_log` (default `0`) | `1` logs a line each time what the particles follow changes: the hour, the weather type, the cave share, a menu that covers the picture, a pause. | Only adds log lines. | Safe |

#### `barrier_merge`

`1` keeps a render pass open through the game's Barrier calls that ask only for fragment ordering and texture invalidation, when no draw of the pass can write a storage buffer or image; the next draw that samples a target it also writes gets a by-region barrier in the pass (the feedback layout), and a draw that samples a written target without writing it ends the pass. In scenes with about a thousand such barriers a frame this cuts the passes from about 1200 to 130 and, on RADV, the GPU time from 24.5 to 7.8 ms; AMD's Windows driver shows no GPU time change. `0` ends the pass at every such Barrier.

**Effect of changing it.** The game's barrier orders every pixel, the in-pass by-region barrier only the pixel a draw writes: a driver that runs it per screen tile could show flicker or squares at the edges of water, decals or particles; `0` rules that out.

#### `perf_census`

With `TOTK_TRACE=perf` and the import memory mode (`TOTK_MEMORY=import`, the automatic mode on an integrated GPU; the mirror mode of a discrete GPU has its own `mem:` lines instead of the census), `0` turns off the dirty census: the `mem: dirty` lines that count, at every submit, the pages the CPU wrote in the pools the replay binds as buffers.

**Effect of changing it.** The census queries the write watch at every submit, 3.5-5 ms of the replay thread a frame on a Steam Deck; with `0` a perf trace measures the frame without that cost, and `tools/perf_summary.py` prints no dirty lines.

#### `skip_cs`

Leaves out every dispatch of the compute shaders it names: up to 16 ids, separated by commas or spaces, each the 16 hex digits after `cs` in a `vk:   last started ...: dispatch ...` pass-mark line of a lost device (fewer digits match every id that starts with them). At the first dispatch the log names each listed id, and then the first dispatch it skipped of each. For finding the shader behind a GPU hang that the pass marks put in one dispatch, such as the hang after the startup logo on Intel GPUs with game 1.2.1 (#1402).

**Effect of changing it.** Whatever the skipped shader writes is missing, so parts of the picture can be wrong or black, and a shader whose results the game reads back can change what it does; remove the line once the test is done.

#### `skip_fs`

Leaves out every draw whose fragment shader it names, in the form `skip_cs` takes: the 16 hex digits after `fs` in the `first draw vs ... fs ...` or `first vs ... fs ..., last vs ... fs ...` part of a pass-mark line of a lost device (fewer digits match every id that starts with them). At the first draw the log names each listed id, and then the first draw it skipped of each; the perf line counts the skipped draws under "waiting for a shader". For finding the shader behind a GPU hang that the pass marks put in one pass of draws.

**Effect of changing it.** Whatever the skipped draws write is missing, so objects, effects or whole passes can be gone or black; remove the line once the test is done.

## Profiling and measurement

| Setting | What it does | Effect of changing it | Safety |
| --- | --- | --- | --- |
| `ab` | Splits game time into blocks of this many seconds in the order A B B A and lets settings written as `ab` take effect only in the B blocks. | Settings that accept `ab` flip on and off every few seconds, so frame times and the picture change with the block; without such a setting it does nothing. | Caution |
| `ab_order` | `baab` runs the `ab` blocks in the order B A A B. A route puts its heavy stretches into the same blocks every run, so one order alone carries the scene into the difference; a pair of runs, one per order, cancels it (`tools/ab_summary.py` with both logs). | None beyond `ab`; without `ab` it does nothing. | Safe |
| `depth_near` (default `1`) | `0`: the scene effects (ambient occlusion, reflections, contact shadows, light beams, sun rays, motion blur, photo depth of field, placed lights) read the game's linear depth as depth times far plane, as they did before; `1` adds the near plane it is measured from. `ab`: the near plane only in the B blocks of an `ab` run. Read at start. | With `0` everything those effects place in the scene lies one near plane (1 m) too close to the camera: wider occlusion and longer contact shadows near the camera, and facets on distant rock in the ambient occlusion. For comparing the two readings in one start of the game. | Safe |
| `hwrt_ab` | With `ab` and hardware ray tracing on, names the one change the B blocks make: `off` idles ray tracing (no capture, no trace), `nocache` drops the static cells, `nocasters` the shadow-map casters, `nochars` the detailed character shadows (`hwrt_chars`), `noalpha` the cutout test, `grass` lets grass and flowers cast again. Read at start. | One start of the game measures or shows both sides in the same weather: the frame rate and the ray-traced picture flip with the block. Without `ab` it does nothing. | Caution |
| `crit` | `<first>-<last>` frame range (with `TOTK_TRACE=sched`) that records every state change and wake of the guest threads, then writes a file at the last frame. | Recording adds overhead to every thread switch in the range and writes one file; `tools/crit_path.py` reads it. | Caution |
| `crit_out` (default `crit.bin`) | Path of the file that `crit` writes. | Only moves the file; nothing is written without `crit`. | Safe |
| `inj_guest` (default `0`) | A measurement aid: `1` spins the game's main thread for `inject_us` microseconds once a frame, right after its frame wait returns, with its virtual core held; `ab` only in the `ab` blocks. If the frame interval grows by the spin, the game's own work holds the frame. | Adds the spin to every frame: for measurement only. | Caution |
| `inj_replay` (default `0`) | A measurement aid: `1` spins the render thread for `inject_us` microseconds once a frame, at the start of the replay of the first submission after a present; `ab` only in the `ab` blocks. If the frame interval grows by the spin, the replay holds the frame. | Adds the spin to every frame: for measurement only. | Caution |
| `inject_us` (default `1000`) | Microseconds of the `inj_replay` and `inj_guest` spin. | | Safe |
| `bench_flight` (default `all`) | The place the benchmark flight goes over: `kakariko`, `lookout-landing`, `faron-forest`, or `all`, one after the other. Each is a fixed 60 s camera path at a fixed hour in clear weather, recorded and reported like the community benchmark (`runtime/bench_flight.c`). | Only picks the place; *Benchmark flight: Start* on the Frame rate page starts it. Link is taken there and put back afterwards. Start it outdoors in the open world, not in a shrine. | Safe |
| `bench_loop` (default `0`) | `1` starts the flight, or the list, again until it is stopped. | A report for every pass. | Safe |
| `pass_times` | `w<first>-<last>`: GPU time of every render pass and dispatch over those world seconds. Each pass and dispatch the replay marks (the marks of `pass_crumbs`, made whatever `pass_crumbs` says) also writes a GPU timestamp at its start and its end; once the world clock passes `<last>` the log gets one `vk: pass times` line with the totals a frame (inside marks, passes, dispatches, and the time between the first and last mark of one submission that no mark covers: copies, clears, uploads, barriers, and the GPU waiting for the next part of a submission recorded in parts) and a line per kind of pass, the costliest first: share, ms a frame, count a frame, average and worst time, draws a frame, and what it is (size, layers, attachment formats, the first draw's shaders; a dispatch: group counts and compute shader). The marks stop after the report (`runtime/vk_pass_times.c`). | Two query commands and a snapshot per pass until the report: GPU work stays the same, the replay pays a little. Compare the totals with the `gpu avg` of `TOTK_TRACE=perf`: work outside any pass (the start and end of a submission, presents) is not in the table. | Safe |
| `profile` | Path of a sampling profile file; the profiler suspends threads to unwind their stacks. | Frames get slower while it samples and the profile file grows; `tools/prof_report.py` reads it. | Caution |
| `profile_chains` | `1` keeps call chains of every thread in the profile. | Larger profile file and more work per sample; has no effect without `profile`. | Caution |
| `profile_frames` | `<lo>-<hi>` samples only while presents lo to hi-1 are pending; `w<lo>-<hi>` uses world-clock seconds. | Limits the profile to a window; has no effect without `profile`. | Safe |
| `profile_main` | `1` samples only the guest main thread. | Narrows the profile; has no effect without `profile`. | Safe |
| `profile_render` | `1` samples only the render thread and keeps its call chains. | Narrows the profile and makes it larger; has no effect without `profile`. | Caution |
| `split_alt` (default `0`) | A measurement aid: `ab` replaces the replay split's draws and microseconds with `split_alt_draws` and `split_alt_us` in the `ab` blocks, so two split settings compare in one run. | Changes where the replay command buffer is split in the switched blocks. | Safe |
| `split_alt_draws` (default `0`) | Draws per replay part in the `split_alt` blocks (`0`: none). | | Safe |
| `split_alt_us` (default `0`) | Least microseconds of replay per part in the `split_alt` blocks. | | Safe |

## Capture and frame dumps

| Setting | What it does | Effect of changing it | Safety |
| --- | --- | --- | --- |
| `dump` | Frame number to dump: every render pass target and storage image of that frame is copied out as PNG, with `passes.txt` and `images.txt`. | Writes many PNG files and shader hashes to disk and slows the dumped frame; size is capped by the dump code. | Caution |
| `dump_buf` | `<addr>:<size>[:<off>:<stride>:<w>:<h>]` snapshots one GPU buffer range after every logged pass of a dump. | Writes `buf_<pass>.bin` files and `bufs.txt`; has no effect without `dump`. | Caution |
| `dump_dir` (default `dump`) | Folder that receives the frame dump files. | Only moves the output. | Safe |
| `dump_log` | Frame number; logs the frames from there up to the dumped frame into `passes.txt`, with PNGs only of targets up to 64K texels. | Writes a longer `passes.txt` and more PNGs; has no effect without `dump`. | Caution |
| `flight_at` | Comma-separated frame numbers that trigger a flight-recorder dump. | Writes a dump folder when each frame is reached; has no effect unless the flight recorder (`TOTK_FLIGHT=1`) is on. | Caution |
| `flight_dir` | Folder for flight-recorder dumps; the default is `flight` beside the folder of `totk.exe`. | Only moves the output. | Safe |
| `flight_frames` (default `600`) | Number of presents the flight recorder keeps. | A larger ring keeps more history and more thumbnails in memory; has no effect unless `TOTK_FLIGHT=1`. | Caution |
| `flight_thumbs` (default `1`) | `0` turns off the 320x180 thumbnail the flight recorder saves for each present. | Dumps hold only `frames.tsv`; thumbnails cost a GPU blit per present when on. | Safe |
| `problem_report_at` | World-clock seconds at which a problem report is saved once, as Ctrl+F8 would (scripted runs and tests). | Writes one zip to `reports` beside `totk.exe`; with `problem_rec = 1` it holds the video too. | Safe |
| `rdoc` | Comma-separated frame numbers to capture with RenderDoc, which is loaded before Vulkan starts. | The game runs under RenderDoc, with its capture options set to keep `VK_EXT_external_memory_host` available and to reference all resources, and captures are written to disk. | Caution |
| `rdoc_dir` | Output folder for RenderDoc captures (the default is `build/captures`). | Only moves the output. | Safe |
| `rdoc_dll` | Path of the RenderDoc library, for when it is not found by default. | A wrong path logs that the library cannot be loaded and no capture is taken. | Safe |
| `shots` | `<lo>-<hi>:<step>` saves every step-th present in the range as `f<n>.png`, scaled to 480x270; `w<lo>-<hi>:<step>` takes them by world-clock seconds. | Writes one PNG per step and adds a readback of the window texture; the pictures clip highlights in HDR. | Caution |
| `shots_dir` (default `.`) | Folder for the `shots` pictures; it is created when needed. | Only moves the output. | Safe |
| `shots_full` | Set to any value to save `shots` at full size instead of 480x270. | Files get far larger and writing them takes longer; has no effect without `shots`. | Caution |

## Automated tests and test hooks

| Setting | What it does | Effect of changing it | Safety |
| --- | --- | --- | --- |
| `replace_check` (default `0`) | In a build whose lift had `--replace-check`: `1` or `all` runs every replaced game function in both versions on the same input and logs differences; a comma-separated list of patch sets checks only theirs ([native-functions.md](native-functions.md)). | Slow while set. The game goes on with the lifted version's outcome. No effect in other builds. | Caution |
| `replace_check_every` (default `1`) | With `replace_check`: checks only every n-th call of each function after its first 256. | A higher number runs faster and compares less. | Safe |
| `look_debug` (default `0`) | `1` logs, once a second while look presets switch by themselves, the game time, the mix of presets, how many settings are overlaid, the fog value in effect beside the player's own and how long the step took (runtime/look_presets.c `look_auto_tick`). | A log line a second. | Safe |
| `shader_census` (default `0`) | Every this many seconds, writes to the log which of the game's named shaders drew and how often, with the Shader manager group of each (`runtime/shader_groups.c`). `0` is off. | Reads the game's shader archives in the background at the start and looks up every draw. | Safe |
| `shader_groups_off` | Test hook of the Shader manager page: the groups to leave out from the start, by their names in `runtime/shader_groups.inc`, separated by commas or `+` (`GRASS,WATER`); an entry with a `/` leaves out every shader whose name in the `shader_census` log starts with it. | Whatever the groups draw is missing. | Safe |
| `vram_limit_mib` | Pretends the device-local memory budget is at most this many MiB, for the paths that react to the budget (`tex_vram_pressure`, mirror refusal); the driver knows nothing of it. | Lets a large card drive those paths; a low value drops released textures and refuses mirrors that would have fit. | Caution |
| `vram_limit_frames` | `vram_limit_mib` holds for this many frames only, then the real budget applies: the room the pools refused a mirror wait for comes back mid-session, which drives `mem_mirror_retry`. | For tests only. | Caution |
| `background_window` | `1` keeps the window behind the user's windows, never fullscreen at start, and F11 keeps its place; SDL windows ignore it. | The window does not come to the front or flash, so it is easy to miss; meant for unattended runs. | Caution |
| `gpu` | `vulkan` or `null`: the graphics back end; `null` has no GPU, completes every submit at once and returns zeros for texture reads. | `null` shows no picture; any other value stops the start with an error. | Caution |
| `input` | `none` reports no input from the keyboard, mouse or controllers. | The game gets no controller input and the menu cursor stops following the mouse; `input_script` still applies. | Caution |
| `input_script` | Path of a file with lines `<frame> <button> [hold]` or `<frame> LSTICK or RSTICK <x> <y> [hold]` that are ORed into the real input. | The game presses those buttons by itself; a file that cannot be opened is logged and ignored. | Caution |
| `ragdoll_sites` (default `0`) | The patch sites behind the ragdoll button (`ragdoll_key`, `ragdoll_pad`); the runtime switches them on at the first press. | Nothing to set by hand. | Safe |
| `move_speed_sites` (default `0`) | The patch sites behind the movement settings (runtime/movement.c); the runtime switches them on while one of those is not the game's. | Nothing to set by hand. | Safe |
| `stamina_cost_sites` (default `0`) | The patch sites behind the stamina settings (runtime/movement.c); the runtime switches them on while one of those is not the game's. | Nothing to set by hand. | Safe |
| `anim_sites` (default `0`) | The patch site behind the animation player ([poses.md](poses.md)); the runtime switches it on when an animation is first played, `anim_no_idle` is turned on, or an actor first walks along a path. | Nothing to set by hand. | Safe |
| `ui_layout_sites` (default `0`) | The patch sites behind `ui_layout`; the runtime switches them on while a preset moves a panel. | Nothing to set by hand. | Safe |
| `inv_cam_demo` (default `0`) | `<ms>`: with `inv_cam = 1`, each opening of the inventory steps the inventory camera through all its shots `<ms>` apart, one round, and saves a screenshot 15% into each glide and one once it has settled (`runtime/inv_cam.c` demo). | The camera moves by itself and screenshots are written; the cursor does not pick the shot until the round ends. | Caution |
| `menu_test` | `<frame>[:<frames per page>]` opens the menu at that frame, shows each tab for 30 frames (or the given count), saves one screenshot per tab and closes the menu. | The menu opens by itself and screenshots are written. | Caution |
| `menu_test_dir` | Folder for the `menu_test` screenshots; the default is the working directory. | Only moves the output. | Safe |
| `menu_test_focus` | Row id (such as `##update_notes` or `TOTK_AUTO_UPDATE`) the cursor goes to on each `menu_test` tab that has it, so the screenshot scrolls to that row and shows its description. | Only changes what the screenshots show. | Safe |
| `menu_test_set` | `<frame>:<key>=<value>[,...][;...]` changes settings live at that frame, with or without the menu open; `SAVE=1` also writes `totk.ini`. | Settings change during play without input, and `SAVE=1` rewrites the file. | Caution |
| `probe_movie` | Text that picks the movie for `totk.exe --probe-movie`: the first file whose path contains it. | Only used by the movie decoder probe; ignored in normal play. | Safe |
| `probe_movie_shot` | Path of a `.ppm` file that the movie probe writes the middle frame to. | Only used by the movie decoder probe. | Safe |
| `probe_movie_bench` | `1` makes the movie probe also time the resampler that fits a movie to a game resolution of another shape, and print the time per frame. | Only used by the movie decoder probe. | Safe |
| `swkbd_answer` | `<text>`, `<cancel>` or `<initial>`: answers the on-screen keyboard (for example a horse name) without opening a window. | The game gets that answer every time it asks for text. | Caution |
| `swkbd_test` | `ok` or `cancel` opens the keyboard window and presses OK or Cancel on the first timer tick. | The keyboard window closes by itself. | Caution |
| `test_amiibo` | `<path>` of an amiibo dump that is tapped when the game searches for an amiibo and the reader is empty (runtime/amiibo.c `test_amiibo_tap`). | Scripted runs scan an amiibo without the menu; auto-remove takes it off after its delay. | Caution |
| `test_amiibo_taps` | `<n>`, default 1: how many times `test_amiibo` taps. | Set it to the scans the script makes; after a refused scan the game searches again by itself. | Caution |
| `test_autobuild` | `<path>` of a blueprint file (`.cai`, `.txt` or a share code) that is added to the Autobuild history once the world has run 10 s (runtime/autobuild.c `autobuild_tick`). | Scripted runs import without the menu; the log says how it ended. | Caution |
| `test_autobuild_export` | `<path>`: after `test_autobuild` (or alone), the newest Autobuild card is written there as a `.cai` and its share code goes to the clipboard and the log. | Scripted runs check an export; the clipboard is replaced. | Caution |
| `test_oom` | `<site>:<n>[,...]` fails the first n allocations at a site: `commit` (guest memory), `staging` (upload buffers), `image` (texture images), `chunk` (draw data buffers). | Each forced failure takes the out-of-memory path: a memory release, a wait of 10 ms per retry and log lines; a large n stalls up to 30 s and then ends the game. | Caution |
| `test_pad` | `<lx>,<ly>,<rx>,<ry>` attaches a virtual gamepad whose sticks rest at these raw SDL axis values (-32768 to 32767). | The game sees a controller with that drift or deflection; a malformed value is logged and ignored. | Caution |
| `test_pad_rumble_ms` | `<n>` gives the `test_pad` gamepad rumble, and each rumble write to it takes n ms, as a slow Bluetooth write does. | Only with `test_pad`; checks that a slow rumble write does not hold up the game thread. | Caution |
| `test_pad_stall` | `<ms>,<s>` makes one update of the `test_pad` gamepad take ms milliseconds every s seconds, as SDL's device detection does when a controller connects or drops. | Only with `test_pad`; checks that no frame waits for a slow SDL gamepad call. | Caution |
| `test_prepare_shaders` | `1` translates every recorded shader on all usable CPUs during start. | Start takes longer and fills the shader cache folder; the CPU is fully used while it runs. | Caution |

## Gameplay and inventory

| Setting | What it does | Effect of changing it | Safety |
| --- | --- | --- | --- |
| `durability_numbers` (default `0`) | `1` draws the hovered weapon's, bow's or shield's remaining uses above the quick-select cursor frame while that strip is open, hidden while the strip slides (QOL tab). [More](#durability_numbers) | Off: the stock strip and the game's own loads. | Safe |
| `durability_mult` (default `1`) | Weapon durability: weapons, bows and shields wear out `1` to `10` times slower and still break; `1` is the game's wear (Gameplay tab slider, steps of 0.5). [More](#durability_mult) | `1`: the game's wear. | Safe |
| `auto_attach` (default `0`) | `1`: after a shot, the material last attached to an arrow goes on the next one too; each still uses one from the pouch (Gameplay tab). [More](#auto_attach) | Off: a material is picked for every arrow. | Safe |
| `fuse_hide_weapon`, `fuse_hide_shield` (default `0`) | `1`: what is fused to the weapon or the shield Link carries is not drawn, so it keeps its own look; the fuse still works (Gear page). [More](#fuse_hide_weapon-fuse_hide_shield) | Off: fuses show as in the game. | Safe |
| `actor_watcher` (default `0`) | `1` turns on the Actors page's live list of everything loaded around Link: search, sort, follow one on the screen, freeze, hide, move or delete it (Actors page). [More](#actor_watcher) | Off: nothing is read and the page is empty. | Risky: a deleted or moved actor can matter to a quest; save first. |
| `enemy_health` (default `0`), `enemy_health_range` (default `40`) | Health above the enemies near Link: `bar`, `number` or `both`, up to that many metres away (HUD page). [More](#enemy_health-enemy_health_range) | `0`: nothing is drawn or read. | Safe |
| `damage_meter` (default `0`) | `1` shows the damage per second of the fight going on, with the total and the last hit (HUD page). [More](#damage_meter) | Off: nothing is drawn or read. | Safe |
| `stamina_bar` (default `0`) | Link's stamina always at the left of the screen: `bar`, `number` or `both` (HUD page). [More](#stamina_bar) | `0`: nothing is drawn or read. | Safe |
| `durability_hud` (default `0`) | `1` keeps the uses left on Link's weapon, bow and shield on the screen (HUD page). [More](#durability_hud) | Off: nothing is drawn or read. | Safe |
| `full_set_bonus` (default `0`) | How far each of the three worn pieces of a series must be upgraded for its set bonus: `0` the game's rule (two stars on each), `star1` one star, `any` no upgrade (QOL tab). [More](#full_set_bonus) | `0`: the game's rule. | Safe |
| `dream_home` (default `0`) | `1`: your house in Tarrey Town holds 32 rooms instead of 15, and the shop there stocks 99 of most rooms (Quality of life tab). Restart required. [More](#dream_home) | Off: the game's 15 rooms. A house with more loses the rest at the next save. | Caution |
| `ui_layout` (default empty) | Layout of the inventory (F1 → Game → Inventory → Layout). Name of a preset (`layouts/<name>.txt` in the save profile) that moves and resizes panels of the game's own menus while it runs (`runtime/ui_layout.c`; the format is in `runtime/ui_layout.h`). Empty: the game's own layout. | A file with a bad line is ignored as a whole and logged. The game's own values are never changed, so clearing the setting gives the original menus back. | Safe |
| `armor_browser` (default `0`) | In F1 → Game → Inventory, browse owned series, search names or effects, filter complete sets and expand a row to favorite it. Favorites live in the profile in `armor-favorites.txt`. | Off hides the browser. The game pouch stays unchanged. | Safe |
| `armor_preview` (default `0`) | `1`: on the armour tab, the inventory's Link shows the piece under the cursor, or the pick in the armour browser's rows, before it is equipped, and ZL pins a piece so it stays on while others are tried, and ZR equips all pinned pieces, or, held, saves them as an armor set with `armor_sets` on (`runtime/armor_preview.c`). | Off: he shows only what is worn. The equipment and the save stay unchanged until ZR or A equips something. | Safe |
| `armor_sets` (default `0`) | `1` saves up to 50 outfits, the first nine accessible with one key, with a list of their defense, effects and set bonus, and sets that go on by themselves in the Depths or at night. [More](#armor_sets) | Off: no keys, list or automatic wearing; saved sets stay. | Safe |
| `map_travel` (default `0`) | `1`: on the map, the left stick click (Left Ctrl) held with A on a stamp or pin fast-travels there with the game's own warp (QOL tab). [More](#map_travel) | Off: A on a stamp opens the stamp menu only. | Safe |
| `map_zgw_chests` (default `0`) | `1`: while the Purah Pad's world map is open, a chest is drawn at each of ZGW's own chests the save has opened, on the layer the map shows (QOL tab, offered with ZGW on). [More](#map_zgw_chests) | Off: the game's map alone. Nothing is written to the save either way. | Safe |
| `quick_travel` (default `0`) | `1`: quick fast travel (QOL tab). The animations before and after a fast travel's load play about five times shorter; the load is the same. [More](#quick_travel) | Off: the game's animations. Read at start. | Safe |
| `map_travel_debug` (default `0`) | `1` logs each A press on the map with the hovered icon's type (2 none, 11 pin, 12 stamp) and whether the left stick click was held. | One log line per A on the map. | Safe |
| `map_travel_height` | `<metres>` replaces the height a stamp warp lands at before Link is set on the ground (Sky 1500, Surface 350, Depths -500), for tests. | A height inside a mountain or far above the ground can hurt Link before he is set down. | Caution |
| `descend` (default `1`) | The built-in Descend (QOL tab): while aiming Ascend, a click of the left stick aims down through the roof, floor or ground under Link, and A takes him to the open space below. From Ultimate Ascend (MIT). [More](#descend) | `0` is vanilla Ascend. | Safe |
| `descend_own` (default `0`) | The port's own Descend, in development on game version 1.2.1 (`runtime/descend.c`): while aiming Ascend, a click of the left stick switches the aim down and the A prompt reads Descend. Ascend itself still goes up. While it is on, the built-in Descend (`descend`) stays off. | Takes effect at the next start. `0` leaves `descend` in charge. | Caution |
| `anim_loop` (default `1`) | `1`: an animation chosen on the Poses page (Camera tab) repeats until it is stopped. `0`: it plays once, then the game's own takes over. [poses.md](poses.md) | Live. | Safe |
| `anim_speed` (default `100`) | How fast the Poses page's animation plays, in percent: `10` to `300`. | Live. | Safe |
| `anim_favorite` (default empty) | The animation `anim_key` and `anim_pad` play, by its name in the game's files. The Poses page writes it. | Live; a name the game has not loaded plays nothing. | Safe |
| `anim_no_idle` (default `0`) | `1`: Link stands still instead of yawning, stretching or shaking his hand when left alone (runtime/anim_player.c). | Live. | Safe |
| `fast_quick_menu` (default `0`) | `1`: faster quick menus (QOL tab). The weapon, bow, shield and material menus open without their opening animation, and they and the ability wheel close as soon as the d-pad is let go. Idea from the GameBanana mod Faster Quick Menu by Catzy123; the port makes its own edits. [More](#fast_quick_menu) | Off: the game's menu timing. Read at start; needs overlays from the current installer or `tools/make_romfs_patches.py`. | Safe |

#### `fast_quick_menu`

`1` serves ten of the game's own quick-menu Sequence modules (`Sequence/*Shortcut*.module.ainb`) with three edits,
made on the player's machine by `tools/fast_quick_menu.py` when the RomFS overlay is generated. Game versions 1.2.1 and
1.4.3 carry identical copies of these files.

- Opening: the weapon, bow, shield and material menus open their screen `Direct` instead of `FromCurrent`, which skips
  the opening animation.
- Starting: the menu's own module starts in the same step that pauses the game and captures the background, not in
  the step after it.
- Closing: on d-pad release, the menu and the ability wheel stop waiting for the equip (`WaitEquip.module`) and run
  the decide wait beside the close step, so control comes back at once.

The idea and the behaviour come from the GameBanana mod "Faster Quick Menu" by Catzy123 (gamebanana.com/mods/732618).
None of its files are used. The overlay rows carry the `fast_quick_menu` tag, and `runtime/romfs.c` skips them when
the setting is off, so changing it needs a restart but no new overlay. A player mod that ships its own copies of these
files keeps them.

#### `durability_numbers`

`1` draws the hovered weapon's, bow's or shield's remaining uses above the quick-select cursor frame while that strip is open, hidden while the strip slides (QOL tab). It switches the `durability_numbers` patch set: the durability read hook (main+0x835F58 on 1.2.1, main+0x2829F4 on 1.4.3) keeps the equipped item's live count and pouch handle, and hovered offsets are read from GameData on the game thread (`runtime/m1_wear.c`). Game versions 1.2.1 and 1.4.3; on 1.1.0 it does nothing. Nothing is drawn while `cheat_durability` is on (the cheat owns the same sites).

**Effect of changing it.** Off: the stock strip and the game's own loads.

#### `durability_mult`

Weapon durability: weapons, bows and shields wear out `1` to `10` times slower and still break; `1` keeps the game's wear. The menu's slider moves in steps of 0.5; totk.ini takes two decimals, and a value above 10 counts as 10. A value above `1` switches the `durability_mult` patch set: the sum of the damage an actor's life component is about to take (`add w9, w8, w9` at main+0x64b48c on 1.2.1, main+0x44039c on 1.4.3) becomes a call to `runtime/durability_mult.c` host_durability_mult, which lowers it for actors named `Weapon_...` only: their life is their uses. Wear comes in whole uses, mostly one a hit, so each item keeps a remainder: the multiplier is held as a reduced fraction, a hit's wear goes in times its denominator, and the whole uses that fit are taken. At `1.5` an item loses two uses every three hits, at `2.5` two in five, at `3` one in three. The maximum uses stay the game's, so repairs, fusing, the durability numbers and mods see the stored value as usual. The change takes effect at the next hit. Game versions 1.2.1 and 1.4.3. `cheat_durability` keeps the uses at their maximum, so the slider has no effect while it is on; the menu hides this row then.

#### `auto_attach`

`1` puts the material you last attached to an arrow on the next arrow after every shot, and again when the bow comes out. Pick another material to switch to it, or pick the plain arrow to remove it and stop. A while aiming (ZR held) does both without the quick menu: it takes the material off, and the next press puts the last one on again. On a horse A keeps spurring and does not switch. Every arrow still uses one material from the pouch, and it stops when none is left; putting the bow away gives an unused one back, as in the game. It waits while Link has no arrows. The `auto_attach` patch set has three sites, handled in `runtime/auto_attach.c`: where the bow takes an attach request (main+0x1240278 on 1.2.1, main+0xe2619c on 1.4.3), where a shot is booked (main+0x15d65fc, main+0x1b78bf4) and one in the main loop between frames (main+0x2a27f48, main+0xb9e600), which makes the same call as a pick in the quick menu. Game versions 1.2.1 and 1.4.3.

**Effect of changing it.** Off: the sites run the game's own instructions. A change takes effect at once.

#### `dream_home`

`1` lets the house of Tarrey Town have 32 rooms, on game 1.2.1 and 1.4.3. The save has room for 128, but above 32 the game loses rooms while building, so the shop stops there (`HOUSE_BUILD` in `runtime/house_schema.h`). Two parts go on together at start: the `dream_home` patch set, whose sites and functions are described in `runtime/dream_home.c`, and a longer room table in the list that sizes the save (`GameData/GameDataList`, `runtime/house_schema.c`). When a mod patches the same code, or its own list has a house table of another length, both stay off for that start and the menu row says so. The save grows by 9064 bytes. Keep the setting on once the house has more than 15 rooms.

#### `fuse_hide_weapon`, `fuse_hide_shield`

`1` stops drawing what is fused to the weapon or to the shield Link carries, in his hand, on his back and on the inventory's Link. The fused thing is an actor of its own; only its model is switched off, the way the game's own function does it (main+0x157bba4 on 1.2.1, main+0x1b87b50 on 1.4.3), so attack power, effects, durability and reach stay those of the fused weapon. The Magic Rod, Magic Scepter and Magic Staff keep showing their gem. Item icons, weapons on the ground and those of others look as in the game, and a weapon that is dropped or thrown shows its fuse again. `runtime/fuse_hide.c` does it once a frame from the main-loop site of the `armor_sets` patch set, which these switches turn on too. Game versions 1.2.1 and 1.4.3.

**Effect of changing it.** Off: fuses show as in the game. A change takes effect at once.

#### `actor_watcher`

`1` fills the menu's Game, Actors page with a live list of every actor the game has loaded: name, distance from Link, type and health, sorted by a click on a column's head, with a search over the shown and the internal name and a filter by type. The health of a weapon, bow or shield is its uses. The chosen actor gets a ring with its name and distance on the screen and these tools:

- **Freeze** skips its behaviour and its motion each frame, so it stands where it is, in the air too, and is still drawn. Its animation stops with it, down to the ears and loose clothing. Hits do nothing to a frozen enemy, also not later: it takes damage again once it is let go, and its animation goes on from the same pose.
- **Hide** stops drawing it and what it holds. It is still there and still acts.
- **Move** puts it at typed coordinates or two metres from Link, with its own rotation.
- **Delete** takes it out of the world, as the spawner takes its actors away. What the map places comes back when the game loads that place again.

The list is read ten times a second from the game's own table of live actors (`runtime/actors.c`), only while the page is open. A row keeps the actor's number, not its address, so a row whose actor is gone does nothing (`runtime/actor_tools.c`). Link and the gear he carries cannot be changed. Game versions 1.2.1 and 1.4.3.

**Effect of changing it.** Off: frozen actors go on, hidden ones show again, the marker goes and nothing is read.

#### `enemy_health`, `enemy_health_range`

Draws the health of every enemy within `enemy_health_range` metres of Link (`10` to `150`) above it: `bar`, `number` (health left and full health) or `both`. The bar turns orange below half and yellow below a quarter. The numbers are the game's own life values, read from its live actors each frame (`runtime/actors.c`) and drawn by the port over the picture (`runtime/ui/game_hud.cpp`), so they show through walls. They hide with the HUD (free camera, photos) and where the game draws no world, such as the map. Game versions 1.2.1 and 1.4.3.

**Effect of changing it.** `0`: nothing is drawn or read. A change takes effect at once.

#### `damage_meter`

`1` shows, at the right of the screen, the damage per second of the fight going on, its total and the last hit. A fight starts with the first health an enemy within 150 m loses and ends five seconds after the last; the rate is the total divided by the time from the first hit to the last, at least one second. The time is the game's own, so a pause or slow motion does not change it. `runtime/damage_meter.c` reads the enemies' health every frame and does not know who dealt the hit: fire, falls, sages and other enemies count too, and damage beyond an enemy's last health does not. Game versions 1.2.1 and 1.4.3.

**Effect of changing it.** Off: nothing is drawn or read. A change takes effect at once.

#### `stamina_bar`

Shows Link's stamina at the left of the screen all the time: `bar` (a line marks each full wheel, extra yellow stamina is a second, thin bar), `number` (stamina left and the most he can have, where one wheel is 100) or `both`. The values are the game's own, read each frame (`runtime/actors.c`); the game's wheel beside Link stays as it is. Game versions 1.2.1 and 1.4.3.

**Effect of changing it.** `0`: nothing is drawn or read. A change takes effect at once.

#### `durability_hud`

`1` shows the uses left and the full uses of the weapon, bow and shield Link carries, at the left of the screen, all the time; yellow from half, red from a fifth. A place with nothing in it is left out. The uses are read each frame from the gear's own actors (`runtime/actors.c`) as the item's own, with the uses a fuse adds after a plus sign (`24 / 24 + 22`): these wear off first, and the game keeps no maximum of them; `durability_numbers` leaves these out. Game versions 1.2.1 and 1.4.3.

**Effect of changing it.** Off: nothing is drawn or read. A change takes effect at once.

#### `full_set_bonus`

How far each piece must be upgraded for a series' set bonus (the Rito set's cold immunity, the Climbing set's cheaper wall jumps) when Link wears all three pieces of that series: `0` keeps the game's rule, two stars on every piece; `star1` asks one star; `any` gives the bonus with no upgrade. The game grants the bonus only when every piece has ArmorParam's `ActivateSetBonus`, which the armour data sets from two stars on. `star1` and `any` switch the `full_set_bonus` patch set: one site at the end of the game's ArmorParam reader (main+0x14ed0c8 on 1.2.1, main+0x9fc9a8 on 1.4.3) sets that flag on each piece read with Rank 2 or more (`star1`) or on every piece (`any`), and never clears it (`runtime/armor_sets.c` host_set_bonus). The game reads the armour it has when it starts and keeps it, so a change takes effect at the next start. Game versions 1.2.1 and 1.4.3. The armor sets list counts the bonus the same way.

#### `armor_sets`

`1` keeps up to 50 armour sets: the menu (Inventory+ > Armor) saves what Link wears (head, body and legs) as a new set, lists every saved set on a line of its own with its defense, effects and set bonus, moves sets up and down, names them, puts them on and clears them; sets 1 to 9 are the quick sets: `armor_next_key` (F4) or `armor_next_pad` puts the next saved quick set on during play, and `armor_back_key` (F2) or `armor_back_pad` puts back the outfit worn before the last change, so a second press swaps back. For a moment after a change a list at the right of the picture shows the quick sets (and the worn set if it is another): its name (the one typed, else the body piece's name when all three pieces are of one series), its defense, its effects and its set bonus (all three pieces of one series at two stars or more), and the pieces no longer in the inventory. A set can be worn automatically in a situation: in the Depths (below y -250) or at night (21:00 to 5:00 game time). Cold and heat are built but not offered yet (`ARMOR_AUTO_TEMPERATURE` in `runtime/armor_sets.h`): the game's temperature levels already count the armour Link wears, so a set put on for the heat would end its own situation; a set saved with either never goes on by itself. It goes on once the situation has held two seconds, and the outfit before comes back when it ends unless it was changed meanwhile; when both apply, the Depths come first. The sets are stored by actor name in `<profile>/armor-sets.txt`; the stats and names come from the game's files as served, mods included (`runtime/armor_data.c`). It switches the `armor_sets` patch set, a site in the sead main loop (main+0xb9e5fc on 1.4.3, main+0x2a27f44 on 1.2.1) from which the outfit is changed through GameData on the game's main thread, and one where the player update stores the heat level Link would need (main+0x724514 on 1.4.3, main+0xb777bc on 1.2.1) (`runtime/armor_sets.c`). Game versions 1.2.1 and 1.4.3. The idea comes from TakeyaSaito's Armor Sets mod.

**Effect of changing it.** Off: no keys, list or automatic wearing; saved sets stay in the file.

#### `armor_next_key`, `armor_back_key`, `armor_next_pad`, `armor_back_pad`

The keys (default F4 and F2; `none` for no key) and gamepad combos (default `none`; `l+r+dpad_right` or `zl+zr+dpad_right` for the next set, `l+r+rstick` or `zl+zr+rstick` for the outfit before) of `armor_sets`. They act in play only, not while the menu or a text entry is open, and the game does not see a combo's buttons from the moment all are held until the last is let go. Live.

#### `map_travel`

`1`: on the map, hold the left stick click (Left Ctrl on the keyboard) and press A on a stamp or pin to fast-travel there, with the warp the map uses for shrines and towers. A alone keeps the game's stamp menu (edit, delete). It switches the `map_travel` patch set: the map's A-press dispatch (main+0xEC29A0 on 1.2.1) calls `runtime/map_travel.c`, which reads the icon's position from GameData and starts the game's warp, the same calls Bivouac (MIT) makes for its camps.

A stamp has only x and z, so the warp lands at a height by the stamp's map layer (Sky 1500, Surface 350, Depths -500; `map_travel_height` overrides it). Once Link is there, a column of raycasts finds the ground and Link is set on it: the top face for a sky stamp, the top of the lowest ground for a surface stamp, the lowest floor for a Depths stamp, and for a pin the face nearest its height. Game versions 1.2.1 and 1.4.3. `map_travel_debug = 1` logs each A on the map with the hovered icon's type.

**Effect of changing it.** Off: A on a stamp opens the stamp menu only; the patch set is off.

#### `map_zgw_chests`

`1`: ZGW adds chests of its own (armour among their rewards) that the game's map does not show. With this on, each one the save has opened is drawn as a chest over the Purah Pad's world map, on its layer (sky, surface or Depths), at the same place through scrolling and zooming; chests not yet opened stay hidden. The port draws them over the map (`runtime/map_chests.c`): nothing goes into the save or the game's map data.

The chest list comes from the companion: when its Map tab opens with the player's ZGW as its source, it writes `build-cache/map-chests.txt` in the install (`installer/companion/api_map.py` `write_game_chests`). The row is offered only while ZGW is on, and stays greyed until that list exists. The game reads the list again each time the map opens.

**Effect of changing it.** Off: the game's map alone. Live.

#### `quick_travel`

A fast travel plays an event before the load, in which Link turns into strands (`Event/EventFlow/DmF_SY_WarpIn.110.bfevfl.zs`), and one after it, in which Link comes back (`DmF_SY_WarpOut.bfevfl.zs`). `1` serves both files with their wait frames, camera move times and warp effect fades divided by five, at least 2 frames each (`runtime/quick_travel.c`). Every step of both events still runs, in the game's order, so a horse, water, climbing and the air are handled as in the game. The load between them is the game's own. The files are changed in memory at start and are the same in game versions 1.2.1 and 1.4.3; a mod's copy is the base when there is one. The arrival's strands (effect `DmF_SY_WarpOut_Warp`) are left out: they take over two seconds to come down and would fall on a player who already walks.

Measured on 1.2.1 with ZGW and a 4K texture pack, the same four trips with each value: from the start of the trip to the HUD's return 17.3, 17.9, 20.3 and 19.8 s off, 10.4, 9.3, 9.7 and 10.6 s on. Leaving went from 5.4 to 1.2 s and the time from the loading screen's close to the HUD from 3.4 to 0.1 s. On 1.4.3 without mods one trip went from 17.6 to 10.4 s.

**Effect of changing it.** Off: the game's own animations.

#### `descend`

The built-in Descend, on game versions 1.2.1 and 1.4.3 (QOL tab). While aiming Ascend, a click of the left stick switches the aim down: a green marker shows where Link comes out under the roof, floor or ground he stands on, the A prompt reads Descend (Depths, with a dimmer marker, over a route down to the Depths), and A goes there through the same preview as Ascend, where B returns. It is based on Ultimate Ascend (MIT): its patch files for 1.2.1 and 1.4.3 in `recomp/descend/` become the patch set `descend` of every build (`tools/exefs_patches.py` descend_lines), with the mod's new code lifted into the game, and the runtime stores the mod's words in main's zero gaps at start whether the setting is on or not (`runtime/mods.c` descend_apply), since only the set's code reads them. One word differs from the release: the Descend prompt takes the message id -3 instead of -1. The game redraws a prompt's text only on a new id and can hold -1 already, so the release's prompt could keep the layout's default text (Japanese "[長押し]"). `recomp/descend/README.md` names it. The switch takes effect at once (`runtime/ui/menu.cpp` qol_apply); the mod starts itself at its first input poll after the set goes on. With Ultimate Ascend installed as a mod that patches the same sites, the mod's copy runs while it is on and this setting does nothing.

**Effect of changing it.** `0` is vanilla Ascend: no left-stick switch and no Descend prompt.

## Online co-op

Not finished, so the released game does not have it: nothing in `totk.ini` turns it on, and none of the settings below do anything. They work only in a build made for testing it, on 1.4.3: [online.md](online.md).

| Setting | What it does | Effect of changing it | Safety |
|---|---|---|---|
| `online_tab` (default `0`) | `1` shows the Online tab and online chat's keys, in a build made for testing it. Takes effect at the next start. | Other players' games can change this one while a session runs. | Save risk |
| `coop_mode` (default `off`) | Online co-op mode (1.4.3): off (single player), host (this game hosts up to 3 guests on coop_port), or join (connect to coop_host:coop_port). An explicit TOTK_COOP environment variable overrides this. Takes effect at the next start. | Online co-op only. | Caution |
| `coop_host` (default `127.0.0.1`) | Server or host IPv4 address / hostname when coop_mode = join. Takes effect at the next start. | Online co-op only. | Caution |
| `coop_port` (default `5578`) | TCP port for hosting or joining a co-op session (1 to 65535). Takes effect at the next start. | Online co-op only. | Caution |
| `coop_name` (default `Player`) | Display name shown above your character to other players. | Online co-op only. | Caution |
| `coop_name_color` (default `auto`) | Name and marker color as RRGGBB, or auto for a marker based on your name. | Online co-op only. | Caution |
| `coop_voice` (default `0`) | Room voice. Enable to listen and hold Right Ctrl during gameplay to talk. | Online co-op only. | Caution |
| `coop_mic_gain` (default `100`) | Microphone input gain in percent (0 to 400), applied before auto gain, compression and the limiter. | Online co-op only. | Caution |
| `coop_agc` (default `1`) | Automatically adjust microphone gain toward speech level. Keeps quiet and loud mics even. | Online co-op only. | Caution |
| `coop_compressor` (default `1`) | Compress loud peaks before the always-on limiter to keep speech even. | Online co-op only. | Caution |
| `coop_gate` (default `0`) | Reduce quiet background audio between words. Uses the voice threshold. | Online co-op only. | Caution |
| `coop_threshold` (default `3`) | Minimum average mic level as a percentage of full scale. Lower values pick up quieter sounds. | Online co-op only. | Caution |
| `coop_activation` (default `0`) | Open your mic during focused gameplay and transmit above the threshold. Off uses Right Ctrl only. | Online co-op only. | Caution |
| `coop_proximity` (default `0`) | Fade received voices between 10 and 60 metres. | Online co-op only. | Caution |
| `coop_chat_key` (default `enter`) | Keys of online chat, used while another player is in the room: type a message, local on/off (text and voice reach only players within 60 metres), private on/off (only one player; each press picks the next), team on/off (only your team). Key names of the bind_ lines, or none. | Online co-op only. | Caution |
| `coop_local_key` (default `k`) | Goes with `coop_chat_key`. | Online co-op only. | Caution |
| `coop_private_key` (default `p`) | Goes with `coop_local_key`. | Online co-op only. | Caution |
| `coop_team_key` (default `o`) | Goes with `coop_private_key`. | Online co-op only. | Caution |
| `coop_quick_pad` (default `none`) | The same by gamepad combo, plus one that opens a list of ready-made messages (up and down choose, A sends, B leaves). Gamepad buttons joined by +, such as l+r+dpad_up or zl+zr+dpad_up, or none. | Online co-op only. | Caution |
| `coop_local_pad` (default `none`) | Goes with `coop_quick_pad`. | Online co-op only. | Caution |
| `coop_private_pad` (default `none`) | Goes with `coop_local_pad`. | Online co-op only. | Caution |
| `coop_team_pad` (default `none`) | Goes with `coop_private_pad`. | Online co-op only. | Caution |
| `coop_party_hud` (default `1`) | Show teammate health, distance and activity during co-op. | Online co-op only. | Caution |
| `coop_arrows` (default `1`) | Point to teammates who are out of view, with their name and distance. | Online co-op only. | Caution |
| `coop_ping_hud` (default `always`) | Show every player's ping to the room during play, with a warning for connection problems: off, problems (only while something is wrong) or always. | Online co-op only. | Caution |
| `coop_progress` (default `0`) | Shared progress (experimental): quests, shrines, Koroks, abilities and map marks done by one player count for all, with their rewards. It changes your save for good, so back it up first. Everyone must enable it. | Online co-op only. | Caution |
| `coop_rescue` (default `0`) | Allow teammates to revive you in a player-hosted room when everyone opts in. | Online co-op only. | Caution |
| `coop_trading` (default `0`) | Stackable material trading (experimental): reviewed offers with both players confirming. Everyone must enable it. | Online co-op only. | Caution |
| `coop_duel` (default `0`) | Player duels (experimental): other players' melee strikes and arrows hurt this Link, with shield blocks and no deaths. Only this game's setting counts: a player without it cannot be hit. Both players must enable it to hit each other. | Online co-op only. | Caution |
| `coop_team` (default `none`) | Team: players of the same one cannot hurt each other in duels, wear its color on their names and map markers, and have a chat of their own. none, red, blue, green or yellow. | Online co-op only. | Caution |
| `coop_bump` (default `0`) | Player bumping (experimental): other players' copies block this Link, so you can bump into each other. Both players must enable it for mutual bumping. | Online co-op only. | Caution |
| `coop_mic` | Voice device names. Empty uses the system default. Game sound has its own output. | Online co-op only. | Caution |
| `coop_output` | Goes with `coop_mic`. | Online co-op only. | Caution |
| `coop_character` (default `link`) | Character other players see you as (and you play as when character models are installed): link, zelda, zelda_dress, riju, tulin, purah, teba, yona or mineru. | Online co-op only. | Caution |
| `coop_password` | Optional room password checked on join (hashed before sending, never logged). Leave empty for no password. | Online co-op only. | Caution |
| `coop_local_only` (default `0`) | When hosting, bind only to 127.0.0.1 so only local games on this PC can connect (1 = loopback only, 0 = all interfaces). | Online co-op only. | Caution |

## Input

| Setting | What it does | Effect of changing it | Safety |
| --- | --- | --- | --- |
| `bind_<button>` | Remaps one Switch button or stick direction to `pad:<name>` or `key:<name>` entries; covers `bind_a`, `bind_b`, `bind_x`, `bind_y`, `bind_l`, `bind_r`, `bind_zl`, `bind_zr`, `bind_plus`, `bind_minus`, `bind_left`, `bind_up`, `bind_right`, `bind_down`, `bind_lclick`, `bind_rclick`, `bind_lstick_left`, `bind_lstick_up`, `bind_lstick_right`, `bind_lstick_down`, `bind_rstick_left`, `bind_rstick_up`, `bind_rstick_right`, `bind_rstick_down` and `bind_shake`. [More](#bind_button) | A line replaces every default of that button; button prompts in the game still show the default layout. | Safe |
| `gamepad_only` (default `0`) | With a controller connected, ignore keyboard and mouse gameplay input and leave the pointer free. | Quick save, quick load, walk and free camera keys are inactive. F1 and F10 still work. Disconnecting the controller restores keyboard and mouse input. | Safe |
| `cam_speed_x`, `cam_speed_y` (default `1`) | How fast the camera turns left and right, and up and down, for the stick and the mouse alike, on top of `stick_sens` and `mouse_sens` (`runtime/mouse_direct.c` `camera_input`). Live. | `0.1`-`3`; the two axes do not affect each other. | Safe |
| `map_cursor_speed` (default `1`) | Patch set `map_cursor_speed`, 1.2.1 main+0xEC3DA0 (1.4.3 main+0x21556B0): the step of the cursor over the Purah Pad's map times the float at +0x104 of the patch page (`runtime/world_tune.c`). Live. | `0.25`-`4`; at `1` the patch is off. | Safe |
| `quicksave` (default `0`) | `1`: `quicksave_key` makes one of the game's autosaves at once and keeps a copy as the quick save (`<profile>/quicksave`), `quickload_key` loads that copy (`runtime/quicksave.c`, game 1.4.3, keyboard and mouse keys only; `docs/controls.md`, "Quick save"). [More](#quicksave) | No menu shows; a line at the top of the picture says *Game saved* or why nothing was saved. | Save risk |
| `quicksave_key` (default `f6`) | The key of quick save with `quicksave = 1`: a key name of the remapping list (`docs/controls.md`, "Remapping") or `none`; an unknown name is logged and `f6` is used. | While `quicksave = 1` the key reaches no binding. | Safe |
| `quickload_key` (default `f7`) | The key of quick load with `quicksave = 1`, as `quicksave_key`; an unknown name is logged and `f7` is used, the same key as `quicksave_key` leaves loading without a key. | While `quicksave = 1` the key reaches no binding; it reloads the quick save, losing the progress since. | Safe |
| `exit_buttons` (default `0`) | Patch set `exitbtn` on game 1.4.3 (`runtime/exit_buttons.c`), the *Exit to Desktop in the game's menus* row on *Game › Quality of life*. Read at start. | `1`: the System tab of the pause menu shows *Exit to Desktop* above *To Title Screen*, and the title menu shows it at its bottom, in the place of the *Nintendo Switch 2 Edition* button the game shows only on a Switch 2 without the upgrade pack. It opens the game's own yes/no window with the port's question (the game's language) and *yes* closes the game as *Quit game* in the F1 menu does: no game save is made, progress since the last save is lost. While on, every lookup of the game's messages passes through a host function that compares two names. `0` runs the game's code as shipped. | Safe |

<a id="bind_button"></a>

#### `bind_<button>`

Remaps one Switch button or stick direction to `pad:<name>` or `key:<name>` entries; covers `bind_a`, `bind_b`, `bind_x`, `bind_y`, `bind_l`, `bind_r`, `bind_zl`, `bind_zr`, `bind_plus`, `bind_minus`, `bind_left`, `bind_up`, `bind_right`, `bind_down`, `bind_lclick`, `bind_rclick`, `bind_lstick_left`, `bind_lstick_up`, `bind_lstick_right`, `bind_lstick_down`, `bind_rstick_left`, `bind_rstick_up`, `bind_rstick_right`, `bind_rstick_down` and `bind_shake`.

**Effect of changing it.** A line replaces every default of that button; button prompts in the game still show the default layout. *Controls › Keybinds* in the menu writes these lines; `docs/controls.md` lists the entry names.

#### `quicksave`

`1`: `quicksave_key` makes one of the game's autosaves at once and keeps a copy as the quick save (`<profile>/quicksave`), `quickload_key` loads that copy (`runtime/quicksave.c`, game 1.4.3, keyboard and mouse keys only; `docs/controls.md`, "Quick save").

**Effect of changing it.** No menu shows; a line at the top of the picture says *Game saved* or why nothing was saved. Quick save takes one of the game's autosave slots and so replaces the oldest autosave, as the game's own autosaves do (the manual save stays); quick load (about 5 s, the picture held while it runs the game's load list underneath) reloads the quick save, losing the progress since.

## Paths and files

| Setting | What it does | Effect of changing it | Safety |
| --- | --- | --- | --- |
| `amiibo_dir` | Folder the Amiibo tab starts in; the tab saves the folder you last browsed here. | Only changes which folder the tab lists first. | Safe |
| `autobuild_any_parts` (default `0`) | `1` lets the Autobuild tab import a blueprint that holds a character (an actor whose name starts with `Enemy_`, `Npc_`, `Animal_`, `Player`, `Horse_` or `GameRomHorse`). Parts missing from the game's files are refused either way. | Such blueprints only come from edited files, and building one has crashed the game (upstream #571). | Risky |
| `autobuild_dir` | Folder the Autobuild tab lists blueprint files from (`.cai`, `.txt`, or a text file holding a share code) and saves exported `.cai` files to; empty means `autobuild` beside `totk.exe`. | Only changes which folder the tab uses. | Safe |
| `exefs` | Folder of the game's ExeFS (with `main.npdm`); a relative path is relative to `totk.exe`'s folder. | Without it, an `exefs` folder next to `totk.exe` is used, else the path set at build time. The game code is compiled into `totk.exe`, and the loader checks the code modules here (`main`, `rtld`, `sdk`, `subsdk*`) by SHA-256, so files from another build or game version stop the start with a message. `main.npdm` may differ (dumpers and converters re-sign it): only its main-thread values are read, and those must match. | Caution |
| `menu_font` | Font file that draws the settings menu: a `.ttf` or `.otf` from the `fonts` folder beside `totk.exe`, by file name; *System › Menu look* lists the folder. | A file the menu cannot read falls back to the built-in Roboto; empty keeps Roboto. Applies at once. | Safe |
| `menu_font_fontconfig` (default `1`) | On Linux, `1` asks fontconfig which font file draws each menu language's name, and `0` keeps the fixed distribution paths (`/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc` and four more). [More](#menu_font_fontconfig) | `0` is for a system whose fontconfig resolves to a font the menu's parser cannot read; the log then says `menu: system font ... left out`. | Safe |
| `mods_dir` (default `mods`) | Folder that holds one subfolder per player mod, beside `totk.exe`. | Mods found there replace game files; see `docs/mods.md`. | Caution |
| `mods_disabled` | Names of mods that are switched off, separated by `\|`. | Listed mods are not applied; the Mods tab writes this line. | Safe |
| `mods_merge` (default `auto`) | `off` stops the setup from merging enabled `.tkcl` mod archives and stops the game from using `build-cache/mods-merged`. | The Mods tab shows each `.tkcl` as not merged and its files do not load; set it back to `auto` and restart through the setup to merge again. | Safe |
| `mod_patches_off` | Names of mod patches (folders in `mod-patches`) that are switched off, separated by `\|`; the Mods tab writes it. | A listed patch is not used and its mod runs with its own files. | Safe |
| `mod_patches_on` | Names of mod patches that are off by default and switched on, separated by `\|`; the Mods tab writes it. | A listed patch replaces some of its mod's files. | Safe |
| `mods_no_code` | Names of mods used without their code part, separated by `\|`; the Mods tab's switch "Use ... without its code" writes it. | A listed mod's code modules and the ExeFS patch files the port cannot apply are left out and the rest of the mod loads, where otherwise the whole mod stays off. Its files may expect the missing code. | Caution |
| `mods_order` | Mod names, top first, separated by `\|`; the top mod wins a file, a byte of game data or an instruction of game code that two mods change. | Changes which mod's file, data or code the game gets, at the next start; unlisted mods go below the listed ones, by name. | Safe |
| `mods_without_code` (default `0`) | `1` uses every mod without its code part, as if `mods_no_code` named them all. | See `mods_no_code`. | Caution |
| `ai_turn_fix` (default `1`) | Corrects Colgera's turn-rate input on game 1.2.1 to match 1.4.3. Above 30 FPS the boss otherwise turns too slowly and can keep circling before its tornado attack. `0` serves the original actor packs. Player mods retain precedence. | Read at start. Requires overlays generated by the current installer or `tools/make_romfs_patches.py`. Older overlay folders remain loadable and need regeneration to gain the fix. Game 1.4.3 already has the corrected input. | Caution |
| `mod_layout` (default `1`) | When a player mod replaces the UI layout archive (`UI/LayoutArchive/Common.Product.<n>.Nin_NX_NVN.blarc.zs`, which button prompt, logo and overhaul mods ship), the port's edits of that archive are made on the mod's copy: the 60 fps quick-menu background fix and, at a game resolution of another shape than 16:9, the UI layout for that shape. [More](#mod_layout) | The first start with a new or changed mod file makes the edited copy in the background with the setup's tools and keeps the mod's own layout; the next start loads `<profile>/layout/<shape>/<mod file hash>/`. | Safe |
| `pipeline_cache` | Path of the Vulkan pipeline cache file (default `pipeline-cache.bin` beside `totk.exe`). | Moves the cache; a new path starts empty and pipelines are built again. | Caution |
| `profile_dir` | Folder of the game profile, which holds the user account id that save data is named after; the default is a `profile` folder beside `totk.exe`, else the build-time path. The game refuses a second startup on a locked profile. If the filesystem cannot provide a lock, the game logs a warning and continues. Use one process per profile. `.totk.lock` stays in the folder after exit, but its OS lock is released automatically. | Another folder means a different set of saves. | Save risk |
| `restbl_byml_items` (default `1`) | `1`: a mod's BYML file that holds more items than the game's copy gets a resource heap grown by the item count as well as by its bytes (BYML stores repeated strings once, so a list of new entries adds few bytes but many objects). `0` sizes it by bytes alone, as before; a test switch to reproduce a heap that runs out. | None at play time: the count runs once while the size table is merged. | Safe |
| `restbl_cache` (default `1`) | `1`: with player mods, the resource size table merged at the last start is served again when nothing it was built from changed: every mod file and shipped table (path, size, write time, file id), the mod list and its order, the RomFS image and `totk.exe` itself. [More](#restbl_cache) | Saves the merge at start: the pass over every mod file and the mods' packs (about 3 s with ZGW, 0.9 s with The Second Quest). `0` builds it at every start. | Caution |
| `romfs` | Folder of the game's RomFS (with `romfs.bin`); a relative path is relative to `totk.exe`'s folder. | Without it, a `romfs` folder next to `totk.exe` is used, else the build-time path; a missing image stops the start with a message. | Save risk |
| `romfs_index` | Path of `romfs-index.bin`, which `tools/romfs_index.py` wrote; the default is beside `totk.exe`. | The index is checked against the image by SHA-256 and size; a mismatch stops the start. | Caution |
| `romfs_mmap` | `1` maps the RomFS image into memory instead of reading it with positional reads. | Changes how the image is read; the log reports when the mapped path is on. | Caution |
| `romfs_mods` | Folder of an overlay with a `manifest.tsv` of sizes and SHA-256 hashes; its files are served in place of the originals. | A missing file, size or hash mismatch, or a changed original stops the start; player mods win over this overlay. | Save risk |
| `romfs_patches` | Folder of an overlay with a `manifest.tsv`, served in place of the original files; the default is `romfs-patches` beside the index. | Same checks as `romfs_mods`; while it is set the Xbox and PC button prompts are off, and the menu says so. | Save risk |
| `romfs_proof_dir` | Folder for the `.romfs-verified-v1` proof file of a full verification; the default is beside the index. | Only moves one small file. | Safe |
| `romfs_verify` | `full` hashes the whole RomFS image at start; `force` hashes it again even when a proof file exists. | Start takes many minutes for a 17 GB image; a proof file is written so later starts skip the hash. | Caution |
| `shader_cache` | Folder of the translated shader cache (default `shader-cache` beside `totk.exe`). | A new folder starts empty, so shaders are translated again during play. | Caution |
| `shared_fonts` | Folder of the extracted system fonts; the default is `shared-fonts` beside `totk.exe`, else beside the RomFS. | Simplified Chinese, Traditional Chinese and Korean need these fonts: without them the game exits before its first frame in those languages. Other languages do not use them. | Caution |

#### `menu_font_fontconfig`

On Linux, `1` asks fontconfig which font file draws each menu language's name, and `0` keeps the fixed distribution paths (`/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc` and four more). The menu merges that file into its font atlas.

**Effect of changing it.** `0` is for a system whose fontconfig resolves to a font the menu's parser cannot read; the log then says `menu: system font ... left out`. Has no effect on Windows, where the file names are fixed, and none on a language the ASCII font already draws. The atlas is rebuilt when the window size or the menu language changes. `TOTK_MENU_FONT` names a file directly and wins over both.

#### `mod_layout`

When a player mod replaces the UI layout archive (`UI/LayoutArchive/Common.Product.<n>.Nin_NX_NVN.blarc.zs`, which button prompt, logo and overhaul mods ship), the port's edits of that archive are made on the mod's copy: the 60 fps quick-menu background fix and, at a game resolution of another shape than 16:9, the UI layout for that shape. `tools/make_romfs_patches.py --archive` edits each part the mod left as the game ships it and keeps the parts it changed. `0` serves the mod's file as it ships.

**Effect of changing it.** The first start with a new or changed mod file makes the edited copy in the background with the setup's tools and keeps the mod's own layout; the next start loads `<profile>/layout/<shape>/<mod file hash>/`. A source build without `build-cache/rebuild.txt` keeps the mod's layout and logs the command to make it.

#### `restbl_cache`

`1`: with player mods, the resource size table merged at the last start is served again when nothing it was built from changed: every mod file and shipped table (path, size, write time, file id), the mod list and its order, the RomFS image and `totk.exe` itself. `<profile>/mods/` keeps the table and its `.key`. `0` builds it at every start. The default is `1`: with ZGW the game code starts about 3 s sooner (4.8 s instead of 7.9 s from launch). A new merge of `.tkcl` archives into `build-cache/mods-merged` writes new files, so the table is built again after one.

**Effect of changing it.** `0` makes every start with player mods slower by the merge: the pass over every mod file and the mods' packs (about 3 s with ZGW, 0.9 s with The Second Quest, more with a texture pack). With `1` a changed, added or removed mod file, another order, a new build or game version builds the table again, and so does a damaged kept table or key; the first start after such a change takes as long as with `0`. A tool that rewrites a mod file in place with the same size and puts back its write and creation times is not seen: set `0` while editing mod files that way.

## Shader translation

| Setting | What it does | Effect of changing it | Safety |
| --- | --- | --- | --- |
| `xlate` | Path of the shader translator program; the default is `totk_xlate` beside `totk.exe`, else under `build/xlate`. | Shaders are translated by that program; if it is missing the log says so and graphics shaders cannot be translated. | Risky |
| `xlate_id` | Text or 64 hex digits that identify the translator build in shader cache keys; the default comes from an `.id` file beside the translator, else a hash of the program. | A value that two different builds share lets the cache serve shaders translated by the other build. | Caution |
| `xlate_keep` (default `0`) | `1` keeps the translation job of a last-frame variant as `<key>.job` with its code. | Writes extra files to the shader cache folder; meant for running the translator by hand. | Caution |
| `xlate_procs` (default `2`) | Number of translator processes allowed during play. | More processes translate new shaders sooner and use more CPU and memory; values below 1 count as 1. | Caution |

## Graphics experiments

| Setting | What it does | Effect of changing it | Safety |
| --- | --- | --- | --- |
| `anv_vs_barrier` | A by-region barrier before each draw in a pass whose vertex shader reads a storage buffer. [More](#anv_vs_barrier) | `1` costs about 5% of the frame rate on an Iris Xe and does nothing useful on other GPUs or on Windows; `0` leaves the one-frame glitches on ANV. | Safe |
| `astc_band` (default `1`) | ASTC textures decoded on the GPU: each step of the decode keeps its scratch buffer (blocks, RGBA8 texels and, with `astc_bc`, BC3 blocks) within 20 MiB, and a texture level larger than that is decoded in bands of whole block rows, one after the other, with the same texels. [More](#astc_band) | A 3000x3000 ASTC 8x8 texture needed 43.9 MiB of scratch in one piece; its allocation took 18-27 ms of the render thread on an integrated GPU. On, a large texture records a few more barriers and copies. | Caution |
| `bind_inc` (default `1`) | `1` (or `on`) prepares a draw from what changed since the draw before (the bind ops mark the slots whose bytes they changed) instead of from the whole bound state; `check` prepares every draw as before, takes every decision of `on` beside it, logs each kind of difference once and counts them in a `bind_inc:` line every 300 frames; `ab` (for measurements) is on in the `ab` blocks, switched per submission; `0` or `off` turns it off: every draw is prepared from the whole bound state. [More](#bind_inc) | Less work per draw on the render thread; a change the marks missed would leave a stale descriptor, a wrong picture or a lost device, which `check` would show first. | Caution |
| `block_views_2d` (default `0` on AMD’s proprietary shader compiler driver for RDNA 1/2, `1` elsewhere) | `1` gives 2D block-compressed images block views too, instead of rendering through an uncompressed stand-in copied back at pass end. | On AMD RDNA 1/2 cards (RX 6600, RX 6700 XT, Ryzen 7000 iGPU) direct block-view draws into 2D BC1 targets corrupt the blocks into horizontal stripes during Lightroot map reveals. | Caution |
| `block_views_3d` (default `0`) | `1` gives 3D block-compressed images block views too. | On some AMD cards a GPU write past the end of the image's memory loses the Vulkan device, and the game stops. | Risky |
| `deswizzle` (default `auto`) | Where block-linear textures are deswizzled: `auto` or `gpu` uses a compute pass where the texture's storage is an imported pool and the CPU elsewhere, `cpu` always uses the CPU, `check` uses the GPU and also deswizzles every upload on the CPU and compares the two. [More](#deswizzle) | `cpu` brings back the long frames on entering new areas (the replay thread deswizzles every texture); `check` waits for the GPU at every upload and is for testing only. | Caution |
| `drawcut` (default `1`) | Cuts per-draw work on the render thread: the traffic table of the memory census (the `mem: traffic` lines) is not counted; the shader table for replay threads is not filled while `replay_workers` is `0`; the shader stages of a program come from its bind instead of the program object, as on the console, where the bind records the shader addresses; the vertex attribute and render target type answers of shader lookups are kept until the game changes those formats. [More](#drawcut) | A cheaper render thread per draw. | Caution |
| `draw_distance` (default `off`) | `subtle`, `balanced` and `extended` scale display radii for scenery by 1.20×, 1.35× and 1.50× and extend the middle LOD band. Restart to apply. | Actor heap headroom and the default application pool grow by 32 MiB for `subtle`/`balanced` or 64 MiB for `extended`. An explicit `app_pool` still takes precedence. If the actor heaps cannot be grown, the preset can still adjust the LOD band. | Caution |
| `dyn_delta` (default `1`) | Records only the pipeline dynamic states (cull mode, depth and stencil tests, vertex input, blend enables, equations and write masks, ...) whose values changed since the last draw in the command buffer, also across pipeline changes; `0` records the full set at every change of pipeline state, as before; `ab` alternates with the `ab` blocks. [More](#dyn_delta) | Fewer commands per pipeline change on the render and recorder threads; a driver that loses dynamic state across pipeline binds would draw with stale state. | Caution |
| `feedback` | `0` samples a target that an earlier draw of the same pass wrote with no barrier; `restart` ends and restarts the pass behind a full barrier; otherwise the feedback-loop layout is used when the GPU supports it. | `0` brings back the old behaviour that the barrier fixed, so the picture can break in passes that read a target they draw into; `restart` costs extra passes. | Risky |
| `feedback_r32_copy` (default `1`) | `1` copies an eligible linearly written R32F attachment before a material samples it, reusing a snapshot while the frame and attachments match; `2` copies before every eligible draw; `0` disables the snapshots. | The default fixes the tested shrine-floor artifact. `0` can bring the artifact back; `2` costs a render-pass restart and copy for each eligible draw. See `docs/shrine-feedback.md`. | Caution |
| `feedback_snap_writes` (default `1`) | `1` drops the reused depth snapshot of `feedback_r32_copy = 1` when a draw that does not read it, or a clear, writes its source, so the next eligible draw copies the current depth; `0` keeps it for the rest of the frame. | `0` brings back geoglyphs that vanish for single frames or seconds while the camera moves. `1` adds a copy each time an eligible material follows other draws into the same depth target, a handful per frame in Hyrule Field. | Caution |
| `feedback_split` (default `auto`) | Hyrule Castle's floor decals and other G-buffer decals whose pieces overlap in one draw are drawn as runs with a barrier inside the pass between them. `auto` does that for every such draw, except on AMD, where it stops at 256 barriers a frame and draws the frame's later decals whole; `1` splits every one on any GPU; `0` none. | On AMD each barrier waits for the GPU to drain: thousands a frame by mossy Zonai walls (Great Sky Island, the Lightning Temple) cost an RX 6600 up to 30 ms a frame at 2496x1404. `0` or the AMD limit can bring back floor tiles and dirt swapping in 16x16 squares where more decals overlap. | Caution |
| `feedback_debug` (default `0`) | `1` logs the shader and attachment masks of distinct feedback draws whose snapshots were considered, plus periodic copy counters. | Adds log output and counter work; it does not change rendering. | Caution |
| `flush_span` (default `0`) | `1` copies one span from the lowest to the highest flushed address of a pool, as an older version did. | Copies far more data to the GPU in crowded towns: an estimated 30-50 ms of GPU time per large copy over PCIe 3.0 x8. | Caution |
| `fragskip` (default `1`) | A graphics draw whose fragment stage reads the same inputs as the draw before in the command buffer (the same fragment bindings and set layout, slots, generations, support and c0 inputs, uniform overlays) keeps the fragment descriptor set of that draw instead of building it again; the vertex set is still built. [More](#fragskip) | Less render-thread work per draw. | Caution |
| `frame_gen` (default `off`) | The frame generator: `off`, or `fsr3`, which brings up AMD FSR 3 frame interpolation and optical flow (FidelityFX SDK 1.1.4) at start; the replay follows the scene and records the motion vectors (the camera's and the moving objects', `fg_objects`), the picture before the HUD and the interpolation of a frame between each two the game draws (`runtime/vk_fg.cpp`). [More](#frame_gen) | The controls answer at the drawn rate, about half a frame later. | Caution |
| `fg_test` | Frame generation checks: `1` presents the generated frame in place of the game's, `2` the picture before the HUD. Read at start. | Shows the frames out of their order: for checks only. | Caution |
| `fg_debug` | `1`: the generated frames hold the SDK's debug view (motion fields, optical flow, disocclusion). Read at start. | For checks only. | Caution |
| `fg_objects` (default `1`) | Frame generation's motion vectors get the per-object pass DLSS uses over the camera's: the moving scene draws (characters, enemies, objects) are drawn again with last frame's blocks (`runtime/vk_exec_draw.c` `vk_mvobj_execute`, `runtime/vk_mvprev.c`). [More](#fg_objects) | About 0.04 ms of GPU and 0.8 ms of the replay thread per drawn frame (RX 9070, 7900X on 4 cores, field, 1080p: 85.6 drawn with `0`, 80.0 with `1`), half of it the host copy of the uniform snapshot the object pass reads. | Safe |
| `fg_shot` | Frame generation shots: a present number, or `w<seconds>` of world time; the window texture, the generated frame and the picture before the HUD of three frames from there go to `fg_shot_dir` as `fg_<present>_<real\|gen\|hudless>.png`. [More](#fg_shot) | Writes PNGs. | Safe |
| `fg_shot_dir` | Folder for the `fg_shot` PNGs (default the working folder). | Only moves the output. | Safe |
| `fg_times` (default `1`) | `0` turns off the GPU timestamps of frame generation's steps; every 600 generated frames a log line gives their GPU times (with a scene upscaler the motion pass is the upscaler's own) and the recording time on the replay thread or, with `replay_workers`, on the worker that recorded each step (median, p99). | Timestamps cost next to nothing. | Safe |
| `shadow_snap` (default `1`) | Shadow storage (Linux, Wine): `1` syncs the pools from per-submission write-watch snapshots, each 2 MiB region queried at most once per submission and shared with the texture checks; `0` queries each pool at every part of a submission, as before. [More](#shadow_snap) | `1` cut the replay thread's write tracking from about 4.4 to 1.3 ms a frame on a Steam Deck; `0` is for comparison runs. | Caution |
| `freeze_idle` (default `60`) | Number of submissions a 2 MiB region stays unwritten before it is made read-only. When unset, the runtime defers remaining candidates after 1 ms and stops freezing new regions for the session if a pass takes 4 ms or longer. An explicit positive value keeps the fixed batch policy. `0` turns freezing off. | A larger value keeps more regions writable and costs more write tracking; a write to a frozen region costs about 60 microseconds. | Caution |
| `gpl_draw_build` (default `1`) | `0` leaves the missing shader libraries of a waiting draw to its background job instead of building them in parallel at once. | Draws whose pipeline is not ready are skipped meanwhile, until the job finishes. | Caution |
| `pipe_icon_wait` (default `1`) | With `pipe_skip = any` or `fullscreen`, wait for pending shaders and pipelines in square D32 passes with at least two colour targets when only the depth buffer was rendered last frame. | Prevents missing parts in cached inventory icons. The first capture of an item can wait for compilation. Existing PNGs stay unchanged. | Caution |
| `lib_prebuild_keep` (default `0`) | Number of recorded graphics shader library variants that stay in memory after the boot prebuild. | Each kept library costs 140-460 KB of memory; the driver cache already makes a rebuild cheap. | Caution |
| `mem_reserve_mib` (default `1536`) | Where device memory takes system memory (a UMA GPU, or a discrete GPU whose driver charges device-local memory to the process commit, measured at start), the system commit or memory kept free for Windows and other programs: below it the headroom block is not kept and released textures are dropped as under VRAM pressure. [More](#mem_reserve_mib) | A larger value gives memory back sooner; a smaller one leaves less for the rest of the system. | Caution |
| `mem_mirror_floor_mib` (default `512`, at most `mem_reserve_mib`) | The same, for the pools' device-local mirrors of a discrete GPU: a mirror is still made while the system can give this much more than its size and the mirrors made since the last query. [More](#mem_mirror_floor_mib) | A larger value refuses mirrors sooner: with 391 MiB of pools refused, an RTX 4060 Laptop on a 16 GB machine drew a frame in 126 ms of GPU time (#1525); a smaller one brings the system nearer its commit limit. | Caution |
| `mem_mirror_retry` (default `1`) | A pool refused its mirror for room (the VRAM budget, `mem_mirror_floor_mib`, a failed allocation) gets another try once its mirror fits again: every 30 frames up to 32 pools or 64 MiB, a pool refused again waiting longer each time (up to 32 s at 60 fps). [More](#mem_mirror_retry) | Off, the GPU keeps reading those pools over PCIe after the memory came back. | Safe |
| `minimal_layout` (default `1`) | `0` skips the compare against one-block tiles when a texture's memory layout is chosen. | The code calls it a negative control for fresh sessions; the comment does not say what the picture does. | Unknown |
| `mirror_gap` (default `2`) | Hot pools at most this many 2 MiB regions apart share one write-watch query. | Changes the number of queries per submission; negative values count as 0. | Caution |
| `mirror_lazy` (default `0`) | Discrete GPU, mirror memory mode: `1` makes a pool's VRAM mirror copy only the 64 KiB granules a binding, copy or fill of the replay touches, each on its first use, and later uploads skip the rest; `0` copies the whole pool on its first use and every page the CPU writes in it. Test values: `count` copies as `0` and logs the granules `1` would keep; `poison` is `1` with every new mirror filled with `0x7f7f7f7f` before its first granule copy, so a read of a granule never copied shows as exploded geometry or wrong colours. Read at start. | `1` cut the bytes copied into mirrors to about a third on the fort route. A reader that declares fewer bytes than the GPU reads gets stale VRAM (broken or flickering objects) that `memory = verify` cannot see. `poison` breaks pictures on purpose. | Caution |
| `movie_host` (default `1`) | `0` leaves every movie decoder to the game's own library. | The code comment says that library aborts at the first movie, so the game stops at the first cutscene. | Risky |
| `movie_pace` (default `1`) | `0` hands every decoded movie frame over at the next present instead of when it is due. | Movies play at the game's frame rate rather than their own, so their speed no longer matches the sound. | Caution |
| `pad_photo_filter` (default `1`) | `0` leaves the shrinking of a Purah Pad photo to the game, which reads one sample per photo pixel; `1` weighs every pixel under it (`runtime/vk_pad_photo.c`). | With `0`, photos have rougher edges, most at a high game resolution. | Safe |
| `pcss_k` (default `0.025`) | Depth-to-penumbra factor of soft shadows at 100 percent, for tuning. | Changes how wide soft shadows blur; has no effect while `pcss` is `0`. | Caution |
| `pipe_cache_lock` (default `auto`) | Whether the pipeline cache autosave holds back pipeline builds while it copies the cache out: `auto` on Intel's drivers only (they faulted when the copy met builds, #681), `1` on every GPU, `0` on none. [More](#pipe_cache_lock) | With the lock a build that meets the copy waits for it, up to about 55 ms for a 120 MB cache; without it on a driver that cannot take the copy beside builds the game can crash during an autosave. | Risky |
| `pipe_save_quiet` (default `1`) | `1` saves the pipeline cache at exit and, as a safety copy, after 3 s without a new pipeline and 30 min since the last save, or after 32 min; `0` saves every 20 s after new pipelines, as before. Either way a save is skipped when the cache has not grown since the last write or the load. Read at start. | Each save writes the whole cache (about 60 MB on 1.4.3), so `1` keeps the writes to a few a session, away from bursts of builds; a crash loses up to 32 min of new pipelines from the cache file (their keys are still written every 2 s and rebuilt at the next start, before play). | Caution |
| `pipe_sync` | Any value other than `0` or empty stops graphics pipelines from being built in the background. | Pipelines are built on the render path, which causes stutter when new effects appear. | Caution |
| `pool_fini_marker` (default `1`) | `1` makes the teardown of a used memory pool (`nvnMemoryPoolFinalize`, synchronous replay) wait for an empty submission that signals a semaphore, with the queue lock released; `0` waits with `vkQueueWaitIdle` while holding the queue lock, as before. [More](#pool_fini_marker) | Both wait for the same GPU work; with `0` the recorder, the present thread and uploads cannot queue work during the wait. | Caution |
| `present_ready` (default `0`) | `1` makes the present thread wait for the GPU blit before handing off an Immediate present. The original slot remains the deadline, so a late frame leaves the next frame's slot in place (vk_backend.c present_main). | The CPU wait is experimental. FIFO and Mailbox use the blit semaphore. `trace = present` reports the CPU wait as `ready wait`. | Safe. |
| `push_stage` (default `vs`, `none` on a discrete Arc under Mesa's Intel driver) | `fs` pushes the descriptor set from the fragment stage instead of the vertex stage; `none` pushes no set and takes every set from the descriptor pools. [More](#push_stage) | `vs` on a discrete Arc under Mesa brings that copy back; `none` elsewhere (integrated Intel graphics on Linux included) writes a pool set per changed draw instead of a push, untimed there. | Caution |
| `rec_async` (default `1`) | `0` makes the submitting thread wait until the recorder thread has recorded and submitted each part; `ab` alternates with the `ab` blocks. | With `0` the submitting thread waits for every part (about 0.3 ms a frame in a town on a Ryzen 7900X). | Caution |
| `rec_end` (default `1`) | `0` lets the submitting thread begin, end and submit a recorded part again, as older versions did. | On some AMD cards the GPU hangs or the scene turns green and then white when a submission is split. | Risky |
| `rec_spin_us` (default `60`) | Microseconds the recorder thread polls for the next packets before it sleeps; `0` polls 4096 pauses instead; `ab` polls only in the B blocks of `ab`. With fewer than 6 logical processors it always polls 4096 pauses. | A longer poll saves an OS wake-up per packet and takes more CPU time; a shorter one sleeps sooner. | Caution |
| `texchk_push` (default `1`) | A texture the replay already resolved in an earlier submission skips its per-submission storage check when none of its memory changed since its last full check: the write watch stamps every page the CPU writes, and the check runs only where a stamp moved, the entry was never uploaded, or 64 submissions passed. `check` runs both and logs a skip the full check would have caught; `ab` switches it with the A/B blocks. | `0` checks every texture in every submission, as before: about 0.7 ms more render-thread time a frame in towns on a Ryzen 9 7900X. | Safe. |
| `tex_vram_pressure` (default `90`) | Percent of the device-local memory budget above which released textures are dropped, 0 to 100; `0` is off. [More](#tex_vram_pressure) | A low value drops textures sooner and re-uploads them; `0` keeps them and lets the card spill into system memory. | Caution |
| `txd_transpose` (default `1`) | `0` turns off the swap of gradient components for gradient texture samples. | Terrain textures turned across the screen show crawling patches again. | Caution |
| `ub_overlay` (default `1`) | `0` copies each uniform update inside a pass into its buffer at once, ending the pass with a full barrier; `ab` alternates with the `ab` blocks. | With `0` scenes with many updated blocks (the terrain, the sky islands) take longer on the GPU; `TOTK_TRACE=perf` prints how many updates stayed in their pass. | Caution |
| `ub_overlay_out` (default `1`) | `0` copies each uniform update between passes into its buffer at once, behind a full barrier of its own; `ab` alternates with the `ab` blocks. Needs `ub_overlay`. | With `0` a run of updates before a pass costs a full GPU barrier each; `TOTK_TRACE=perf` prints how many updates between passes were overlaid. | Caution |
| `ub_reuse` (default `1`) | A uniform block that an update of this submission covers only in part is bound from a merged copy (its bytes, then the updates on top); `1` binds the last copy of the same range again while the newest update over it, the snapshot state and the command buffer are unchanged, and lets the next draw with equal inputs skip its descriptor build; `0` makes a new 64 KiB copy for every binding; `check` makes the new copy beside every reuse and logs the reuses whose bytes differ (on the perf line with `trace = perf`). [More](#ub_reuse) | `0` costs about a millisecond of replay a frame on the sky islands; `check` costs more than `0`. | Safe |
| `ubo_snapshot` (default `1`) | `0` binds live memory for uniform blocks; `ab` alternates with the `ab` blocks. | Without snapshots late draws read another object's matrix, so objects can be drawn in the wrong place. | Risky |
| `null_attach` (default `auto`) | `auto` turns it on for AMD's LLPC drivers with dynamic colour blend, where the Ultrahand, Fuse and Ascend target pick breaks without it (#1971); `1` gives the colour slots of a render pass that hold no target, below its last target, a dummy attachment (an `R8_UNORM` image covering the pass, writes masked off, loads and stores `DONT_CARE`) instead of a null image view; the pipelines name that format for those slots. [More](#null_attach) | One or two dummy images per scene resolution (1.4 MiB at 1600x896, at most 24, freed when the device goes); pipelines with empty slots are built again once. | Caution |
| `vk_no_float64` (default `0`) | `1` clears the 64-bit float feature, so the translator lowers FP64 to FP32. | Shaders change, so the shader cache entries for it are made again; precision of FP64 shaders drops. | Caution |
| `vk_no_host_import` (default `0`) | `1` leaves `VK_EXT_external_memory_host` off even when the GPU has it, so the game takes the path of a GPU without it: every CPU-visible pool gets shadow storage, as under Wine. For testing that path. | Shadow storage costs CPU copies before each submission and more memory than imports. | Caution |
| `vk_ssbo_align` (default unset) | Power of two that storage buffer offsets are treated as needing, to test the unaligned path. | The translator and the draw code round storage offsets down to it; shaders are translated again. | Caution |
| `vk_subgroup` (default `32`) | Subgroup size to pin where the driver allows it. | A value other than 32 changes what the translator is told about the GPU, and shaders are translated again. | Caution |
| `volume_mask_bias` (default `1`) | `0` leaves the game's water volume mask draws (a volume's front faces tested LEQUAL without depth writes, blended ONE/ONE with reverse subtract) without the depth bias toward the viewer that `vk_pipeline.c` gives them; `ab` alternates with `TOTK_AB`. [More](#volume_mask_bias) | Puddles and still water then flicker again where the volume's top face lies on the water surface; a test setting. | Caution |
| `vram_headroom` (default `1`) | `0` turns off the spare half-block of video memory that a background thread keeps per memory type. | Texture allocations on the render thread can wait for a new block again. | Caution |
| `vs_outs` | `all` declares all 32 vertex shader output locations; otherwise only the union of the paired fragment inputs. | Larger vertex shaders and new pipelines; unwritten outputs read the same as before. | Caution |
| `wb_eager` (default `1`) | With `sync_ahead` on, `1` copies small GPU-drawn targets that the game reads back to CPU-readable memory at the end of the frame that drew them, so the write-back at a fence wait does not wait for the GPU; `0` waits as before; `check` reads both ways and compares. [More](#wb_eager) | With `0` the game thread stalls about every ninth frame while the copy queues behind the frame on the GPU, which takes back part of the frame-ahead gain. | Caution |
| `wb_exact` (default `1`) | `0` decides write-back of GPU-written textures by page only. | A target that shares a page with data the CPU writes can go unwritten, so a name label next to the reticle can blink. | Caution |
| `wb_fast` (default `1`) | Read tightly packed texture data directly from staging and write complete aligned blocks together when copying GPU results back to game memory. Restart after changing this setting. | Set `0` to restore the intermediate buffer and row-by-row writes when investigating graphics issues. Both modes return the same set of textures to the game. | Caution |
| `wb_grass_lag` (default `1`) | With `sync_ahead` and `wb_eager` on, keep the previous frame's grass cut map so a fence wait can return it after replay has recorded the next one. `0` keeps only the newest copy. Read at start. | With `0`, a GPU-bound run waits for the exact frame about every 17th frame again. The extra copy is 64 KiB at the default grass size and up to 256 KiB when grass range grows the map. | Caution |
| `wb_merge` (default `1`) | `0` copies GPU-written ranges back as plain copies instead of writing word by word the words that changed; with `shadow = 1` it also leaves ranges the GPU has yet to write back out of the copy into the shadow. [More](#wb_merge) | In mirror memory mode, and with `shadow = 1`, the GPU's copy can overwrite words the CPU wrote, which breaks effects such as falling rain and waterfall splashes. | Caution |

#### `anv_vs_barrier`

A by-region barrier before each draw in a pass whose vertex shader reads a storage buffer. Off by default (`0`). Only Intel GPUs with Mesa's ANV driver on Linux need it: there such reads see stale data and campfire smoke and clouds are drawn as white or dark blobs, or the sky flashes white for single frames (#927). Set `1` to turn it on.

**Effect of changing it.** `1` costs about 5% of the frame rate on an Iris Xe and does nothing useful on other GPUs or on Windows; `0` leaves the one-frame glitches on ANV.

#### `bind_inc`

`1` (or `on`) prepares a draw from what changed since the draw before (the bind ops mark the slots whose bytes they changed) instead of from the whole bound state; `check` prepares every draw as before, takes every decision of `on` beside it, logs each kind of difference once and counts them in a `bind_inc:` line every 300 frames; `ab` (for measurements) is on in the `ab` blocks, switched per submission; `0` or `off` turns it off: every draw is prepared from the whole bound state. `check` also counts what changed between draws in that line.

**Effect of changing it.** Less work per draw on the render thread; a change the marks missed would leave a stale descriptor, a wrong picture or a lost device, which `check` would show first. In 0.4.1 a GTX 1050 Ti lost the device at one place with it on, after the validation layer reported a descriptor pool reset while a command buffer still used its sets; the cause is not found yet. A lost device or a wrong picture that goes away with `bind_inc = 0` points here.

#### `deswizzle`

Where block-linear textures are deswizzled: `auto` or `gpu` uses a compute pass where the texture's storage is an imported pool and the CPU elsewhere, `cpu` always uses the CPU, `check` uses the GPU and also deswizzles every upload on the CPU and compares the two.

**Effect of changing it.** `cpu` brings back the long frames on entering new areas (the replay thread deswizzles every texture); `check` waits for the GPU at every upload and is for testing only. The log names the mode in use.

#### `drawcut`

Cuts per-draw work on the render thread: the traffic table of the memory census (the `mem: traffic` lines) is not counted; the shader table for replay threads is not filled while `replay_workers` is `0`; the shader stages of a program come from its bind instead of the program object, as on the console, where the bind records the shader addresses; the vertex attribute and render target type answers of shader lookups are kept until the game changes those formats. `0` does all of it per draw, as before; `ab` alternates with the `ab` blocks.

**Effect of changing it.** A cheaper render thread per draw. With `0` the census logs `mem: traffic` again; `shader_memo=check` also checks the kept answers and logs a program set again after its bind.

#### `dyn_delta`

Records only the pipeline dynamic states (cull mode, depth and stencil tests, vertex input, blend enables, equations and write masks, ...) whose values changed since the last draw in the command buffer, also across pipeline changes; `0` records the full set at every change of pipeline state, as before; `ab` alternates with the `ab` blocks.

**Effect of changing it.** Fewer commands per pipeline change on the render and recorder threads; a driver that loses dynamic state across pipeline binds would draw with stale state. `TOTK_TRACE=perf` prints the calls and commands per submission.

#### `fragskip`

A graphics draw whose fragment stage reads the same inputs as the draw before in the command buffer (the same fragment bindings and set layout, slots, generations, support and c0 inputs, uniform overlays) keeps the fragment descriptor set of that draw instead of building it again; the vertex set is still built. `0` builds both sets of every draw that `bind_skip` does not skip; `ab` alternates with the `ab` blocks; `check` builds every set and compares it with the one `1` would have kept, logging the mismatches (count and the first 16). Needs `bind_skip` at `1` and `bind_inc` off.

**Effect of changing it.** Less render-thread work per draw. `TOTK_TRACE=perf` prints the fragment sets kept and built per frame.

#### `frame_gen`

The frame generator: `off`, or `fsr3`, which brings up AMD FSR 3 frame interpolation and optical flow (FidelityFX SDK 1.1.4) at start; the replay follows the scene and records the motion vectors (the camera's and the moving objects', `fg_objects`), the picture before the HUD and the interpolation of a frame between each two the game draws (`runtime/vk_fg.cpp`). With FSR 3.1 or FSR 4 as the scene upscaler (`scene_upscaler`) it reads the upscaler's depth and motion vectors at the scene's size and interpolates the upscaled picture (`runtime/vk_dlaa.c` `fg_prepare`). Each frame then goes out as two presents: the generated picture once the GPU has drawn the frame (a timeline wait, not before the pacer's time), the game's half the smoothed interval later (`runtime/vk_backend.c` `present_pair`); `fps_limit` counts the pictures shown and the game draws half, 30 at least (`runtime/frame_rate.c` `frame_step_cap_ns`). Off with DLSS (`scene_upscaler = dlss`, untried with frame generation) or HDR output (`hdr = 1`, until the HDR path below is tested on an HDR display), and while a menu background or a loading or event fade is open; the game then draws at the whole limit. With `replay_workers` above 0 the scan of a chunked submission finds the picture before the HUD and its copy is recorded on the chunk that holds the place, after the prepare; the interpolation follows the last chunk (`runtime/vk_dlaa.c` `vk_dlaa_hud_plan`). The HDR path, kept off for now (`runtime/vk_fg.cpp` `vk_fg_wanted`): with HDR output on an HDR10 swapchain the float picture the present reads is interpolated in place of the window texture, as scRGB with 1.25 times the display's peak as the top of the luminance range, and the generated frame is encoded to PQ like the game's; a frame whose window texture is not a copy of that float picture (a movie) goes out alone. The swapchain gets one image more. Applies at once: turned on in the menu, the contexts are made at the next frame (a hitch of about 0.1 s once); turned off, they stay until exit.

**Effect of changing it.** The controls answer at the drawn rate, about half a frame later. Costs about 1.5 ms of GPU and 0.6 ms of the replay thread per drawn frame at 1080p (RX 9070, 7900X on 4 cores: 94 drawn without it, 86 drawn and 169 shown with it, no limit). For displays of 120 Hz and more.

#### `fg_objects`

Frame generation's motion vectors get the per-object pass DLSS uses over the camera's: the moving scene draws (characters, enemies, objects) are drawn again with last frame's blocks (`runtime/vk_exec_draw.c` `vk_mvobj_execute`, `runtime/vk_mvprev.c`). `0`: the camera's motion alone; Link, whom the camera follows, then carries the world's motion and the generated pictures show him twice. Read at start. Beside a scene upscaler frame generation takes the upscaler's motion vectors and this setting does nothing. `dlaa_objmv = 0` also turns the object pass off.

**Effect of changing it.** About 0.04 ms of GPU and 0.8 ms of the replay thread per drawn frame (RX 9070, 7900X on 4 cores, field, 1080p: 85.6 drawn with `0`, 80.0 with `1`), half of it the host copy of the uniform snapshot the object pass reads.

#### `fg_shot`

Frame generation shots: a present number, or `w<seconds>` of world time; the window texture, the generated frame and the picture before the HUD of three frames from there go to `fg_shot_dir` as `fg_<present>_<real\|gen\|hudless>.png`. In HDR they are the float pictures, clipped at the HUD's white in the PNG; the log line of each gives its largest channel value before the clip.

**Effect of changing it.** Writes PNGs.

#### `shadow_snap`

Shadow storage (Linux, Wine): `1` syncs the pools from per-submission write-watch snapshots, each 2 MiB region queried at most once per submission and shared with the texture checks; `0` queries each pool at every part of a submission, as before.

**Effect of changing it.** `1` cut the replay thread's write tracking from about 4.4 to 1.3 ms a frame on a Steam Deck; `0` is for comparison runs. Under Wine/Proton the default is `0` until it has been measured there; `1` turns it on. No effect where shadow storage is off (Windows by default).

#### `mem_reserve_mib`

Where device memory takes system memory (a UMA GPU, or a discrete GPU whose driver charges device-local memory to the process commit, measured at start), the system commit or memory kept free for Windows and other programs: below it the headroom block is not kept and released textures are dropped as under VRAM pressure.

**Effect of changing it.** A larger value gives memory back sooner; a smaller one leaves less for the rest of the system.

#### `mem_mirror_floor_mib`

The same, for the pools' device-local mirrors of a discrete GPU: a mirror is still made while the system can give this much more than its size and the mirrors made since the last query. On a UMA GPU, where a mirror is physical memory, mirrors stop at `mem_reserve_mib`. A pool without a mirror is read by the GPU from system memory over PCIe.

**Effect of changing it.** A larger value refuses mirrors sooner: with 391 MiB of pools refused, an RTX 4060 Laptop on a 16 GB machine drew a frame in 126 ms of GPU time (#1525); a smaller one brings the system nearer its commit limit.

#### `mem_mirror_retry`

A pool refused its mirror for room (the VRAM budget, `mem_mirror_floor_mib`, a failed allocation) gets another try once its mirror fits again: every 30 frames up to 32 pools or 64 MiB, a pool refused again waiting longer each time (up to 32 s at 60 fps). `0` keeps them imported for the session, as before. The `mem: mirror frame` line counts `retried` and `made`.

**Effect of changing it.** Off, the GPU keeps reading those pools over PCIe after the memory came back. On, one room check every 30 frames while pools stay refused, nothing per draw.

#### `pipe_cache_lock`

Whether the pipeline cache autosave holds back pipeline builds while it copies the cache out: `auto` on Intel's drivers only (they faulted when the copy met builds, #681), `1` on every GPU, `0` on none. The save at exit always holds them back. Read at start.

**Effect of changing it.** With the lock a build that meets the copy waits for it, up to about 55 ms for a 120 MB cache; without it on a driver that cannot take the copy beside builds the game can crash during an autosave.

#### `pool_fini_marker`

`1` makes the teardown of a used memory pool (`nvnMemoryPoolFinalize`, synchronous replay) wait for an empty submission that signals a semaphore, with the queue lock released; `0` waits with `vkQueueWaitIdle` while holding the queue lock, as before. Read at the first teardown.

**Effect of changing it.** Both wait for the same GPU work; with `0` the recorder, the present thread and uploads cannot queue work during the wait.

#### `push_stage`

`fs` pushes the descriptor set from the fragment stage instead of the vertex stage; `none` pushes no set and takes every set from the descriptor pools. Mesa's Intel driver copies the whole previous push set on every push, which held an Arc B580 at 15-20 fps on the Great Sky Island (#1226). Read at start; the log names the mode in use.

**Effect of changing it.** `vs` on a discrete Arc under Mesa brings that copy back; `none` elsewhere (integrated Intel graphics on Linux included) writes a pool set per changed draw instead of a push, untimed there.

#### `tex_vram_pressure`

Percent of the device-local memory budget above which released textures are dropped, 0 to 100; `0` is off. First those the game has overwritten with a later texture and left alone for 30 s, then those that can be uploaded again.

**Effect of changing it.** A low value drops textures sooner and re-uploads them; `0` keeps them and lets the card spill into system memory. Also a slider in the menu.

#### `ub_reuse`

A uniform block that an update of this submission covers only in part is bound from a merged copy (its bytes, then the updates on top); `1` binds the last copy of the same range again while the newest update over it, the snapshot state and the command buffer are unchanged, and lets the next draw with equal inputs skip its descriptor build; `0` makes a new 64 KiB copy for every binding; `check` makes the new copy beside every reuse and logs the reuses whose bytes differ (on the perf line with `trace = perf`).

**Effect of changing it.** `0` costs about a millisecond of replay a frame on the sky islands; `check` costs more than `0`.

#### `null_attach`

`auto` (the default) turns it on for AMD's LLPC drivers (the Windows driver for RDNA 3 and 4, AMDVLK) when dynamic colour blend is available, and leaves it off elsewhere; `0` and `1` override. On those drivers, with colour slot 0 empty, pipelines drop the fragment shader's location-1 output, the object-ID pass Ultrahand, Fuse and Ascend pick their target from (#1971; first met with Adrenalin 26.12.1, Vulkan driver 2.0.424): the beam fires but nothing highlights. `1` gives the colour slots of a render pass that hold no target, below its last target, a dummy attachment (an `R8_UNORM` image covering the pass, writes masked off, loads and stores `DONT_CARE`) instead of a null image view; the pipelines name that format for those slots. Also a workaround to try on Intel's legacy Windows driver for 6th-10th generation graphics (HD 520, UHD 620, driver 101.21xx), which crashes inside `vkCmdBeginRendering` after the logo (#1343); untested there, and the crash dumps do not show that the empty slots are the cause. Also in `totk.ini.example`.

**Effect of changing it.** One or two dummy images per scene resolution (1.4 MiB at 1600x896, at most 24, freed when the device goes); pipelines with empty slots are built again once.

#### `volume_mask_bias`

`0` leaves the game's water volume mask draws (a volume's front faces tested LEQUAL without depth writes, blended ONE/ONE with reverse subtract) without the depth bias toward the viewer that `vk_pipeline.c` gives them; `ab` alternates with `TOTK_AB`.

**Effect of changing it.** Puddles and still water then flicker again where the volume's top face lies on the water surface; a test setting.

#### `wb_eager`

With `sync_ahead` on, `1` copies small GPU-drawn targets that the game reads back to CPU-readable memory at the end of the frame that drew them, so the write-back at a fence wait does not wait for the GPU; `0` waits as before; `check` reads both ways and compares. Without `sync_ahead` it does nothing.

**Effect of changing it.** With `0` the game thread stalls about every ninth frame while the copy queues behind the frame on the GPU, which takes back part of the frame-ahead gain. `check` is slow and for testing.

#### `wb_merge`

`0` copies GPU-written ranges back as plain copies instead of writing word by word the words that changed; with `shadow = 1` it also leaves ranges the GPU has yet to write back out of the copy into the shadow.

**Effect of changing it.** In mirror memory mode, and with `shadow = 1`, the GPU's copy can overwrite words the CPU wrote, which breaks effects such as falling rain and waterfall splashes.

#### `astc_band`

ASTC textures decoded on the GPU: each step of the decode keeps its scratch buffer (blocks, RGBA8 texels and, with `astc_bc`, BC3 blocks) within 20 MiB, and a texture level larger than that is decoded in bands of whole block rows, one after the other, with the same texels. The scratch then comes from the upload scratch pool instead of a fresh device allocation per texture. `0` decodes up to 32 MiB of texels, or one whole level, in one step, as before. Read at start.

**Effect of changing it.** A 3000x3000 ASTC 8x8 texture needed 43.9 MiB of scratch in one piece; its allocation took 18-27 ms of the render thread on an integrated GPU. On, a large texture records a few more barriers and copies.

## Motion vectors and DLSS

| Setting | What it does | Effect of changing it | Safety |
| --- | --- | --- | --- |
| `dlaa_cam_jitter` (default `1`) | Game 1.4.3: `1` puts the jitter fed to DLSS into the game's camera (the projection's centre terms and the view-projection, where the game copies them into its camera blocks); `0` moves the viewport of the scene's draws instead, as on the other game versions. [More](#dlaa_cam_jitter) | With `0`, water seen at a low angle flickers with DLAA: the game's full-screen passes rebuild positions with a camera the scene was not drawn with; a test setting. | Caution |
| `dlaa_jitter` (default `1`) | `0` turns off the camera jitter fed to DLSS. | DLSS gets no jitter between frames; a test setting. | Caution |
| `dlaa_maskdebug` (default `0`) | `1` shows the reactive mask in place of the picture. | The frame shows a debug image while it is set. | Caution |
| `dlaa_mv` (default `1`) | `0` sends zero motion vectors to DLSS. | DLSS sees no motion, so moving content can smear; a test setting. | Caution |
| `dlaa_mvdebug` (default `0`) | `1` shows the motion vectors in place of the picture, x in red and y in green. | The frame shows a debug image while it is set. | Caution |
| `dlaa_survey` (default `0`) | `1` logs what is drawn into the light target that DLSS reads. | Adds log output and per-draw work. | Caution |
| `dlaa_times` (default `0`) | `1` times the DLSS passes on the GPU. | Adds GPU timestamps and log lines. | Caution |
| `dlss_reactive` (default `0`) | `1` builds a reactive mask for DLSS where it ran. | Changes how DLSS blends moving areas; a test setting. | Caution |
| `fsr3_debug` (default `0`) | With `scene_upscaler = fsr3`: `1` creates the FSR 3.1 context with the SDK's input checks, whose warnings go to the log (the first 32). | Adds checks to every FSR 3.1 dispatch and log lines. | Caution |
| `fsr3_view` (default `0`) | With `scene_upscaler = fsr3`: `1` shows FSR 3.1's own debug view of its inputs and state in place of the picture. | The frame shows a debug image while it is set. | Caution |
| `fsr4_debug` (default `0`) | With `scene_upscaler = fsr4`: `1` creates the FSR 4 context with the AMD libraries' input checks, whose findings go to the log. | Adds checks to every FSR 4 dispatch and log lines. | Caution |
| `mv_check` | Frame interval; every that many DLSS frames copies the light target and motion images to host memory and logs how well the vectors explain the picture. | Costs a GPU-to-host copy and a comparison on the completion thread at each interval. | Caution |
| `mv_survey` (default `0`) | `1` notes the uniform blocks of each scene draw and compares them with those of earlier frames. | Adds per-draw work and log output. | Caution |
| `mvobj_addr_slot` (default `1`) | The tables that the per-object motion reads for every scene draw (`runtime/vk_mvprev.c` `slot_of`, `runtime/vk_exec_draw.c` `mo_prev_cached` and `mvobj_draw_`) take the slot of an entry from the address of the uniform block (`vk_mv_slot`), so the blocks that the game writes next to each other use the same cache lines. [More](#mvobj_addr_slot) | With `0` each table read is a cache line of its own (Steam Deck, FSR 3.1, a save at the Great Sky Island: 0.4 ms a frame more). | Safe |
| `mvobj_all` (default `0`) | `1` also lists draws for object motion that read no object blocks (terrain and grass). | More draws are checked and listed, which costs time. | Caution |
| `mvobj_banks` (default `0`) | `1` logs which words of the other uniform banks changed for each scene draw. | Adds log output and per-draw work. | Caution |
| `mvobj_equal` (default `0`) | `1` uses an EQUAL depth compare for the object motion pass, for comparison. | Changes which pixels get object vectors; the code comment names the default as the one that hides objects behind nearer geometry. | Caution |
| `mvobj_exact` | Hex bank mask; only draws whose position uses exactly these banks get object motion. | Fewer draws get object vectors, so their motion falls back to the camera's. | Caution |
| `mvobj_exec` (default `1`) | `0` lists object motion draws but never records them. | Objects get camera motion only. | Caution |
| `mvobj_noc4` (default `0`) | `1` draws again positions that have no scene camera bank. | Those draws get this frame's view, so they can show wrong motion. | Caution |
| `mvobj_only` | Hex bank mask; only draws whose position reads no bank outside the mask get object motion. | Fewer draws get object vectors. | Caution |
| `mvobj_times` (default `0`) | `1` adds timings to the object-motion summary. | The clock reads themselves cost frame time. | Caution |
| `mvprev_check` (default `0`) | `1` verifies the stored first bytes of each previous-frame table entry. | The code comment measures 3.6 ms per frame. | Caution |
| `mvprev_grow` (default `1`) | `0` keeps only three banks in the previous-frame tables. | Object motion that depends on the other banks is no longer tracked. | Caution |
| `mvprev_relax` (default `1`) | How the object motion checks last frame's bone (c5) and place (c7) blocks: a place block on its 3x4 matrix alone, a copy that was the only neighbour bound last frame checked on its translation alone (up to 1000 units: a teleport or another object's block is refused), one picked from two neighbours with rotations free up to 2.5 and translations up to 16 units. `ab` alternates. `0`: the strict check on the whole block, which refused fast-turning bones and place blocks whose other values changed, so frame generation drew Link, his horse and vehicles twice. | `0` brings the double images back. | Caution |
| `mvprev_skip` | Hex bank mask of banks left out of the previous-frame copy, replacing the default. | Different banks are tracked, which changes object motion. | Caution |
| `mvprev_trust` | Hex bank mask of banks whose found previous-frame copy is taken without the check. | A copy that does not match is used anyway, which can give wrong motion. | Caution |
| `reflex` (default `off`) | `off`, `auto`, `on`, or `boost`; reduces system input latency. [More](#reflex) | Only one of the two runs; on a GPU with neither extension the setting does nothing. | Safe |

#### `dlaa_cam_jitter`

Game 1.4.3: `1` puts the jitter fed to DLSS into the game's camera (the projection's centre terms and the view-projection, where the game copies them into its camera blocks); `0` moves the viewport of the scene's draws instead, as on the other game versions. Needs `ubo_snapshot`.

**Effect of changing it.** With `0`, water seen at a low angle flickers with DLAA: the game's full-screen passes rebuild positions with a camera the scene was not drawn with; a test setting.

#### `mvobj_addr_slot`

The tables that the per-object motion reads for every scene draw (`runtime/vk_mvprev.c` `slot_of`, `runtime/vk_exec_draw.c` `mo_prev_cached` and `mvobj_draw_`) take the slot of an entry from the address of the uniform block (`vk_mv_slot`), so the blocks that the game writes next to each other use the same cache lines. `0` takes the slot from a hash of the whole address, as before. Read once.

**Effect of changing it.** With `0` each table read is a cache line of its own (Steam Deck, FSR 3.1, a save at the Great Sky Island: 0.4 ms a frame more). The motion vectors are the same.

#### `reflex`

`off`, `auto`, `on`, or `boost`; reduces system input latency. `on` and `boost` enable NVIDIA Reflex Low Latency (`VK_NV_low_latency2`); `auto` enables Reflex, or AMD Anti-Lag 2 (`VK_AMD_anti_lag`, Mesa RADV and AMD's Windows driver) on a GPU without Reflex. Read at start.

**Effect of changing it.** Only one of the two runs; on a GPU with neither extension the setting does nothing. Both coordinate simulation and presentation so input reaches the screen sooner when the GPU is the limit, holding frames to the frame limit the pacer uses (`fps_limit`, the monitor's rate for `display`). `boost` also keeps NVIDIA GPU clocks high in CPU-bound scenes.

## Scheduling and host

| Setting | What it does | Effect of changing it | Safety |
| --- | --- | --- | --- |
| `ap_first_us` (default `250`) | With `async_preempt` on, microseconds a thread waiting for a virtual core spends spinning before it first interrupts the owner; 10 to 1000, clamped. | A shorter wait hands a busy core over sooner in a scene whose waits outlast it, at the cost of more switches between the two threads; `async_preempt = 0` turns the interruption off. | Caution |
| `app_pool` | Size in bytes of the guest application memory pool; accepts decimal or `0x` hex. | The default depends on the resolution settings; `0` stops the start with a message, and too small a pool leaves the game without memory. | Risky |
| `volume` (default `100`) | Master volume in percent (0 to 200). At 200 the mixer doubles the amplitude. | Above 100, loud peaks may clip. Music, effects and voice controls stay at 0 to 100. | Caution |
| `menu_fps`, `cutscene_fps` (default `0`) | A frame limit of its own for the game's inventory, map and system pages, and for its movies and cutscenes (`runtime/fps_scene.c`). Live. | `0` keeps `fps_limit`; `30`, `45`, `60`, `90` or `120` lowers it there and never raises it. A cutscene without subtitles counts once the HUD has been gone for a second. | Safe |
| `audio_off` | Any value mixes audio without opening an output device. | The game runs in silence and reports two channels; same as `audio = none`. | Caution |
| `heap_lazy` (default `0`) | The game's heap is committed a 1 MiB chunk at a time when the game first touches it, instead of all at once when the game sets its size (about 2.1 GiB at boot on 1.4.3). [More](#heap_lazy) | `1` lowers the game's committed memory (RAM plus page file) by the heap the game never touches (sky island: peak commit about 6.4 to 5.8 GiB), which helps PCs whose commit limit is near the game's needs; each first touch of a 1 MiB chunk costs a fault and a commit (about 600 a run, 8 ms in all). | Caution |
| `kspin_us` (default `20`) | Microseconds a guest wait or a wait for a virtual core polls before it sleeps; `0` turns the poll off; `ab` polls only in the B blocks of `ab`. Off with fewer than 6 logical processors. | A wake within the poll costs no OS wake-up; a longer poll takes more CPU time from other threads. | Caution |
| `kwork` (default `0`) | Three shortcuts on the game's threads with the same results: priority inheritance and lock hand-offs walk only the threads waiting for a lock instead of every waiting thread, calls to host functions find them by address range instead of a hash lookup, and a recording called again in the same submission leaves its last-use mark unwritten. [More](#kwork) | Less CPU time on the game's threads per lock wait, host call and command-buffer call; `0` restores the old paths, with the same game behaviour. | Safe |
| `mem_reserve_mib` (default `1536`) | MiB of system memory kept free for Windows, other programs and the game's own heap when the renderer sizes what it keeps in device memory, where device memory takes system memory (integrated GPUs, and discrete GPUs whose driver charges it to the process). [More](#mem_reserve_mib) | A larger value keeps fewer released textures and spare blocks when the system runs short; a smaller one lets the game use more before it holds back. | Caution |
| `one_per_core` (default `0`) | `1` keeps the process on the first logical processor of each physical core; `ab` switches it with the `ab` blocks. | Busy threads stop sharing a core with a sibling thread, which can help or hurt on the CPU; it only applies when the CPU has hyperthreads. | Caution |
| `pcore` (default `1`) | On a hybrid CPU (performance and efficiency cores), the game's main and render threads and the replay, recorder and present threads prefer the performance cores; `0` turns that off. | With `0` Windows may run those threads on efficiency cores; no effect on a CPU with one kind of core. The log says which cores were found. | Caution |
| `reexec` | Counter of address-space retries that the runtime sets itself when it starts the process again. | The counter is cleared when the window is recreated; a value of 20 or more stops the start with a fatal error. | Risky |
| `replay_chunks` (default `0`) | Most chunks a submission is cut into when `replay_workers` is set; `0` uses twice the number of recording threads. | Fewer chunks leave threads idle at the end of a submission, more add scan and submit work per chunk; no effect while `replay_workers` is `0`. | Caution |
| `replay_chunk_draws` (default `128`) | Least draws a chunk of the chunked replay holds before it may end at a pass. | Small values make many short chunks, large ones leave big submissions on few threads; no effect while `replay_workers` is `0`. | Caution |
| `replay_state_check` (default `0`) | `1` compares the replay state after the last chunk of a chunked submission with the state of the scan and logs differences. | Adds a comparison per submission and log lines on a mismatch; no effect while `replay_workers` is `0`. | Caution |
| `drawplan_check` (default `0`) | `1` checks the per-draw lookups against the slower ones they replace: each pipeline binding's copy of its shader reflection entry, set ranges and texture mask, the uniform snapshot's direct index against a binary search, each resolve cache hit against the locked pool index lookup, the paired vertex and fragment shader lookups against the lookups in order, and the shader table hits that skip the chunk scan's table against that table; the mismatch counts and the resolve cache hit rate go to the log at exit. [More](#drawplan_check) | Adds a comparison per binding of every draw, a locked second lookup per uniform binding and per resolved address, and a second shader lookup per draw; frames get slower. | Caution |
| `draw_memo` (default `1`) | In three parts. [More](#draw_memo) | Same shaders and feedback answers; less render-thread work per draw. The resolve cache takes up to 21 MiB (32 threads at most). | Caution |
| `usnap_fast` (default `1`) | In three parts. [More](#usnap_fast) | Same snapshot and descriptors; less render-thread work before each replay and per uniform descriptor built; `check` costs much more. | Caution |
| `pipe_keep` (default `1`) | In two parts. [More](#pipe_keep) | Same pipeline, dynamic state and vertex input; less render-thread work per draw that changes only depth, stencil or cull state; up to 1 KiB more memory per pipeline cache entry. | Caution |
| `prog_trim` (default `1`) | In two parts. [More](#prog_trim) | Same shaders and descriptors; less render-thread work per draw; about 420 KB per replay context. | Caution |
| `bind_fast` (default `1`) | Works on top of `bind_inc`, in three parts. [More](#bind_fast) | Less render-thread work per draw than `bind_inc`; a change the marks or the epoch missed would keep a stale descriptor (a wrong picture or a lost device), which `check` would show first. It shares `bind_inc`'s risk: `bind_inc` lost the device on one NVIDIA PC (GTX 1050 Ti) in 0.4.1, cause not found. | Caution |
| `rec_copy` (default `1`) | In three parts. [More](#rec_copy) | Less render-thread work per new descriptor set and more on the recorder thread, which can fall behind on a CPU without a spare core; two copies of the called commands and the copy of large recordings leave the game's recording threads; a handed-over buffer may be up to half empty while its recording lives. | Caution |
| `skip_dense_ub_chunks` (default `1`) | With `replay_workers` above 0, a submission with fewer than 10 draws per inline uniform update stays in one stream, since a chunked replay restarts the pass at each update; `0` chunks every submission of at least `2 * replay_chunk_draws` draws, as before; `ab` applies the rule in the B blocks of `ab` (`TOTK_AB`). | On a GPU-bound PC the single stream records fewer passes; on a CPU-bound PC it gives up the recording threads. The `vk: replay` log line names the mode; no effect while `replay_workers` is `0`. | Caution |
| `replay_skew_us` (default `0`) | Debug: the even chunks of a chunked submission wait this many microseconds before they record, so the chunk after each one records first. | Shows a recording that depends on which thread gets to a chunk first in every submission; slows the replay; no effect with fewer than 2 `replay_workers`. | Caution |
| `replay_queue_pool_fini` (default `1`) | With `replay_async` on, `1` queues an `nvnMemoryPoolFinalize` teardown (`runtime/vk_backend.c` `vk_be_pool_fini`) into the replay queue; `0` drains the queue first, as before. Read at start. | `1` saves the drain at every pool teardown; no effect while `replay_async` is `0`. | Caution |
| `replay_queue_write_texels` (default `1`) | With `replay_async` on, `1` queues an `nvnTextureWriteTexels` image write (`runtime/vk_backend.c` `vk_be_write_texels`) into the replay queue; `0` drains the queue first, as before. Read at start. | `1` saves the drain at every texture write; no effect while `replay_async` is `0`. | Caution |
| `restart_wait` | Set by the runtime when it restarts itself; names the old process by id and creation time so the new process waits for it to exit. | Meant for the runtime's own use; the code does not describe a manual value. | Unknown |
| `spin` (default `1`) | `0` makes a guest thread that polls memory keep its virtual core. | Polling threads can starve the thread whose item they wait for, so frames can stall. | Caution |
| `spin_handoff_us` (default `50`) | Microseconds a polling wait lasts before it gives its virtual core to a waiting thread. | A shorter value hands cores over sooner; a longer one keeps them longer. | Caution |
| `tex_block_mib` (default `64`) | Block size in MiB of the pool that holds the game's textures; images of a quarter block or more get memory of their own. `0` puts textures in the default pools with the buffers. | Larger blocks hold more memory that no texture uses; smaller ones mean more allocations from the driver. | Caution |
| `tex_released_mib` (default `256`) | MiB of textures the game released that are kept for reuse; older ones beyond it are dropped. `0` keeps up to 2048 of them, whatever their size. | A larger value keeps more device memory and process commit; a smaller one makes the game create more textures again. | Caution |
| `tex_raw` (default `1`) | A linear (not block-linear) texture is copied into its image on the GPU straight from the game's memory pool. `0` copies its rows on the CPU of the render thread, as before. A linear texture the game rewrote while `sync_ahead` answers the frame wait one frame late, or one outside an imported pool, is still copied on the CPU. | Less render-thread work per linear texture upload; the GPU reads the rows over the bus instead. | Caution |
| `vma_block_mib` (default `64`) | Block size in MiB that the Vulkan memory allocator takes from the driver for buffers and other images on heaps over 1 GiB; larger allocations than half a block get memory of their own. `0` uses the allocator's 256. | Larger blocks hold more memory that nothing uses; smaller ones mean more allocations from the driver. | Caution |

#### `heap_lazy`

The game's heap is committed a 1 MiB chunk at a time when the game first touches it, instead of all at once when the game sets its size (about 2.1 GiB at boot on 1.4.3). File reads, save writes and Vulkan imports commit their pages first. Windows only; Linux already backs pages on first use.

**Effect of changing it.** `1` lowers the game's committed memory (RAM plus page file) by the heap the game never touches (sky island: peak commit about 6.4 to 5.8 GiB), which helps PCs whose commit limit is near the game's needs; each first touch of a 1 MiB chunk costs a fault and a commit (about 600 a run, 8 ms in all).

#### `kwork`

Three shortcuts on the game's threads with the same results: priority inheritance and lock hand-offs walk only the threads waiting for a lock instead of every waiting thread, calls to host functions find them by address range instead of a hash lookup, and a recording called again in the same submission leaves its last-use mark unwritten. `1` turns all three on; `ab` alternates with the `ab` blocks.

**Effect of changing it.** Less CPU time on the game's threads per lock wait, host call and command-buffer call; `0` restores the old paths, with the same game behaviour.

#### `mem_reserve_mib`

MiB of system memory kept free for Windows, other programs and the game's own heap when the renderer sizes what it keeps in device memory, where device memory takes system memory (integrated GPUs, and discrete GPUs whose driver charges it to the process).

**Effect of changing it.** A larger value keeps fewer released textures and spare blocks when the system runs short; a smaller one lets the game use more before it holds back.

#### `drawplan_check`

`1` checks the per-draw lookups against the slower ones they replace: each pipeline binding's copy of its shader reflection entry, set ranges and texture mask, the uniform snapshot's direct index against a binary search, each resolve cache hit against the locked pool index lookup, the paired vertex and fragment shader lookups against the lookups in order, and the shader table hits that skip the chunk scan's table against that table; the mismatch counts and the resolve cache hit rate go to the log at exit.

**Effect of changing it.** Adds a comparison per binding of every draw, a locked second lookup per uniform binding and per resolved address, and a second shader lookup per draw; frames get slower.

#### `draw_memo`

In three parts. Shader key: the shader memo is keyed on what a shader lookup reads (the program, the vertex attribute types, the render target formats, the texture and image slots each stage's shader reads, the slot generation), so a draw that changes only blend, depth, stencil, raster or vertex stream state, or slots its shaders do not read, keeps the previous draw's shaders. Feedback key: the last full feedback scan (which attachments of the open pass a fragment shader samples) is kept per handle, so a scan of the same shader in the same pass under the same slot generation looks up only the handles that changed. Draw rest: guest addresses resolve to pool buffers through a per-thread cache of whole pools by 1 MiB region, both stages' shader lookup keys are made before either lookup, the memo entries a draw reads are fetched ahead, and binding reflection and set ranges come from copies made with the pipeline. `1` (the default) turns all three on and `0` turns them off; `ab` is `1` in the B blocks of `ab` (`TOTK_AB`) and `0` in the A blocks. `check` checks the first two (`shader key check:` and `feedback delta check:` lines every 600 frames and on each early difference) and runs draw rest as `1`: it has no check mode (`drawplan_check` checks it). The shader and feedback keys are not used in chunks of a chunked replay.

**Effect of changing it.** Same shaders and feedback answers; less render-thread work per draw. The resolve cache takes up to 21 MiB (32 threads at most).

#### `usnap_fast`

In three parts. The uniform snapshot is built from the uniform binds the submit already walked, with less sorting and lookup work, and a bound block's copy is found through a direct index of the regions. A 1024-entry hint table of the region last found per address serves the submissions still built the old way (a fast build that failed). Each uniform bind gets its snapshot region when the snapshot is built and the replay takes it at the bind instead of probing the index; each uniform slot also keeps the overlay scan's last "none". `1` (the default) turns all three on and `0` turns them off; `ab` is `1` in the B blocks of `ab` (`TOTK_AB`) and `0` in the A blocks. `check` builds the snapshot both ways and compares the region tables and copied bytes (counts at exit), compares the hint with the search (a `TOTK_USNAP_FAST=check (usnap hint)` line every 600 submissions) and the kept regions with a lookup (a `usnap binds check:` line every 600 frames). The bind regions are not used in chunks of a chunked replay.

**Effect of changing it.** Same snapshot and descriptors; less render-thread work before each replay and per uniform descriptor built; `check` costs much more.

#### `pipe_keep`

In two parts. Pipeline keygen: the previous draw's pipeline is kept when the state written since changed only fields the pipeline key leaves out (depth and stencil state; cull mode, front face and polygon offset enables with the polygon mode unchanged) and the shaders and draw fields are the same, so the 360-byte state copy, its compare, hash and cache probe are skipped. Vertex input: a draw records the vertex input description kept with its pipeline cache entry instead of building it from the vertex shader's inputs and the attribute and stream states. `1` (the default) turns both on and `0` turns them off; `ab` is `1` in the B blocks of `ab` (`TOTK_AB`) and `0` in the A blocks. `check` takes the full path, compares what each part would have given and logs a `pipe keygen check:` line every 600 frames (the vertex input counts too). Not for chunks of a chunked replay.

**Effect of changing it.** Same pipeline, dynamic state and vertex input; less render-thread work per draw that changes only depth, stencil or cull state; up to 1 KiB more memory per pipeline cache entry.

#### `prog_trim`

In two parts. Program objects: each program keeps its last two shader pairs with the inputs that chose them (vertex attribute types, target output types, the types of the slots each stage reads); after the previous-draw shader memo misses, a pair whose inputs equal the bound state's is taken without building, hashing and looking up the answers. Draw trim: three copies and fetches are left out: with `draw_memo` and `bind_inc` the texture descriptor memo entries are fetched ahead only for the bindings a draw builds again; with `draw_memo` the shader memo's key holds only the target formats and the read slots' handles; an incremental push of `bind_inc` does not copy its descriptors into the push signature, so a later push of the same bytes is recorded again (same descriptors, one more command). `1` (the default) turns both on and `0` turns them off; `ab` is `1` in the B blocks of `ab` (`TOTK_AB`) and `0` in the A blocks. `check` looks both shaders up on every program object hit, does the three trims as before and logs `prog obj check:` and `draw trim check:` lines every 600 frames. Program objects are not used in chunks of a chunked replay.

**Effect of changing it.** Same shaders and descriptors; less render-thread work per draw; about 420 KB per replay context.

#### `bind_fast`

Works on top of `bind_inc`, in three parts. Bind dirty: `bind_inc`'s machinery runs whatever `bind_inc` says, visits only the bindings the bind ops marked as changed (a build that moves a generation other kept bindings read gives the draw a second pass) and allocates graphics descriptor sets one at a time. Bind fast: the generations a draw's descriptors depend on come from the draw before while one epoch, bumped after every change of them, has not moved, and a draw with the draw before's pipeline and unchanged bindings skips its descriptor build (never a pipeline with a storage buffer built on every draw). Slot desc: a draw with another pipeline takes the uniform buffer (slots 3 to 20) and sampled texture descriptors whose slot was not rebound and whose inputs did not change since the slot's last build. `1` (the default) turns all three on and `0` turns them off; `ab` is on in the B blocks of `ab` (`TOTK_AB`): with `bind_inc` `1` the A blocks run `bind_inc` alone, without it they run none of it. `check` keeps bind dirty on and checks the other two (`bind fast check:` and `slot desc check:` lines every 600 frames). With `bind_inc` `check`, `1` and `check` both run bind dirty's check instead: every binding built, `bind_inc`'s check, and a `bind_dirty check:` line every 300 frames with the bindings the dirty map left out; bind fast does not run there, slot desc is checked only with `check`. Not for chunks of a chunked replay. With `bind_stats` the per-draw line counts the second passes.

**Effect of changing it.** Less render-thread work per draw than `bind_inc`; a change the marks or the epoch missed would keep a stale descriptor (a wrong picture or a lost device), which `check` would show first. It shares `bind_inc`'s risk: `bind_inc` lost the device on one NVIDIA PC (GTX 1050 Ti) in 0.4.1, cause not found.

#### `rec_copy`

In three parts. Descriptor writes: each descriptor set write made through an update template goes to the recorder thread as a packet ahead of the set's bind instead of being written on the render thread (no effect with `vk_recorder = 0` or `desc_template = 0`; the `vk_rec` perf line counts them). Calls by reference: an `nvnCommandBufferCallCommands` of a recording without deferred texture, image or sampler binds and without `FenceSync` is recorded as one call record naming the called recording instead of a copy of its commands (recordings under 256 bytes and calls nested more than 4 deep are still copied). End hand-over: `nvnCommandBufferEndRecording` hands a recording of at least 32 KiB that fills at least half of a buffer of at most 4 MiB over as the finished recording instead of copying it out (`runtime/nvn_api_cmd.c` `hand_over`). `1` (the default) turns all three on and `0` turns them off; `ab` is `1` in the B blocks of `ab` (`TOTK_AB`) and `0` in the A blocks. `check` works as `1` and verifies each part: the recorder confirms each write against the descriptor pool journal (`descwrite check:` counts on the `vk_rec` perf line and at exit, the first 8 violations logged), and every called or handed-over recording is hashed and compared at each call, submit and replay (freed called recordings wait in a quarantine of at most 256 blocks and 64 MiB; mismatches logged, the first 8 in detail). While `rec_copy` is set in the environment or totk.ini (not by its default) the log gets a `maincopy` line every 7200 submits and an `endhand` line every 60 frames.

**Effect of changing it.** Less render-thread work per new descriptor set and more on the recorder thread, which can fall behind on a CPU without a spare core; two copies of the called commands and the copy of large recordings leave the game's recording threads; a handed-over buffer may be up to half empty while its recording lives. `check` hashes every called and handed-over recording several times: a check run, not a timing run.

## Generated-code patches

These names are code patch sets built into the generated game code (`recomp/patches-*.txt`). `rt_patches_init` reads the environment name at start, then the resolution and mouse code switches some sets itself.

| Setting | What it does | Effect of changing it | Safety |
| --- | --- | --- | --- |
| `ability_guard` (default `1`) | Patch set that checks the target a Recall or Ultrahand pick hands to the game (1.4.3 main+0x1bd01c4, 1.2.1 main+0x1622bf0, 1.1.0 main+0x16315a0) and drops it for that frame where the game's own code would fault on it: the holder, the actor or its component unreadable, or the word the game's reference writes not writable (`runtime/ov_ability.c`). [More](#ability_guard) | `0` runs the game's code as shipped: the random crash reading `0xffffffffffffffff` during an ability pick can return. | Risky |
| `autobuild_guard` (default `1`) | Patch set (game 1.2.1 and 1.4.3): where the function at 1.2.1 main+0xaefd34 (1.4.3 main+0x271f48) would set a flag through a null pointer (this+0x28), the list entry is passed over (#571). | `0` runs the game's code as shipped: previewing a blueprint that holds an actor such as Ganondorf can crash reading `0x880`. | Risky |
| `aspect_patch` (default `0`) | Patch set that feeds the camera the output's aspect ratio when it is not 16:9. | The resolution code switches this set on or off itself at start, so a value here is replaced; the code does not settle what a manual value does. | Unknown |
| `map_view_patch` (default `0`) | Patch set (game 1.2.1 and 1.4.3) that widens the full map's view test, so place names, caves, dungeons, Koroks and Zonai reliefs show across a map as wide or tall as a screen of another shape than 16:9. | The resolution code switches this set on or off itself at start, so a value here is replaced. | Unknown |
| `audio_drain_fix` (default `1`) | Patch set that sends the game's audio thread back to its command ring after each list (1.1.0 main+0x7bf0d0, 1.2.1 main+0x883780, 1.4.3 main+0x149244), so it takes every queued list per 5 ms audio frame instead of one (#337). [More](#audio_drain_fix) | `0` runs the game's code as shipped: above about 200 game updates a second the ring fills, and the game's guard (1.2.1 main+0x9bcdc4) switches the sound commands off until the game is restarted once 300 updates in a row find it full. | Safe |
| `fixed_res_patch` (default `0`) | Patch set that holds the game's dynamic resolution at 100 percent (the scene tier). | The resolution code switches this set from `dynamic_res` (on at `0`); a manual value is replaced. | Unknown |
| `freecam_patch` (default `0`) | Patch set of the hook in the camera component update behind the free camera (`freecam_pad`, `freecam_key`) on game 1.4.3; the *Free camera* row on *Camera › Free camera*. [More](#freecam_patch) | `1` puts the hook in the camera update: while the free camera is off it runs the game's own load and one compare. | Safe |
| `fov_patch` (default `0`) | Patch set that scales the camera's vertical view angle by the field-of-view setting. | The resolution code switches this set itself whenever the field of view is not 100 percent or `vert_plus` widens the view; a manual value is replaced. | Unknown |
| `horse_spur_chime_fix` (default `1`) | Patch set on 1.4.3 and 1.2.1 (set `spurchime`, main+0x215028c on 1.4.3, main+0x1af5240 on 1.2.1): the horse gauge HUD calls Play on a spur icon's Recover animation every frame until it ends, and each call sends the integer frame to the sound link, where frame 0 starts the recovery chime. While the animation is below frame 1 the set skips the repeated calls, so a recovered spur chimes once at any frame rate (#939). The first call of each recovery and every call from frame 1 on run as before; the animation itself advances without them. | `0` runs the game's code: above 30 fps the chime starts several times per spur (four at 120 fps) and sounds doubled or distorted. | Safe |
| `lightning_fix` (default `1`) | Patch set on 1.1.0, 1.2.1 and 1.4.3 (set `lightning`; 1.4.3 main+0x62b1fc, main+0x62b3d8, main+0x62b51c; 1.2.1 main+0xab8d50, main+0xab9014, main+0xab8f90; 1.1.0 main+0xbddb30, main+0xbddd70, main+0xbdddf4): in a thunderstorm the world manager's lightning update runs once per frame and draws, each update, a random number for each of three fixed chances, 0.013333 for a distant bolt and 0.01 for a near strike and for the environment's lightning flag that near strikes also set (#1287). [More](#lightning_fix) | `0` runs the game's code: the higher the frame rate, the more distant bolts and lightning flags. | Safe |
| `mouse_direct_patch` (default `1`) | Patch set of the hooks in the game's camera code behind `mouse_mode = direct` on games 1.1.0, 1.2.1 and 1.4.3. | `0` stops `mouse_mode = direct` from taking effect; other mouse modes are unaffected. | Safe |
| `optref_guard` (default `1`) | Patch set that treats a negative value in the optional reference at object +0x6b0 (1.4.3 main+0x1bd01c0, 1.2.1 main+0x1622bec, 1.1.0 main+0x163159c) as absent instead of loading through it (#1005). | `0` runs the game's code as shipped: the random crash reading `0xffffffffffffffff` after minutes to hours of play can return. | Risky |
| `patch_output` (default `0`) | Patch set that makes the game use the configured output size for its swapchain and display configuration. | The resolution code switches this set whenever the output differs from the base size; a manual value is replaced. | Unknown |
| `patch_scene` (default `0`) | Patch set that makes the game use the configured scene render size. | The resolution code switches this set from the render size setting; a manual value is replaced. | Unknown |
| `report_guard` (default `1`) | Patch set on 1.4.3 only: in the model scene's report loop (main+0xa22d8, main+0xa2310) an object whose report handle is negative or whose row index is 0x8000 or more gets coverage 0 for that frame and its handle reset, the path the game takes after every read, instead of reading past the report rows. [More](#report_guard) | `0` runs the game's code as shipped: a bad row index reads far past the rows and crashes, the class Weeping of the Empire met while using Ultrahand and aiming. | Risky |
| `shutter_fix` (default `1`) | Patch set `shutter` on 1.2.1 and 1.4.3: the speed of the two launchers of Tenbez Shrine (Dungeon034) is scaled by 1 + 0.065 x (1 - frame ratio)^2 (#1215). On 1.4.3 they are the actors with the shouldUseOunceSpeed flag (main+0x25e55d0). On 1.2.1 the RomFS overlay marks their Speed and QueryBlackboardGetF32FromActor scales that value (main+0x1f9ad68). [More](#shutter_fix) | `0` runs the game's code: above about 45 fps the ball leaves the launcher too slowly and stays on the rim of the other launcher or falls into the pit. | Safe |
| `travel_freeze_fix` (default `1`) | Patch set `travelfreeze` on 1.2.1 and 1.4.3: before a load the game compacts its texture and model memory for up to 800 ms, and no frame is shown meanwhile. The set makes that time limit 0, so it does one short step (1.2.1 main+0xad3798, 1.4.3 main+0xd758d8). [More](#travel_freeze_fix) | `0` runs the game's code as shipped: a freeze of up to 0.8 s in many fast travels and save loads. | Safe |

#### `ability_guard`

Patch set that checks the target a Recall or Ultrahand pick hands to the game (1.4.3 main+0x1bd01c4, 1.2.1 main+0x1622bf0, 1.1.0 main+0x16315a0) and drops it for that frame where the game's own code would fault on it: the holder, the actor or its component unreadable, or the word the game's reference writes not writable (`runtime/ov_ability.c`). Every other target goes on unchanged; a target that fails UltraTears' live-actor test is only logged (`ability: target kept although ...`).

**Effect of changing it.** `0` runs the game's code as shipped: the random crash reading `0xffffffffffffffff` during an ability pick can return.

#### `audio_drain_fix`

Patch set that sends the game's audio thread back to its command ring after each list (1.1.0 main+0x7bf0d0, 1.2.1 main+0x883780, 1.4.3 main+0x149244), so it takes every queued list per 5 ms audio frame instead of one (#337).

**Effect of changing it.** `0` runs the game's code as shipped: above about 200 game updates a second the ring fills, and the game's guard (1.2.1 main+0x9bcdc4) switches the sound commands off until the game is restarted once 300 updates in a row find it full. The guard starts over whenever two audio frames fall between two updates, so by the code it fires only while the audio frames come evenly, 5 ms apart: with `audio = none`, or while the audio device takes nothing and the mixer keeps time by its own timer. The guard's count and the switch have not been read in a run. With a device playing the game kept its sound in every run on Linux with PipeWire and 1024-frame device periods, where the frames come in bursts after each period; on Windows the bursts are read from the code (`gap_ns = 0` in `runtime/audren.c`), not measured; a device with periods of 240 frames or less was not tried and may pace as evenly as the timer. The set acts only when more than one list is queued, so below that rate it seldom changes anything. Measured at `fps_limit = 240` (Linux, PipeWire), seconds with sound with `0` and with `1`. On 1.2.1: without a device 6 of 119 and 111 of 119; with a device 111 of 119 and 112 of 119; with the game's stream paused for 5 s from outside (`pw-cli`, not a real device stalling) 4 of 120 (silent from the pause on, also after the device resumed) and 113 of 119; a pause of 2 s silenced the game with `0`, a pause of 1 s did not. On 1.4.3: without a device 3 of 119 and 113 of 120; with a device 111 of 119 with `0`; with the stream paused for 5 s, in 60 s runs, 3 of 59 and 51 of 59; a pause of 2 s with `0`, 4 of 59.

#### `freecam_patch`

Patch set of the hook in the camera component update behind the free camera (`freecam_pad`, `freecam_key`) on game 1.4.3; the *Free camera* row on *Camera › Free camera*. Read at start.

**Effect of changing it.** `1` puts the hook in the camera update: while the free camera is off it runs the game's own load and one compare. `0` runs the game's code as shipped: the combo and the key do nothing and the game gets the combo's buttons.

#### `lightning_fix`

Patch set on 1.1.0, 1.2.1 and 1.4.3 (set `lightning`; 1.4.3 main+0x62b1fc, main+0x62b3d8, main+0x62b51c; 1.2.1 main+0xab8d50, main+0xab9014, main+0xab8f90; 1.1.0 main+0xbddb30, main+0xbddd70, main+0xbdddf4): in a thunderstorm the world manager's lightning update runs once per frame and draws, each update, a random number for each of three fixed chances, 0.013333 for a distant bolt and 0.01 for a near strike and for the environment's lightning flag that near strikes also set (#1287). The set multiplies each chance by the frame ratio, at most 1, so above 30 fps a storm has as much lightning per second as at 30 fps; at 30 fps and below the chances are the game's own. On 1.1.0 the chances are rodata constants and the frame ratio needs one dereference more ([patches-v110.md](patches-v110.md)).

**Effect of changing it.** `0` runs the game's code: the higher the frame rate, the more distant bolts and lightning flags. Counted on 1.4.3 in one storm (205 s, the reporter's save) with a local build that logs each draw that succeeds: distant bolts 22, 52 and 94 to 96 a minute at 30, 60 and 120 fps with `0`, and 26, 27 and 20 to 24 with `1`; the lightning flag 19, 34 and 64 to 80 a minute of the storm's lightning phase with `0`, 12 to 17 with `1`. Near strikes stayed at 14 to 18 per run at every rate with either value. On 1.2.1 counted from screenshots only (no logging build; a storm in Hyrule Field, one screenshot every 0.2 s, each counted bolt checked by eye): 19 screenshots with a distant bolt a minute at 30 fps, about 61 at 120 fps with `0`, 15 with `1`; the same count on 1.4.3 gives 25 to 26, 65 to 68 and 16 to 20.

#### `report_guard`

Patch set on 1.4.3 only: in the model scene's report loop (main+0xa22d8, main+0xa2310) an object whose report handle is negative or whose row index is 0x8000 or more gets coverage 0 for that frame and its handle reset, the path the game takes after every read, instead of reading past the report rows. On valid rows the game's code runs unchanged.

**Effect of changing it.** `0` runs the game's code as shipped: a bad row index reads far past the rows and crashes, the class Weeping of the Empire met while using Ultrahand and aiming.

#### `shutter_fix`

Patch set `shutter` on 1.2.1 and 1.4.3. The speed of the two launchers of Tenbez Shrine (Dungeon034) is scaled by 1 + 0.065 x (1 - frame ratio)^2 (#1215). The factor is 1.0 at 30 fps and below. Every other actor gets its value unchanged.

- 1.4.3 (main+0x25e55d0): the AI node QueryBlackboardGetF32FromActorForOunce scales its value when the actor's shouldUseOunceSpeed flag is set. Only the two launchers set it.
- 1.2.1 (main+0x1f9ad68): the game has neither that node nor the flag. The RomFS overlay sets the two launchers' Speed to 1.0000001 (bits 0x3f800001) in Banc/SmallDungeon/Dungeon034_Static.bcett.byml.zs, without changing the file's size. QueryBlackboardGetF32FromActor scales exactly that value. `0` also leaves the overlay's map out. Needs overlays made by the current installer or `tools/make_romfs_patches.py`; with an older overlay the code is on but no actor carries the mark, so nothing changes.

**Effect of changing it.** `0` runs the game's code: above about 45 fps the ball leaves the launcher too slowly and stays on the rim of the other launcher or falls into the pit. Measured: on dev at 60 fps the ball stuck from the first shots; with the set at 60 and 120 fps it went back and forth as at 30.

#### `travel_freeze_fix`

Patch set `travelfreeze` on 1.2.1 and 1.4.3. Before a fast travel or a save load brings in the new area, the game moves the textures and models in its resource heap together, for at most 800 ms, on the main thread or on one the main thread waits for. It skips this while the heap has fewer than two free blocks, so the first loads of a session seldom have it. The set makes the limit 0 (1.2.1 main+0xad3798, 1.4.3 main+0xd758d8): each phase makes one step, 1 to 11 ms in the runs below, and ends as it does when the time is over.

**Effect of changing it.** `0` runs the game's code: the picture stands still for up to 0.8 s in the loading screen. Measured on 1.2.1 with ZGW and the 6.25 GiB texture heap, two sessions of up to 12 scripted fast travels with each value. With `0` the compaction ran in 16 loads, 14 of them for the full 0.8 s, and in none with `1`. Free memory stays in more pieces with `1` (up to about 540 free blocks, against 14 after a compaction), and once the largest free block was 3 MiB. In the one session of each value that counted them, no resource load had to wait for room or was given up. On 1.4.3 with ZGW and a 4K texture pack, one session of 8 fast travels with each value: with `0` the compaction took 731 and 443 ms and the longest frames were 733 and 445 ms, with `1` it took at most 5 ms and no frame during the travels was over 200 ms. Without a texture pack, 1.4.3 showed no clear freeze from it.

## Native cheats

The port's own cheat switches (`runtime/native_cheats.c`, [cheats-native.md](cheats-native.md)): one patch set per
switch, off unless `totk.ini` or the environment says otherwise, the same rows as the top of the Cheats page. Every one
replaces instructions in the game's code at the offsets named here, so it switches while the game runs and leaves no
memory write of ours behind; a game version whose build carries no sites for a switch greys its row out. The 1.2.1
offsets below are the ones that version's patch table patches.

| Setting | What it does | Effect of changing it | Safety |
| --- | --- | --- | --- |
| `cheat_arrows` (default `0`) | Patch set `native_arrows`, 1.2.1 main+0x15D66C0 (1.4.3 main+0x1B78CD0): the arrow-use code asks the inventory for 0 arrows instead of -1, so a shot takes nothing. | `1` makes every bow shot free; `0` runs the game's own code and arrows are used up again. The switch takes effect at the next shot. | Safe |
| `cheat_health` (default `0`) | Patch set `native_health`, 1.2.1 main+0x64C008 (1.4.3 main+0x4407D0): the health update writes the maximum into the current health each time it runs, so a hit is refilled at the next update. [More](#cheat_health) | `1` keeps the health bar full; `0` runs the game's own update and damage sticks again. | Safe |
| `cheat_durability` (default `0`) | Patch set `native_durability`, 1.2.1 main+0x835F58, main+0x836440 and main+0x1B73A14 (1.4.3 main+0x2829F4, 0x282E58 and 0x21ECA9C): the uses of the equipped weapon, bow and shield, and of what is fused to them, are set to their maximum when the game copies them into the save data, and a shot of a rod that shoots gems costs no energy. [More](#cheat_durability) | `1` stops weapons, bows and shields wearing out while it is on, and an equipped item that is already worn goes back to its full uses; fire still breaks them, as the game's own item destruction path is untouched. | Safe |
| `cheat_stamina` (default `0`) | Patch set `native_stamina`, 1.2.1 main+0x9F1DC4 (1.4.3 main+0x31D398): the drain step copies the value instead of adding it, so the stamina bar does not fall. | `1` keeps the stamina wheel full (sprinting, climbing, swimming, charging); `0` runs the game's own drain. The bar still shows the game's own value, it just never drops. | Safe |
| `cheat_zonai` (default `0`) | Patch set `native_zonai`, 1.2.1 main+0x1A6949C (1.4.3 main+0x20B2A1C): a Zonai device use asks the inventory for 0 devices instead of -1, so placing a device takes nothing. | `1` makes device uses free; `0` runs the game's own code and a use consumes one again. | Safe |
| `cheat_food` (default `0`) | Patch set `native_food`, 1.2.1 main+0x1A6D2C0 and main+0x1A6D3D0 (1.4.3 main+0x20B3ABC and 0x20B3B98): a food use asks for 0 items and always takes the branch that skips the removal. | `1` makes eating free; `0` runs the game's own code and eating consumes the dish. | Safe |
| `cheat_free_shopping` (default `0`) | Patch set `native_shopping`, 1.2.1 main+0x1E8B2A0 (1.4.3 main+0x250767C): the purchase price the shop computes becomes 0. | `1` buys and sells with no rupee cost (the amount paid is 0); `0` runs the game's own price. | Safe |
| `cheat_battery` (default `0`) | Patch set `native_battery`, 1.2.1 main+0xB96074 and main+0xB960EC (1.4.3 main+0x78251C and 0x782568): the battery store keeps the full charge instead of the drained one. | `1` keeps the Zonai battery from being spent (devices and vehicles stay powered); `0` runs the game's own drain. | Safe |
| `cheat_damage` (default `1`) | Patch set `damage_dealt`, 1.2.1 main+0x9FA178 (1.4.3 main+0x335CA4): the attack multiplier of Link's status effects is multiplied by this number as it is stored. | `0.1`-`100` times the damage Link deals, on top of attack meals and armour bonuses; `1` (and `0`, the old "off") is the game's own. | Safe |
| `cheat_timestop` (default `0`) | Patch set `native_timestop`, 1.2.1 main+0xB3920C (1.4.3 main+0x68C15C): the clock's delta read becomes a zero, so the world clock stands still. | `1` stops time: the world's clock and the events timed by it do not advance; `0` runs the game's own clock. | Caution |
| `cheat_fall_damage` (default `0`) | Patch set `native_fall_damage`, 1.2.1 main+0x9E442C: the fall check always takes the branch that skips the damage and the landing reaction. | `1` makes falls harmless (`cbnz` becomes `b`); `0` runs the game's own check. | Safe |
| `cheat_stealth` (default `0`) | Patch set `native_stealth`, 1.2.1 main+0x695E28 and main+0x699360: the noise/stealth factor becomes `0.0` at the two places it is computed. | `1` keeps enemies from noticing you; `0` runs the game's own factor. | Safe |
| `cheat_amiibo` (default `0`) | Patch set `native_amiibo`, 1.2.1 main+0x194C8EC (1.4.3 main+0x1F87E4C): the scan handler ignores the game-data flag of an amiibo already used today, so the same amiibo can be scanned again; the scan cooldown timer still applies. Also a row on the Amiibo tab. | `1` lets each amiibo drop items more than once a day; `0` keeps the daily limit. | Safe |
| `cheat_amiibo_drops` (default `0`) | Patch sets `native_amiibo_rare_1` and `native_amiibo_rare_2`, 1.2.1 main+0x194DA64, main+0x194E17C and main+0x1950B60 (1.4.3 main+0x1F88F14, 0x1F898B4 and 0x1F8B954): `1` takes the GreatHit branch of the drop roll on every scan; `2` also makes the GreatHit pick accept only paraglider fabrics (pouch category `Parasail`), through the drop tier the picker stores at patch page +96. Also a selector on the Amiibo tab. | `0` the game's roll (GreatHitRate1st 20 %, raised after misses); `1` every scan gives its rare drop; `2` the rare drop is a fabric not owned yet, and an amiibo whose fabric is owned gives its large (BigHit) drop instead. | Safe |
| `cheat_pickup` (default `0`) | Patch sets `native_pickup_2`, `native_pickup_4` and `native_pickup_8`, 1.2.1 main+0x162A408: the pickup count argument becomes 2, 4 or 8. | `2`/`4`/`8` picks up several of an item at once; `0` runs the game's own count. The value is a selector in the Cheats tab. | Safe |
| `cheat_horse_stamina` (default `0`) | Patch set `native_horse_stamina`, 1.2.1 main+0x1CADA90 (1.4.3 main+0x233765C): horse spur countdown becomes `nop`. | `1` keeps horse spurs full; `0` restores normal drain. | Safe |
| `cheat_temperature` (default `0`) | Patch set `native_temperature`, 1.2.1 main+0xB7D13C and 0xB7D208: hot/cold checks return 0. | `1` keeps Link comfortable in extreme heat and cold; `0` restores weather effects. | Safe |
| `cheat_gloom` (default `0`) | Patch set `native_gloom`, 1.2.1 main+0x64C7A8 and 0x64C92C: gloom damage becomes 0. | `1` prevents gloom from reducing maximum hearts; `0` restores gloom damage. | Safe |
| `cheat_sage_cd` (default `0`) | Patch set `native_sage_cd`, 1.2.1 main+0xBAA738 and 0xDAB18C: companion cooldown check always passes. | `1` removes Sage ability cooldowns; `0` restores normal cooldowns. | Safe |
| `cheat_weapon_charge` (default `0`) | Patch set `native_weapon_charge`, 1.2.1 main+0x15D7A0C (1.4.3 main+0x1B7A48C): weapon charge step becomes 3.0. | `1` speeds up charged melee attacks; `0` restores normal charge speed. | Safe |
| `cheat_bow_charge` (default `0`) | Patch set `native_bow_charge`, 1.2.1 main+0x1D2F89C: bow charge step becomes 2.5. | `1` speeds up bow draw; `0` restores normal draw speed. | Safe |
| `cheat_quickfire` (default `0`) | Patch set `native_quickfire`, 1.2.1 main+0x1D2FE5C: bow shot cooldown stored as zero. | `1` removes delay between bow shots; `0` restores normal fire rate. | Safe |
| `cheat_sword_beam` (default `0`) | Patch set `native_sword_beam`, 1.2.1 main+0x1E36238: Master Sword beam damage becomes 2.0. | `1` doubles Master Sword beam damage; `0` restores default beam damage. | Safe |
| `cheat_no_slip` (default `0`) | Patch set `native_no_slip`, 1.2.1 main+0x1D57248: climbing slip flag becomes 0. | `1` stops slipping in rain or on wet surfaces; `0` restores normal slipping. | Safe |
| `cheat_dive_boost` (default `0`) | Patch set `native_dive_boost`, 1.2.1 main+0x1D64AA8: dive velocity step becomes 3.0. | `1` speeds up skydiving; `0` restores default dive speed. | Safe |
| `cheat_jump_higher` (default `0`) | Patch set `native_jump_higher`, 1.2.1 main+0x107EA8C: jump velocity becomes 2.5. | `1` increases jump height; `0` restores normal jump height. | Safe |
| `cheat_always_run` (default `0`) | Patch set `native_always_run`, 1.2.1 main+0x1D6AEF0: default gait flag becomes 1. | `1` makes Link run by default; `0` restores walking default. | Safe |
| `cheat_zonai_duration` (default `0`) | Patch set `native_zonai_duration`, 1.2.1 main+0x118E5CC: device life timer delta becomes 0.0. | `1` prevents Zonai devices from blinking and despawning; `0` restores normal duration. | Safe |
| `cheat_buff_timer` (default `0`) | Patch set `native_buff_timer`, 1.2.1 main+0x9E3B7C: buff timer reloaded from max each pass. | `1` keeps meal/elixir buffs active; `0` lets buffs count down normally. | Safe |
| `cheat_free_upgrades` (default `0`) | Patch set `native_free_upgrades`, 7 sites in 1.2.1 main: upgrade material requirements ignored. | `1` makes armor and horse upgrades free of materials; `0` restores requirements. | Safe |
| `cheat_show_shrines` (default `0`) | Patch set `native_show_shrines`, 1.2.1 main+0xEC206C and 0xD23F60: discovery checks return 1. | `1` shows all shrines and caves on the map; `0` shows only discovered ones. | Safe |
| `cheat_show_koroks` (default `0`) | Patch set `native_show_koroks`, 1.2.1 main+0xD25670: always takes Korok display branch. | `1` shows all Korok seeds when zoomed in; `0` shows only found Koroks. | Safe |
| `cheat_zonai_limit` (default `0`) | Patch set `native_zonai_limit`, 1.2.1 main+0xC6A3CC: spawn-limit check becomes 1. | `1` removes the 21-device world spawn cap; `0` restores the cap. | Caution |
| `cheat_blood_moon` (default `0`) | Patch set `native_blood_moon`, 1.2.1 main+0x280A5D8: blood moon timer becomes -1.0. | `1` triggers a Blood Moon on the next check; turn back to `0` afterwards. | Caution |
| `cheat_shield_surf` (default `0`) | Patch set `native_shield_surf`, 1.2.1 main+0x1D81A68 (1.4.3 main+0x240CBF8): the shield-surf friction multiplier is stored as 0.0. | `1` lets shield surfing keep its speed on any shield; `0` restores normal friction. | Safe |
| `cheat_mask` (default `0`) | Patch set `native_mask`, 1.2.1 main+0xAD9AD4 and 0xAD9ADC (1.4.3 main+0x48ED64 and 0x48ED6C): every mask an enemy honours counts as worn in its `IsMaskTarget` check. | `1` makes monsters that fall for Majora's Mask leave you alone until you hit them; `0` restores normal aggression. Bosses are unaffected. | Safe |
| `cheat_animals` (default `0`) | Changes the game's loaded filter table, no patch set: Link and the sages leave the three `PerceptionFilterPrey` rows of `SubLayerHitMaskSensorCollection` and the same animals' sight, hearing and intuition (`runtime/animals_calm.c`). | `1` keeps wildlife, farm animals and dogs from noticing you, so nothing runs away until it is hit or scared by fire or a blast; `0` puts everything back. Bears, wolves, horses, cuccos and monsters are unaffected. | Safe |
| `cheat_fairies` (default `0`) | Patch set `native_fairies`, 1.2.1 main+0x1701718 (1.4.3 main+0x1CD7FD0): the call that takes a used fairy out of the pouch becomes `nop`. | `1`: a fairy that saves Link stays in the pouch; `0`: it is used up. | Safe |
| `cheat_no_fairy` (default `0`) | Patch set `native_no_fairy`, 1.2.1 main+0xE48134 (1.4.3 main+0x1D0BF34): the test for a fairy that can help always says no. | `1`: Link is defeated at zero hearts even with fairies, which stay in the pouch; `0`: a fairy saves him. | Safe |
| `cheat_arrow_materials` (default `0`) | Patch set `native_arrow_materials`, 1.2.1 main+0x1736C68, main+0x17370B4, main+0x16CE76C and main+0x16CE8DC (1.4.3 main+0x1D1FA58, main+0x1D1FFD4 and main+0x1C95A2C): the call that takes the material as it goes on the arrow does not run, and the calls that give it back when it comes off unused skip that same one. | `1`: materials put on arrows are not used up, also with `auto_attach`; at least one must be in the pouch; `0`: one per arrow. | Safe |
| `cheat_attack_speed` (default `0`) | Patch sets `native_attack_speed_1_5` and `native_attack_speed_2`, 1.2.1 main+0x62E868 (1.4.3 main+0x41CA28). | `1.5` or `2` multiplies melee attack speed; `0` restores normal speed. | Safe |
| `cheat_day_length` (default `0`) | Patch set `native_day_length`, 1.2.1 main+0xB3920C (1.4.3 main+0x68C15C): the clock's step, which follows the frame time, times the float at +0x100 of the patch page (runtime/native_cheats.c). | `2`/`3`/`4` makes days that many times longer; `1/2`, `1/5`, `1/10` and `1/30` make them that much shorter, so at `1/30` a day passes in 48 seconds; `0` restores the normal day. | Caution |
| `cheat_climb_speed` | A name of 1.8.0 and older, read as `speed_climb = 2.5` (`migrate_speeds` in runtime/cfg.c). | Use the new name. | Safe |
| `cheat_swim_speed` | A name of 1.8.0 and older, read as `speed_swim = 3` (`migrate_speeds` in runtime/cfg.c). | Use the new name. | Safe |
| `cheat_glider` | A name of 1.8.0 and older, read as `speed_glider`: `1.5`, `2` and `3` were the length of a step, so `4.3`, `5.7` and `8.6` times the speed (`migrate_speeds` in runtime/cfg.c). | Use the new name. | Safe |
| `speed_run` (default `1`) | runtime/movement.c, patch set `move_speed`: the factor Link's animations play at, and with it the way they carry him, 1.2.1 main+0x65AFB0 and 0x65B084 (1.4.3 main+0x47F4C0 and 0x47F57C), while he sprints. | `0.25`-`5` times the game's speed; `1` runs the game's own code. | Safe |
| `speed_walk` (default `1`) | runtime/movement.c, patch set `move_speed`: the factor Link's animations play at, and with it the way they carry him, 1.2.1 main+0x65AFB0 and 0x65B084 (1.4.3 main+0x47F4C0 and 0x47F57C), while he moves on foot without sprinting. | `0.25`-`5` times the game's speed; `1` runs the game's own code. | Safe |
| `speed_climb` (default `1`) | runtime/movement.c, patch set `move_speed`: the factor Link's animations play at, and with it the way they carry him, 1.2.1 main+0x65AFB0 and 0x65B084 (1.4.3 main+0x47F4C0 and 0x47F57C), on walls and ladders. Up to 1.8.0 this was `cheat_climb_speed`; its `1` in an older `totk.ini` is read as `2.5`, what it did. | `0.25`-`5` times the game's speed; `1` runs the game's own code. | Safe |
| `speed_swim` (default `1`) | runtime/movement.c, patch set `move_speed`: the factor Link's animations play at, and with it the way they carry him, 1.2.1 main+0x65AFB0 and 0x65B084 (1.4.3 main+0x47F4C0 and 0x47F57C), in the water; the factor of swimming itself, main+0x171E910 (main+0x1CFCFE0); and the way the swim dash carries him in a step, main+0x1D87224 (main+0x2412B90), while its animation keeps the game's rate. An older `cheat_swim_speed = 1` is read as `3`. | `0.25`-`5` times the game's speed; `1` runs the game's own code. | Safe |
| `speed_glider` (default `1`) | runtime/movement.c, patch set `move_speed`: the speed the paraglider goes for, how fast it gets there, and its limit, 1.2.1 main+0x1D6EDE0 and 0x1D6EE08 (1.4.3 main+0x23F9F94 and 0x23F9FBC). | `0.25`-`10` times the game's speed; `1` runs the game's own code. | Safe |
| `stamina_drain` (default `1`) | runtime/movement.c, patch set `stamina_cost`: every cost of an action, per second and at once, 1.2.1 main+0x1623BC4 and 0x1623CB0 (1.4.3 main+0x1BD10A0 and 0x1BD1154). | `0`-`5` times the game's cost; `0` makes every action free. Nothing to change while `cheat_stamina = 1`. | Safe |
| `stamina_recovery` (default `1`) | runtime/movement.c, patch set `stamina_cost`: what the wheel refills in a step, 1.2.1 main+0x9F1CA8 (1.4.3 main+0x31D2C8). | `0`-`5` times the game's refill; at `0` the wheel does not fill up again. | Safe |
| `stamina_free_sprint` (default `0`) | runtime/movement.c, patch set `stamina_cost`: the same costs, told apart by the behaviour node that asks for them. | `1` makes sprinting free; the other actions still cost stamina. | Safe |
| `stamina_free_glide` (default `0`) | runtime/movement.c, patch set `stamina_cost`: the same costs, told apart by the behaviour node that asks for them. | `1` makes gliding free; the other actions still cost stamina. | Safe |
| `stamina_free_climb` (default `0`) | runtime/movement.c, patch set `stamina_cost`: the same costs, told apart by the behaviour node that asks for them. | `1` makes climbing free; the other actions still cost stamina. | Safe |
| `stamina_free_swim` (default `0`) | runtime/movement.c, patch set `stamina_cost`: the same costs, told apart by the behaviour node that asks for them. | `1` makes swimming free; the other actions still cost stamina. | Safe |
| `moon_jump` (default `off`) | runtime/movement.c, patch set `move_speed`: the vertical part of the velocity of Link's physics controller, once a step while the button is held. | `x`, `y`, `b`, `l`, `r`, `zl`, `zr`, `lclick` or `rclick` is the button to hold; it keeps its own action. | Safe |
| `moon_jump_speed` (default `10`) | runtime/movement.c: the speed `moon_jump` lifts Link at. | `1`-`50` metres per second. | Safe |
| `gravity_link` (default `1`) | runtime/movement.c, patch set `move_speed`: the gravity scale of Link's physics controller, as ExecutePhysicsSetCharacterGravityScale sets it. Multiplies what the game itself sets. | `0`-`5` times the game's gravity. | Safe |
| `gravity_world` (default `1`) | runtime/movement.c, patch set `move_speed`: the physics system's master gravity scale, the one TriggerSetGravityMasterScale lowers in the Water Temple. | `0`-`5` times the game's gravity, for every actor. Below `1` the game also gives Link his low gravity moves. | Safe |
| `glider_float` (default `0`) | runtime/movement.c, patch set `move_speed`: Link's gravity scale is zero while he glides. | `1` keeps the paraglider at its height. | Safe |
| `link_size` (default `1`) | runtime/movement.c, patch set `move_speed`: the scale of Link's actor, set by the function OneShotChangeScale calls, 1.2.1 main+0xE4D1F4 (1.4.3 main+0x2AF599C). | `0.2`-`5` times his size. | Safe |
| `damage_taken` (default `1`) | Patch set `player_life` (runtime/player_cheats.c), 1.2.1 main+0x64B490 (1.4.3 main+0x4403A0): the damage of the frame is multiplied before Link's life component takes it. Parts under a quarter heart add up over hits. | `0`-`10` times the damage Link takes; at `0` hits still knock him back. | Safe |
| `health_regen` (default `0`) | runtime/player_cheats.c, the same site: out of combat, Link's life grows by this many quarter hearts a second of play. | `0` off, up to `40`; hearts broken by gloom stay broken. | Safe |
| `health_regen_delay` (default `5`) | runtime/player_cheats.c: how many seconds after the last hit on Link or on an enemy `health_regen` starts. | `0`-`60`. | Safe |
| `drop_copies` (default `0`) | Patch set `player_drop`, 1.2.1 main+0xCD74E8, 0x1A66454, 0x1A66D4C and 0x1A674E0 (1.4.3 main+0x8998DC, 0x20A57F4, 0x20A6190 and 0x20A69BC): when you drop the materials Link holds, or a weapon, bow or shield from the inventory, the actor spawner makes this many more in front of him. Copied gear is new, with the same material fused to it and without its bonus. | `0`-`20`. | Safe |
| `world_time` (default `game`) | runtime/world_env.c: the world manager's setTime (1.2.1 main+0x1B576E4, 1.4.3 main+0x21CD794), the setter of the game's ExecuteWmSetTime node, once per change or new world; patch set `world_time_hold` (the clock step's load at 1.2.1 main+0xB3920C, 1.4.3 main+0x68C15C, becomes `fmov s8/s9, wzr`) while the value is not `game`. | `0`-`23` sets that hour and holds it; `hold` stops the clock where it is; `game` lets it run. | Safe |
| `world_time_min` (default `0`) | runtime/world_env.c: the minutes added to the hour of `world_time` in the same setTime call. | `0`-`59`, only with an hour picked. | Safe |
| `world_weather` (default `game`) | runtime/world_env.c: setWeather (1.2.1 main+0x1E0D604, 1.4.3 main+0x21D0798), the setter of OneShotWmSetWeatherForFlowchart, asked again once a second; resetWeather (1.2.1 main+0x1E0D714, 1.4.3 main+0x21D0814) on `game`. | `clear`, `cloudy`, `rain`, `heavy_rain`, `snow`, `heavy_snow`, `thunderstorm`, `thunder_rain` or `sunshower` holds that weather everywhere; `game` hands it back to the forecast. | Safe |
| `world_climate` (default `game`) | runtime/world_env.c: setClimate (1.2.1 main+0x1E08B98, 1.4.3 main+0x21D06DC), the setter of OneShotWmSetClimateForFlowchart, asked again once a second; resetClimate (1.2.1 main+0x1E08BF8, 1.4.3 main+0x21D0730) on `game`. | A region's name gives the whole world its climate: temperature, wind, sky and weather chances. Cold and heat hurt as they do there. `dark_woods` turns the sky black, day and night: the game gives that climate its AlwaysDarkness palette (exposure 0, no sun, black fog) at every hour. | Caution |
| `world_clouds` (default `0`) | runtime/world_env.c: setCloudShape (1.2.1 main+0x1E09908, 1.4.3 main+0x21CD858), the setter of ExecuteWmSetCloudShape, at every pad read, since the request holds for one frame. | `1`-`20` picks another pattern the clouds are made from. | Safe |
| `world_blood_sky` (default `0`) | runtime/world_env.c: setBloodyMoonRate (1.2.1 main+0x1E0889C, 1.4.3 main+0x21CFD94), the setter of the cutscene node ExecuteWmSetBloodyMoonTransitionForTimeline; resetBloodyMoonRate (1.2.1 main+0x1E088FC, 1.4.3 main+0x21CFDE8) at `0`. | `1`-`100` blends that share of the Blood Moon's sky palette in; the Blood Moon event, its respawn and cutscene, do not start. | Safe |
| `spawn_count` (default `1`) | runtime/spawner.c: how many actors one spawn of the Cheats page's Spawn group makes, in rows of ten ([spawner.md](spawner.md)). | `1`-`100`. | Safe |
| `spawn_distance` (default `4`) | runtime/spawner.c: how far in front of Link or the free camera spawned actors appear, in metres. | `1`-`30`. | Safe |
| `random_enemies`, `random_bosses`, `random_items`, `random_weapons`, `random_sizes` (default `0`) | runtime/randomizer.c: at start, the overworld's placement files get other actors, contents and sizes ([randomizer.md](randomizer.md)). | `1` on, from the next start. The save remembers what was defeated or picked up. | Caution |
| `random_seed` (default `1`) | runtime/randomizer.c: the number the changes are drawn from. | `0`-`999999`; the same number gives the same world. | Safe |
| `spawn_size` (default `100`) | runtime/spawner.c: the size of spawned actors, in percent of their own. | `10`-`1000`. Extreme sizes can move oddly. | Safe |
| `spawn_place` (default `link`) | runtime/spawner.c start_job: where spawned actors appear. | `link` in front of Link, `camera` in front of the free camera, `spot` at `spawn_spot`. | Safe |
| `spawn_spot` (default `0 0 0`) | runtime/spawner.c start_job: the coordinates for `spawn_place = spot`. | East, north and height as the game's map shows them. | Safe |
| `spawn_offset_right`, `spawn_offset_up`, `spawn_offset_forward` (default `0`) | runtime/spawner.c start_job: shifts the place, in metres; at coordinates east, up and north. | `-100`-`100`. | Safe |
| `spawn_health` (default `0`) | runtime/spawner.c keep_health: the life written into a spawned actor. | `1`-`99999`; `0` leaves the actor's own. | Safe |
| `anim_key` (default `none`) | runtime/input.c: the key that plays the favorite animation or stops the one that plays ([poses.md](poses.md)). | A key name as for the other port hotkeys; `none` for none. | Safe |
| `anim_pad` (default `none`) | runtime/input.c: the gamepad combo that does the same. | `none`, `l+r+north` or `zl+zr+north`. | Safe |
| `spawn_again_key` (default `insert`) | runtime/input.c: the key that spawns the last setup again in play. | A key name as for the other port hotkeys; `none` for none. | Safe |
| `spawn_again_pad` (default `none`) | runtime/input.c: the gamepad combo that spawns the last setup again in play. | `none`, `l+r+north` or `zl+zr+north`. | Safe |
| `world_time_hold` (default `0`) | Patch set `world_time_hold`, switched by runtime/world_env.c while `world_time` is not `game` (the Time stop and Day length sets of the same site are off meanwhile). | The world code switches this set itself, so a value here is replaced. | Unknown |

#### `cheat_health`

Patch set `native_health`, 1.2.1 main+0x64C008 (1.4.3 main+0x4407D0): the health update writes the maximum into the current health each time it runs, so a hit is refilled at the next update.

**Effect of changing it.** `1` keeps the health bar full; `0` runs the game's own update and damage sticks again. It is not invincibility: the damage still lands, the bar is refilled after it.

#### `cheat_durability`

Patch set `native_durability`, 1.2.1 main+0x835F58, main+0x836440 and main+0x1B73A14 (1.4.3 main+0x2829F4, 0x282E58 and 0x21ECA9C): the uses of the equipped weapon, bow and shield, and of what is fused to them, are set to their maximum when the game copies them into the save data, and a shot of a rod that shoots gems costs no energy.

**Effect of changing it.** `1` stops weapons, bows and shields wearing out while it is on, and an equipped item that is already worn goes back to its full uses; fire still breaks them, as the game's own item destruction path is untouched. The extra uses a fuse adds still wear off first, as without the cheat; the item's own uses then stay full. `0` runs the game's own code: items wear again, from the uses they have then.

## DualSense

Options for a PlayStation 5 DualSense controller over USB or Bluetooth (`runtime/input.c`). All are off or untouched by default and have no effect on Xbox, Switch or other controllers. Game audio is never routed to the controller speaker.

| Setting | What it does | Effect of changing it | Safety |
| --- | --- | --- | --- |
| `dualsense_triggers` (default `0`) | `1` enables DualSense adaptive trigger resistance via `SDL_SendGamepadEffect`: bow-draw section resistance on ZR (R2) and lighter continuous resistance on ZL (L2) whenever those triggers are pressed (not gated on equipped gear). Resistance clears while the F1 menu or text entry is open. | Applies at once; `0` clears both trigger motors. No effect on non-DualSense controllers. | Safe |
| `dualsense_trigger_strength` (default `70`) | Scales DualSense adaptive trigger force from `0` to `100` percent (`0` disables resistance). | Applies at once while `dualsense_triggers = 1`. | Safe |
| `dualsense_led` (default `default`) | Sets the DualSense lightbar via `SDL_SetGamepadLED`: `default` leaves the controller LED untouched, `off` sets RGB `(0, 0, 0)`, and `green`, `blue`, `gold` or `crimson` sets that colour. | Applies at once on a connected DualSense; no effect on other controllers. | Safe |
