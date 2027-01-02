# Controls

Input comes from the first SDL3 gamepad, the keyboard and the mouse, merged into one Switch controller (`runtime/input_win.c`). Buttons are ORed; each stick takes the source with the larger deflection. Keys and mouse buttons count only while the game window is in the foreground. `TOTK_INPUT=none` disables both (automated runs). `TOTK_*` settings can also be set in `totk.ini` next to `totk.exe` (`input = none`, `motion = 0`, `rumble = 0`); the environment overrides the file. `TOTK_RUMBLE_STRENGTH` is the rumble strength in percent (0 to 300, default 130; 0 is the same as `rumble = 0`). `TOTK_RUMBLE_CURVE` is the exponent applied to the amplitude before the strength (0.2 to 1.5, default 0.6; lower makes weak pulses stronger, 1 is linear). `TOTK_RUMBLE_TRIGGERS=1` also drives the impulse triggers of an Xbox pad.

**Gamepad only** in F1 → Controls (`gamepad_only = 1` under `[input]`, or `TOTK_GAMEPAD_ONLY=1`) keeps the mouse
free and ignores physical keys, clicks, movement and scrolling during gameplay and in the game's menus while a
controller is connected. The default is off. Disconnect the controller to use the keyboard and mouse again.
While connected, the controller also disables the quick save and load keys (F6 and F7 by default), the walk key and the free camera key in this mode.
The setting stays on for the next connection. F1, F10, the settings menu, text entry, input scripts and the screenshot, colour grade bypass and HUD toggle keys still work.

`TOTK_PAD_LAYOUT` (`pad_layout`, the *Button layout* row on *Controls › Controller*, live) picks which face button is Switch A, and with it moves the four face buttons as a whole:

- `nintendo`: by position, as on a Switch (the table below). Each action sits where it does on a Switch: on a PlayStation pad attack (Y) is square, jump (X) triangle, A circle and B cross.
- `xbox`: south A, east B, west X, north Y, as an Xbox pad labels them; on a PlayStation pad cross is A, circle B, square X, triangle Y, so attack is on triangle.
- `western`: A and B as with `xbox` (south A, east B), X and Y where a Switch has them (west Y, north X). Confirm and interact are the bottom button, and attack stays on the left one (labelled X on an Xbox pad, square on a PlayStation pad) with jump on the top one.
- `auto` (default): `nintendo` for a pad whose east button SDL reports labelled A (Switch Pro Controller, Nintendo-layout pads), `xbox` for the others.

A remapped button sits on top of the layout (Remapping, below): changing the layout later still swaps the face buttons, remapped ones included. The log names the layout in effect (`input: gamepad layout ...`); the menu shows it under *Automatic*. Which controller's buttons the game's prompts show is `TOTK_PROMPTS` (see Button prompts below). 0.1.9's `pad_layout = xbox_prompts` is read as `pad_layout = nintendo` with `prompts = xbox`, and the menu writes it that way.

| Switch | Gamepad (by position, Nintendo layout) | Keyboard and mouse | Action in the world |
|---|---|---|---|
| Left stick | left stick | W A S D | move |
| Right stick | right stick | mouse; arrow keys as a second source | camera |
| Y | west | left mouse button, T | attack |
| ZL | left trigger (over 50%) | right mouse button, Z | shield, lock on |
| ZR | right trigger (over 50%) | F, X | bow |
| X | north | Space | jump |
| B | south | Left Shift | run, cancel |
| A | east | E | interact, pick up |
| L | left shoulder | Q | abilities |
| R | right shoulder | R | throw weapon |
| Left stick click | left stick click | Left Ctrl | crouch |
| Right stick click | right stick click | C | first-person view |
| D-pad left, up, right, down | D-pad | 1 2 3 4 | quick-select |
| Plus | Start | Tab | menu, inventory |
| Minus | Back | M | map |
| Right stick shaken left and right | shake the right stick | G | detach a fused part from what Ultrahand holds |

Esc is unbound in the game; it opens the settings menu and releases the mouse cursor (see Mouse camera), and `cursor_key` (F9 by default) releases the cursor the same way without the menu, its next press capturing it again. Z and X duplicate ZL and ZR so menu pages turn with two neighbouring keys; the menu tabs (L, R) are Q and R. T duplicates Y for the game's menus, where the left mouse button is A while the pointer is shown (sort the inventory with T). The mouse wheel zooms the Purah Pad's map and its camera, steps the game's menus and the d-pad strips (see Mouse in the game's menus), and is unbound elsewhere. The bindings are `input_map` in `runtime/input_map.c`: for every Switch button its keys (platform-neutral key ids) and its gamepad buttons, each by position or as the face button with that letter, which the layout in use decides; `runtime/input_win.c` and `input_sdl.c` translate the system's key codes, `runtime/input.c` SDL's gamepad buttons.

## Xbox and PlayStation button prompts

`TOTK_PROMPTS` (`prompts`, the *Button prompts* row on *Controls › Controller*, read at start) picks the controller whose buttons the game's prompts show: `nintendo` (default) keeps the game's own, `xbox` shows an Xbox controller's, `playstation` a PlayStation controller's, `pc` the keyboard and mouse (PC button prompts, below).

- L, R, ZL, ZR, Plus and Minus become LB, RB, LT, RT, Menu and View, and the d-pad prompts a cross with an arrow for each direction meant. The letters on the keys are cut out in the game's own text font.
- A, B, X and Y name the label of the button the pad layout presses, so each prompt names the button to press. `pad_layout = nintendo` plays an Xbox pad by position: the right button, labelled B, does Switch A (interact, confirm), and the bottom one, labelled A, does Switch B (run, cancel), so the prompts swap A with B and X with Y. `xbox` and `auto` put Switch A on the button labelled A, and the letters stay. `western` puts A and B on the buttons labelled so and X and Y where a Switch has them, so the prompts swap X with Y only: attack (Switch Y) shows X.

| Switch | `nintendo` layout | `xbox` or `auto` layout | `western` layout |
|---|---|---|---|
| A, B, X, Y | B, A, Y, X | A, B, X, Y | A, B, Y, X |
| L, R | LB, RB | LB, RB | LB, RB |
| ZL, ZR | LT, RT | LT, RT | LT, RT |
| Plus, Minus | Menu, View | Menu, View | Menu, View |
| D-pad | cross | cross | cross |

The action prompt (`DoCommand_00`) shows its button in a diamond whose shape gives the face buttons' positions as on a Switch, with the other three letters around it. With `nintendo` its letters are swapped with the rest and every one names the button in that place. With `xbox` and `auto` the letters stay and the diamond is laid out as an Xbox pad: A at the bottom, B on the right, X on the left and Y at the top, the button the prompt names lit in its place, its bar reaching left from X and right from the others (`tools/make_romfs_patches.py`, `bflyt_xbox_diamond`: the panes of `blyt/DoCommand_00.bflyt` take their partner's place, A's of B and X's of Y). With `western` only A and B trade places (A at the bottom, B on the right) and X and Y keep theirs, with their letters swapped so the top one reads Y and the left one X. The sticks keep the Switch icons, and so do prompts drawn as fixed images (some tutorial animations).

### PlayStation

`prompts = playstation` shows a PlayStation pad's buttons: the face buttons as ○ (circle), × (cross), △ (triangle) and □ (square), L1, R1, L2 and R2 on the shoulders and triggers, Options and Share on Plus and Minus, and the d-pad as a cross. Each prompt names the button to press, so the shapes follow `pad_layout`:

| Switch | `nintendo` layout | `xbox` or `auto` layout | `western` layout |
|---|---|---|---|
| A, B, X, Y | ○, ×, △, □ | ×, ○, □, △ | ×, ○, △, □ |
| L, R | L1, R1 | L1, R1 | L1, R1 |
| ZL, ZR | L2, R2 | L2, R2 | L2, R2 |
| Plus, Minus | Options, Share | Options, Share | Options, Share |
| D-pad | cross | cross | cross |

The game's text fonts already have the four shapes (U+25CB, U+00D7, U+25B3 and U+25A1), so the action prompt's diamond uses them as text; the action prompt's button image and the button guide's images are drawn with the same shapes. The game loads `romfs-patches-playstation` (`pad_layout = nintendo`) or `romfs-patches-playstation-xbox` (`xbox`, `auto`) in place of `romfs-patches`; the setup writes both with `tools/make_romfs_patches.py --prompts playstation` and `--prompts playstation-xbox` (`tools/button_icons.py`, `playstation_icons`). With `xbox` and `auto` the diamond is laid out as for the Xbox prompts: × at the bottom, ○ on the right, □ on the left and △ at the top. At a game resolution of another shape the prompts follow the shape's UI layout as the Xbox ones do (below).

The prompts are part of the game's fonts, textures and messages, so they follow the layout and not the bindings. A button remapped with a `bind_` line or on *Controls › Keybinds* keeps the prompt the game draws for it, which then names the wrong button. Use the Xbox or PlayStation prompts with the default bindings.

The game reads its UI archive and fonts once at boot, so the prompts change at the next start, also after `pad_layout` changes between `nintendo` and the others (the menu says *prompts change after restart*); the buttons change at once. Under that note the menu offers *Restart now*, as does its bottom row on every tab: after a confirmation it writes `totk.ini`, closes the game as *Quit game* does and starts the game again with the same command line, which waits until the old process is gone before it opens the log and the saves (`runtime/window_state.c`, `gfx_window_closed`; `plat_restart` and `plat_restart_wait` in `runtime/platform/win32.c` and `linux.c`). Progress since the last save is lost, as with *Quit game*; while the game writes a save, the confirmation waits. With `prompts = xbox` the game loads `romfs-patches-xbox` (`pad_layout = nintendo`) or `romfs-patches-xbox-label` (`xbox`, `auto`) next to `romfs-index.bin` in place of `romfs-patches` (`runtime/rom_patches.c`, `rom_patches_load`; `runtime/input_map.c`, `input_prompts_folder`): the same 60 fps patches, with the prompts drawn from the game's own files by `tools/make_romfs_patches.py --prompts xbox` or `--prompts xbox-label` (`tools/button_icons.py`, after MacNativeGames' `make_button_icons.py`), which the setup runs next to the plain one:

