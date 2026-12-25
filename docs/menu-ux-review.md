# F1 settings review and plan

This review is about the menu up to 1.8.0. The menu described in [menu.md](menu.md) replaced it.

## Status

The review below describes the menu as it was; the plan has been carried out on branch `menu-ux`, with these results.

| Item | State |
|---|---|
| P0: present modes paired by value, colour profile list and arrows through one handler, Reset all over the whole table with Dream Home kept, confirmations with Continue first and Esc / B closing, TKMM *Restore author defaults* on a deliberate press | Done; `tests/menu_reset_bindings_test.py` covers the reset scope |
| P1: quick save greyed out off game 1.4.3, its keys shown and opening their Keybinds cells | Done |
| The 16 pages in four groups (Graphics, Play, Content, System), rows moved as proposed; old names still found by search | Done; `tools/menu_map.py`, the settings-menu pages, gallery, `docs/menu.md` and README updated |
| Link rows with the current value (`›`), Back over jumps, per-page row memory, **Jump to section** on long pages | Done |
| `changed` instead of `default`, `restart needed` only when the value differs from the one the game started with | Done |
| Mods: *Open mods folder* first, **Configure options** with a count, *Choose one* / *Chosen*; Texture packs: installed packs first, a conflict row that opens the overriding mod | Done |
| **Find a setting** (`Ctrl+F`): every page indexed as drawn, typo-tolerant scoring, aliases, results with page and section, Enter opens the first | Done; `tests/menu_search_test.py` |
| Device preset preview (what it sets, current values in brackets) and a save-failed notice | Done |
| Translations of the new strings | The page names, group names, search hint, section picker and `changed` are in all 12 catalogs; the longer descriptions fall back to English until the TranslateGemma pass before release |
| Installer `_desktop_resolution` against `cfg_recommended_preset`, rail scrolling at high DPI, the Amiibo timer wrap, a visible divider grip | Not done |
| Player tests (below) | Not run |

**Recommendation — keep the three columns and change what players see first.** The current menu looks cohesive.
It gets harder to use once a player knows the outcome they want but has to guess which tab owns it. A player looking
at **Performance overlay** on Screen has a good reason to expect the frame rate limit nearby. Today it is on General.

This review covers all 16 tabs and eight detail shots in the [Windows 1.4.3 gallery](settings-gallery.md) on
**game 1.2.1**, plus the working tree at `a7b432e2` with local changes. Device recommendations, backups, TKMM
options and Dream Home also received a source review. The gallery predates some of those changes. The findings
below come from screenshots and source inspection. The proposed player tests have yet to run.

## What looks good

- The old Screen tab showed the whole navigation list. Green locates the page, gold marks focus,
  and the help pane leaves the setting visible while explaining it. Keep the typography, palette, and adjustable split.
- [Menu backgrounds](images/focus/background.png) keep the image outside the reading area. The dark panel still
  works on a bright background. Keep **Continue** prominent and separated from Restart and Quit.
- [Descend](images/focus/descend-conflict.png) is still selectable when blocked. Its help names the conflicting
  mod and explains the remedy. Use this pattern for missing hardware, game versions and prerequisites.
- Free camera displays its current shortcut and links to the binding. Use the same
  pattern wherever a feature and its shortcut live apart.

## Where players lose the trail

The old Color tab shows about nine rows at once. The current menu map finds
53 settings across Color's conditional branches. Only the active profile's rows appear, but even in SDR
someone looking for HDR has to scroll through several screens of grading controls. Put output first and let
players jump straight to a section such as Presets, Tone or Clarity.

| Player goal | What gets in the way today | Proposed route and wording |
|---|---|---|
| Get a smooth picture | Screen offers the profiler before the device recommendation. General owns the cap and frame generation. Mods calls its link “60 FPS patch” even at other caps. | **Display → Recommended for this PC** previews changes. **Performance → Frame rate limit** owns the cap. Display and Mods link to its current value. |
| Turn on HDR | The Screen link mentions HDR but lands on Color profile. The HDR switch follows grading, LUTs and clarity. | **Color & HDR → HDR output** first, with current output and requested output together. Link there directly from Display. |
| Enable quick save and find the keys | Controls says “the two rows below”. The keys moved to Keybinds. The nearby shortcut lands on Screenshot. Backup counts live under General. | **Gameplay & saves → Quick save and load** shows the assigned keys and links to their cells. Follow with **Backups kept after saving** and **Backups kept at startup**. |
| Take a clean photo | Camera has two settings and a link labeled “Its own tab”. Free camera shows “Hide game HUD · Off” beside “Hide HUD with free camera · On”. [Keybinds](images/tabs/keybinds.png) says to enable Free camera “above”. | **Camera & photo** has separate **Game camera** and **Free camera** sections. Show the effective automatic HUD rule and the independent manual shortcut. Link the disabled binding to the enabling switch. |
| Change a controller or audio device | Stick dead zones follow mouse and gameplay options. The audio device follows five individual cue mutes. | **Controls** starts with layout, prompts, sticks and gyro. **Sound** starts with master volume, device and speakers. Group cue mutes below the mixer. |
| Find a mod conflict | [Texture packs](images/tabs/texture-packs.png) puts acquisition first even with a pack installed. A clipped name and “See Mods for details” leave the player to match entries. | Show installed packs first when present. **View conflicts** opens the matching entry and names the winner. Explain that ordinary mods take file priority over texture packs regardless of order. |
| Set up the ZGW map | “Link coordinates” and “Coordinates feed” sit under General → Running. The distinction matters to someone who wants a clean screen. | **General → Integrations** offers **Show coordinates on screen** and **Share coordinates with ZGW map**. Link from Mods when ZGW is present. |

