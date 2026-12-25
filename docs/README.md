# Documentation

Every document in this folder, grouped by who it is for. Start at the [main README](../README.md) for what the fork is
and how to install it.

## Playing

| Document | What it covers |
|---|---|
| [Features at a glance](../README.md#features-at-a-glance) | Every feature the fork adds: where it is in the menu, the game updates it works on, its default |
| [TotK Companion](companion.md) | [Edit saves](companion.md#edit-a-save), [configure mods](companion.md#mod-options), explore temple floors and preview reports |
| [Photo controls](../README.md#free-camera-and-photo-mode) | Lock focus with F5 or [teleport to the free camera](settings-gallery.md#teleport-to-the-camera) with T |
| [Lighting and colour](../README.md#lighting-and-colour) | [Placed lights](settings-gallery.md#placed-lights), fog, light beams, motion blur, clouds and SDR film effects |
| [Settings gallery](settings-gallery.md) | Every F1 page on `main` and the [1.8.0 release gallery](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/blob/v1.8.0/docs/settings-gallery.md) |
| [What's in 1.9.1](../README.md#whats-in-191) | Recent highlights. [CHANGELOG.md](../CHANGELOG.md) has each release's changes |
| [Windows and Linux downloads](../README.md#installing) | Choose the Windows setup or experimental Linux AppImage and [update an existing install](../README.md#updating) |
| [Texture packs](mods.md#hd-texture-packs) | Import HDPacks, run it alongside ZGW and check which mod wins a conflict |
| [Menu themes](settings-gallery.md#menu-themes) and [backgrounds](settings-gallery.md#menu-backgrounds) | Pick a colour theme or your own colours and font, or a picture of your own with fit, brightness and blur |
| [installer.md](installer.md) | The setup: what it asks for, what it builds from your files, updating an install |
| [controls.md](controls.md) | Gamepad, keyboard and mouse bindings, the free camera's keys, remapping |
| [menu.md](menu.md) | The F1 settings menu: its layout, each tab and what it is for |
| [settings-menu.md](settings-menu.md) | The F1 menu's window and tab list, one page per tab (generated from the source) |
| [settings-menu/](settings-menu/) | One page per tab: its rows in order, each ini key linked to its explanation in `settings.md` or its line in `totk.ini.example` (generated) |
| [mods.md](mods.md) | Installing RomFS, ExeFS and TKMM mods, code plugins and HD texture packs |
| [outfits.md](outfits.md) | Sharing outfits: picture cards and codes, with dyes and ZGW's body colors |
| [autobuild-codes.md](autobuild-codes.md) | Sharing Zonai builds: share codes and `.cai` files in and out of your Autobuild History |
| [cheats.md](cheats.md) | Atmosphère cheat files, and how they sit beside the port's own switches |
| [zgw.md](zgw.md) | Running the ZGW mod: which builds work and what the build-file patch changes (the step-by-step guide is [tools/zgw/README.md](../tools/zgw/README.md)) |
| [graphics-suite.md](graphics-suite.md) | The fork's graphics options: what each does, what it costs, the known issues |
| [frame-times.md](frame-times.md) | What the fork's options cost in milliseconds per frame, and how to estimate it for your card |

For defaults see the [tab reference](settings-menu.md) and [example configuration](../totk.ini.example).
Those pages follow the source branch. The [settings gallery](settings-gallery.md) shows every page and the [ray tracing levels](settings-gallery.md#hardware-ray-tracing).

What is coming next: [ROADMAP.md](../ROADMAP.md). What has shipped: [CHANGELOG.md](../CHANGELOG.md).

## Testing and reporting

| Document | What it covers |
|---|---|
| [tester-guide.md](tester-guide.md) | Building and running the port on your GPU, collecting logs, reporting results |
| [settings.md](settings.md) | The settings the menu does not show: diagnostics, test hooks, paths, experiments, patch switches |
| [agents/symptoms.md](agents/symptoms.md) | A symptom → usual cause → first check table, mostly for graphics bugs |

## Developing

| Document | What it covers |
|---|---|
| [architecture.md](architecture.md) | How the Switch ARM64 program becomes a native x86-64 one: the pipeline and the upstream projects |
| [building.md](building.md) | Toolchain, setup, the extract, lift and link steps, build variants and the checks |
| [native-functions.md](native-functions.md) | Running our own C in place of a game function: the patch line, the switch, the check of both versions and its limits |
| [maxwell.md](maxwell.md) | The Maxwell / NVN GPU behaviour the Vulkan renderer must match, and the TotK bugs other ports fixed |
| [graphics-suite-devlog.md](graphics-suite-devlog.md) | How the fork's graphics suite was built: milestones, measurements, dated findings and open faults |
| [cheats-native.md](cheats-native.md) | How the native cheat switches were found and reviewed, site by site |
| [patches-v110.md](patches-v110.md) | Which patch sets cover game 1.1.0, and where |
| [pgo.md](pgo.md) | Profile-guided builds: training, invalidation and release packaging |
| [performance.md](performance.md) | What a pull request that makes the game faster has to show |
| [pr-review-kit/](pr-review-kit/README.md) | Rules and background for reviewing community pull requests |
| [../CONTRIBUTING.md](../CONTRIBUTING.md) | Reporting bugs and preparing pull requests |

## For AI coding agents

| Document | What it covers |
|---|---|
| [agents/running.md](agents/running.md) | Running a build without a person at the controls, scripting input, capturing evidence |
| [agents/debugging.md](agents/debugging.md) | A cheap-first method for diagnosing a bug, with stop conditions |
| [agents/symptoms.md](agents/symptoms.md) | Where to start from a player's description of a bug |

The repository-wide agent instructions are in [AGENTS.md](../AGENTS.md).