- every prompt but the button guide in play is text in the button font, `scft/External.bfotf` in each `Font/Font*.Nin_NX_NVN.bfarc.zs`: glyphs U+E040 to U+E043 (A B X Y), U+E044 to U+E047 (L R ZL ZR), U+E04B and U+E04C (Plus, Minus), U+E049 and U+E060 to U+E065 (the d-pad). fontTools writes the font again, so the archives grow and the folder also carries the resource size table (`System/Resource/ResourceSizeTable.Product.<n>...rsizetable.zs`) with their entries raised by as much; without that the game stops at start.
- the button guide in play draws L and ZL from the images `Nt_KeyTexL_00` and `Nt_KeyTexZL_00` of the Common archive's `timg/__Combined.bntx`, painted with the same icons. The action prompt draws its button from `Nt_KeyTexA/B/X/Y_00`, whose image data is swapped for `nintendo`, and the diamond's letters are text the game takes from `LayoutMsg/DoCommand_00.msbt` of each language's `Mals` archive (and the layout's own text panes behind it), swapped the same way.

`pad_layout = western` loads `romfs-patches-xbox-western` (`--prompts xbox-western`): the images, glyphs and letters of X and Y alone are swapped.

With `prompts = playstation` the game loads `romfs-patches-playstation` (`pad_layout = nintendo`), `romfs-patches-playstation-western` (`western`) or `romfs-patches-playstation-xbox` (`xbox`, `auto`) the same way, written by `tools/make_romfs_patches.py --prompts playstation`, `--prompts playstation-western` and `--prompts playstation-xbox`: the same 60 fps patches, with the face buttons' images and the diamond's letters drawn as ○ × △ □, the shoulders and triggers as L1 R1 L2 R2, Options and Share, and the button guide's L and ZL images. The game's text fonts already have the four shapes, so the diamond's panes and messages hold those characters instead of the letters.

