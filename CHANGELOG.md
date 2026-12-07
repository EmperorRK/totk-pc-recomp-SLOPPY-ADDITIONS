# Changelog

The fork's releases, newest first. Each is a tag on `main` with a setup on the
[releases page](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS/releases). The upstream bases are
[TotK Recomp 0.5.1](https://github.com/valentderah/totk-pc-recomp) (v1.0–v1.2) and its 0.5.2 line
(v1.3 to v1.3.4.1).

## 1.3.4.1 — 2026-12-06

Two controls the players asked for:

- **Cursor key:** F9 by default (`cursor_key` in `totk.ini`, `none` turns it off; the *Cursor key* row of the Controls
  tab remaps it) frees the mouse cursor without opening the settings menu, so the game window keeps the keyboard and
  the gamepad and the mouse can move to another window; its next press, or a click in the game window, captures it
  again. The mouse camera and the mouse buttons stop while the cursor is free, and the key presses no binding.
- **Restart now in the menu:** the settings menu's bottom row has a Restart now button on every tab, next to Quit game,
  so a controller can restart the game after a setting marked *after restart* without closing the window by hand. It
  writes `totk.ini` first, then relaunches with the same command line, as the prompts' Restart now does; it asks for
  confirmation, and progress since the last save is lost.

## Unreleased

- **Keybinds tab, Capture button, screenshot and color bypass hotkeys:** Switch Pro Controller's Capture button
  (Xbox Series Share / DualSense mute, SDL `MISC1`) is now supported as `capture` and is the default free camera
  toggle (`freecam_pad = capture`, unbound in the game so it never fires a Switch action). Added live screenshot
  capture (`screenshot_pad = guide` / `screenshot_key = none`, saving tonemapped PNGs into `screenshots/` next to
  `totk.exe` with a toast) and a live Color grade A/B bypass toggle (`color_bypass_key` / `color_bypass_pad`). All
  port hotkeys, fixed shortcut references and Switch button remapping now live on a dedicated **Keybinds** tab under
  *System* with cross-hotkey conflict warnings.
- The Compendium Patcher's map edition follows Link from the Coordinates feed without capturing the game window.
- **ZGW companion app map edition in two clicks:** the Compendium Patcher now turns your own
  `Zelda-Gone-Wild-1.0.8-portable-x64.exe` into the map edition (live position, ZGW chest progress, Sky / Surface /
  Depths) and installs it with shortcuts. It ships only the edition's own code and edits; Zelda Dungeon's sharper map
  pictures are an optional step you download yourself. No Node.js, build tools or `app.asar` needed any more
  ([guide](tools/compendium-patcher/README.md)).
- **Frame rate limit slider:** the General tab's frame rate limit is a slider from 30 to 240 fps, with the monitor's
  rate at its top end (`fps_limit = display`); any whole rate in between can be picked, not only the old list.
- **Disabled mods' cheats stay off:** a cheat of a mod that is switched off no longer turns on from its
  `cheat_<id> = 1` line in `totk.ini`; it turns on again with its mod.
- **Amiibo lifted off the reader:** lifting the amiibo in the menu, or the auto-remove after a scan, now tells the game
  the figure left the reader, as the console's reader does.

## 1.3.4 — 2026-12-06

Amiibo update: the two amiibo additions below, in code, on game 1.2.1 and 1.4.3. Both are off by default and live, on
the Amiibo tab and on the Cheats tab. They need no mod cheat and no data mod, so they work beside ZGW.

- **Unlimited amiibo:** scan the same amiibo again the same day; the game no longer answers "This amiibo can't be used
  again today". The short wait between two scans stays. It replaces the "Inf. Amiibo Usage" mod cheat: while it is on,
  that cheat's row is hidden and turned off.
- **Amiibo rare drops:** a selector for what a scan's chest holds. *Normal* keeps the game's roll. *Guaranteed* gives
  the rare drop every time (a paraglider fabric, armour or a weapon, depending on the amiibo). *Fabrics only* gives the
  amiibo's paraglider fabric while you don't own it yet, and its next-best rare drop once you do.

Also in this release:

- **Quality-of-life tab layout:** the tab gets the rows column and description pane the other tabs have.
- **Portuguese:** a Portuguese Windows gets the game's Brazilian Portuguese text, and the menu takes upstream's
  Portuguese locale work.
- **Alt-Tab fix:** the click that brings the window back no longer reaches the game after the cursor is captured again.
- **Setup robustness:** an extraction copied from another system (other line endings or file times) is kept instead of extracted again, the extraction
  key carries over for installs that record no version, and the kit step retries a blocked file swap.
- **Contact shadow fixes:** the sun visibility survives a later G-buffer pass and is used only within the frame that
  drew it, and frames without it are skipped.
- **Version information:** `totk.exe` and `TotK-Setup.exe` carry Windows version information, and the README explains
  antivirus warnings on these new unsigned files.
- **Link coordinates:** the tooltip notes that the switch was made for live view in the updated ZGW companion app map
  editions.

The ray-tracing known issue is unchanged.

## 1.3.3.1 — 2026-12-06

Repair release: puts back what the 0.5.2 merge dropped, and gives 1.2.1 more room for graphics settings.

- **Colour and render features work again:** the 0.5.2 merge took upstream's draw path and left the fork's features
  unconnected, so their settings did nothing. The colour grade (Color tab), Hide HUD, the scene effects (GTAO, SSR,
  SSGI, depth of field), MSAA and the hardware ray-tracing hooks are connected again.
- **Larger heap budget on game 1.2.1:** settings that grow the game's memory (shadow map 2048, a long grass range) were
  cut back at about 917 MB because more crashed while loading the material shaders. The cause was the size of the game's
  own heap; the port now holds it at the largest size that boots (3008 MiB), and the growth budget rises to 990208 KiB.
  Default settings are unchanged; 1.1.0 and 1.4.3 keep the old budget.
- **Settings table fixes:** removed two stray rows the merge added (`hud_width`, `input`), gave `lod_bias` its -1..1
  range, and `--probe-cfg` passes again.
- **Probe fix:** `--probe-vkexec` no longer crashes reading the quick-select menu when no game is loaded.

The ray-tracing known issue is unchanged.

## 1.3.3 — 2026-12-06

Quality-of-life, DLSS and cel-shading update on the 0.5.2 base:

- **Durability numbers** (Quality-of-life tab, off by default, game 1.2.1): shows the hovered weapon's, bow's or
  shield's remaining uses above the D-pad quick-select selection frame, hides while the strip slides, reads live
  equipped state from GameData, and follows the game picture on letterboxed screens.
- **Cel shading toggle fix:** restored the per-draw shader swap (`vk_cel_select`) in `runtime/vk_exec_draw.c` that the
  0.5.2 merge dropped in v1.3.2, so turning Cel shading off on the Lighting tab changes the picture again.
- **DLSS models M and L:** added `m` (steadiest, slower) and `l` (Ultra Performance) to `dlss_preset` and the
  12-language menu selector.
- **Documentation:** reworked the README, added `CHANGELOG.md`, `ROADMAP.md`, `docs/README.md`, `docs/frame-times.md`,
  and updated the ZGW tool guides.

The ray-tracing known issue is unchanged.

## 1.3.2 — 2026-12-05

The upstream **0.5.2** merged onto the 1.3 line (its six group performance switches and the reworked exec/draw path),
with the quick wins of 1.3.1. The ray-tracing known issue is unchanged.

## 1.3.1 — 2026-12-05

Quick wins on the 1.3 base:

- the **Link coordinates** overlay (General tab, off by default; made for live view support in the updated ZGW
  companion app map editions);
- a **texture LOD bias** selector (Advanced → Render fixes, nine steps from -1 to +1, clamped to the GPU's limit,
  0 by default);
- a toast when a non-16:9 output falls back to 16:9 with bars for want of its HUD layout;
- the selector list now opens in the right-hand pane.

The ray-tracing known issue is unchanged.

## 1.3 — 2026-12-04

The **0.5.2 merge**: upstream 0.5.2 (release-candidate base) plus every fork feature on one branch, one setup for
1.2.1 and 1.4.3.

- The **1.4.3 native cheats** (the first eight).
- The **second 1.2.1 cheat tranche**: time stop, no fall damage, stealth, and the damage, glider and pickup selectors.
- The **selector list** on every multi-value settings row.

Ray tracing is left in a partially broken state ([README, Known limitations](README.md#known-limitations)).

## 1.2 — 2026-12-04

The first native cheats (the eight), the Cheats tab's translated rows, and the RT 10B alpha-cutout work; upstream 0.5.1.

## 1.1 — 2026-12-03

Adaptive VSync, `refresh_cap`, the guarded texture heap, the present-mode enumeration fix; upstream 0.5.1.

## 1.0 — 2026-12-03

The first release of the fork: the graphics suite, the free camera, the profiler, the rebuilt menu; upstream 0.5.1.