These routes follow [menu.cpp](../runtime/ui/menu.cpp) functions `tab_screen`, `tab_general`, `mods_builtin_rows`,
`tab_color`, `tab_controls`, `tab_keybinds`, `tab_freecam`, `tab_sound` and `tab_texpacks`. See also
[freecam.c](../runtime/freecam.c) `freecam_hide_hud_active` and [overlay.c](../runtime/overlay.c) `overlay_beats`.

## Fix misleading behavior first

| Priority | Source finding | Acceptance check |
|---|---|---|
| P0 | **Adaptive and Immediate are reversed.** `tab_screen` lists Adaptive third. [cfg.c](../runtime/cfg.c) `metas` puts `immediate` third. [option_rows.cpp](../runtime/ui/option_rows.cpp) `opt_choice` pairs by position. | Pair each label explicitly with its value. Exercise arrows and the list, reopen, and check the requested mode against [gfx_present.c](../runtime/gfx_present.c) `pick_present_mode`. Label any driver fallback separately. |
| P0 | **Custom color maps to `vivid`.** `tab_color` supplies five labels for seven stored choices. Stepping onto Custom can reset the grade. `select_draw` writes a list choice directly, bypassing the preset callback used by arrows. | Give both input paths one change handler. Punchy produces identical slider values either way. Custom preserves edited values. Test SDR and HDR separately, including existing preset files. See [vk_color_grade.c](../runtime/vk_color_grade.c) `vk_color_apply_builtin_preset`. |
| P0 | **Reset all has a silent cutoff.** `reset_all` visits 256 of 346 metadata entries, then adds bindings. It skips `COLOR_LUT` onward, including backups and gameplay options. In this branch, resetting [Dream Home](mods.md#bigger-dream-home) to Off can put an expanded home at risk. | Define and preview the scope. Enumerate eligible settings without a fixed count. Exclude save-sensitive options from bulk reset and explain why. Test the first omitted and last entries, bindings, overrides and Cancel. |
| P0 | **Some actions are too easy to trigger.** The local TKMM defaults row treats left/right as activation. Quit leads with the destructive action. Reset and Quit do not share Restart's cancellation handling. | Require deliberate activation for **Restore author defaults**. Use Cancel first and block page changes in every confirmation. Esc or controller Back closes one layer and restores its caller. Test with keyboard and pad. |
| P1 | **Quick save can look enabled on unsupported versions.** [quicksave.c](../runtime/quicksave.c) `quicksave_on` requires game 1.4.3. | On 1.2.1 show **Requires game 1.4.3** on a focusable inactive row. On 1.4.3 show the actual bindings, including remaps. Replace positional directions in [ui_text.c](../runtime/ui_text.c) across languages. |

## Proposed navigation

Keep the rail at 16 destinations. Combine the two camera pages under one clearly divided heading to make room for
Performance. Keep the game's field of view separate from the photo lens. Use an always-visible section picker on
long pages so a controller user can jump to a section without typing or opening every section in sequence.

| Rail group | Pages in order | Placement rules |
|---|---|---|
| Graphics | **Display**, **Performance**, **Image quality**, **Lighting**, **Color & HDR** | Display owns window, output resolution and final scaling. Performance owns cap, frame generation, queue, background cap and overlay. Show profiler controls in Pipeline mode. Image quality starts with scene upscaling and render scale, then anti-aliasing, textures and distance. Label the effective scale when an upscaler controls it. |
| Play | **Gameplay & saves**, **Camera & photo**, **Controls**, **Keybinds** | Move Quality of life and gameplay tweaks into Gameplay & saves. Give saves a visible section shortcut. Camera sections cover Game camera, Free camera, Lens, Time and Paths. Controls owns device behavior. Keybinds owns the editable assignments. |
| Content | **Mods**, **Texture packs**, **Cheats**, **Amiibo** | Keep the four destinations visible. A mod with options gets **Configure** and a count. Mark required single choices as **Choose one** and use switches for independent options. Put **Open mods folder** above the list. |
| System | **Sound**, **General**, **Advanced** | General leads with languages, then menu appearance, updates and version. Group play time, background behavior and integrations. Keep diagnostics and troubleshooting in Advanced. |

Keep existing configuration keys and accept old page names in search. Where a feature belongs in two places, link
to one editor and display its current value. Each link should land on the named row, open its section and preserve
the previous page, focus and scroll position for Back.

## Visual changes worth making

1. **Make actions look different.** Use a labeled switch for On/Off, a list indicator for choices, a visible range
   and editable value for sliders, and a right arrow for a link. Use verbs for actions. Style read-only status as
   text. Offer **Custom…** in size and rate lists to remove duplicate preset and exact-value rows.
2. **Make exceptions easy to spot.** Remove repeated “default” stamps. Show the default and reset action in help.
   Distinguish **Changed** from **Restart required**. Count only differences from active startup values in the
   restart summary. Reverting a change clears it. A failed save stays visible.
3. **Keep the focused row readable.** Put the full label at the top of help, followed by one plain sentence,
   any prerequisite, performance cost and a controller-accessible **Details** view. Wrap the cut-off
   [Amiibo timer](images/tabs/amiibo.png) and match its blue controls to the rest of the menu. At high DPI,
   scroll the rail independently and move help into Details if the three columns no longer fit.
4. **Use the empty title space.** Add **Find a setting** and input-specific hints for changing pages and going
   back. Retain the current Continue placement and confirmations. Give the draggable divider a visible grip.

## Delivery order

1. **Correct values and actions.** Ship the P0 checks and the version gate above. Preview the device recommendation
   before applying it, show which values will change, and check the save result. Compare
   [presets.py](../installer/presets.py) `_desktop_resolution` with [cfg.c](../runtime/cfg.c)
   `cfg_recommended_preset` on a 1920×1200 mid-range desktop. Setup can keep 1920×1200 where F1 picks 1920×1080.
2. **Prove the routes in the current layout.** Correct the help text and add exact jumps for FPS, HDR, bindings,
   and conflicts. Extend `go_to` and `layout_menu` in [menu.cpp](../runtime/ui/menu.cpp) with per-page memory
   and a return path for explicit jumps. Keep ordinary tab cycling out of Back history. Try these routes before
   changing familiar tab positions. Use the mod's identity to resolve its current row after reordering. Resolve
   binding targets to the correct cell through [binds_page.cpp](../runtime/ui/binds_page.cpp) `binds_key_row`.
3. **Test the proposed rail and rows.** Implement the page map above in a prototype, then check it with players.
   Start with Display, Performance, Camera and Gameplay. Apply the same control and status rules to Mods and
   Amiibo. For TKMM match `mods_select_option` in [mod_options.inc](../runtime/mod_options.inc). Distinguish
   conflicts computed at startup from pending changes to order or options. Keep old guide links working and
   update the page order used by screenshot tests.
4. **Add global search.** Index stable destinations, localized labels, prior names and aliases such as `fps`,
   `frame cap`, `photo mode`, `F6`, `DLSS` and `ZGW`. Include installed content and conditional controls.
   Searching for a hidden setting should explain its prerequisite and offer a jump to it. Results show the page,
   section and value. Selecting a result only moves focus. Back returns to the query. Add text input to
   [menu_win.cpp](../runtime/ui/menu_win.cpp) and [menu_sdl.cpp](../runtime/ui/menu_sdl.cpp) and suppress Q/E
   tab changes while typing. The section picker remains usable with a pad alone.
5. **Verify and update the guides.** Localize navigation and search terms. The Keybinds label currently falls
   back to English in all 11 other catalogs. Check long translated labels, CJK mod options and 720p at 100–200%
   scaling, 1080p and ultrawide. Refresh the gallery, controls guide and [menu_map.py](../tools/menu_map.py)
   `render_overview`. Its diagram omits Restart and its save explanation contradicts [option_rows.cpp](../runtime/ui/option_rows.cpp)
   `apply` and `opt_save_tick`. At review time `python tools/menu_map.py --check` flags the overview, Advanced,
   General, Quality of life and Texture packs. Regenerate and rerun that check with the final layout.

## How to decide whether it is better

Give five players the same tasks on the existing menu and the proposal. Alternate which version they see first.
Run a keyboard/mouse pass and a controller pass without search. Ask them to cap the game at 90 FPS, find HDR,
change the quick-save key, hide the HUD for a photo, locate the backup limit, and identify which mod overrides a
texture pack. Use game 1.4.3 for quick save and a prepared conflict for the last task.

Record first tab chosen, wrong turns, time to the correct row and unintended changes. **Proposed acceptance target**
is at least four of five players finding each destination unaided within 15 seconds, with zero accidental changes.
Repeat with search and check that each alias opens the exact setting, including blocked cases. If players still
miss a destination, test a clearer label or a direct link before adding another tab.
