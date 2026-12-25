# TotK Companion

A window beside the game to start it and for your profiles, saves, backups, mods, the map and bug reports. It runs outside `totk.exe`, works
with the game closed, and can stay on a second monitor while you play. The game holds no network code for it: the
companion is a separate program, and nothing it does changes a frame of the game.

## Opening it

- **With the game closed:** Start menu › **TotK Companion** (made by the setup next to the game's own entry; on Linux
  the applications menu entry of the same name).
- **From the game:** F1 › Companion › **Open the Companion** (or jump straight to **Open map**, **Manage saves**,
  **Manage mods**, **Open wiki** or **Report a problem**). [See both shortcuts](settings-gallery.md#totk-companion).
- **By hand:** `<install>\build-kit\python\pythonw.exe -m installer.companion [--page NAME]`, or
  `./SLOPPY-ADDITIONS-1.5.0-linux-x86_64.AppImage --companion` on Linux.

Opening it again while it runs shows the page you asked for in the window you already have; there is never a second
window. Closing the window ends the companion about half a minute later.

## The window

The companion opens as an app window of a Chromium-family browser: Microsoft Edge on Windows (part of Windows 10 and
11), else Chrome, Brave or Chromium. It uses its own browser profile, under the companion's data folder, so it never
sees your browsing data and your browser never sees it. Without any of those browsers it opens as a tab of your default
browser: every page works there, only the window position is not remembered.

It remembers where you put the window and how large it was. If that place is gone at the next start (the monitor was
unplugged, the resolution dropped) the window opens in the middle of the main monitor instead. On Linux the window
manager places the window; only its size is kept.

The window wears the colours of the game's F1 menu: the **Menu theme** you picked there, your own colours included. Text
too faint to read on its background is made lighter or darker. Change the theme in the game and the companion follows
when you go back to it.

## Play and profiles

The first page shows where you left Link, the picture the game keeps with your newest save, and starts the game with
**Play**. Below it are your profiles, each with its own picture. A profile has its own saves, its own mod list (order,
switches, options and the mods used without their code) and its own [start settings](#start-settings). Controls and every
other setting are shared.

### Before you start

- **Mods:** says when a mod's code or a mod archive makes the game rebuild first. **Rebuild now** does it without
  starting the game, so the next **Play** starts at once.
- **Save backup:** when your save was last backed up, and **Back up now**.
- **Update:** **Check for updates** asks GitHub for a newer release, only when you press it. **Download** gets it, and
  **Install** closes the companion, updates and starts the game. Your saves, mods and settings stay.

When the game closes with an error, the page says so and offers a [safe start](#safe-start) and the problem report.

### Profiles

- **New profile** asks for a name, whether to start a new game or copy the saves of the profile in use, and whether to
  keep its mods or turn them all off. The places you marked on the map belong to a profile too: a copy of the saves takes
  them along, a new game starts with none. A copy without mods is a safe place to test whether a mod causes a problem: your
  first save stays as it is.
- **Use** switches to a profile. The game's own shortcut, a restart from F1 and a rebuild then start that profile too.
  Change its mods on the **Mods** page or in F1 as usual; the list is kept when you switch away.
- **Remove** moves the profile's folder, with its saves, to `profiles-removed` in the install folder. The profile in
  use and **Main** cannot be removed.
- A mod you install later is on in the profile you installed it in and off in the others.
- A mod with code (ExeFS patches, a plugin or code cheats) that this install has not built yet makes the game rebuild
  itself at the next start, which takes a few minutes. Built mods stay in the game and are only switched on or off, so
  switching between profiles needs no new rebuild. While the setup builds, the page shows **Rebuilding…** and changes
  nothing; the game then starts by itself.

Profiles change only with the game closed. **Main** is the save folder you already had; it is never moved. The other
profiles are in `profiles` in the install folder, and the `profile_dir` line of `totk.ini` names the one in use. If you
wrote that line yourself with a folder that is not one of the profiles, or set `TOTK_PROFILE_DIR` in the environment,
the page says so and does not switch.

### Share your mods as a list

**Share mods** beside a profile saves a small `.totkmods` file: the names of the mods that are on, their order, their
options and, for mods you installed from GameBanana in the companion, where to get them. It holds no mod files, folders of
your PC or saves.

**Load a mod list** makes a new profile from such a file. The page first compares it with your mods and names the ones you
miss or have in another version. **Download** gets a missing mod when the list knows its GameBanana page; it stays off in
your other profiles. Mods still missing are left out: install them later and load the list again. A list made for another
game version says so. The switches for ZGW's own patches are not part of the list.

### Start a profile directly

**Shortcut** puts a shortcut on your desktop that starts the game with that profile, without opening this window. It keeps
working after you rename the profile. If it cannot start the game (the game is already running, or the profile was removed),
the Play page opens and says why.

Steam, Playnite and other launchers can use the shortcut, or this command as a non-Steam game. It runs until the game
closes. Leave the name out for the profile in use:

- Windows: `<install>\build-kit\python\pythonw.exe -m installer.companion --install "<install>" --play "Profile name"`
- Linux: `./SLOPPY-ADDITIONS-1.5.0-linux-x86_64.AppImage --companion --install "<install>" --play "Profile name"`

### With a controller

Press a button and the companion's window follows the controller: the D-pad or left stick moves between buttons, the bottom
face button presses, the right one goes back, the shoulder buttons change the page and the right stick scrolls. Left and
right change a list you stand on. It listens only while its window is in front. Typing a name, picking a file and the
question before a removal still need a keyboard or mouse.

## Start settings

The settings most people choose before they play: resolution, upscaler, frame generation, ray tracing, HDR, draw distance,
game language, button prompts and more. They belong to the profile in use, so one profile can look its best while another
runs fast. Switching profiles switches them too; a profile made before this page existed takes over the settings in use at
its first switch.

A change counts after **Save**, from the next start. **Fill in for this PC** picks what the setup recommends for your
graphics card and screen; look it over, then save it. Changing one of these settings in the F1 menu changes it for the
profile in use as well. The page changes nothing while the game runs.

### Safe start

Starts the game once without mods and with plain picture settings (a 1920 × 1080 window, no upscaler, ray tracing or HDR), on a
copy of your save. If the game works that way, a mod or a setting is the cause. Your save, mods and settings are not
touched, and what you play in a safe start is not kept: the copy in the install's `safe-start` folder is replaced each time.

## Saves

The **Saves** page shows the slots of your committed save, newest first, each with its picture (when it was saved, hearts,
rupees, the save layout) and every backup in the save backup store (the
game's own snapshots at each in-game save and at each start, and your own).

- **Which profile:** the install the companion was started for (F1, the Start menu entry). Started without one, it
  uses a profile you picked before, else the last install the setup made. When two installs on this PC hold saves and
  nothing says which one you play, the page asks instead of guessing, and remembers your answer.
- **While you play:** the page reads a copy of your last committed save, checked to be one whole in-game save (a save
  that lands while it copies makes it copy again). It never reads the half-written working copy, and it never writes
  while the game runs: the companion takes the same profile lock the game holds, so only one of them can change saves.
- **Unknown saves:** a save layout the companion does not know (a newer game update) is shown read-only, with its
  layout number.

## Edit a save

Close the game, open **Saves**, and choose **Edit…** beside a slot. The editor shows what it can change in that slot:

- **Status:** rupees (0 to 999999), hearts (1 to 40), stamina wheels (1 to 3, in fifths: one stamina vessel is
  0.2) and battery cells (1 to 8, in fifths). Lowering the hearts below the current hearts lowers those too.
- **Materials, Arrows, Zonai devices, Key items:** the count of every item you carry, 1 to 999 (key items such as
  Korok seeds, Poes, Lights of Blessing and Bubbul gems 0 to 9999). Single key items without a count, such as the
  paraglider, are not listed. Items are named from your own game files when the companion can read them (the
  Compendium map's RomFS or the install's), otherwise by their internal names.
- **Weapon, Bow and Shield durability:** 1 to 9999 for each item you carry.
- **Horses:** the names of your registered horses, up to 15 characters.

Change any of them and choose **Back up and save**. Only the changed values are written. The companion locks the
profile, checks that the slot still matches what the page read, and verifies a complete backup of that user's save
first. The backup appears under **Before an edit** and can be restored from the same page; restoring it also
restores the other slots for that user.

The editor overwrites only the bytes of the values it changes, so keys a mod added and everything else stay as they
were. It adds and removes nothing: an item you do not carry cannot be added. Unknown layouts and slots with an
outstanding game commit stay read-only, and so does a group whose data the editor cannot identify uniquely (the other
groups stay editable). If the save changed since opening the editor, reload the page before editing. How the
values are found is in `installer/companion/editor.py`.

## Save manager

The buttons on the Saves page change saves only with the game closed: each one takes the game's profile lock first,
and while the game runs they say so and change nothing. Every change makes a backup in the save backup store first,
in the same format the game uses, so the game and the companion read each other's backups.

- **Take a snapshot** puts a whole copy of your save into the store, with a name you choose. Your own backups and the
  ones the companion makes before a change (*pre-restore*, *pre-import*, *pre-edit*) are kept until you delete them; the game's
  own snapshots are kept and removed by the game, so the companion does not delete them.
- **Restore** puts a backup back as your save after checking it against its manifest (a damaged backup is refused).
  Your current save becomes a *pre-restore* backup first. The swap survives a crash or power cut: the next start of
  the companion finishes it or puts the old save back.
- **Import** takes a save from another emulator or a backup tool: a folder or a `.zip` from Ryujinx
  (`bis/user/save/0000000000000001/0`), yuzu, Eden and their forks (`nand/user/save/...`), JKSV or Checkpoint. The
  page shows what it found (slots, layout, rupees, hearts) before anything changes, and your save becomes a
  *pre-import* backup. It refuses a folder with two saves in it, a save from a newer game update than your install, a
  save layout it does not know, and archives with paths that leave the folder.
- **Export as .zip** writes a `.zip` of your save to your Desktop, with the save files at the top of the zip as emulators and
  JKSV expect.

## Compendium

Open **Compendium** with the game closed or on another monitor while playing. If the install has no
available map, choose the vanilla `romfs` folder containing `index.json` and `romfs.bin`. The companion
remembers a successful choice. Cancelling leaves the previous map intact. No additional app is required.

The page follows the old ZGW Complete Map's layout: a tool rail on the left (**Filters**, **Search**, **Hero's Path**,
**Live**, **Save**) opens a panel beside the map, and the layer switch, **Live**, the chosen save and
**Hide done** float over the map's top right; the bottom right shows the position under the mouse and the zoom
buttons. **Filters** lists the categories in groups, each with its own icon and how many places it has (done/total
once a save is chosen); **Core**, **Show all** and **Hide all** set them at once, and the companion remembers the
choice. Hover a marker for its name; click it for the detail card, or for a list when markers overlap. Surface, Sky and
Depths show the fully revealed map. Choose a save or backup to see the places visited in that slot.

### Story progress on the map

Leave **Map as the chosen save shows it** selected to see the Zora sludge, Rito blizzard, Lightning Temple
and sky islands as they appear at that point in the story. With no save selected, the map shows the world
after the regional quests. To compare the two versions, switch between **Map before the regional quests**
and **Map after the regional quests**. Companion remembers the setting. Switch back to the default to
follow your save again.

### Temple and castle floors

1. Choose **Temples** beside Sky, Surface and Depths, or click a temple marker and choose **Floor map**.
2. Select the Wind, Fire, Water or Lightning Temple or Hyrule Castle at the top right.
3. Pick a floor to see its chests and locks. Each floor button counts unfinished locations.
   The world map's category filters do not hide markers on floor maps.

If Link is inside, **Follow live position** opens his current floor. To see the floor from a save instead,
choose **Save → Show where this slot was saved**. [Floor map coverage](map-feature-audit.md#dungeon-floors)

### Finding places and tracking progress

The map uses the game's own map pictures at three levels of detail and switches as you zoom; at the closest zoom a
1000-unit map square is 2000 pixels wide. **Place names** labels towns, temples and large areas on the overview and
smaller places as you zoom in; where two names would overlap, the larger place keeps its name. On the overview the
region names (Hebra, Lanayru Wetlands, Central Hyrule Depths) are drawn above the markers.

**Search** finds places, quests, armor and Hyrule Compendium entries at once: a quest opens in **Quests**, an armor
piece in **Outfits**, and a Compendium entry is turned on in **Objects**.

**Map data** starts as **Vanilla map data**. To add ZGW's chests and names, choose **Add ZGW from its romfs
folder…** and pick the `romfs` folder inside the ZGW mod, or the mod folder around it (folder names in any case,
as Linux tells `romfs` and `RomFS` apart). If TKMM packed ZGW as a `.tkcl` file, choose **Add ZGW from its .tkcl
file (TKMM)…** and pick that file: the companion reads the copy TotK Recomp Setup merged from it (under
`build-cache/mods-prepared`), so run the setup once after adding or updating the `.tkcl`, with the game in English.
On Linux the companion opens the desktop's own file window (zenity, or kdialog on KDE) and falls back to Tk. When
no file window can open, every page that picks a file or folder asks for the path as text; on the map `~` and Wine or
Proton paths such as `Z:\home\…` work there. The companion never looks for ZGW by itself.
ZGW's chests say **Added by ZGW**, and a link to one tells you to switch to **Vanilla + ZGW** when vanilla
is shown. A ZGW release for another game version is refused; **Open vanilla map** keeps you browsing.

Besides the named places, the map reads every chest (named by its contents), Korok seed, bubbulfrog, Hudson
sign, Sage's Will, Old Map, Yiga schematic, schema stone, Dragon's Tear, stone tablet, Great Fairy, device
dispenser, overworld boss, Lynel, cooking pot, cherry tree, Goddess statue, Gloom spawn site, Koltin stop,
temple boss (and its Depths rematches), travel gate, Zonai elevator, minigame and one-of-a-kind chest weapon from
your RomFS, with the Tech Labs and Bargainer statues as their own categories. Zonaite deposits are grouped by
area ("10 Zonaite deposits"); the Objects tab shows each one. The first time takes a few seconds. A selected Korok shows its puzzle and, for flower trails, races and Korok friends, its path; from the
closest zooms every shown Korok's path is drawn. With a save chosen, each place says what the save records:
a shrine cleared or only found (an amber dot), a lightroot lit, a tower unlocked, a chest opened, a seed found,
a boss defeated, a cave visited, a temple cleared (its main quest done) or its Depths rematch won. Lynels,
cooking pots, cherry trees and the other landmarks above are not recorded by the game; mark them yourself. **Progress** counts, per category, what the save (or your marks) has done, and with a save the quests done
and the armor pieces owned. **Quests** lists the 253 quests of the
adventure log by kind, with giver, region and steps; with a save it shows which are done, in progress (up to the
current step, which also appears on the map as a Quest Objective) or can be started, and what a locked quest
needs. **Outfits** lists every armor piece by set with its effect, the shops and Bargainer statues that sell it,
the chests that hold it (click to show the chest), who makes it from another piece (ZGW's Hylian Royal Hood is the
Hylian Hood with the hood down, changed by Cece), the quest or challenge that gives it and the materials of the next
upgrade, counted against your pouch. **Objects** shows where each Hyrule Compendium entry (creatures, monsters, materials, equipment) is
placed: turn entries on to draw them as coloured dots.

### Hero's Path and live tracking

**Hero's Path** draws
the chosen slot's recorded route on the current layer, with a dot at the newest point and red crosses where Link
died. Its playback replays the journey: drag the timeline or play it forwards or backwards at 1× (a minute of
play a second) to 200×; the map follows the head and changes layer with it, **Last hour** draws only the hour
before the head, and the list of deaths jumps to each one. **Show where this slot was saved** (under Save) puts a
pin where the slot was saved. **Live** can also keep or clear the trail behind Link and stop following his layer.
**Settings** holds the display choices (place names, Korok paths, marker size) and **Clear all my marks**. A
place the slot has no flag for says so.

Click a place or chest to **Mark as done** or **Mark as not done**; your mark wins over the save, and
**Hide done places** hides them. Players of the old ZGW Complete Map (the Windows-only app the Compendium Patcher
built) can bring its progress and settings over with **Import old map progress…** and its `map-progress.json` (in
`%APPDATA%`, in the old app's settings folder, not its install folder). Importing twice adds nothing, and marks for
places this map does not show wait until they appear. The import does not add ZGW markers: those come from **Add ZGW
from its romfs folder…** under **Map data**, which takes the ZGW mod's `romfs` folder (usually `mods/ZGW/romfs`).
**Choose RomFS…** takes only the vanilla game data, the `romfs` folder of a TotK Recomp install with `index.json`
and `romfs.bin`. Without the old app there is nothing to import, so players on Linux can skip that card.

A place's card shows its position as the game's minimap does: X, north (negative in the south) and the height above the
sea. **Copy coordinates** copies the same numbers.

**Follow live position** temporarily requests coordinates from a running game. Select it each time
you open the map. Clearing it or leaving the page stops the request when the last map disconnects.
A crash or lost connection leaves a request valid for at most five seconds, checked twice a second.
The independent **F1 › Companion › Live map › Coordinates feed** setting stays as you set it. Older builds need
that setting enabled manually. A missing or stale feed hides the marker and leaves browsing available.

The companion renews a local request once a second next to the position file. On Windows this is
`%LOCALAPPDATA%\TotK Recomp\live-position.json.request`. Linux uses
`$XDG_RUNTIME_DIR/totk-recomp-live-position.json.request` or, without a desktop runtime directory,
`$HOME/.local/state/totk-recomp/live-position.json.request`. No runtime network connection is involved.

The setup kit compiles the port's CPU decoder on first use in each session. Run
`python tests/companion_map_test.py` from the kit with the test file copied under `tests/` and
`COMPANION_TEST_ROMFS` set to a private vanilla folder to include the real-input check.
See the [map audit](map-feature-audit.md) for coverage and outstanding checks.

## Mods

The **Mods** page has three tabs.

- **Installed** lists the mods in the order the game uses them: a mod higher in the list wins whatever two mods both
  change. Move mods with the arrows, switch them on or off, then **Save order and switches**; the game uses them at
  its next start. The list shows what each mod holds (files, patches, code, cheats, a TKMM archive) and what the game
  said about it at its last start. **Remove** moves a mod to `mods-removed` beside the mods folder, where **Put back**
  finds it again; nothing is deleted.
- **Install from a file** takes a `.zip`, `.7z`, `.rar` or TKMM `.tkcl`. The companion unpacks it into a staging
  folder beside the mods folder, shows every mod it found in it, and moves the one you pick into the mods folder,
  switched on and at the top of the order. A package that holds several variants (one folder per option, as many
  GameBanana zips do) shows each one: install every variant you want, each becomes a mod of its own, and the order
  decides which wins where two change the same file. `.7z` and `.rar` are
  unpacked by the system's own `tar` (Windows 10 1803 or later; `bsdtar` on Linux), the same way the game's texture
  pack import does; nothing extra is installed.
- **GameBanana** browses and searches the TotK mods on gamebanana.com. **Download and check** downloads only files
  GameBanana has scanned as clean, checks the size and checksum GameBanana lists, and then shows the package like
  Install from a file.
- **Nexus Mods** opens the TotK page on nexusmods.com in your browser. Nexus lets apps download only with a
  registered application and your own key, so for now download the mod there ("Manual download") and use Install from
  a file.

### Mod options

A TKMM `.tkcl` archive can offer options: groups of alternatives its author lets you choose between, such as a
colour or a strength. **Options…** beside the archive shows them as the game's F1 › Mods does: a group marked *one
of* takes one option, a group marked *any of* any number, and a *required* group at least one. **Save options**
stores the choice in `totk.ini` (`mods_options`), and the setup merges the archive with it at the next start, so the
merged files are those of the options you chose. **Use the author's defaults** removes your choice. Choose the
options before the first start after installing an archive to merge it only once. You can also choose and save them
while the game runs: close it and start it again to merge them.

A TKMM *project* folder (a `.tkproj` file or an `options` folder of option groups, as the TKMM editor saves a mod)
is packed into a `.tkcl` archive when it is installed, so its options can be chosen the same way. One already in the
mods folder shows **Pack with options**, which packs it in place in the order and moves the folder to
`mods-removed`. Packing reads the unmodified game files from the install and takes a minute or two.

The companion installs only mods it recognises: a mod folder in a layout the game reads (`romfs`, `exefs`, `cheats`,
the Atmosphere layout or a bare RomFS), a TKMM archive or project, whose version-bound files fit your game. It labels
as *untested*, and leaves to you, a mod with code modules (`subsdk`), ExeFS patches or a resource size table for
another game version. The setup merges TKMM archives at the next start, a minute or two. It refuses UltraCam and WiiXLaunch,
which are Switch plugins the port replaces with its own settings, folders with nothing the game reads, archives with
paths that leave the folder, and links. Changes to the mods folder, the order and the switches wait until the game is closed.

## Builds

Zonai builds shared in the Discord server's `#autobuild-codes` channel, with a screenshot, the parts, the game update each needs and who made it. **Send to
game** writes the build's code as a `.txt` file into the `autobuild` folder of your install; in the game, F1 ›
Autobuild lists it under the build files folder. **Copy code** puts it on the clipboard for *Paste code from
clipboard* instead. The game checks the code again when you add it. The list is a small file on GitHub, loaded when
you open the tab and kept for ten minutes. A bot checks every posted code with the game's own rules; a post
whose code passes shows here a few minutes later, and the ones staff marked Featured come first. See [autobuild-codes.md](autobuild-codes.md) for sharing a build.

## ZGW wiki

The ZGW app carries the mod's wiki: install guides, troubleshooting, gameplay pages and the armour catalogue. The
companion can show it in a tab of its own. On **Play**, under **Add to the companion**, **Choose the ZGW app…** asks for your copy of the app: the
portable or setup `.exe` (1.0.8 or later), or the `app.asar` in an installed copy's `resources` folder. The companion
copies the wiki pages, their pictures, scripts and styles (about 10 MB, a few seconds) into its data folder, and the
**ZGW wiki** tab appears. Nothing is downloaded, and nothing of ZGW comes with the companion: without your copy of the
app there is no tab.

The pages work as in the app. Search covers the wiki; armour pages and their search results stay hidden until you
accept the spoiler notice, as in the app. A **Map** link beside a chest opens the **Compendium** tab at that chest
(with ZGW map data chosen there), and links to other websites open in your default browser. The app's own menu (home, map,
gallery, settings) is hidden. **Change**, above the pages, has the rest: **Copy again from another ZGW app** replaces the copy after a ZGW update; the old copy
stays until the new one is complete. **Remove the copy** deletes it and hides the tab.

The `.exe` is read with the system's `tar`, like `.7z` mods. The pages run in a sandboxed frame: they cannot reach
the companion's calls, and their files may load nothing from the internet. A click on a link to another website
is handed to the companion window, which opens it only when it is one of the copied pages' own links.

## Report a problem

If you want a screenshot or video, use [Ctrl+F8 in the game](tester-guide.md#save-a-problem-report).
The Companion report is for diagnostics you can review even after the game closes.

The **Report a problem** page (also F1 › Companion › Support › Report a problem) packs one zip for a bug report onto
your Desktop: the game's last two logs (the end of each, at most 4 MB), the mod, patch, plugin and cheat reports from
`build-cache`, the `totk.ini` settings the port knows, the release and setup steps, the names of your mod folders and
a short system line. Before anything is written the page shows every file as it will be in the zip.

It never holds saves, backups, game files, keys, screenshots or crash dumps. Paths are cut to the game folder
(`<install>`), and your home folder, user name, the computer name, the keys file, 32-digit hex values (the length of a
Switch key) and e-mail addresses are replaced by `<home>`, `<user>`, `<computer>`, `<keys>`, `<hex32>` and `<email>`. Settings the port does not
know are left out, since a mod's or tool's entry can hold a path.

## Data it keeps

Windows: `%LOCALAPPDATA%\TotK Recomp\companion`; Linux: `~/.local/state/totk-recomp/companion`
(`$XDG_STATE_HOME`). `window.json` (placement), `instance.json` (the running companion's port and token), `browser\`
(the window's browser profile), `profile.json` (the profile you picked, only when you picked one), `map-prefs.json`, `map-marks.json` (the marks
of **Main**; each added profile has a `map-marks-<id>.json`) and
`map-legacy\` (map choices, your marks and kept copies of imported old-map files), `zgw-wiki\` (the ZGW wiki
copied from your ZGW app, only when you chose one), `tmp\` (copies while a page reads them). Deleting the folder resets the companion; it holds nothing of your saves.

## For developers

The code is `installer/companion/` (see its `__init__.py`). Why this design, and what it replaced: the companion plan's
host decision (a browser in app mode served by the setup's own Python, rather than WebView2): no new package in the
setup's Python, one host for Windows and the AppImage, and the map uses the same Leaflet renderer.

- The server listens on 127.0.0.1 only, on a random port. Every request must carry `Host: 127.0.0.1:<port>`, and every
  `/api/` call this run's token (header `X-Companion-Token`, or `?t=` for the event stream and downloads). POSTs
  must be `application/json`.
- A page is `web/page-<name>.js` (`Companion.page(name, {title, order, render})`) plus its calls, registered with
  `@server.route(method, path)` in a module `installer/companion/__init__` imports.
- Tests: `python tests/companion_test.py` (no browser, no game files). `python -m installer.companion --selftest`
  starts the server, calls it with and without the token and stops.
- `TOTK_COMPANION_HOME` moves the data folder; `TOTK_COMPANION_BROWSER` picks the browser (a path, `default` for a
  tab, `none` for no window).
