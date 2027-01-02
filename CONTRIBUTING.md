# Contributing

## The one hard rule

Nothing that came out of the game goes into the repository: no game files, keys, extracted data, recompiled C, compiled binaries, shaders, shader caches, fonts, audio or movies. Not in commits, not in issues, not in pull requests. Only information about the game goes in: addresses, hashes, patch code we wrote, shader and bind-state identifiers.

Two checks enforce this:

- CI runs `tools/check_content.py` on every push and pull request.
- The same check runs before each local commit once you enable the hook:

  ```sh
  git config core.hooksPath .githooks
  ```

A failing check is never bypassed with `--no-verify`. If it flags a file by mistake, change the check in a separate pull request and say why.

Links to game files, keys or firmware in issues or pull requests get the issue closed and the content removed.

## Code from other projects

Code may be copied only from projects under MIT, BSD, ISC, zlib or Apache-2.0. Each copy keeps its original header and gets a row in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) with the source commit.

GPL projects (yuzu, suyu, OpenSmash-Ultimate, Unicorn inside the game binary) can be read to understand behaviour, but their code is not copied. Unicorn is fine as a separate test tool.

## Reporting bugs

Use the issue form. Include the port version and game update from the General tab of the settings menu (F1), your GPU and driver (Copy system info in the menu's Advanced tab copies them), the log (`logs\totk.log` next to `totk.exe`; after a crash, copy it before you start the game again), and the steps to reproduce. Screenshots are fine; recordings of long gameplay are not needed.

## Suggesting features

Ideas and feature requests are welcome: use the [Feature request](https://github.com/EmperorRK/TOTK-Unbound/issues/new?template=5-feature.yml) issue form. Check [ROADMAP.md](ROADMAP.md) and [open feature requests](https://github.com/EmperorRK/TOTK-Unbound/issues?q=is%3Aissue+label%3Aenhancement) first to see whether the idea is already tracked.

## Pull requests

### Branch

Open pull requests against `main`. Branch from the current `main` and rebase on it before you open the pull request. This fork has no `dev` branch: accepted work goes into `main`, and a release is a tag on `main` (`v1.3.3`), so keep `main` in a state that builds and boots.

### Before you start

- Search the open pull requests and issues on the topic. When another pull request already covers it, improve that one or say in yours how they differ.
- Fixes are reviewed before features, in order of how many players the bug hits. A feature with a design in `docs/milestones/` (mods, cheats, the menu) follows that design. For a feature without one, open an issue first.
- Find out where the bug reproduces: OS, GPU vendor and generation, driver, game update, settings. Put that in the description.

### What the change must keep

- **The default for everyone.** A fix for one setup (a GPU vendor, a memory size, a display) is gated on that setup. Players without the problem see no change.
- **A switch.** New behaviour on the frame path or in rendering sits behind a `totk.ini` setting or a `TOTK_*` variable, so a player can turn it off and a reviewer can compare. A new setting is described in [totk.ini.example](totk.ini.example) and [docs/settings.md](docs/settings.md).
- **The fix, not a disabled feature.** A crash that goes away with a feature off points at the bug in that feature. Turning the feature off for a vendor is not a fix.
- **The frame time on weak hardware.** Game threads and the render thread do no file I/O, no GPU allocations, no per-draw state copies and no global atomic counters. Memory kept per frame or per object is freed. The full list with measured costs: [docs/pr-review-kit/02-performance.md](docs/pr-review-kit/02-performance.md), "What the hot path must not do".
- **Other GPUs.** New Vulkan code queries each feature, extension, format and limit it uses and keeps a working path without it. Nothing is hardcoded from what one GPU reports.
- **Text in the catalogs.** Text a player sees gets an id in `runtime/ui_text.h` and an entry in `runtime/ui_text.c` for every menu language (English, Russian, Brazilian Portuguese, Simplified Chinese, German, French, Spanish, Italian, Dutch, Japanese, Korean, Vietnamese); installer text goes into `installer/text/*.json`.
- **The generator owns generated C.** Change `recomp/`, never `generated/`.

### Checks by what you changed

Run every row that matches your diff and list the results in the description. Commands and details: [docs/building.md](docs/building.md), "Checks".

| You changed | Run |
|---|---|
| anything | `python tools/check_content.py --staged`; `build\<ver>\totk.exe --selftest` |
| `recomp/`, `runtime/cpu.h`, `runtime/simd.h` | the differential tests against Unicorn: `tests\diff\lift.py`, `simd.py`, `atomic.py`, `func.py`, `tests\flags_check.py`, `tests\fp_ops_check.py`, `tests\excl_mt.py`; the same with a `--cpu v2` build |
| `recomp/jumptables.py` | `tests\jumptables_check.py`: 0 disagreements on 1.2.1 and 1.4.3 |
| `runtime/` | `--probe-kernel`, `--probe-vkexec`, `--probe-nvn-tex`, `--probe-shader`, plus the probe for the file you touched (`totk.exe --help` lists them) |
| `tools/tkformats/Xlink*.cs`, `tools/tkmerge/SharedFiles.cs` (sound and effect tables) | `dotnet run --project tests/xlink_check -- <game file> [<mod file>...]` for `SLink2` and for `ELink2` |
| `tools/tkformats/Animation*.cs`, `tools/tkmerge/SharedFiles.cs` (the player's animations) | `dotnet run -c Release --project tests/animation_check -- <game file> [<mod file>...]` for `AS/Player.root.asb` and for `Model/Player_Animation.anim.bfres` |
| `tools/tkformats/` (the merger's archive, data and message files) | `dotnet run -c Release --project tests/tkformats_check -- <extracted RomFS>`; `python tests\mod_system_check.py`; a ZGW merge before and after with `--index`, compared line by line |
| sound, movies, the console's services, controller calls, menu texts | `python tests\services_test.py --cc <clang>`: 14 s, needs neither the game nor a build |
| settings | `python tests\settings_test.py --cc clang --mutants`; `totk.exe --probe-cfg`; `python tests\settings_doc_check.py` |
| `runtime/ui/`, `runtime/ui_text.c` | `python tests\menu_parts_test.py --out build\menu-parts`; `python tests\ui_text_user_check.py` |
| button prompts | `.venv-py314\Scripts\python tests\romfs_prompts_test.py` |
| `tools/modcode.py`, `tools/cheats.py` (cheats that write code) | `.venv\Scripts\python tests\modcode_test.py` and `tests\cheats_vm_check.py` |
| mods, ExeFS patches | `.venv\Scripts\python tests\exefs_patches_test.py`; `totk.exe --probe-mods` |
| `installer/` | `python tests\setup_core_engine_test.py`, and the other `tests\setup_core_*_test.py`; `python tests\companion_test.py`, `launch_options_test.py` and `cli_test.py` |
| `tools/ground_bands.py` (4K pack ground colours) | `python tests\ground_bands_test.py`; a run with the pack above open snow, screenshots before and after |
| `tools/txtg.py`, `tools/imgops.py`, `tools/zgw_skin.py` (ZGW clean skin) | `python tests\zgw_skin_check.py`; a run with the generated mod above ZGW, cel shading off, screenshots before and after |
| `runtime/dev_console.c` (developer console) | `clang -std=gnu11 -Iruntime -I<Vulkan headers> tests/dev_console_test.c -o <out>`, then run it; `tests/dev_console_ui_test.cpp` for its window (the command is in the file) |
| `tools/zgw_arm.py`, `tools/ainb_graph.py` (ZGW right arm) | `python tests\zgw_arm_setup_test.py`, `python tests\zgw_arm_check.py --zgw <ZGW folder>`; a run with an arm row switched on in the Mods tab: shoulder, elbow, nails and rings in two outfits, cel shading on and off |
| `runtime/quick_travel.c`, `runtime/event_flow.h` (quick fast travel) | `python tests\quick_travel_check.py --cc <clang> <the two event files>` |
| `runtime/resolution.c`, `runtime/heap_growth.c`, `runtime/heap_table.c` (game resolution, heap sizes) | `clang -std=gnu11 -Iruntime tests/resolution_test.c runtime/resolution.c runtime/heap_growth.c runtime/heap_table.c -lzstd -o <out>`, then run it |
| `runtime/quicksave.c`, `runtime/quicksave_save.c`, `runtime/quickload.c` (quick save and quick load) | `clang -std=gnu11 -Iruntime tests/quicksave_test.c runtime/quicksave.c runtime/quicksave_save.c runtime/quickload.c -o <out>` (a file `layout.h` with `#define MOD_MAIN_BASE 0x7000000000ull` on the include path), then run it |
| `runtime/map_hints.c` (undiscovered places on the map) | `clang -std=gnu11 -Iruntime tests/map_hints_test.c -o <out>` with a `layout.h` on the include path that holds `#define MOD_MAIN_BASE 0x7000000000ull`, then run it; `python tests/input_check.py` |
| `runtime/weather_freq.c` (rain and thunderstorm frequency) | `clang -std=gnu11 -Iruntime tests/weather_freq_test.c runtime/weather_freq.c -o <out>` (the same `layout.h` on the include path), then run it |
| `runtime/mirror_world.c`, `runtime/mirror_hud.h` (mirrored world) | `clang -std=gnu11 -Iruntime tests/mirror_world_test.c runtime/mirror_world.c -o <out>`, then run it; the minimap, the map and an item's name in the game |
| `runtime/tex_astc.c` (ASTC textures on the CPU) | `clang -std=gnu11 -Iruntime tests/tex_astc_test.c runtime/tex_astc.c -o <out>`, then run it |
| `runtime/tex_probe.c`, `runtime/tex_probe_tiles.c`, `runtime/astc_probe.c`, `runtime/probe_vk.c` (`--probe-vkmem`, `--probe-astc`) | `clang -std=gnu11 -Iruntime tests/probe_test.c` with these four and `runtime/tex_deswizzle.c runtime/nvn_tex.c runtime/tex_astc.c -o <out>`, then run it (half a minute) |
| `runtime/item_data.c` (what Inventory+ shows about an item) | `python tests\item_power_check.py --cc <clang>` (Python 3.14 with `--romfs <extracted RomFS>` also checks every weapon of the game) |
| `runtime/tap_sprint.c` (tap to sprint) | `python tests\tap_sprint_check.py --cc <clang>` |
| `runtime/achievements*.c` (achievements), `runtime/launcher_report.c` | `python tests\achievements_check.py --cc <clang>` |
| `runtime/armor_dye.c` (dye outfit) | `clang -std=gnu11 -Iruntime tests/armor_dye_test.c -o <out>`, then run it |
| `runtime/armor_preview.c` (try on armor) | `clang -std=gnu11 -Iruntime tests/armor_preview_test.c -o <out>`, then run it |
| `runtime/zgw_clothes.c` (reactions to the Princess' New Clothes) | `clang -std=gnu11 -Iruntime tests/zgw_clothes_test.c -o <out>`, then run it |
| `runtime/loot_limit.c` (more dropped items) | `clang -std=gnu11 -Iruntime tests/loot_limit_test.c -o <out>`, then run it |
| `runtime/armor_look.c` (armor look) | `clang -std=gnu11 -Iruntime tests/armor_look_test.c -o <out>`, then run it with a scratch folder |
| `runtime/outfit_code.c` (outfit codes and cards) | `clang -std=gnu11 -Iruntime tests/outfit_code_test.c -o <out>`, then run it; a card made in the game, read back after a JPEG copy |
| `runtime/platform/plat_load_win.c` (load and temperature in the overlay) | `clang -std=gnu11 -Iruntime tests/cpu_heat_test.c -o <out>`, then run it (Windows); `python tests\platform_test.py --cc <clang> --only system` |
| `runtime/heap_meter.c` (texture heap meter) | `python tests\heap_meter_check.py --clang <clang>` |
| `runtime/nvn_*.c`, `nvn_*.h` (graphics front end) | `totk.exe --probe-nvn`, `--probe-nvn-tex`; `python tests\nvn_maps_check.py --clang <clang>` |
| `runtime/heap_guard.c` (low-memory guard) | `python tests\heap_guard_check.py --clang <clang>` |
| `runtime/durability_mult.c` (weapon durability) | `python tests\durability_mult_check.py --cc <clang>` |
| `runtime/sword_recharge.c` (Master Sword recharge) | `python tests\sword_recharge_check.py --cc <clang>` |
| `runtime/cloth_step.h`, `runtime/cloth_fixed.h` (cloth) | `clang -std=gnu11 -Iruntime tests/cloth_step.c -o <out>` and the same with `tests/cloth_fixed.c`, then run both |
| `runtime/dream_home.c`, `runtime/house_schema.c`, `runtime/list_grow.c`, `runtime/house_flow.c` (bigger dream home) | `python tests\dream_home_check.py`; `python tests\dream_home_diff.py --cc <clang> <main of 1.2.1> <main of 1.4.3>`; `python tests\house_schema_check.py <clang> <romfs>` (Python 3.14); `python tests\house_flow_check.py --cc <clang> <the two shop event files>` |
| `runtime/pouch_slots.c`, `runtime/pouch_schema.c`, `runtime/pouch_save.c`, `runtime/list_grow.c` (more weapon, bow and shield places) | `python tests\pouch_sort_check.py <clang> <main of 1.2.1> <main of 1.4.3>` (Unicorn); `python tests\files_test.py --cc <clang> fs_host`; `python tests\pouch_schema_check.py <clang> <romfs of 1.2.1> <romfs of 1.4.3>` (Python 3.14); `python tests\pouch_save_check.py <clang> <folder with copies of saves>` |
| `runtime/full_pouch_flow.c` (swapping at a full pouch) | `python tests\full_pouch_flow_check.py --cc <clang> <DmF_SY_Get.bfevfl of 1.2.1> <of 1.4.3>`, unpacked; with `--sanitize` where Clang has the sanitizers |
| `runtime/sort_cursor.c` (the quick menu's cursor after a sort) | `clang -std=gnu11 -Iruntime tests/sort_cursor_check.c -o <out>`, then run it |
| `runtime/update.c` | `python tests\update_notes_test.py --out build\update-notes-test` (`--cc` names Clang when it is not on PATH) |
| `runtime/jpeg_enc.c`, `report_pack.c`, `deflate_fixed.c` (problem reports, flight thumbnails) | `python tests\report_pack_check.py` and, for `deflate_fixed.c`, `python tests\deflate_test.py` (`--cc` names Clang when it is not on PATH; the first opens the AVI with ffprobe when it is on PATH) |
| `runtime/redact.c`, `installer/companion/report.py` (private details in reports) | `python tests\redact_check.py` (`--cc` names Clang when it is not on PATH) and `python tests\companion_report_test.py` |
| `tools/scene_check.py` (scenes against a baseline) | `python tests\scene_check_test.py` (Windows; needs NumPy and Pillow) |
| shader translator | `tools\xlate_smoke.py`; `tools\shader_census.py --version <ver> --translate` with no new failure groups |
| rendering | a run in a scene where the change acts, with `TOTK_VK_VALIDATION=1`: no new validation messages; screenshots before and after |
| frame path, timing, scheduling | the measurements below |

Checks that need game files run on your own copy of the game. Results go into the pull request as text: pass or fail, counts, log lines. Never attach logs or dumps that contain game data.

### Proof

- **A bug fix** shows the bug before the change and gone after it, on the same repro: a screenshot pair, a log line, a probe or test that fails before and passes after. A scripted repro (`TOTK_INPUT_RECORD`, [docs/controls.md](docs/controls.md), "Scripted input") is the strongest. If the bug cannot be reproduced on your hardware, say so and point at the code that causes it.
- **A crash fix** names the crash: the log's crash report, `vk: pass marks` lines for a lost device.
- **Parts you could not run** (Linux-only code, HDR, vendor-only paths) are listed as unrun and gated away from everyone else.

### Performance measurements

A change on the frame path, in timing or in scheduling carries these numbers, or it waits until someone measures it.

1. **Ceiling first.** Before the work, estimate the share of the frame the changed code holds on the critical path (`TOTK_CRIT` + `tools/crit_path.py`). A ceiling of a few percent is not worth a hot-path change.
2. **Build 1.4.3** with prepared shaders in that build folder (`tools/prepare_shaders.py`, [docs/building.md](docs/building.md) step 6). Caches copied from another build folder do not count.
3. **A heavy scene** where the change acts: a fight with a large enemy and a crowd, or a town, with `TOTK_FPS_LIMIT=360`.
4. **Whole runs, switch off and on, at least two each**, the same save and the same input script, timed by game seconds:

   ```powershell
   .venv\Scripts\python tools\run_game.py build\v143 --script <input.txt> --seconds 60 --quiet --env TOTK_TRACE=perf,sched --env TOTK_FPS_LIMIT=360 --env <SWITCH>=0
   ```

   `--quiet` waits until no other game or build runs. Close everything heavy on the machine. Before reading the numbers, check that each run reached the world and showed the same scene.
5. **Report per run**: average fps, 1% low or worst frame, the number of `perf: slow frame` lines, VRAM; `tools/perf_summary.py` condenses the log. Add CPU, GPU, driver, RAM, resolution and the settings you changed.

Beyond that, a performance pull request reports the replay and game-thread time next to the frame interval, uses a counterbalanced pair per switch (`tools/ab_series.py`) when the switch takes `ab`, and names the failure modes it ruled out. Why a frame number alone can hide a cut or a cost, and what is rejected: [docs/performance.md](docs/performance.md).

A switch toggled inside one block order on a moving scene gives false results: use a counterbalanced pair or whole runs. Zero new slow frames is a hard bar; an fps gain does not buy back new hitches. Background and the reasons behind each rule: [docs/pr-review-kit/02-performance.md](docs/pr-review-kit/02-performance.md).

### Description and commits

Fill in the pull request template: problem, change, where it reproduces, checks, measurements, what stayed unrun. One topic per pull request.

Commit messages are plain English sentences, without `feat:`, `fix:` or other prefixes. A commit that works on an issue ends its subject with the issue numbers: `Render the handheld scene at the asked size on 1.4.3 (#998, #536)`.

### Review and merge

The maintainers review every pull request against [docs/pr-review-kit/](docs/pr-review-kit/): read it to see what gets a pull request rejected, which bug classes are already fixed and which invariants a change must keep. A good pull request that misses the project's conventions is fixed up while merging rather than sent back. Part of a pull request can be taken; the reason for what was left out or rejected is posted on the pull request.

Accepted work merges into `main` and reaches players with the next tagged release; [CHANGELOG.md](CHANGELOG.md) lists what each one shipped.

## What is where

| Path | What it holds |
|---|---|
| [`docs/`](docs/README.md) | every document, indexed by reader in [docs/README.md](docs/README.md) |
| [`runtime/`](runtime) | the port's runtime in C and C++: the Vulkan renderer, the in-game menu, the graphics passes and switches |
| [`recomp/`](recomp) | the static recompiler (Python) and one patch set per game update |
| [`installer/`](installer) | the setup application |
| [`tools/`](tools) | build and packaging scripts, the [ZGW converter](tools/zgw/README.md), the [Compendium Patcher](tools/compendium-patcher/README.md) |
| [`tests/`](tests) | the checks a change has to pass |
| [`totk.ini.example`](totk.ini.example) | every player setting with its default; copy lines into `totk.ini` next to `totk.exe` |
| [`CHANGELOG.md`](CHANGELOG.md) | the releases |
| [`ROADMAP.md`](ROADMAP.md) | what is planned next, by area and status |
| [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md) | the code taken from other projects, with its licence |
| [`CONTRIBUTING.md`](CONTRIBUTING.md) | how to report bugs and prepare pull requests |
| `config.example.toml` | for building from source: copy to `config.local.toml` and set your game and key paths ([docs/building.md](docs/building.md)) |
| `recomplauncher.json` | the manifest [RecompLauncher](https://recomplauncher.com) reads from a release; its `name` and `repo` are ours ([docs/installer.md](docs/installer.md)) |
| `VERSION` | the port's version, stamped into the setup |
| `AGENTS.md`, `CLAUDE.md` | instructions for AI coding agents working on the repo |

## Releases

A release is a tag on `main` (`v<VERSION>`) with the setup zip from `tools/make_custom_setup.py`. Build the native `.tkcl` merger helper first: `python tools/build_tkmerge.py` reads `refs/TkSharp` (`tools/fetch_refs.sh`) and writes `build/tkmerge/totk_tkmerge.exe` and its `.id`, which the packer copies into the setup's `bin/` and stops without. Write its [CHANGELOG.md](CHANGELOG.md) entry first, under `## <version> — <date>`, and start the GitHub release notes from it: `python tools/release_notes.py <version> > notes.md`, then `gh release create v<version> --title <version> --notes-file notes.md` (or `gh release edit`). Players download one file, `TOTK-Unbound-<version>-windows.zip`; it must carry `release-files.json`, which the in-game update reads to fetch only the files that changed ([docs/installer.md](docs/installer.md), "Updating the port"). Attach no other Windows zip: RecompLauncher picks a release's download by the words in its file name, and with the old `-update-windows.zip` beside the full one (1.3.7.1) it installed the update download, which cannot set up a game. Add known issues to the changelog entry, not only to the release page, so the two never disagree. Open the entry with an **In short:** for players, one sentence of 25 words or less, follow it with a **Highlights:** line and five to eight one-line items saying what the player gets and where (*F1 › Tab*); the release page shows those two and links to the rest (`tools/check_release_docs.py` requires both), and put file names, addresses and other developer detail under a `<details>` *Technical detail* block. Keep player-facing feature explanations focused on additions from 1.3.3.5 onward.

For each release, match `VERSION` to the newest dated changelog entry and the README's “What's in” heading and links.
Keep the player-facing text short; the changelog entry carries the detail:
- README “What's in <version>”: at most three bullets of two lines or less, each saying what the player gets and where to
  find it (*F1 › Tab › Row*). They replace the bullets of the release before it, which CHANGELOG.md keeps.
- A bug-fix release (1.7.1) adds one line under the current release's bullets instead of a new “What's in”.
- GitHub release text: the **In short:** line, five to eight one-line highlights, the install steps and a link to the
  full changelog entry, about 1,500 characters in all.
Update “Current features” for the release notes, the README highlights and the feature table in
[docs/features.md](docs/features.md) when behaviour changes.
Refresh affected [gallery](docs/settings-gallery.md) captures with `menu_test` over black and review for private data.
Each release also carries an experimental Linux AppImage, `TOTK-Unbound-<version>-linux-x86_64.AppImage`, built on
Linux (WSL Ubuntu works) from the same commit: `.venv/bin/python tools/make_release_linux.py --out build/release/linux
--appimage build/release/TOTK-Unbound-<version>-linux-x86_64.AppImage`. It needs `generated/v121` (or `v143`),
`build/pgo`, `refs/MacNativeGames` and `refs/TkSharp`, make, pkg-config, readelf and the .NET 10 SDK; it downloads
its own LLVM, sysroot and Python ([docs/installer.md](docs/installer.md), "Linux release"). Attach it beside the
Windows zip. It is tested less than Windows: the release notes and [docs/install.md](docs/install.md#linux-experimental) list what does not
work there, so update that list when a Linux gap closes or a new Windows-only feature lands.

Run `python tools/menu_map.py --check docs/settings-menu.md` and `python tools/check_release_docs.py` before publishing.
Publishing the release runs `.github/workflows/release-tools.yml`, which attaches the ZGW tool zips.

The releases page shows every release of the newest line (1.8.0, 1.8.1, ...) and only the last release of each older
line from 1.3 on. When a new line starts (1.9.0), hide the earlier releases of the line before it by turning them into
drafts: `gh api --method PATCH repos/<owner>/<repo>/releases/<id> -F draft=true`. Never delete a release or its tag: a
draft keeps its files and notes. Hide a release only after its replacement is published, link to its changelog entry
instead of its release page, and check that `releases/latest` still names the newest version, because the in-game update
reads it. Publishing a draft again runs `release-tools.yml`, which rebuilds that release's tool zips: disable the
workflow first (`gh workflow disable release-tools.yml`) and enable it afterwards.

## Coding agents

AI-assisted code is welcome. You are responsible for having read and run it, and the pull request says which checks ran on your machine.

Point your agent at [AGENTS.md](AGENTS.md) (Claude Code reaches it through `CLAUDE.md`), this file and [docs/pr-review-kit/](docs/pr-review-kit/) before it writes code. [docs/agents/](docs/agents/) holds what it needs to run the game unattended, measure, and debug: the method, the bug classes of a recompiled Switch game, and a symptom catalog. The rules in them bind the agent as they bind you:

- Key values stay out of prompts, logs, commands and files. The agent passes the keys file path to the tools.
- Results in the pull request come from runs that happened. A check the agent did not run is listed as not run.
- The agent writes the description in its own words about this diff. A review kit checklist pasted in with every box ticked tells the reviewer nothing.

## Code and docs

- Code, comments, commit messages and documentation are in English.
- ZGW is the mod's only name, in prose, code, file names and release notes; its long form is never used.
- Comments say what the code does and why. Cite our code by file and function, upstream code by project, file and function.
