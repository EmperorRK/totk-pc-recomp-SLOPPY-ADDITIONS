# TotK Recomp

Static recompilation of *Tears of the Kingdom* (Switch, ARM64) into a native Windows x86-64 exe with a Vulkan renderer. Design: [docs/architecture.md](docs/architecture.md). Toolchain, build commands and tests: [docs/building.md](docs/building.md).

## Game content boundary

This repository is public. Game data lives outside it and every derived file stays in ignored folders.

- The user's game and key paths are in `config.local.toml` (ignored). Pass the keys file path to tools; the tools read it themselves. Key values stay out of your output, logs, commands and files.
- Everything extracted or generated goes under `build/` or `generated/`.
- Every file the code generator emits carries the marker defined as `GENERATED_MARKER` in `tools/check_content.py`.
- Run `python tools/check_content.py --staged` before proposing a commit. It is the same check CI runs.

## Reusing code

`refs/` holds the upstream checkouts (`tools/fetch_refs.sh` recreates it). Read-only.

- Copy only MIT, BSD, ISC, zlib or Apache-2.0 code, keep its header, and add a row to `THIRD_PARTY_NOTICES.md`.
- yuzu, suyu, OpenSmash-Ultimate and other GPL code: read for behaviour, write our own.
- `tools/vendor/` stays byte-identical to upstream; Windows changes go in `tools/extract.py`.

## Code

- Build C with MSYS2 UCRT64 Clang (`C:\msys64\ucrt64\bin`). Generated C uses GNU extensions, so `cl.exe` is out. Call Ninja from that directory by full path or put it first on PATH.
- Two Python environments: `.venv` (3.12) for the lifter and the build, `.venv-py314` for the extraction and shader scripts, which need `compression.zstd`.
- Generated C is never edited by hand: change the generator (`recomp/`).
- Every lifter change passes the differential tests against Unicorn ([docs/building.md](docs/building.md), "Checks"). After changing `recomp/jumptables.py`, `tests\jumptables_check.py` reports 0 disagreements on 1.2.1 and 1.4.3.
- `recomp/layout.py` alone decides module bases.
- Graphics effects: [docs/pipeline.md](docs/pipeline.md) maps the game's frame (passes, targets, uniform rows) and where our effects plug in. Read it before adding one, and add what you measure.
- Graphics bugs: [docs/maxwell.md](docs/maxwell.md) lists the Maxwell behaviour the Vulkan path must match and the TotK bugs other ports fixed.
- Comments say what the code does and why, in words that stand on their own. Cite our code by file plus function (a line number may follow as a hint) and upstream code by project, file and function: `refs/` moves, so its line numbers rot. Commit hashes belong to the attribution of copied code.

## Running and debugging

- Running the game, screenshots, frame dumps, timings: [docs/agents/running.md](docs/agents/running.md).
- Investigating a bug, glitch or crash: search [docs/agents/symptoms.md](docs/agents/symptoms.md) by the player's words first, then follow [docs/agents/debugging.md](docs/agents/debugging.md). Read the code before running the game.

## Pull requests

Preparing a pull request: target `main` (this fork has no `dev` branch; releases are tags on `main`); the checks by changed area, the proof and the performance runs it carries are in [CONTRIBUTING.md](CONTRIBUTING.md), "Pull requests". Reviewing one: [docs/pr-review-kit/](docs/pr-review-kit/).

## Writing

Code, comments, docs and commit messages are in English. Commit messages are plain sentences without type prefixes.

- ZGW is the mod's only name. Write ZGW in prose, code, comments, file names, release assets and release notes; the long form never appears. An upstream file is named by ZGW and its version (`ZGW-1.0.8-portable-x64.exe`) or described, not quoted under that name.
- Players see the bare version number, `1.5.0`. A release title, the setup window, the game's menu, the loading window, Discord and update notices never show `-custom` or `+<commit>`; a test build adds its branch, `1.5.0 (tkmm-native-support)`. Show versions through `display_version` (`tools/build_game.py`, `installer/updatecheck.py`) and the game's `rt_port_label`; the full string (`VERSION`, `rt_port_version`) is for logs, reports and the update check. Title a release `<version>` (`gh release create v<version> --title <version>`) and build its package on `main` or at the tag, or it is labelled as a test build.
- The releases page shows every release of the newest line and the last release of each older line; the rest are drafts, never deleted. Tidy it when a new line starts: [CONTRIBUTING.md](CONTRIBUTING.md), "Releases".
