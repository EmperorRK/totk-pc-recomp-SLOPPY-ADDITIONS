# Roadmap

What the fork plans to add, grouped by area, with where each item stands. It is a plan, not a promise: an item can move,
change shape or be dropped once the game's code has been studied. The [feature table](README.md#features-at-a-glance) lists defaults. What has already shipped is in the [changelog](CHANGELOG.md). Feature ideas and requests
are welcome — [open a feature request](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/issues/new?template=5-feature.yml)
if something you want is not listed below.

**Status:** **Done** means merged into `main`. A listed release number tells you when it shipped. **Testing**: built, being checked in the game. **In progress**: research or code under way.
**Planned**: designed, not started. **Later**: wanted, but waits on something else.

## Next up

Descend, repeat amiibo scans and zero shield-surf friction are available now.

| Feature | What it does | Status |
|---|---|---|
| **Infinite amiibo uses** | Scan an amiibo again the same day: a switch that takes over the "Inf. Amiibo Usage" cheat, on the Amiibo and Cheats tabs, with a rare-drop selector beside it. | Done: shipped in 1.3.4 |
| **Shield surfing without wear or friction** | Surf on a shield without it wearing down, and with less drag. | Done: *Zero shield-surf friction* (PR #260, v1.7.0); *Infinite durability* stops the wear |
| **Descend** | The reverse of Ascend: aim down, travel down through the ground, preview the exit, and drop out or go back. [Check for conflicting mods](docs/controls.md#descend-with-remapped-controls). | Done on 1.2.1 and 1.4.3 |

## Gameplay and the world

These settings are on the **Game** tab; time, weather and the spawner are on its **Cheats** page.

| Feature | What it does | Status |
|---|---|---|
| **Third cheat tranche** | 23 more native switches, among them horse stamina, gloom, faster weapon and bow charge, quick-fire and the Master Sword beam. [List](README.md#native-cheats) | Done: shipped in 1.4.6 (18 of the 37 switches also on 1.4.3) |
| **Teleport** | Move Link to a chosen point. | Done: coordinates and [saved places](docs/settings-gallery.md#teleport) ship in 1.9.0, beside [map stamps](docs/settings-gallery.md#travel-to-a-map-stamp) and [the free camera](docs/settings-gallery.md#teleport-to-the-camera) |
| **Auto-attach arrows** | After a shot, the material you last attached goes on the next arrow too, until you switch, remove it or run out. | Done: ships in 1.9.0 |
| [Armor sets](docs/settings-gallery.md#armor-sets) | Save up to 50 outfits and switch between nine of them with a shortcut. | Done: shipped in 1.7.0, 50 sets since 1.7.3 |
| [Time control](docs/settings-gallery.md#time-and-weather) | The native cheats can stop time or extend the day by 2×, 3× or 4×. | Done: choosing an hour shipped in 1.7.0 (PR #222) |
| **Blood moon control** | Hold off the scheduled blood moons. | Planned |
| **Free Autobuild** | Autobuild supplies missing parts without spending Zonaite. | Done: shipped in 1.8.0 (PR #338) |
| [Autobuild share codes](docs/autobuild-codes.md) | Share Zonai builds as text codes or `.cai` files: add one to your History, copy a card out. | Done: shipped in 1.7.1. Next: a Builds tab in the Companion |
| **Zonai device limit** | Raise the number of Zonai devices out at once, if the real limit can be found. | Done: the *Remove Zonai spawn limit* cheat (1.4.6; game 1.4.3 since 1.7.0) |
| [Weather control](docs/settings-gallery.md#time-and-weather) | Choose the weather or tint the sky without triggering a Blood Moon. | Done: shipped in 1.7.0 (PR #222, #232) |
| **Durability numbers on 1.4.3** | The hovered weapon's, bow's or shield's remaining uses on the quick select, on game 1.4.3 too (1.2.1 has them since 1.3.3). | Done: shipped |
| **Better inventory** | [Try armor on](docs/settings-gallery.md#try-on-armor) before equipping it, [move and stretch the panels](docs/settings-gallery.md#inventory-layout), a [camera](docs/settings-gallery.md#inventory-camera) that frames the item under the cursor, and poses. | Partly done: trying armor on and the layout editor shipped in 1.8.0. Poses are still planned. |
| **Ascend upgrades** | The other half of the Ultimate Ascend mod: a larger Ascend search range and ascending through the Depths ceiling. | Later: after Descend |
| **More rooms in a house** | [Bigger dream home](docs/mods.md#bigger-dream-home): 128 rooms in Tarrey Town instead of 15. | Done: ships in 1.9.0 |
| **Custom map pins** | More map pins, with a colour per label. | Later: needs the same save test |
| [Actor spawner](docs/spawner.md) | Spawn enemies, weapons, food, Zonai devices and more in front of Link. | Done: shipped in 1.8.0 (PR #359) |
| [Quick fast travel](docs/settings-gallery.md#quick-fast-travel) | Shorter animations when Link leaves and arrives. | Done: shipped in 1.8.0 (PR #354) |
| [Ragdoll button](docs/settings-gallery.md#ragdoll-button) | Link goes limp and tumbles at the press of a button. | Done: shipped in 1.8.0 (PR #353) |
| [Weapon durability](docs/settings-gallery.md#weapon-durability) | Weapons, bows and shields wear out up to 10 times slower. | Done: shipped in 1.8.0 (PR #339) |

## Tools for players and testers

| Feature | What it does | Status |
|---|---|---|
| [Temple and castle floors](docs/companion.md#temple-and-castle-floors) | Find chests and locks by floor and see the world as it appears in the selected save. | Shipped in 1.5.2 |
| [Companion map upgrades](docs/companion.md#compendium) | Track collectibles from a save, check quests and outfits, and replay Hero's Path. | Shipped in 1.5.1 |
| [True pause](docs/controls.md#free-camera) | Freeze the world, for screenshots and for checking a picture, while the camera still flies. | Done: ships in 1.9.0 |
| **Benchmark suite** | Fixed scenes that report their frame times as a file, so cards and settings can be compared. | Partly done: the 60-second [community benchmark](README.md#community-performance) (`Ctrl+F11`) |
| **Camera smoothing** | A smoother mode for the game's own camera, if the existing one isn't enough. | Planned |
| **High frame rate notes** | Document the frame rate the game's physics can take (240 fps is measured). | Planned |
| **Cinematic sequencer** | Keyframes that hold the free camera, the time of day and the weather, played back as one shot, saved and loaded as files, with a jump to a keyframe's spot. | Later: after time and weather control |
| [Menu search](docs/settings-gallery.md#find-a-setting) | Press Ctrl+F to find a setting on any page and change it right there. | Done |
| [A new settings menu](docs/menu.md) | Fewer, clearer groups, a start page with the settings people use most, one line per setting, a mark only on what you changed, and the game in view beside the menu. | Done: ships in 1.9.0 |
| [Photo tools](docs/settings-gallery.md#take-photos) | A self-timer, framing guides, photo shapes, saved views and a free camera that follows Link. | Done: shipped in 1.8.0 (PR #347) |
| [Window mode](docs/settings-gallery.md#window-mode) | Windowed, borderless or exclusive fullscreen. | Done: shipped in 1.8.0 (PR #340) |
| **VRR check** | Prove that variable refresh engages in borderless fullscreen, and add an explicit setting for it if it does not. | Planned |

## Graphics

Several of these port changes that moistman7 proposed to the upstream project (pull request numbers in brackets).

| Feature | What it does | Status |
|---|---|---|
| **Any frame rate limit** | The frame rate limit becomes a 30–240 slider, with the monitor's rate at one end (#1660). | Done: shipped in 1.3.5 |
| **Contact shadows while cooking** | Contact shadows could darken rooms and caves around the cooking pot. The fix (from upstream) shipped in 1.3.4; it is being checked while cooking indoors and in a cave. | Testing |
| **Grass reach on 1.2.1** | The grass range setting also moves the grass blades and the far grass on 1.2.1, as it does on 1.4.3 (#1697). | Done: ships in the next release |
| [Placed lights](docs/settings-gallery.md#placed-lights) | Set up to 32 persistent lamps and spotlights with any colour above Link or at the free camera with F3, and change them while you watch. | Four lamps shipped in 1.5.2; the rest ships in the next release |
| [Fog, lighting and clouds](docs/settings-gallery.md#lighting) | Adjust fog live or change light, bloom and clouds on restart. | Shipped in 1.5.1 |
| [Light beams and motion blur](README.md#lighting-and-colour) | Show sunlight through gaps in shadows and blur scenery as the camera moves. | Shipped in 1.5.1 |
| [Fog and sky colors](docs/settings-gallery.md#sky-and-weather) | Volumetric fog with its own tint, and sky and environment colors separate from the scene. | Done: ships in 1.9.0 |
| [Wet surfaces and realistic water](docs/graphics-suite.md#wet-surfaces) | Wet ground and puddles in the rain, clearer water with finer waves. | Done: ships in 1.9.0 |
| [Look presets](docs/menu.md#look-presets) | Save, share and switch the picture settings by day, night and place. | Done: ships in 1.9.0 |
| **Sharper Purah Pad photos** | Photos made from every pixel, with a full-size copy in the screenshots folder. | Done: ships in 1.9.0 |
| **Better HDR** | A cleaner SDR fallback, dithering and more precise skies in HDR (#1642). | Planned |
| **HDR in linear light** | Blend the picture and the menu in linear light, with a calibration screen and HDR capture (#1654, #1695). | Later: after Better HDR |
| **DLSS Frame Generation** | NVIDIA's frame generation through Streamline, on RTX 40 and 50 cards; you supply NVIDIA's files (#1595). | Later: last, because it hooks the same Vulkan calls as HDR and ray tracing |

## Ray tracing

Hardware ray tracing is **experimental** and off by default. [Lighting](docs/settings-gallery.md#hardware-ray-tracing)
offers Low, Medium and High on supported GPUs. The levels build from sun and placed-light shadows to ambient
occlusion, sky visibility and bounced sunlight.

The renderer now filters shadows across frames and handles grass separately. Slow camera turns in the two
test scenes showed no extra flicker compared with ray tracing off. The remaining checks are to repeat those
tests on other GPUs and in more locations, and to check moving characters. The filter tracks camera movement
but has no motion data for animated objects. [Measurements and limitations](docs/graphics-suite.md#hardware-ray-tracing-experimental)

## Fixes waiting

| Problem | What happens | Status |
|---|---|---|
| **Disabled mods' cheats** | A cheat of a mod that is switched off can still turn on from `totk.ini`. | Done: shipped in 1.3.5 |
| **Amiibo removal** | The amiibo emulation never told the game the figure was lifted off the reader. | Done: shipped in 1.3.5 |
| **8x MSAA stipple** | 8x MSAA with supersampled shading leaves a dot pattern on hair and cut-out edges. | Planned |
| **Picture checks** | Blocky character shadows, speckles in the global illumination, dark shapes in the daytime sky, and SSR/SSGI never checked on water and metal in daylight. | Planned |

## Compatibility requests

The Windows setup supports game updates 1.2.1 and 1.4.3 and accepts untested 1.1.0 dumps.
[Game 1.5.0](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/issues/52) is unsupported.

An [experimental Linux AppImage](README.md#linux-experimental) is available and players run it, Steam Deck included
(run setup in Desktop Mode). Report problems in a
[bug report](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/issues/new/choose).
[Linux build instructions](docs/building.md#linux-in-progress) are available for source builds.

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
