# Running and observing the game as an agent

How an agent runs a build into gameplay without a person at the controls, captures what the game shows, and reads the
results without flooding its context. Setting names and file formats live in [settings.md](../settings.md) and
[controls.md](../controls.md); this page says which to use when. How to judge a performance change:
[pr-review-kit/02-performance.md](../pr-review-kit/02-performance.md).

## Before the first run

- **A build dir per change.** Build into its own folder (`tools/build_game.py --out build/<ver>-<name>`) so a
  comparison has two exes side by side. After every build check the exe's modification time: a failed link leaves the
  old `totk.exe` in place and you test old code.
- **Prepared shaders in that folder.** `tools/prepare_shaders.py build/<dir> --version <ver>` ([building.md](../building.md)
  step 6). Without it the game compiles shaders during play, and every timing and every "a draw is missing" shot of the
  first minutes says nothing about your change. Shader and pipeline caches are not copied between build folders.
- **The same `totk.ini` on both sides** of any comparison. A folder without one runs at the defaults; check the log's
  `resolution:` line of each run before comparing them.
- **Saves.** `tools/run_game.py` copies the profile `build/profile`, swaps in a save from `build/save-backup/<name>/`
  and deletes the copy afterwards, so the real profile is never written. To make a backup, copy the user folder from
  `build/profile/save/` into `build/save-backup/<name>/`. Pick a save that starts where the change acts.

## Running

```powershell
.venv\Scripts\python tools\run_game.py build\<dir> --save <name> --seconds 30 [--script <input.txt>] [--shot out.png] [--env KEY=VALUE] [--quiet] [--tag <name>]
```

- `--seconds` is game time since the world loaded (the log line `frame step: world clock starts` marks the start), at
  any frame rate. Measure and script by game time; a frame count at another fps is another scene.
- `--script` replays input ([controls.md](../controls.md), "Scripted input"). A new script starts with every line of
  `tools/input/load_save.txt`, which loads the first save from the title: A every 2.5 s until the load ends, because a
  slow boot eats presses and a run left on a title dialog shows nothing. Its timed line stops those presses when the
  world clock starts; a script without a timed line would carry them into the world. `TOTK_INPUT_RECORD` turns a person's play into
  a script; ask the user to record the repro rather than guessing the button sequence.
- To look at one exact place, put Link and the free camera there by coordinates with the script lines `TELEPORT` and
  `CAMERA` (controls.md, "Scripted input") instead of flying or walking there: the result is the same view in every
  run, also with other games running on the machine.
- Stick lines take raw axis values from -32767 to 32767 (`runtime/input.c`, script parser): `LSTICK 0 1` is a
  deflection too small to move. Positive y on the left stick walks forward, away from the camera. To see the player
  character from the front, walk toward the camera for a moment: `@4500 LSTICK 0 -32767 200` turns the character to face the
  camera with one step, and 400 ms brings it close to the lens. Without input the camera shows its back.
  To orbit the camera instead, hold the right stick: at full deflection it turns about 90 degrees per 600 ms, so
  `@4500 RSTICK 32767 0 1000` swings it 180 degrees to the character's front without moving the character (1500 ms is
  about 270). Measured in the Gerudo desert save of the cel-shading tests; the rate is the game's default camera speed.
- Timed lines (`@<ms>`) run on the world clock, which stops while a menu is open: in the inventory a timed `RSTICK`
  line does not rotate the character view. Turn the character in the world before opening the menu (`@4500 PLUS 100`
  opens the inventory).
- `--env TOTK_TEST_AMIIBO=<dump.bin>` taps that amiibo when the game searches for one and the reader is empty, at most
  `TOTK_TEST_AMIIBO_TAPS` times (default 1); auto-remove (on by default) takes it off again after 2.5 s. Set the count
  to the scans the script makes: after a refused scan the game searches again on its own, and an unlimited tap would
  scan every 2.5 s (runtime/amiibo.c `test_amiibo_tap`).
