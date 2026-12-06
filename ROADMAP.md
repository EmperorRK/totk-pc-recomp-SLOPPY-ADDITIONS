# Roadmap

What the fork plans to add, grouped by area, with where each item stands. It is a plan, not a promise: an item can move,
change shape or be dropped once the game's code has been studied. Every new feature arrives **off by default**, as
everything in the fork does. What has already shipped is in the [changelog](CHANGELOG.md).

**Status:** **Done**: merged into `main`, ships with the next release. **Testing**: built, being checked in the game. **In progress**: research or code under way.
**Planned**: designed, not started. **Later**: wanted, but waits on something else.

## Next release (1.4)

The 1.4 release ships once shield surfing and Descend pass their in-game checks. Infinite amiibo uses shipped early, in
1.3.4, together with a rare-drop selector.

| Feature | What it does | Status |
|---|---|---|
| **Infinite amiibo uses** | Scan an amiibo again the same day: a switch that takes over the "Inf. Amiibo Usage" cheat, on the Amiibo and Cheats tabs, with a rare-drop selector beside it. | Done: shipped in 1.3.4 |
| **Shield surfing without wear or friction** | Surf on a shield without it wearing down, and with less drag. | In progress |
| **Descend** | The reverse of Ascend: aim down, travel down through the ground, preview the exit, and drop out or go back. Modelled on the Ultimate Ascend mod. | In progress |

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
| **Better inventory** | Rotate and zoom Link in the inventory screen. | Later |

## Tools for players and testers

| Feature | What it does | Status |
|---|---|---|
| **True pause** | Freeze the game on one frame, for screenshots and for checking a picture. | Planned |
| **Benchmark suite** | Fixed scenes that report their frame times as a file, so cards and settings can be compared. | Planned |
| **Camera smoothing** | A smoother mode for the game's own camera, if the existing one isn't enough. | Planned |
| **High frame rate notes** | Document the frame rate the game's physics can take (240 fps is measured). | Planned |

## Graphics

Several of these port changes that moistman7 proposed to the upstream project (pull request numbers in brackets).

| Feature | What it does | Status |
|---|---|---|
| **Any frame rate limit** | The frame rate limit becomes a 30–240 slider, with the monitor's rate at one end (#1660). | Planned |
| **Contact shadows while cooking** | Contact shadows can look wrong while cooking indoors or in a cave; to be reproduced, then fixed. | Planned |
| **Grass reach on 1.4.3** | The grass range setting acts on 1.4.3 as fully as it does on 1.2.1 (#1697). | Planned |
| **Fog and sky grading** | Colour grading that can treat fog and sky separately from the scene. | Planned |
| **Better HDR** | A cleaner SDR fallback, dithering and more precise skies in HDR (#1642). | Planned |
| **HDR in linear light** | Blend the picture and the menu in linear light, with a calibration screen and HDR capture (#1654, #1695). | Later: after Better HDR |
| **DLSS Frame Generation** | NVIDIA's frame generation through Streamline, on RTX 40 and 50 cards; you supply NVIDIA's files (#1595). | Later: last, because it hooks the same Vulkan calls as HDR and ray tracing |

## Ray tracing

Implementing working hardware ray tracing is in the plans. The experimental tracer is partly broken in the 1.3 line
([Known limitations](README.md#known-limitations)), so the work restarts with a repair rather than new features:

1. **Repair:** measure the tracer again on the 0.5.2 base and fix what the merge broke.
2. **Finish the started work:** the motion vectors and the denoiser that the merge stopped half-way.
3. **Decide what comes next** once 1 and 2 are done.

## Not planned

| Idea | Why not |
|---|---|
| Custom map pins | Withdrawn. |
| More rooms in a house | The mod that does it is a compiled Switch code mod, not a patch the port can take over; on hold. |
| A larger game memory pool (above 2 GiB) | Blocked for now. |
| Spawning any actor | No safe way to do it yet; parked. |
| PlayStation button prompts on an Xbox layout | Not a bug in this fork: its Xbox layout already shows the right symbols. |
| SSAO, and moistman7's RTAO/RTGI | The fork's own XeGTAO, RTAO and GI cover them. |

Ideas and requests are welcome as [issues](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/issues).