The Switch prompts stay, with a note under *Button prompts* and a `RomFS overlay: ...` line in the log, when the folder is missing (an install made by an older setup, or one where the setup could not prepare it and showed a warning; running the setup again on the install folder writes it; an install whose setup's tools sit next to the game makes it itself, see below), when it fails its check, with a game resolution of another shape than 16:9 that has no folder of its own (below), and when a RomFS mod (a player mod or the `romfs_mods` folder) replaces one of its fonts: `romfs-patches` then loads in its place, where two overlays replacing one file would stop the game. A mod that replaces the UI layout archive (`UI/LayoutArchive/Common...`) or a message archive (`Mals/...`), as ZGW does, gets the prompts on its own copies instead: on the first start with that mod the Switch prompts stay (*fitted to your mods: on after a restart*) while the game runs `make_romfs_patches.py --prompts <style> --archive <mod's archive> --mals <mod's messages>` in the background. It writes `<profile>\prompts-mods\<folder>\<hash of the mod files>\`, and from the next start the mod's files are served with the prompts' edits (log: `RomFS overlay: <mod>: its <file> with the button prompts`). A changed mod file makes a new folder. This needs the setup's tools next to the game, as the missing folders above do. In a source build, `.venv-py314\Scripts\python tools\make_romfs_patches.py --version <ver> --prompts xbox` (and `--prompts xbox-label`) writes `build\<ver>\romfs-patches-xbox` (`-label`); `--prompts playstation` and `--prompts playstation-xbox` write `build\<ver>\romfs-patches-playstation` and `-playstation-xbox` the same way. It needs fontTools from `tools/requirements-py314.txt`. `--xbox-prompts` is the older name of `--prompts xbox`.

A missing prompts folder, at 16:9 or of a game resolution's shape, is made by the game itself on an install whose setup left its tools next to the game (`build-cache/rebuild.txt`): choosing those prompts or a pad layout that needs it, or starting the game with them selected, starts `make_romfs_patches.py --background` for it (`runtime/rom_folders.c`, `romfs_folders_prepare`; `runtime/ui/menu.cpp`, `folders_tick`, once the choice has stayed for 1.5 seconds). The note says *prompt files being made in the background; used at the next start*; when the tools did not start it says so and *Try again* starts them again. A source build has no `rebuild.txt` and keeps the notes above.

At a game resolution of another shape than 16:9 the game loads `romfs-patches-<style>-<w>x<h>` (`romfs-patches-xbox-<w>x<h>`, `-xbox-label-`, `-xbox-western-`, `-playstation-`, `-playstation-xbox-` or `-playstation-western-`) in place of `romfs-patches-<w>x<h>`: the same prompts with that shape's UI layout, `make_romfs_patches.py --prompts <style> --aspect <w>x<h> --reuse <install>\romfs-patches-<style> --out <install>\romfs-patches-<style>-<w>x<h>`. The setup writes it for the shapes of the connected displays and `output_res`, for the selected prompts only (installer Shapes step), as for the PC prompts below. At another size, without that folder, the Switch prompts stay (*off at this game resolution*) until the game has made it in the background (above).

## PC button prompts

`prompts = pc` (*PC* on the *Button prompts* row) shows the key or mouse button the default keyboard bindings press each Switch button with, whatever the pad layout. The game loads `romfs-patches-pc` in place of `romfs-patches`, written by `tools/make_romfs_patches.py --prompts pc` (`button_icons.py`, `pc_icons`), which the setup runs next to the Xbox ones:

| Switch | Prompt |
|---|---|
| A, B, X, Y | E, Shift, Space, left click (T in text prompts) |
| L, R, ZL, ZR | Q, R, right click, F |
| Plus, Minus | Tab, M |
| D-pad | 1 (left), 2 (up), 3 (right), 4 (down), as a cross or the keys of the directions meant |
| Left stick, its press | W A S D (or the keys of the directions meant), Ctrl |
| Right stick, its press | the mouse, with an arrow for each direction meant, C |

- The glyphs keep the width of the game's own, so the right-aligned guides do not run into their text. A key is a rounded square with its label cut out in the game's own text fonts (Shift: an arrow over its name); a mouse button is a mouse with that button filled and the others hollow.
- The button guide in play draws every button from images of the Common archive (`Nt_KeyTexA/B/X/Y/L/ZL_00`, `Nt_KeyTexLSt_00` and `_01`, the stick tilted and pressed): all of them are painted with the same icons. The letters of the action prompt's diamond are one character of the Normal font each: E, an arrow for Shift, a bar for Space, L and R for the mouse buttons.
- Y has two keys, the left mouse button and T. The button guide in play and the action prompt show the left button, which attacks there; the prompts in text (the menus' guides such as *Sort*, the dialogue log's) show T, because while a menu has the pointer the left button is that menu's A, and T presses Y everywhere (`PC_TEXT_KEYS` in `tools/button_icons.py`). With a `bind_y` line, the text prompts take its first key that is not a mouse button (its only key when all are mouse buttons).
- They follow the bindings of the install's `totk.ini` as the setup found them: its *Drawing the keyboard and mouse prompts* step passes the file as `--binds` (the first key of each `bind_` line), and the keyboard defaults without one. After a change on *Controls › Keybinds* run the setup again: that step alone runs, since it is keyed by the `bind_` lines (`Prompts` in `installer/core/buildparts.py`). The Xbox prompts follow the defaults.
- At a game resolution of another shape than 16:9 the game loads `romfs-patches-pc-<w>x<h>` in place of `romfs-patches-<w>x<h>`: the same prompts with that shape's UI layout, `make_romfs_patches.py --prompts pc --aspect <w>x<h> --reuse <install>\romfs-patches-pc --out <install>\romfs-patches-pc-<w>x<h>`. The setup writes one for each of the fifteen sizes it lays the UI out for, so on a display of one of those shapes the game resolution follows the display with these prompts too. At another size, without that folder, the Switch prompts stay (*off at this game resolution*).

## Window keys

| Key | Gamepad | Action |
|---|---|---|
| F1 or Esc | Minus and Plus together | open or close the settings menu; the game gets no input while it is open |
| F10 | L3 + R3 (both stick clicks) | performance overlay: off, frame rate, full panel |
| F11 | | fullscreen on or off, saved to `totk.ini`: borderless, or exclusive when that was the last *Window mode* picked |
| F9 (`cursor_key`) | | with `mouse_sens` above 0 and `mouse_camera` not `off`: release the cursor from the mouse camera, or capture it again, without the settings menu (`mouse_camera = off` keeps it free for good) |
| F6, F7 | | with `quicksave = 1`: quick save and quick load, as in Half-Life, with no menu; `quicksave_key` and `quickload_key` choose other keys ([Quick save](#quick-save)) |
| `screenshot_key` (`none` by default) | Home / Guide (`screenshot_pad`) | save the next presented frame as a PNG in `screenshots/` ([Screenshots](#screenshots)) |
| `color_bypass_key` (`none` by default) | `color_bypass_pad` (`none` by default) | toggle **Bypass grade (A/B)** live without opening the menu (configured on the **Keybinds** tab) |
| `effects_bypass_key` (`none` by default) | `effects_bypass_pad` (`none` by default) | switch every picture effect of the port off for a before/after look, and back on with all settings as they were ([Compare without effects](graphics-suite.md#compare-without-effects)) |
| the key left of 1 | | with `dev_console = 1` in `totk.ini`, or after a start with `-dev`: the [developer console](#developer-console) |

The Minus+Plus combo never reaches the game. In the menu the arrow keys, the D-pad or the left stick move, Enter or A selects, Q and E or L and R switch tabs, Esc or B goes back (Switch button names, as in the table above).

### Developer console

A line to type commands in, over the running game, for testing. It is off by default. The game gets no keys while it is open;
the same key or Esc closes it. Tab completes a command, Up brings back the last ones. It is in English only.

| Command | What it does |
|---|---|
| `help [command]`, `clear` | the list, or how one goes; empties the window |
| `pos` | where Link is: east, north and height as the minimap shows them |
| `tp <east> <north> <height>`, `tp <saved place>`, `tp places`, `tp back` | takes Link there, as the menu's *Teleport* page does |
| `give rupees <n>` | adds rupees |
| `give <item> [n]` | drops up to 20 of something from the spawn list in front of Link, by the name the game shows or the actor's |
| `spawn <actor> [count=<n>] [distance=<m>] ...`, `spawn remove` | the input script's `SPAWN` line |
| `time [<hour>[:<minute>]]`, `time game` | shows or sets the time of day; `game` gives it back to the game |
| `get <setting>`, `set <setting> <value>` | any setting of `totk.ini`. As in the menu, `set` counts at once where that is possible and is kept |
| `bench [start\|stop]` | the 60 s benchmark |

## Remapping

The *Keybinds* tab of the settings menu lists all port hotkeys at the top, followed by every Switch button, the eight stick directions the keys drive (movement and camera) and the shake key, each with two key cells and two controller cells: either button presses it, so a back paddle can jump while the face button goes on jumping, and works in menus. Select a cell, press A or Enter, then press the new key, mouse button or controller button; Esc or five seconds without a press cancel, and a controller button cancels a key cell. Delete, Backspace or X clears the selected cell. A key another action has moves to the new one (the description names the action it left); a controller button swaps with the one it replaces, or simply moves when the cell was empty. The *Button layout* row heads the buttons, and the remaps sit on top of it: a face button (south, east, west, north) chosen in either controller cell follows the layout, so switching between Nintendo and Xbox later moves it with the other face buttons, while any other button (a shoulder, the d-pad, a back paddle) is physical and stays where it is in both layouts. Putting every button back as the layout in use has it, or *Reset all buttons*, returns to the defaults. F1, F8, F10, F11 and Esc cannot be bound (the menu, the flight recorder and the window keep them). Punctuation keys are named by their place on a US keyboard; the menu shows the character the keyboard layout in use puts there.

The tab writes `totk.ini` lines, one per Switch button or stick direction: `bind_<button> = <entry>, <entry>, ...`. The button is `A B X Y L R ZL ZR PLUS MINUS LEFT UP RIGHT DOWN LCLICK RCLICK`, or a stick direction `LSTICK_LEFT LSTICK_UP LSTICK_RIGHT LSTICK_DOWN` (movement, W A S D by default) and `RSTICK_...` (camera, the arrow keys), or `SHAKE` (keys only, G by default). An entry is `pad:<name>` or `key:<name>`:

- pad names: `south east west north l r zl zr start back lstick rstick dpad_left dpad_up dpad_right dpad_down lpaddle1 rpaddle1 lpaddle2 rpaddle2 touchpad capture` (`zl`, `zr` are the triggers; the paddles are the back buttons of an Xbox Elite, DualSense Edge or Steam Controller, upper pair 1, lower pair 2; `touchpad` is the touchpad click of a DualSense or DualShock 4; `capture` is SDL's `MISC1` button — the Capture button of a Switch Pro Controller, Share on an Xbox Series pad, or the mute button of a DualSense; no Switch button has the paddles, touchpad or capture by default)
- key names: `a` to `z`, `0` to `9`, `f2` to `f7`, `f9`, `f12`, `num0` to `num9`, `space tab enter backspace lshift rshift lctrl rctrl lalt capslock insert delete home end pageup pagedown up down left right`, `num_add num_sub num_mul num_div num_decimal`, `minus equals lbracket rbracket semicolon apostrophe comma period slash backslash grave`, `mouse_l mouse_r mouse_m mouse_x1 mouse_x2`
- `pad:face_a`, `pad:face_b`, `pad:face_x` and `pad:face_y`: the face button the layout gives Switch A, B, X or Y (east, south, north and west in `nintendo`; south, east, west and north in `xbox`; south, east, north and west in `western`), so the entry moves with `pad_layout`. The Keybinds tab writes these for the face buttons.
- `key:default` and `pad:default` keep that part's defaults (`pad:default` is each layout's own button).
- `none` leaves the button unbound.

A line replaces every default of that button, pad and keyboard, so list the keys you still want or use `key:default`. Pad names are physical positions, so a line means the same in both layouts and replaces the layout's own button for that Switch button; the `face_` names follow the layout instead. Stick directions take keys only: the controller's sticks and the mouse camera always work. Buttons without a line keep the table above, less any key a line binds: with `bind_X = key:t`, T presses X only, not also Y. Names are case-insensitive. An invalid entry logs one `input: bind ...` line and is skipped; a line without a valid entry changes nothing. The `TOTK_BIND_<button>` environment variables work like any other setting. A changed line applies at once (`runtime/input_win.c` builds the tables again at its next poll).

A pad that reports its face buttons swapped (A/B and X/Y, as some GuliKit models do) is fixed with:

```
bind_A = pad:south, key:E
bind_B = pad:east, key:lshift
bind_X = pad:west, key:space
bind_Y = pad:north, key:mouse_l
```

## Free camera

On game 1.2.1 and 1.4.3, one gamepad button or combo, or one key, runs the free camera:

| Press | Free camera off | Flying | Locked |
|---|---|---|---|
| tap | starts flying from the game camera's view | locks the view; Link gets the controls | flies on from the same view |
| hold half a second | starts flying | back to the game's camera | back to the game's camera |

So you can go back and forth to correct the framing or change Link's clothes: position, angle, roll and zoom stay. A
note at the top of the picture says so when a flight starts and at its first lock. *Leave the free camera* on the Free
camera page, or the optional `freecam_exit_pad` and `freecam_exit_key` (both `none` by default), leave as well, for a
pad whose button sends no long press; the menu offers the Home button, among others.

To do it all with taps, turn on *Free camera button also leaves* on the Keybinds tab (`freecam_cycle = 1`): the tap on a
locked view then goes back to the game's camera, so one button, Home for example, goes through flying, locked and off.

It is off by default: turn on *Free camera* on *Camera › Free camera* (`freecam_patch = 1`) and restart. `freecam_pad`
defaults to `capture` (a Switch Pro Controller's Capture button, Share on an Xbox Series pad, or the DualSense's mute
button — unbound in the game, so toggling the camera never triggers a Switch action), and `freecam_key` defaults to
`none`. Both can be changed in `totk.ini` or on *Controls › Keybinds* (for example ZL+ZR+L3, LT+RT+L3 on an Xbox pad, the
Home button, and F2; `none` turns one off). An input script can press the combo as a
gamepad would; the keys bound to its buttons do not. While the free camera moves, the world goes on but the game gets
no input, so Link stands where he was.

While the free camera flies, `freecam_warp_pad` (ZL+ZR and the bottom face button by default: LT+RT+A on an Xbox pad)
or `freecam_warp_key` (T by default) teleports Link to where the camera is and switches the free camera off, so he is
yours again at once. There is no distance limit. Link keeps the camera's height, so from high up he falls (and can
take fall damage), and a far place can still be loading when he arrives. The buttons of the combo reach the game only
once they are let go. Both are on *Controls › Keybinds* and change live; `none` turns one off.

Hold `freecam_slow_pad` (the left stick's click by default) or `freecam_slow_key` (Left Shift by default) in flight to
move, turn, roll and zoom at a fifth of the speed, for exact framing. Both are on *Controls › Keybinds* and live.

More hotkeys work in flight. On a gamepad hold both triggers and press the button; positions are those of the pad, so
*left face button* is X on an Xbox pad.

| Hold ZL + ZR and press | Key | What it does | Settings |
|---|---|---|---|
| left face button | H | the camera goes back to Link and flies on from there; zoom and roll stay | `freecam_back_pad`, `freecam_back_key` |
| right face button | U | puts Link back where he stood before the last teleport | `freecam_undo_pad`, `freecam_undo_key` |
| D-pad up | K | adds a keyframe to the camera path | `freecam_path_add_pad`, `freecam_path_add_key` |
| top face button | P | plays the path, or stops it where it is | `freecam_path_play_pad`, `freecam_path_play_key` |
| D-pad right | V | goes to the next saved view | `freecam_view_next_pad`, `freecam_view_next_key` |
| D-pad down | B | saves the view in the first empty slot, never over another one | `freecam_view_save_pad`, `freecam_view_save_key` |
| D-pad left | L | locks on to the character in the middle of the picture, or goes back to Link | `freecam_lock_pad`, `freecam_lock_key` |
| right stick click | O | starts recording the flight, or ends it | `freecam_flight_rec_pad`, `freecam_flight_rec_key` |
| left stick click | I | plays the recorded flight, or stops it where it is | `freecam_flight_play_pad`, `freecam_flight_play_key` |

The undo key also works with the free camera off, for the moment right after a teleport; *Undo teleport* on the Free
camera page does the same. Each teleport can be undone once, until Link travels or a place loads. An undo while he
falls is safe: he takes no fall damage for the three seconds after it. After a long way
back he may bob up and down for a few seconds until the ground there has loaded. All are on *Controls › Keybinds* and live; `none` turns one off.

*Lock on to a character* works on people, enemies, horses and other animals (not fish or insects) up to 150 m away that no wall hides, near the
middle of the picture. Follow, aim, orbit, dolly zoom and automatic focus then work on that character; with follow and
orbit off, the camera aims at it. *Aim height* moves the point it aims at. The lock ends when the character leaves the
world or the free camera switches off.

*Stop at walls and ground* (`freecam_walls`, off by default) uses the game's own collision, which exists only around
Link: far away from him the camera still flies through everything. Water never stops it. Paths, saved views and recorded
flights ignore it.

A recorded flight (`freecam-flight.txt` next to `totk.exe`, one pose a line: seconds, x, y, z, yaw, pitch, roll, zoom)
lasts up to five minutes and stays until you record the next one. It plays at the same place in the world, whatever
follow, aim or orbit say. *Smooth the replay* evens it out without changing the recording. Runs of the input script
steer all of this with `PATH lock`, `PATH record 1`, `PATH replay 1`, `PATH walls 1`, `PATH smooth 0.5` and
`PATH status`, which logs the pose.

Camera paths are edited on *F1 › Camera › Camera paths*. Each keyframe can have its own time to the next one and its own
movement; without them the length of the whole path and *Even speed* decide, as before. Once one keyframe has either,
every keyframe is passed at its own second, and *Ease in / out* softens only the start and the end. *Position* puts the
camera at any second. *The whole path* moves and turns all keyframes about the root point, which is the middle of the
path until you set it at Link or at the camera. A path file (`freecam-paths/*.path`) holds one keyframe a line: x, y,
z, yaw, pitch, roll, zoom, seconds and movement (0 smooth, 1 even, 2 slow start, 3 slow stop, 4 both, 5 stay, then cut).
Older files without the last two load as they are.

*Actors on a path*, on the same page, gives an actor a copy of the path (`runtime/actor_path.c`). Record his path, give it
to him, clear it, record the camera's own, and *Play* runs both together on one clock. *Play / stop the actors* runs them
without the camera. The actor looks where he travels, and with *Walk along* on he walks or runs in step with the path
(`runtime/actor_walk.c`): the clip follows the distance covered, so his feet stay put on the ground, and the game's own animation is back
as soon as the path ends, stops or is forgotten. Past twice the pace his run was made for he slides a little. He glides in
the pose he has when *Walk along* is off, when the path hangs more than half a metre over the floor (*Stay on the ground*
off), and when his kind has no walking animation: fish, insects, Chuchus, Keese and Like Likes, for example. His
mind stays his own. The paths are forgotten when he leaves the world or the game closes.

*Pause the world* on the Free camera page, or `pause_key` and `pause_pad` on *Controls › Keybinds* (both `none` by default),
stops Link, enemies, physics, weather, effects and sound where they are. The free camera and the settings menu keep
working, so you can fly around a moment and take its picture. Press it again and everything goes on from there. It is
not there while the game pauses by itself (the inventory, a load, a film), and a teleport or a quick load ends it.

*Pause the world with free camera*, on the same page (`freecam_pause`, off by default), does it for you: the world stops
when the free camera starts to fly and goes on when you leave.

- **Locked view:** the world runs, because Link has the controls. Fly on and it stops again.
- **Your own pause wins:** if you paused before you opened the camera, the world stays paused after you leave.
- **Letting it run in flight:** the pause key, button or row ends the pause until you next open the free camera. A
  teleport, a quick save or load, or a place that loads does the same.
- **In the inventory or another pause of the game:** the camera's pause waits and starts when the game goes on.
- **Actors on a path:** the world runs while they travel, and stops again when the path ends.

The game HUD (hearts, minimap, icons, text) hides on its own while the free camera is on and comes back when it
leaves (`hud_toggle_auto = 1`, the default; the *Hide HUD with free camera* row on *Camera › Free camera*). A separate
rebindable toggle hides or shows it at any time, for a clean screenshot with the free camera off: `hud_toggle_key`
(F12 by default) or `hud_toggle_pad` (a gamepad button or combo, Home included; `none` by default), both on the
Keybinds tab and live. The F1 settings menu stays visible either way.

The game's menus always show, also with the HUD hidden: the inventory, the map, the ability wheel and the D-pad menus,
ZGW's among them. The text of a conversation shows while the free camera hides the HUD, so you can talk to people with
the view locked; it stays hidden if you hid the HUD yourself, with the toggle or with `freecam_hide_hud = always`.

`first_person_key` (none by default) or `first_person_pad` (`none`, `l+r+lstick` or `zl+zr+lstick`) turns the
first-person camera on or off in play on game 1.2.1 and 1.4.3, the same as the *First-person camera* row on Camera &
photo, and the change is saved. Both are on *Controls › Keybinds* and live. The game's own first-person view (right stick
click, C) is a separate thing and keeps its binding.

`ragdoll_key` or `ragdoll_pad` (`none`, `l+r+west` or `zl+zr+west`), both `none` by default, makes Link go
limp and tumble the way he was moving, on game 1.2.1 and 1.4.3. It is the game's own reaction to a heavy blow without
the blow: no damage by itself, and he gets up on his own. Falling off something still hurts. Pressing it again while he is limp does nothing. Both are on the Keybinds
tab and live.

`anim_key` or `anim_pad` (`none`, `l+r+north` or `zl+zr+north`), both `none` by default, plays the animation saved as
favorite on the Poses page (Camera tab), or stops the one that plays ([poses.md](poses.md)). Both are on the Keybinds
tab and live.

`zgw_pose_key` or `zgw_pose_pad` (`none`, `l+r+west` or `zl+zr+west`), both `none` by default, steps through ZGW's poses
while you play with ZGW ([poses.md](poses.md#zgws-poses)). Both are on the Keybinds tab and live.

`hood_key` or `hood_pad` (`none`, `l+r+east` or `zl+zr+east`), both `none` by default, lowers or raises
the Hylian Hood in play, on game 1.2.1 and 1.4.3, at every upgrade level and without a visit to Cece in Hateno Village.
Other headgear gets a short message. The change is part of your save, as when Cece does it. Both are on *Controls › Keybinds* and live.

With depth of field on (*Camera › Photos*), `dof_measure_key` (F5 by default) or `dof_measure_pad` (`none` by default)
measures the distance to whatever is in the centre of the frame and locks the focus there: it sets *Focus distance*
and switches *Focus mode* to Manual, with a short note at the top of the picture. The *Measure focus
distance* row does the same from the menu, and *Reset focus distance* returns the distance to 8 m.

`gloss_pick_key` or `gloss_pick_pad` (both `none` by default, *Controls › Keybinds*) makes the surface in the middle of the
picture glossy: a floor, a wall, a piece of an outfit. Each press goes one step on: satin, polished, wet, and back to the
game's own look. A note names the surface. It changes everywhere the game uses the same texture and is kept in
`glossy-surfaces.txt` beside `totk.ini`; *Graphics › Cel shading* lists the picked surfaces with their levels. On the
ground the key steps the *ground* slider of that page, as all ground types are one surface to the game. Skin, hair, eyes, most
grass and water stay as they are.

Press **F3** to place a light above Link or at the free camera. Press it again there to remove the light.
Under **Keybinds**, change **Place light key** (`world_light_key`) or assign **Place light button**
(`world_light_pad`). The controller shortcut starts off. Choose Capture, L + R + D-pad left or ZL + ZR +
D-pad left. Changes apply immediately. [Light settings and placement](graphics-suite.md#placed-lights)

With *Placed particles* on (**Graphics → Particles**), a key of your choice (`emitter_key`, none by default) or a gamepad
combo (`emitter_pad`: Capture, L + R + D-pad down or ZL + ZR + D-pad down; none by default) sets down a spot that gives
off particles at Link's feet or at the free camera. Press it again there to remove it.
[Placed particles](graphics-suite.md#particles)

Press **Insert** in play to spawn the [actor spawner](spawner.md)'s last setup again. Under **Keybinds**, change **Spawn
again** (`spawn_again_key`) or assign a controller shortcut (`spawn_again_pad`: L + R + North or ZL + ZR + North; off by
default).

Locked, the view stays where the flight left it and the game gets its input back. Link walks where the left stick
points on screen, as the game steers him by the camera it draws. The right stick and the mouse turn the game camera,
which still follows Link unseen.

The **Free camera** tab controls roll, live FOV, orbit mode, smoothing, movement and turn speeds, slow motion and
photo-mode depth of field. Its path recorder saves camera paths to `freecam-paths/`. See
[menu.md](menu.md#free-camera) for the rows and what each one does.

| Gamepad | Keyboard and mouse (default bindings) | Free camera |
|---|---|---|
| Left stick | W A S D | forward and back along the view, and sideways |
| ZR / ZL (RT / LT) | X / Z | straight up / down; a trigger by how far it is pressed |
| Right stick | mouse, arrow keys | turn (yaw and pitch; pitch stops 5 degrees short of straight up or down) |
| R / L (RB / LB) | R / Q | each press doubles / halves the speed, 0.25 to 512 m/s, and shows it |
| Left stick click, held | Left Shift, held | everything at a fifth of the speed |
| D-pad left / right | 1 / 3 | roll the camera left / right |
| D-pad up / down | 2 / 4 or mouse wheel | narrow / widen the field of view |
| A | its key | take a photo ([Screenshots](#screenshots)) |
| Y | its key | the next colour look: each `.cube` file in `color-luts`, then none (SDR) |
| X | its key | the next framing guide: thirds, golden ratio, centre cross, none |

A, Y and X go by the Switch buttons, so your bindings and the button layout count, and do nothing while ZL or ZR is
held. `freecam_photo_buttons = 0` turns them off.

The camera uses your current stick, trigger, shoulder button and D-pad bindings (`bind_` lines).
The mouse turns the free camera at the game camera's rate (0.08 degrees a count at `mouse_sens = 1`) and the game's
mouse camera gets none of it meanwhile. Each switch starts at the game camera's position and view. The first flight goes at 8 m/s, a later one at the speed
the last one ended with, until the game closes. The speed follows the clock, so it is the same at any frame rate and game speed. The horizon stays level until you roll the camera.

How it works (`runtime/freecam.c`): the camera component update (main+0x628460) copies each component's eye, target
and up into its sead camera. The site `freecam` (`recomp/patches-v143.txt`, main+0x6286d4) runs before that copy and
writes the component's one-shot eye and target overrides (+0x180, +0x198), which the update takes in place of the pose
and then clears, so the game camera's own state is never changed and resumes the frame the free camera ends. Locked,
the site keeps writing the overrides without moving them. The up
vector is levelled through the component's up offset (+0x200), which is kept and put back. Of the three components a
frame updates, the free camera drives the two that share the player camera's eye and leaves the one at the default pose
(eye 0, 0, 10). After a load replaced the components it picks the new ones and keeps its position.

## Mouse camera

`mouse_mode = direct` (the default) turns the camera by the raw mouse motion on games 1.1.0, 1.2.1 and 1.4.3, through hooks in the game's camera code (`runtime/mouse_direct.c`, the `mouse_direct` sites of `recomp/patches-v110.txt`, `recomp/patches-v121.txt` and `recomp/patches-v143.txt`). None of them changes a step of the gamepad alone. The free-orbit camera receives raw-count
angular increments at its final spherical-angle output: 0.08 degrees per count on both axes at sensitivity 1 (about
14.3 cm a turn at 800 DPI), with no time multiplier, curve or carry into later frames. The controller's persistent pitch/yaw move with
the output. Mouse input is removed from its stick path first, so the camera's later vertical signed-square curve and
velocity filters cannot process it a second time.
The aiming camera (bow, throwing), the Purah Pad camera, the scope, the ability camera (Ultrahand, Fuse, Ascend,
Recall, Autobuild), the horse camera, lock-on, the bow drawn while locked on, climbing (walls and objects), the
waterfall's turn, shield surfing, the wakeboard and the dialogue cameras take the mouse the same way, at the same
degrees per count: each turns by
the stick times its own speeds and the frame time and adds that to a base angle, so the load of the stick it turns by
gets the gamepad's part only and the load of that base angle gets the mouse's degrees (`runtime/mouse_cameras.c`, two sites per
axis per camera). Their speeds, time step, slow motion (bullet time) and, for the Purah Pad camera and the abilities,
the eased curve their pitch moves along do not touch the mouse; their own limits, collision and blends apply to the
result. Past the pitch limit of the scope or the ability camera the stick moves the camera's distance; the mouse's
motion past the limit keeps doing that through the stick. Recall's cursor is the ability camera's offset mode: the
camera keeps a direction, the stick moves the cursor across the screen (ReverseRecorderCursorSpeed, within
ReverseRecorderCursorRange) and the camera follows it by up to ReverseRecorderCameraRange (10 degrees across, 7.8 up).
The mouse moves the cursor so that its aim, the camera's follow plus the cursor's angle from the screen's centre (the
offset taken as the screen's half width or height at the camera's 50 degree view and aspect ratio), turns as many
degrees a count as the camera does elsewhere. The follow range is read from the game each step (until it has been read
once, the mouse is stick input there). The stick loads that only test for input keep the mouse in the stick. A step with mouse motion that no
direct hook took is logged (`mouse: step N with mouse motion took the stick path`, the first 30, then one in 600, with
the player's state), so the cameras still on stick input show in `logs/totk.log`.
Some cameras run none of the direct hooks and read their turn from input the hooks never see: Autobuild's placement
camera turns by the right stick but, in direct mode, not by the mouse (issue #1300). After two
camera steps in a row that ran no direct hook (none of the free orbit, the load sites above or Ultrahand's held-object
input), the mouse acts as the right stick there, as with `mouse_mode = stick`, until a step runs a direct hook again
(`mouse: the camera runs no direct hook; the mouse acts as the right stick` and `... runs a direct hook again` in the
log, the first 6 changes; `count_hooks` in `runtime/mouse_direct.c`).
Lock-on keeps pointing the camera at the target; the stick, and so the mouse, adds an offset around that direction,
which the game limits and lets return: the mouse's degrees are the step's turn the game adds to the offset and judges
the return by.
Shield surfing and the wakeboard turn their pitch by the square of the stick's y and move a second camera parameter
with it: their stick y keeps the mouse (that parameter and the camera's state follow it as before), the pitch gets
the degrees, and the pitch turn the game made from y is cut to the gamepad's share (p |p| / t |t|). Their stick x, and
the dialogue camera's (which is also its test for input), give a tiny value in the mouse's direction when the
gamepad's axis is at rest, so the camera still sees input without a stick turn.
Two inputs stay stick input: the waterfall's vertical axis moves the camera's height, not an angle, and the horse's
lock-on without a target (HorseLockOnEmpty) turns the stick's position into an offset that returns when the stick
does, which a mouse has no position for.
Those receive input after
the radial dead zone, unit-circle clamp and stick response exponent: x is 0.0343 stick units a count over the frame
ratio (the stick turns yaw 70 x / 30 degrees a step) and y 70 / 51 times that, linear like their pitch (51 y / 30
degrees a step), so both axes turn by the same amount for the same motion. `stick_sens` (which scales the game's
stick turn rates) is divided out. While the player uses an ability and the ability camera's hooks do not take the
mouse, its part is scaled by 1 / 0.8 and 70 / (1.5 x 51), the ability camera's own stick scales.
The player's verbs are read every 50 ms from the player actor (the player root's GOT slot main+0x3969918, the
component array +0x228, its AS component +0x158 and the verbs of its five slots). Ultrahand has a separate hook after
its manipulation input's power curves; it gets 0.01 stick units a count over the frame ratio, at most three full tilts
a step.
`mouse_aim_scale` (0.1 to 3, default 1) multiplies the mouse's motion while the bow is drawn (the verb UseBow or
DrawnBow with ZR held). The game's camera inversion and gamepad response remain in effect. `mouse_sens` scales raw
counts, with the same meaning as in 0.3.10 (the free camera turns 0.08 degrees a count at 1, and now every other camera
does too); its scale differs from the stick-emulation mode.
*Controls › Mouse* switches between *Direct* and *Stick emulation* (`mouse_mode = stick`).
The orbit camera keeps its desired pitch at the final angular output, including stationary frames, so a later game
filter cannot recenter it. The persistent filter state accounts for the camera's current vertical offset instead of
accumulating corrections. A gamepad vertical input releases that mouse target to the game's own. The game's
lock-on, recenter and override (aiming) drive the camera themselves: the mouse stops holding without restoring its
earlier target, and when they end (or after the camera went 100 ms without a step) it holds the pitch the camera has
then, so the camera does not spring back to a pitch from before the aim or to the game's default after a shot.
While the ability wheel is open (L held and its screen, ShortCutMainItem_00 or ShortCut_00, has the focus), mouse
counts move its virtual cursor, which stays where it was when the mouse stops. L or the D-pad held with no wheel or
strip on screen (L soothes the horse, turns menu tabs) leaves the mouse on the camera; with the menu cursor off
(`menu_cursor = 0`) the screens are not read and the buttons alone decide.
The horizontal quick lists (D-pad up/left/right: materials, shields and weapons) use separate 32 ms right-stick steps,
with at least 32 ms of neutral between them. At sensitivity 1, 32 horizontal counts request a step; a large flick
cannot queue continued scrolling after the mouse stops. Vertical movement is ignored in these lists. Switching or
releasing a selector resets its cursor/step state without sending the last movement to the camera. Selector input is
not consumed by the direct camera or Ultrahand hooks. The scroll wheel steps these lists too: each notch is one step,
away from you to the left, towards you to the right.
To detach a fused part from what Ultrahand holds, shake the mouse left and right, or press G (`bind_SHAKE`). A press
swings the right stick left and right for 0.8 s, holding the key keeps it swinging. With `mouse_mode = direct` a shake
of the mouse while Ultrahand holds an object swings the right stick with it: once the swings (10 degrees of camera turn
or more each, 125 counts at sensitivity 1) change direction twice within 0.35 s, the stick goes full tilt the
way the mouse moves, each side held at least two frames so the game reads it, and goes neutral as soon as the mouse
rests. Only your own swings reach the stick, so nothing keeps swinging after you stop; shake until the part comes off.
The camera hooks ignore that swing (the mouse turns the camera in degrees already). Turning a held object back and
forth at an ordinary pace is slower and does not count. The arrow keys or the gamepad's right stick shaken by hand
work too.
A step of the gamepad alone, with no mouse motion and no pitch the mouse holds, reaches the camera exactly as without
the hooks.
The mapping below is still used when the camera-input hook is unavailable or the game disables camera input.
On 1.1.0 and 1.2.1 `mouse_aim_scale` has no effect (the bow-in-hand state is not read there).

In stick-emulation mode, mouse motion (raw input) becomes right-stick deflection. Each presented frame takes the counts moved since the last frame, divides by the frame time and sets the deflection to `counts per second * TOTK_MOUSE_SENS / 3000` of full, held for that frame, so the turn rate does not depend on the frame rate. This is not mouselook: the game's stick curve and dead zone still apply, so very slow movements do nothing and a fast flick saturates. The mouse deflection competes with the gamepad and arrow keys by the larger-deflection rule.

`TOTK_MOUSE_CAMERA` (`mouse_camera`, the *Mouse capture* row on *Controls › Mouse*: `on`, `off` or `auto`, default `on`) decides whether the cursor is captured at all. `off`: no mouse camera and no capture, whatever `mouse_sens` and the gameplay tweaks ask, so a controller player's pointer stays free for another program beside the game (such as the ZGW companion's Compendium). `auto`: the cursor is captured while keyboard and mouse are the device used last and freed as soon as the gamepad is used; a key press or a mouse click in the window captures it again (the click does not reach the game), while moving the mouse alone does not, so the pointer can travel across the window to another program. `on` behaves as before. `TOTK_MOUSE_SENS` (0 to 10, default 1; higher turns faster, 0 turns the mouse camera and the cursor capture off). While the window is the foreground window the cursor is hidden and confined to the client area. It is released on focus loss, minimise, while F11 changes the window, during a size or move loop and while a text entry is open. Esc releases it by hand: the cursor shows, the mouse camera and mouse buttons stop, and the window can be moved, minimised or closed. A mouse click inside the client area captures it again; that click does not reach the game. `cursor_key` (`TOTK_CURSOR_KEY`, a key name of the bindings, F9 by default, `none` for no key; the *Cursor key* row of the Keybinds tab sets it by pressing the key) frees it the same way without opening the menu, and its next press captures it again; the keyboard and the gamepad keep playing meanwhile, and while the key is set it presses no binding. Activating the window by a click on its title bar or border does not capture, so it can be dragged or closed right away; Alt+Tab or a click in the client area captures as before. `TOTK_INPUT=none` disables the capture too.

`TOTK_STICK_DEADZONE` (0 to 50, default 8) is the gamepad stick dead zone in percent of full deflection, the same for both sticks. It is round: a stick inside the circle reads centred, and the rest of its travel is scaled to start at 0 at the edge, so full deflection still reaches full. Raise it for a stick that drifts. The game's own dead zone applies after it. `TOTK_LSTICK_DEADZONE` and `TOTK_RSTICK_DEADZONE` (the *Left/Right stick dead zone* rows under *Analog sticks* on the Controls tab) set one stick each and fall back to `TOTK_STICK_DEADZONE` while unset, so a worn stick can get a larger zone than the other. With a gamepad connected each row shows its stick's deflection now, before the dead zone (*stick now*): let go of the stick and set the row a few percent above the value it rests at.

The stick direction bits (`StickLLeft` to `StickRDown`) are derived from the sticks at 50% deflection. A gamepad plugged in later is picked up within one second; with none connected the log says `input: no gamepad`.

## Mouse in the game's menus

On game 1.4.3, while one of the game's menus has its focus box (the frame the d-pad moves: the title, the save list, the inventory and its System tab, Options, shops, dialogue choices), the cursor is released from the mouse camera and shown in the middle of the window. A focus gap of up to 300 ms (a tab switch, a popup opening: the game drops the focus box for a frame or two) keeps the pointer where it is instead of capturing and centring it again. The item under the pointer takes the focus as if the d-pad had moved there, with the game's highlight, sound and description; a left click is A on it, a right click is B. The middle and side mouse buttons keep their bindings (bound to L and R they turn the tabs), and T presses Y (sort). The scroll wheel moves the focus up and down, one step a notch (a full-tilt push of the left stick for 70 ms with 50 ms of neutral after it, up for a turn away from you), so a long list of items scrolls without moving the pointer; `menu_cursor = 0` turns this off with the pointer. The keys and the pad keep working, and the focus moves with the pointer only when the pointer moves: after the wheel, a key or the pad moved the focus off the pointer's item, the pointer takes it back once it has moved 6 layout units (the menus' 1280 x 720: about 9 window pixels at 1080p, 18 at 4K) from where it was then (`DEAD_ZONE` in `runtime/menu_cursor.c`), so a hand resting on the mouse does not undo a scroll; a click acts at once. With `pointer_image = 1` (off by default) the game window shows a pointer of its own while the cursor is not captured, a gold arrowhead drawn at the window's DPI (`runtime/cursor_art.c`), in place of the system arrow. This happens only while the keyboard and mouse are the device used last: after a gamepad button press or a stick pushed past half way the menus are as on the console, with no pointer, until the mouse moves or a key is pressed (`input_kbm_last` in `runtime/input.c`). The ability wheel, the d-pad strips, Autobuild and the Purah Pad's camera stay gameplay: the mouse keeps the camera there. The map has no focus box; it is found in `eui::ScreenMgr`'s list of open screens (every 100 ms: the Purah Pad's frame `AppMenuOverlay_00` with `AppMap_00` and the menu background `AppMenuBG_00`), and there the mouse moves the map's cursor as the left stick does, with the cursor still captured, and the scroll wheel zooms: each notch is a full-tilt push of the right stick (the map's zoom) for 100 ms with 50 ms of neutral after it, up (in) for a turn away from you; a fast scroll's notches wait their turn (at most four), a turn the other way drops them. The Scope opens the same map screen without the menu background and keeps the mouse camera. The Purah Pad's camera (the ability wheel's camera) opens the frame and its pointer `CameraPointer_00` without `AppMap_00` (the Scope has it); there the scroll wheel zooms as the camera's guide shows: each notch is a press of the d-pad's up (in, for a turn away from you) or down for 100 ms with 50 ms of release after it (`menu_cursor_camera`). The Scope itself has no zoom; the wheel does nothing there. When the menu closes the cursor is captured again.

`runtime/menu_cursor.c` reads eui's screens at each pad read and moves the focus with the writes `eui::BoxCursorMgr::moveBoxCursor` makes, so no game code is called. `menu_cursor = 0` (`TOTK_MENU_CURSOR=0`, live; the *Mouse in the game's menus* row of the Controls tab) turns it off; `TOTK_MENU_CURSOR_LOG=1` logs every screen it reads (by default the first six), with the layout size, the node count and the hit panes it uses.

### Left click on the map

With `map_click = 1` (off by default, so each key presses one controller button as everywhere else), on game 1.4.3, while the Purah Pad's map is open (found as above; the Scope is not the map), the left mouse button presses A at the map's cursor instead of the button it is bound to (Y by default). A press is A or the binding from the moment the button goes down until it is released, so a button held as the map opens or closes keeps what it pressed (`poll_merged` in `runtime/input.c`). `map_click = 1` (`TOTK_MAP_CLICK=1`, live; the *Left click on the map* row of the Controls tab) turns it on and `0`, the default, leaves the left button on its binding there. The map is found only while `menu_cursor` is on.

### Clicks in dialogue

With `dialogue_click = 1` (off by default, so each key presses one controller button as everywhere else), on game 1.4.3, while a dialogue box is open (the layout `MessageDialog_00`: a character's lines and the game's own messages), the left mouse button presses B and the right one A, instead of the buttons they are bound to. B continues the text as A does and also shows the rest of a line that is still scrolling in; the left button's default, Y, would open the dialogue log there, and the log stays in the way until B closes it. Dialogue choices are a menu with the focus box, so the pointer above takes their clicks and a left click is A on the choice under it: clicking through a conversation fast does not pick the choice the focus starts on. A press is the dialogue's button or the binding from the moment the button goes down until it is released: the click that closes the last box does not become an attack while it is still held, and a button held when the box opens does not skip its first line. Between two lines of a conversation the game closes the box and opens it again, so both buttons stay B and A for 500 ms after the box was last open (`DIALOGUE_GAP_MS`); the first clicks after a conversation fall in that time too, as they do for a player who taps the button through the last line. `TOTK_MENU_CURSOR_LOG=1` logs how long each such gap was. The dialogue window has no focus box of its own: the scan of `eui::ScreenMgr`'s open screens (every 100 ms) finds its screen, and from then on that screen's state is read at every pad read (`dialogue_shown` in `runtime/menu_cursor.c`), so the first click after a box opens is already the dialogue's. `dialogue_click = 1` (`TOTK_DIALOGUE_CLICK=1`, live; the *Clicks in dialogue* row of the Controls tab) turns it on and `0`, the default, leaves both buttons on their bindings; the setting does not depend on `menu_cursor`. The log names the first box it sees (`menu_cursor: a dialogue box is open ...`).

## Quick save

With `quicksave = 1` (off by default; the *Quick save and load* row on *Game › Saves*, live), on game 1.4.3, one key saves the game at once and another loads that save: F6 and F7 by default, the keys Half-Life has for them. No menu shows on the screen (`runtime/quicksave.c`). It is for the keyboard and the mouse only (a gamepad has no quick save button yet) and for game 1.4.3 only (the addresses below are 1.4.3's; on 1.2.1 the setting does nothing).

Quick save asks the game for one of its own autosaves, the way its event graphs do: it calls the AutoSaveMgr's request with the kind the sequence node `OneShotAutoSaveMgrRequestAutoSave` uses, after the game's own check whether it would autosave now. That check also holds autosaves back for some ten minutes after the game's last one; quick save, being the player's own, skips that wait (it sets the AutoSaveMgr's timer to 0, and puts it back when the game says no for another reason), as Save in the System tab does. The game then saves as it does after a shrine or a story event, its autosave icon included, into one of its autosave slots: the oldest autosave is replaced, as by any autosave of the game. The commit of that save names the slot folder it wrote (`fs_save_commits` in `runtime/save_live.c`), and quick save keeps a copy of it: `<profile>/quicksave/slot`, with the slot's name in `<profile>/quicksave/slot.txt`. *Game saved* shows at the top of the picture for a few seconds (`menu_toast`, `runtime/ui/menu.cpp`). The game can take the request and still hold the autosave back (seen once in a fight in the Depths); when no save commit comes within 5 s, quick save takes its request back, so the game does not save some time later on its own, and says it is not possible right now. The game's manual save is not touched.

Quick load has no request in play to start from: the game starts a load only from its own load list (System tab) or its Game Over screen, and loads the slot that screen names. So quick load goes through the load list as a player with a controller would, but out of sight. *Loading the quick save* shows at the top of the picture, and from the next frames on the window keeps that picture (`gfx_present_hold` in `runtime/gfx_present.c`, as while the window is minimized) while quick load presses Plus, R until the System tab shows, Load, A on the list's first save and Load on the confirmation. From that confirmation on, every read the game makes of a file in a slot folder (`save:/slot_NN/<file>`) opens the quick save's file instead (`fs_save_read_from` in `runtime/fs_host.c`; the log names each one, `fs: quick load: ... read from ...`), so the game loads the quick save whichever slot the list offered first, and no slot of the save is written for it. The redirect ends with the load: once the game has read the quick save's files, its loading fade has closed and the HUD has been back for half a second (`quickload: slot reads go to the save again`); at once when a menu with the focus box opens, so a Load right after it lists and loads the slots as they are. The picture comes back with the game's loading fade, about 5 s after the key. When a step finds a screen it does not expect, or none within its time, the log names the step, B is pressed until no menu has the focus box, the picture comes back and the line says *Quick load failed*. The quick save stays in the profile, so F7 loads the same state again until F6 makes a new one.

Both start only in play: a save loaded, the HUD (`PlayerStatus_00`) open, no menu with the focus box, no dialogue box and no loading fade. Anywhere else, and wherever the game itself would not autosave (a cutscene, an event, a fight), nothing happens but a line at the top of the picture (*Quick save is not possible right now*), and the log says why (`quicksave: not now: ...`). Without a quick save F7 says so. Quick save's calls into the game run on the game thread in its pad read, between two of its own calls; while quick load runs the game gets only its presses, not the player's input. While the setting is on its two keys reach no binding; with it off nothing changes and nothing is logged.

The keys are `quicksave_key` and `quickload_key` (`TOTK_QUICKSAVE_KEY`, `TOTK_QUICKLOAD_KEY`, live). The *Quick save key* and *Quick load key* rows under the switch take any key or mouse button the way a binding's cell does: select the cell, press the key (Esc cancels); Delete, Backspace or X leaves that one without a key (`none`). In `totk.ini` the value is a key name of the [Remapping](#remapping) list, in any case, or `none`. A name the list does not have is logged (`quicksave: quickload_key: unknown key '...', f7 is used`) and the default is used; the same key for both saves and leaves loading without a key. With the setting on the log names the keys in use (`quicksave: f6 saves, f7 loads`). A key a binding also uses presses only quick save or quick load while the setting is on: the row says which button it took (*also A*).

`QUICKSAVE` and `QUICKLOAD` lines in an input script ([Scripted input](#scripted-input)) start it as the keys do.

## Screenshots

Enable **F1 → Camera → Photos → Gameplay clips** (`screenshot_clips = 1`, off by default) to keep recent
gameplay and game audio in memory. Tap the screenshot key or controller combination for a normal screenshot
on release. Hold it (`screenshot_clip_hold`, default `0.5` s) to save a video in
`clips/clip-YYYYMMDD-HHMMSS.avi` beside `totk.exe`. With clips off, screenshots still trigger immediately
on press.

Clips run on the background recorder thread (MJPEG with optional mono game audio) and can be tuned live
under **F1 → Camera → Photos → Gameplay clips**:

| Setting | Default | What it does |
|---|---|---|
| `screenshot_clips` | `0` | enables the rolling clip buffer and tap-vs-hold screenshot shortcut |
| `screenshot_clip_res` | `720p` | maximum clip size: `480p` (854×480), `720p` (1280×720), or `1080p` (1920×1080), aspect ratio kept and never upscaled past the window |
| `screenshot_clip_fps` | `30` | clip frame rate: `15`, `30`, or `60` fps |
| `screenshot_clip_time` | `20` | clip length in seconds (`5` to `60`) |
| `screenshot_clip_quality` | `medium` | JPEG quality: `low`, `medium`, or `high` |
| `screenshot_clip_audio` | `1` | `1` records mono game audio in clips; `0` records video only |
| `screenshot_clip_hold` | `0.5` | hold duration in seconds (`0.2` to `2.0`) before saving a clip |

The recorded frames stay in memory, at most 512 MiB of them. The highest settings together (1080p, 60 fps, high,
a minute) can pass that, and the clip then holds fewer seconds. A slow processor can miss frames at 1080p and 60 fps.

Saving a clip leaves the history available for another clip. If recording has just started or the recorded
picture changed size, the clip can be shorter. The **Problem recorder** switch still controls whether
Ctrl+F8 includes video in a report (always 480p, 15 fps and 20 s, whatever the clips are set to).

A press of the screenshot gamepad button (`screenshot_pad`, default `guide` — the Home / Guide button) or key
(`screenshot_key`, default `none`) saves the next presented frame into `screenshots/<date>_<time>.png` next to
`totk.exe` (`runtime/screenshot.c`, `runtime/gfx_present.c`). The image is taken from the swapchain, so it matches what
appears in the window, with HDR tonemapped to sRGB; with frame generation active it saves the game's own frame rather
than the generated one. A brief toast at the top of the screen confirms the save or reports a write failure.

The **Photos** rows on *Camera › Photos* change what is saved, live:

| Setting | What it does |
|---|---|
| `screenshot_clean = 1` | leaves the port's overlays (FPS counter, messages, the mods list) out, except the Inventory+ screens, which take the place of the game's own inventory; `0` keeps them all |
| `screenshot_hide_hud = 1` | hides the game's HUD for the moment of the photo |
| `pad_photo_full = 1` | also saves each photo you keep in the Purah Pad's album at the game's resolution, as `<date>_<time>_pad.png`; the album's own photo stays 1280x720. Nothing is added at a game resolution of 1280x720 |
| `screenshot_timer` | self-timer of up to 10 seconds with a countdown |
| `screenshot_size = game` | saves the game's picture before it is fitted to the window: with a game resolution above the window's the photo is larger than the screen. The port's overlays are never on it. A photo with an Inventory+ screen is the window's size |
| `screenshot_crop` | `square`, `4x5`, `9x16`, `4x3` or `21x9`, cut from the middle; the free camera darkens what is cut off |

Both settings live under **Port hotkeys** on the **Keybinds** tab and change live. `screenshot_pad` takes any single button
or `+`-joined combo of pad names plus `guide`/`home` (for example `guide`, `capture`, `l+r`, or `none`); unlike the
free camera combo, the buttons keep their own game function. `screenshot_key` takes any key or mouse button from the
[Remapping](#remapping) list or `none`; while it is set it presses no Switch binding. Screenshots work in play and in
the free camera, and are ignored while the settings menu or a text entry is open. When `freecam_pad` is the same button,
it runs the free camera and takes no picture; the same goes for `freecam_exit_pad` while the free camera is on. Note
that Steam Input or OS overlays may intercept the Home / Guide button or hide Capture/Share unless Steam Input is
disabled for the game.

## Gameplay tweaks

With `gameplay_tweaks_enabled = 1` (`TOTK_GAMEPLAY_TWEAKS_ENABLED=1`, live; off by default in `totk.ini`), the mouse wheel and keyboard can drive common gameplay interactions directly:

- **Ultrahand object rotation**: turning the mouse wheel while Ultrahand holds an object rotates it directly without holding R or pressing the D-pad (`gameplay_ultrahand_rotate = 1`, sensitivity `gameplay_rotation_sensitivity = 1`). Holding C while scrolling rotates around the alternate axis (`gameplay_ultrahand_c_axis = 1`).
- **Ultrahand distance**: holding the right mouse button while scrolling pushes or pulls the held object closer or farther (`gameplay_ultrahand_distance = 1`, sensitivity `gameplay_distance_sensitivity = 1`).
- **Free-roam weapon switching**: scrolling the mouse wheel in free roam steps through equipped weapons (`gameplay_weapon_wheel = 1`, sensitivity `gameplay_weapon_sensitivity = 1`). Press E to confirm the chosen weapon; right click or pressing B cancels.
- **Quick-selection menus**: scrolling the mouse wheel browses items while a quick-selection menu (weapons, bows, shields, materials) is open (`gameplay_item_wheel = 1`, sensitivity `gameplay_item_sensitivity = 1`). A and D keys step left and right through the strip (`gameplay_item_ad = 1`).
- **Smooth map zoom**: the mouse wheel performs continuous inertial zooming on the Purah Pad map (`gameplay_map_zoom = 1`, sensitivity `gameplay_map_zoom_sensitivity = 1`). It works with `menu_cursor = 0` too: the map is still found then, and the mouse moves the map's cursor there as with the menu cursor on, while the game's other menus stay without the pointer.

All sub-toggles default to 1 and sensitivities to 1 (range 0.25 to 4.0), so enabling `gameplay_tweaks_enabled` activates the full suite immediately while allowing individual features to be toggled or tuned.

For keyboard-only item selection with a free pointer, set `mouse_sens = 0` under `[input]`. Enable gameplay tweaks
and leave `gameplay_item_ad = 1`. Set `gameplay_ultrahand_rotate`, `gameplay_ultrahand_distance`, `gameplay_item_wheel`,
`gameplay_weapon_wheel` and `gameplay_map_zoom` to 0. Each of those wheel controls requires mouse capture.

## Nintendo controllers

SDL's HIDAPI Switch driver reads the Switch Pro Controller (USB and Bluetooth), the Joy-Cons and the Nintendo Switch
Online controllers (NES, SNES, N64, Sega Genesis). What each one gets:

- **Buttons:** by position, with the Nintendo layout picked by `pad_layout = auto` (the Pro Controller labels its east
  button A). Capture is bindable (`capture` in the remapping rows and `freecam_pad`), Home is `guide`. Two Joy-Cons
  connected together are one controller (SDL combines them); their SL and SR buttons are the paddles. A single Joy-Con
  is held sideways as a small controller of its own: SDL gives it a stick, four face buttons, and SL and SR as the
  shoulder buttons, so ZL, ZR, the second stick and a few buttons are missing.
- **Gyro and accelerometer:** Pro Controller, single Joy-Con and the pair (the right Joy-Con's sensors). A controller
  connected over Bluetooth can drop SDL's request to start its sensors while it is still busy with the connection, and
  SDL repeats the request only after data that was flowing stops, so the gyro stayed dead until a reconnect. The game
  now notices that no data has come 1.5 s after the sensors were turned on, turns them off and on again (up to six
  times) and logs `input: "<name>" sends no motion data ... turned them off and on again` and, once data comes, `input:
  motion data arrives after N sensor restart(s)` (`runtime/gamepad_motion.c`, `silent`).
- **HD rumble:** `rumble_hd = 1` (*HD rumble (Switch controllers)* on *Controls › Motion and rumble*, live, on by default) sends the
  game's own vibration values, both bands with their frequencies, to a Pro Controller or a single Joy-Con as a raw
  rumble report (`SDL_SendGamepadEffect`), so it feels as on the Switch. `rumble_strength` scales the amplitudes, 130 %
  playing them as the Switch does; `rumble_curve` is for two-motor pads and does not apply. A single Joy-Con gets the
  stronger side. A Joy-Con pair keeps SDL's two-motor rumble (left Joy-Con low, right high), because SDL passes a raw
  report to one Joy-Con of the pair only. `rumble_hd = 0` gives all of them the two-motor rumble.
  The reports stay 30 ms apart, as SDL keeps its own: SDL reads no buttons or sticks from a Switch controller while a
  report waits to be written, and it drops none, so faster ones froze the controller for as long as it shook
  (`runtime/gamepad_rumble.c`, `HD_APART_NS`).
- **Player and Home lights:** SDL lights the first player light of the controller it opens. The Home button's ring
  stays as the controller has it.
- **Battery:** SDL reports it for these controllers, but the menu shows a battery only for a DualSense.
- **Under Steam Input:** the buttons come from Steam's virtual pad and the motion from the controller itself (see
  Steam Input and motion below); rumble is the virtual pad's two-motor rumble.

### Switch 2 controllers

SDL 3.4 reads the Switch 2 Pro Controller, the Joy-Con 2 and the Switch 2 GameCube controller only over USB, and only
in builds with libusb (`SDL_hidapi_switch2.c`, which starts the controller through a bulk USB endpoint). The upstream
Windows `SDL3.dll` this port ships has no libusb, and on Windows libusb would also need the WinUSB driver installed on
the controller's second interface (Zadig). Bluetooth is not supported in any SDL release yet (3.4.22 and the 3.5.2
preview). So on Windows these controllers need a bridge program:

Windows does not present the Switch 2 Pro Controller as a gamepad SDL can open (the log says `input: no gamepad`), so it needs a bridge program that wakes it and creates a virtual gamepad. The DS4Windows fork by hbashton ([github.com/hbashton/DS4Windows](https://github.com/hbashton/DS4Windows), tested with release VIIPERRC4.5.1, a pre-release) with the output set to an emulated DualSense gives buttons, rumble, gyro and accelerometer, and reads the sticks through the controller's calibration (they rest at 0 to 2%). The game reads its virtual DualSense directly; the log then shows `input: gamepad "DualSense Wireless Controller" (rumble, gyro and accelerometer, ...)` and `input: motion sensors on`. Its release notes also list Joy-Con 2 support, which is untested here.

Bridges that output a ViGEm DualShock 4 (ProCon2Windows, connectyourpro as tested) give buttons and rumble but no motion: their virtual DualShock 4 reports a gyro and an accelerometer that never change, so motion aiming and Ultrahand rotation do nothing. Run one bridge at a time; Steam Input can also claim the controller, so close Steam if the bridge does not find it.

## Steam Input and motion

A game Steam starts sees Steam's virtual gamepad in place of the controllers Steam Input reads (Steam lists them in
`SDL_GAMECONTROLLER_IGNORE_DEVICES`), and that virtual pad has no gyro or accelerometer. With `motion = 1` the game
clears that list before SDL starts (`runtime/gamepad.c`, `take_steams_list`): buttons and sticks still come from the virtual
pad, so Steam's remapping applies and nothing is read twice, and when the virtual pad has no sensors the gamepad thread
opens the real controller behind it for its gyro and accelerometer only (`motion_source`). The log then shows
`input: motion from "<name>" (<vendor>:<product>), the controller behind Steam Input's virtual gamepad`. This covers the
Steam Controller and the Steam Deck's built-in controls, which Steam Input cannot be turned off for, and other
controllers Steam Input wraps. A controller Steam hid serves for buttons only while no other gamepad is there (Steam's
virtual pad can come up after the game starts); once the virtual pad is up the buttons move to it. With `motion = 0`
at start Steam's list stays in force.

Steam switches the controller's gyro off while the game's layout binds nothing to it: the reports keep coming with the
gyro at zero, and the game's request for it (SDL renews it every 3 s) does not win. The layout needs a gyro binding,
for example Gyro Behavior "As Mouse"; its activation only decides when Steam itself moves the mouse, the game gets the
gyro all the time. Pick an activation the game does not need (a back button), or Steam's mouse turns the camera on top
of the game's own motion. Under Steam the Steam Controller's gyro arrives already corrected, so it keeps a bias of its
own (`gyro_bias_pad` ends in "(under Steam)").

`motion_server = 192.168.1.20` (*Motion over the network* on *Controls › Motion and rumble*, live, off by default)
takes the motion from a server in the network instead of the gamepad's own gyro: a phone app that serves its motion, or a
program on a handheld that reads the built-in gyro. Both speak the Cemuhook protocol, also called DSU. Type the address the
app shows (`127.0.0.1` for a program on the same PC), `address:port` when it is not 26760, and `/2` to `/4` behind it for
another of its controllers. The buttons still come from the gamepad or the keyboard, so the phone can be fastened to a
gamepad without a gyro. The gyro settings and *Calibrate gyro* work on it as on a gamepad's. The game sends nothing to the
network while the setting is empty. The log says `input: motion comes from the motion server` once it does
(`runtime/motion_server.c`).

`gyro_roll_free = 1` (*Upright aim on a tilted handheld* on *Controls › Motion and rumble*, live, off by default) is for handhelds,
where the screen and the sensor are one device. The game splits the aim into pitch and yaw by the down the six-axis
sensor reports; with the device rolled (one grip held lower) its x axis is no longer level, so tilting the screen up or
down, a turn about that axis, partly counts as a turn about the vertical and the aim moves diagonally (#1721). With the
switch on, `runtime/motion_fusion.c` `slant_out` hands the fusion each sample as the motion of the same controller
without its roll: the rate about the x axis stays the pitch rate, the rate about the vertical without the x axis's part,
scaled back to its full size, becomes the yaw rate about the up of a pose pitched like the device and not rolled, and
the acceleration points along that pose's down with the measured magnitude. Calibration and the drift tracker still see
the controller's own motion. A controller held level gets the same pitch and yaw either way. A rotation about the
screen's normal (steering) still turns the aim by its part about the vertical, which a reclined screen has, as with
the switch off. Changing the switch starts a fresh orientation.

On Linux the gamepad keeps playing while the game window has no focus (#971), except in a game Steam started: the
Steam overlay and Steam's menus (the Quick Access menu and the Steam menu in SteamOS's Game Mode) take the focus while
they are open, and the presses meant for them must not reach the game too (#1462). Steam sets `SteamGameId` for its
own games and for non-Steam shortcuts; the log then says `input: the gamepad pauses while the window has no focus`.
`pad_background = 1` keeps the gamepad playing behind other windows under Steam too, `0` pauses it everywhere
(`runtime/gamepad.c`, `set_background_hint`; read at start). On Windows the game window is not SDL's, and the gamepad always plays.

## Scripted input

`TOTK_INPUT_SCRIPT=<file>` replays presses. It is ORed with real input and still applies under `TOTK_INPUT=none`. One event per line, `#` starts a comment:

```
<frame> <button> [hold_frames]            # A B X Y L R ZL ZR PLUS MINUS LEFT UP RIGHT DOWN LCLICK RCLICK; hold defaults to 4
<frame> LSTICK|RSTICK <x> <y> [hold_frames]   # -32767..32767, up is +y
<frame> MOUSE <dx> <dy>                  # raw mouse counts, once; down is +dy
@<ms> <button> [hold_ms]                  # timed on the world clock
@<ms> LSTICK|RSTICK <x> <y> [hold_ms]
@<ms> MOUSE <dx> <dy>
<frame> WHEEL <notches>                   # scroll wheel notches, once; + away from the player
@<ms> WHEEL <notches>
<frame> QUICKSAVE|QUICKLOAD                # quicksave = 1's save or load key, once
@<ms> QUICKSAVE|QUICKLOAD
<frame> SCREENSHOT|CLIP                   # what a tap or a hold of the screenshot button does, once
@<ms> SCREENSHOT|CLIP                     # (that button itself does not listen to scripted presses)
<frame> TELEPORT <x> <y> <z>               # Link to these world coordinates, once
@<ms> TELEPORT <x> <y> <z>
<frame> CAMERA <x> <y> <z> <tx> <ty> <tz>  # the free camera at x y z, looking at tx ty tz, once
@<ms> CAMERA <x> <y> <z> <tx> <ty> <tz>
@<ms> SET <setting> <value>                 # a live setting, once: two states of one view in one run
@<ms> GLOSS <type> <percent>                # the Cel shading page's gloss of a type of item (vk_itemtype.c KEYS), not saved
@<ms> GLOSSPICK                               # what the gloss key does to the surface in the middle of the picture (vk_itempick.c), saved
@<ms> SPAWN <actor> [weapon=<actor>] [shield=..] [bow=..] [fuse=..] [count=<n>]
@<ms> SPAWN remove                         # the actor spawner (docs/spawner.md); remove takes its actors away
@<ms> PAUSE                                # as the pause key: the world stops, or goes on
@<ms> GOTO <east> <north> <height>         # as Go on the Teleport page, in the minimap's numbers
@<ms> PATH <step>                          # the camera path: add, clear, play [from to], stop, pause [0], seek <s>,
                                           # goto <key>, seconds <key> <s>, curve <key> <0-5>, earlier <key>, bring,
                                           # move <x> <y> <z> <degrees>, root <0-2>, save|load <name>, log
                                           # for the actors': give spawned|link|middle [glide], act [0], forget
@<ms> SPAWN setup <name>                  # a saved setup; also: SPAWN report, SPAWN hurt <life>
@<ms> ANIM play|face <animation>           # the animation player (docs/poses.md): the body's animation, the expression
@<ms> ANIM stop|pause|resume|key           # key: as anim_key
@<ms> ANIM frame <n>                       # go to this frame and pause
@<ms> ANIM pose [<animation>]              # hold it while the player stands still with empty hands; no name: let go
@<ms> ANIM log <seconds>                   # log the clips of the player's list twice a second
@<ms> FLIGHT                               # starts the benchmark flight, or stops it
@<ms> SET <key>=<value>                    # changes a live setting, for tests; totk.ini is not written
```

`TELEPORT` and `CAMERA` are for tests that need one exact view. `TELEPORT` moves Link as the free camera's
teleport does (game 1.2.1 and 1.4.3): he falls if the point is above the ground, and a place far away may not be
loaded when he arrives, so give it a few seconds before the next step. `CAMERA` needs `freecam_patch = 1`; it
switches the free camera on when it is off and leaves it where the line says until a stick moves it. Coordinates
are the game's (x east, y up, z south), as the log's `freecam:` lines print them. Prefer these lines to a flown
route: the free camera flies on real time while a script's lines run on game time, so a flight ends metres off
when the game runs slow for a moment.

`<frame>` counts 60 Hz ticks of game time since the first frame (presented frames at 60 fps), so the title menus get the presses at the same game time at any frame limit. `@<ms>` counts milliseconds of the world clock: game time stepped since the end of the first save load (the player leaves the title screen's origin), so a timed event lands at the same game time at any frame rate and load length. A later load, such as fast travel, still shifts what follows. In a script with timed lines the untimed ones stop when the world clock starts, as the load ends at another tick in each run. Each event logs once (`input: script frame N tick T: A`). `tools/input/load_save.txt` loads the first save from the title screen.

`TOTK_INPUT_RECORD=<file>` (`input_record` in `totk.ini`, or Input recording in the menu) writes the merged input in the same format, one line per button press and per stick segment: events before the world clock starts by tick, the rest timed; a button or stick held when the world clock starts is cut there and goes on as a timed event. The file replays as a script, which makes it the repro to attach to a bug report.

In direct mouse mode the recording also writes one `MOUSE` event per consumed raw displacement. These are one-shot
displacements rather than held stick segments. They replay without cursor capture, including with `input = none`;
the game must be accepting camera input when the event reaches its camera update. Where the mouse acts as the right
stick (`mouse_mode = stick`, a camera with no direct hook, the game not accepting camera input), a script's `MOUSE`
lines move the right stick as the mouse would, also without cursor capture or with `input = none`, for 100 ms after
each line (`runtime/mouse_stick.c`); spread a turn over lines a frame apart, as a real mouse moves.

`TOTK_TEST_PAD=<lx>,<ly>,<rx>,<ry>` attaches an SDL virtual gamepad at start whose sticks rest at these raw SDL axis values (-32768 to 32767, down is +y), so a drifting or held stick can be tested without a controller: the values go through the gamepad mapping and `TOTK_STICK_DEADZONE` like a real pad's, and `TOTK_INPUT_RECORD` shows what reached the game.

All SDL gamepad calls run on the gamepad thread (`runtime/gamepad.c`), which reads the controller every
2 ms; the game's nn::hid poll takes the state that thread last read and never waits for SDL. SDL's device detection
(a controller connecting or dropping, a Switch Pro Controller's handshake, HID enumeration after any device change)
can take hundreds of milliseconds; on the game's thread it froze a frame for that long (#1768, #740).
`TOTK_TEST_PAD_STALL=<ms>,<s>` with `TOTK_TEST_PAD` makes one update of the test gamepad take `<ms>` ms every `<s>`
seconds, to check that no frame waits for it.

## RenderDoc capture (blocked)

`TOTK_RDOC=<frame>[,...]` (`runtime/rdoc_win.c`; `TOTK_RDOC_DIR`, `TOTK_RDOC_DLL`) loads RenderDoc before `vkCreateInstance`. RenderDoc hides `VK_EXT_external_memory_host`, which guest pool imports need (`runtime/vk_poolmem.c`); without it the back end gives CPU-visible pools shadow storage, as on any GPU without the extension (`vk_no_host_import`). Captures on that path are untested.

## Descend with remapped controls

Check **F1 → Game → Quality of life → Descend** first. If the row is greyed out, read the explanation below the rows.
When it names a mod, disable that mod in **F1 → Mods** and restart to use built-in Descend.
[See the conflict message](settings-gallery.md#descend-conflicts).

With Descend enabled, aim Ascend. Press the control assigned to **Left stick click**
(default L3 or Left Ctrl). With a valid downward destination, press A to travel.

If Link crouches instead, search `logs/totk.log` for `replaces the built-in Descend`. A mod that replaces the
same code takes priority at startup, and the Quality of life switch cannot override it. Up to version 2.0.3 an older
Master Cycle Zero did this too ([issue #53](https://github.com/EmperorRK/TOTK-Unbound/issues/53)); since then Descend
stays on beside it.

If the log shows no conflict, check **F1 → Keybinds**. A custom gamepad binding replaces the default unless it
includes `pad:default`. For example, `bind_lclick = key:default, pad:lpaddle1` keeps Left Ctrl and assigns
the action to the first left paddle. Try Left Ctrl while aiming, then compare the assigned button with the
default binding. If it still fails, include your game update, bindings and active mods in a [bug report](../README.md#reporting-a-problem).