- `--shot` saves the last frame and builds pipelines synchronously: use it for pictures, never for timing.
- `--quiet` waits until no other `totk.exe` or `ninja.exe` runs. Every timing you report comes from a `--quiet` run.
- The log goes to `<dir>\logs\<tag>.log`; the tool prints `<log>: rc=<code>`.

Run one game at a time for timings, memory and flicker: two instances share the GPU's memory and the CPU, and both runs'
numbers are void. A check of what a feature does can run beside another one.

Running `totk.exe` yourself: set `TOTK_ASSUME_FOCUS=1` (an unfocused window otherwise pauses the game),
`TOTK_INPUT=none` (the user's keyboard and pad stay out) and `TOTK_BACKGROUND_WINDOW=1`. Stop only the process you
started, by PID: `taskkill /IM totk.exe` also closes the user's game.

**Check that the run reached the world** before trusting it: the world clock line is in the log and the shot shows the
scene you expected. Title menus on a slow boot eat presses, and runs of one script drift apart after 10-15 game seconds
(enemy AI, physics, weather). Two runs are comparable only when shots at the same game second show the same scene.

## Observing

| You need | Use |
|---|---|
| pictures over a time span | `TOTK_SHOTS=w<lo>-<hi>:<step>` (world seconds) and `TOTK_SHOTS_DIR`; 480x270 by default |
| the frames around a hitch or a one-frame glitch | `TOTK_FLIGHT=1`: keeps the last 600 frames with timings and thumbnails, dumps on F8, on a frame over `TOTK_FLIGHT_SPIKE_MS` or at `TOTK_FLIGHT_AT=<frame>`, and writes the frames without pictures to `<start>-crash` when the game crashes (empty when the run was killed); `python tools/flight_view.py <dump dir>` lists the worst frames and writes a contact sheet |
| every render pass of one frame | `TOTK_DUMP=<frame>` (or `w<ms>`: the first frame at that world-clock time, which a scripted run reaches at another frame number each time; `TOTK_DUMP_LOG` takes the same form and then logs each frame's world time) and `TOTK_DUMP_DIR`: a PNG per pass target plus `passes.txt` (draws, bound textures with swizzles, storage buffers, copies, clears) and `images.txt`; `TOTK_DUMP_BUF` adds a guest buffer |
| Vulkan misuse | `TOTK_VK_VALIDATION=1` (needs the Vulkan SDK), run into the world; compare the message kinds with a run without your change. The layer caps repeats, so counts are not totals |
| which pass the GPU was in at a device lost | the `vk: pass marks` lines; on by default on AMD, `TOTK_PASS_CRUMBS=1` elsewhere |
| which object held the address of a GPU memory fault | `TOTK_ADDR_REPORT=1` (off by default: it slows recording, on AMD's Windows driver more and more over a session); the `vk: fault address` lines after the device lost |
| a crash | the crash report at the end of the log: exception, guest and host addresses, registers |
| what a player saw, from their machine | their problem report zip (Ctrl+F8, `runtime/problem_report.c`, [tester-guide.md](../tester-guide.md#save-a-problem-report)): `video.avi` (MJPEG, the last 20 s at 15 fps; extract frames with `ffmpeg -i video.avi -vf fps=5 f%03d.png`), `frametimes.tsv` and `inputs.tsv` on the same clock as `video_frames.tsv` (ms before the report), `report.txt` with the player position, mods and settings, and the log |
| a run on a large card that acts like a small one | `TOTK_VRAM_LIMIT_MIB=<MiB>` |

Frame dumps: a draw's argument lines come before its pass header. Pass numbers shift between runs, so find a pass by
its draw count or its targets, not by its number. RenderDoc cannot capture this renderer ([controls.md](../controls.md),
"RenderDoc capture").

## Measuring

| What | How |
|---|---|
| Mean FPS, 1% low and stutter counts for each logged 60-second period and exit remainder | Run `python tools/perf_summary.py --frametime before.log after.log` on comparable runs. Each row covers its own period, which can include loading. |
| fps, worst frame, render-thread waits, GPU busy time, VRAM, `bound: gpu\|cpu\|pace` | `--env TOTK_TRACE=perf,sched`, then `python tools\perf_summary.py <log> <lo> <hi>` |
| how long each in-game loading screen takes (save load, fast travel, shrine, respawn) | the `load <n>:` lines (`runtime/loadtime.c`): seconds from the loading fade's opening to the HUD's return, frames presented, RomFS files and bytes read and host zstd time in that span; each also goes to `<profile>/loading-screens.txt`. For the same load each run, `--env TOTK_MAP_TRAVEL_TEST=<x>,<z>` travels there 10 s after Link stands in the world (`runtime/map_travel.c` travel_test) |
| rendering cost during loads | Compare the same trip with and without `--env TOTK_LOADING_FPS=60`. This experimental cap only lowers the frame limit while the loading fade is visible. Values below 30 leave pacing unchanged. The timer excludes the HUD confirmation period from all counters. |
| how long each part of the start takes | `--env TOTK_LOG_TIME=1`: every `[host]` line starts with `+<seconds>` since the first log line (the config read); the gaps between lines are the phases. Off by default, because the log parsers in `tools/` expect the plain `[host] ` prefix |
| slow frames | count the `perf: slow frame` lines; each names what the render thread was blocked on (pipeline, translation, texture, fence, pacing) |
| the frame's critical path, by thread and state | `TOTK_CRIT=w<lo>-<hi>` and `TOTK_CRIT_OUT=<absolute path>` with `sched` tracing, then `python tools\crit_path.py <file>` |
| where GPU time goes, by render pass and dispatch | `TOTK_PASS_TIMES=w<lo>-<hi>`; the `vk: pass times` lines once the world clock passes `<hi>`, the costliest kinds first |
| what each of our effects costs on the GPU | `perf_overlay = pipeline` in `totk.ini`; the `vk_prof: at exit` lines list every active scope's average and peak in milliseconds when the run ends |
| where CPU time goes | `TOTK_PROFILE=<path>` and `TOTK_PROFILE_FRAMES=w<lo>-<hi>`, then `python tools\prof_report.py <profile> <totk.map>`; `TOTK_PROFILE_RENDER=1` samples the render thread with call chains |
| a switch on a static scene | a setting set to `ab` with `TOTK_AB=<seconds>` alternates the two sides in blocks of game time; `python tools\ab_summary.py <log> --skip <seconds>`. On a moving scene compare whole runs instead |

A single run proves little: runs of one script on one build spread by a third in their 1% lows. Compare medians of at
least two whole runs per side, on a quiet machine.

## Comparing a build with a baseline

`python tools\scene_check.py` runs a fixed set of scenes from a JSON file and compares pictures, frame time and log with
stored runs of an unchanged build (Windows only). `record` measures how much unchanged runs differ, `check` runs each
scene once: exit 1 is a failure, exit 2 means pictures and log pass but the machine was not quiet enough to judge the
frame time. The scene file and the store hold game content, so they stay outside the repository. The top of the script
describes the scene file. A scene needs a view that is the same in every run, so a fight does not work: record refuses a
baseline whose runs differ too much.

## Probes

Each probe is a mode of `totk.exe`, run from the build folder; `totk.exe --help` lists them with what each
covers (`runtime/cmdline.c`). `--selftest` needs no game files. `--probe-kernel`, `--probe-vkexec`, `--probe-nvn-tex` and
`--probe-shader` cover most runtime changes and run in seconds: run them before any game run.

## Reading output without filling the context

- Game logs run to megabytes. `grep` the lines you need, `tail` the end, pipe `perf_summary.py` through `grep SUMMARY`.
- Generated C runs to hundreds of thousands of lines per file. `grep -n` the function, then print its line range.
- Look at screenshots downscaled: paste several into one 1280x720 grid and read the grid once. Write down what it shows
  instead of opening it again.
- Send long builds and runs to the background with their output in a file; read the last lines when they end.
- Keep a notes file in the build folder from the first finding: what is ruled out, the leading hypothesis, the next
  step, temporary debug edits with file and line. A fresh session continues from it.
