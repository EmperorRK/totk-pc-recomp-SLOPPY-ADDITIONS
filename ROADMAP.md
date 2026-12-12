# Roadmap

What the fork plans to add, grouped by area, with where each item stands. It is a plan, not a promise: an item can move,
change shape or be dropped once the game's code has been studied. The [feature table](README.md#features-at-a-glance) lists defaults. What has already shipped is in the [changelog](CHANGELOG.md). Feature ideas and requests
are welcome — [open a feature request](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/issues/new?template=5-feature.yml)
if something you want is not listed below.

**Status:** **Done**: merged into `main`, ships with the next release. **Testing**: built, being checked in the game. **In progress**: research or code under way.
**Planned**: designed, not started. **Later**: wanted, but waits on something else.

## Next up

Shield surfing is in progress. Descend and repeat amiibo scans are available now.

| Feature | What it does | Status |
|---|---|---|
| **Infinite amiibo uses** | Scan an amiibo again the same day: a switch that takes over the "Inf. Amiibo Usage" cheat, on the Amiibo and Cheats tabs, with a rare-drop selector beside it. | Done: shipped in 1.3.4 |
| **Shield surfing without wear or friction** | Surf on a shield without it wearing down, and with less drag. | In progress |
| **Descend** | The reverse of Ascend: aim down, travel down through the ground, preview the exit, and drop out or go back. [Check for conflicting mods](docs/controls.md#descend-with-remapped-controls). | Done on 1.2.1 and 1.4.3 |

## Gameplay and the world

The rows go on the Quality-of-life tab; a separate World tab comes once there are three of these.

| Feature | What it does | Status |
|---|---|---|
| **Third cheat tranche** | Eight more native switches, among them horse stamina, gloom, companions, faster weapon and bow charge, quick-fire and the Master Sword beam. | Planned |
| **Teleport** | Move Link to a chosen point. | Planned |
| **Auto-attach arrows** | Attach a material to arrows automatically. | Planned |
| **Time control** | Speed up, slow down or stop the day clock. | Planned |
| **Blood moon control** | Hold off the scheduled blood moons. | Planned |
| **Free Autobuild** | Autobuild without spending zonaite. | Later |
| **Zonai device limit** | Raise the number of Zonai devices out at once, if the real limit can be found. | Later |
| **Weather control** | Choose the weather. | Later: after time control |
| **Durability numbers on 1.4.3** | The hovered weapon's, bow's or shield's remaining uses on the quick select, on game 1.4.3 too (1.2.1 has them since 1.3.3). | Done |
| **Better inventory** | In the inventory screen: turn Link with the right stick, zoom to the head, torso or legs for an armour piece, preview armour on Link before equipping it, and cycle camera poses. Rotation and zoom come first; preview and poses after them. Our own code, so it works beside ZGW. | Later |
| **Ascend upgrades** | The other half of the Ultimate Ascend mod: a larger Ascend search range and ascending through the Depths ceiling. | Later: after Descend |
| **More rooms in a house** | Raise the dream-home room limit above 15. | Later: needs a save test |
| **Custom map pins** | More map pins, with a colour per label. | Later: needs the same save test |
| **Spawning actors** | Spawn a chosen actor near Link. | Later |

## Tools for players and testers

| Feature | What it does | Status |
|---|---|---|
| **True pause** | Freeze the game on one frame, for screenshots and for checking a picture. | Planned |
| **Benchmark suite** | Fixed scenes that report their frame times as a file, so cards and settings can be compared. | Planned |
| **Camera smoothing** | A smoother mode for the game's own camera, if the existing one isn't enough. | Planned |
| **High frame rate notes** | Document the frame rate the game's physics can take (240 fps is measured). | Planned |
| **Cinematic sequencer** | Keyframes that hold the free camera, the time of day and the weather, played back as one shot, saved and loaded as files, with a jump to a keyframe's spot. | Later: after time and weather control |
| **Menu search** | A search box over all settings, so a row can be found without knowing its tab. | Planned |
| **Clearer menu rows** | Switches that look like switches, a mark on changed values instead of on defaults, sliders for number ranges and lists for long choices. | Planned |
| **VRR check** | Prove that variable refresh engages in borderless fullscreen, and add an explicit setting for it if it does not. | Planned |

## Graphics

Several of these port changes that moistman7 proposed to the upstream project (pull request numbers in brackets).

| Feature | What it does | Status |
|---|---|---|
| **Any frame rate limit** | The frame rate limit becomes a 30–240 slider, with the monitor's rate at one end (#1660). | Done: shipped in 1.3.5 |
| **Contact shadows while cooking** | Contact shadows could darken rooms and caves around the cooking pot. The fix (from upstream) shipped in 1.3.4; it is being checked while cooking indoors and in a cave. | Testing |
| **Grass reach on 1.4.3** | The grass range setting acts on 1.4.3 as fully as it does on 1.2.1 (#1697). | Planned |
| **Fog and sky grading** | Colour grading that can treat fog and sky separately from the scene. | Planned |
| **Better HDR** | A cleaner SDR fallback, dithering and more precise skies in HDR (#1642). | Planned |
| **HDR in linear light** | Blend the picture and the menu in linear light, with a calibration screen and HDR capture (#1654, #1695). | Later: after Better HDR |
| **DLSS Frame Generation** | NVIDIA's frame generation through Streamline, on RTX 40 and 50 cards; you supply NVIDIA's files (#1595). | Later: last, because it hooks the same Vulkan calls as HDR and ray tracing |

## Ray tracing

Version 1.4 fixed missing geometry. Hardware ray tracing remains experimental.
[Leave it off for everyday play](README.md#known-limitations).

1. **Check shadow stability.** Retest the [flickering report](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/issues/37) on the current renderer.
2. **Finish the started work:** the motion vectors and the denoiser that the merge stopped half-way.
3. **Decide what comes next** once 1 and 2 are done.

## Fixes waiting

| Problem | What happens | Status |
|---|---|---|
| **Disabled mods' cheats** | A cheat of a mod that is switched off can still turn on from `totk.ini`. | Done: shipped in 1.3.5 |
| **Amiibo removal** | The amiibo emulation never told the game the figure was lifted off the reader. | Done: shipped in 1.3.5 |
| **8x MSAA stipple** | 8x MSAA with supersampled shading leaves a dot pattern on hair and cut-out edges. | Planned |
| **Picture checks** | Blocky character shadows, speckles in the global illumination, dark shapes in the daytime sky, and SSR/SSGI never checked on water and metal in daylight. | Planned |

## Compatibility requests

The Windows setup supports game updates 1.2.1 and 1.4.3 and accepts untested 1.1.0 dumps.
[Game 1.5.0](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/issues/52) and a packaged
[Steam Deck or SteamOS build](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/issues/17)
are open requests without a release date. [Linux build instructions](docs/building.md#linux-in-progress) are available for source builds.

## Releases

| Item | What it does | Status |
|---|---|---|
| **Signed setup** | Code-sign `TotK-Setup.exe` (an open-source certificate), so antivirus programs and Windows SmartScreen warn less. | Later |
| **Upstream code-generator speed-ups** | Take the upstream project's change to the generated game code: it addresses the CPU state more compactly (hot code 3.5-7% smaller) and turns TBL/TBX vector lookups into one x86 instruction. Needs a full regeneration and the differential tests, so it comes as its own sync, together with grass reach on 1.4.3. | Planned |

## Not planned

| Idea | Why not |
|---|---|
| A larger game memory pool (above 2 GiB) | Blocked for now. |
| PlayStation button prompts on an Xbox layout | Not a bug in this fork: its Xbox layout already shows the right symbols. |
| SSAO, and moistman7's RTAO/RTGI | The fork's own XeGTAO, RTAO and GI cover them. |

Ideas and requests are welcome — [suggest a feature](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/issues/new?template=5-feature.yml) or browse [existing requests](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/issues?q=is%3Aissue+label%3Aenhancement).
