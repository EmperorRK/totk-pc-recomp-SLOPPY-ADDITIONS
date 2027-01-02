# Mods

TOTK: Unbound loads the mods players make for the Switch emulators (Ryujinx, yuzu and its forks): texture and model
packs, gameplay and text changes from GameBanana and similar sites, TKMM's merged output, code patches (`.ips`,
`.pchtxt`) and Atmosphère cheat files. No mod or cheat file ships with the port.

## Teleport and your own places

*F1 › Game › Teleport* takes Link to any spot by the three numbers the minimap shows: east, north and height. Type them
in and choose *Teleport*. Within 150 m he is there at once; farther away the game's own fast travel takes him, with its
loading screen. He is set on the floor nearest to the height you gave, so a height matters where floors lie above each
other: about 1000 and more for the sky islands, below -300 for the Depths. *Go back* returns him to where he was.

*Save this spot* adds where he stands to your places. Choose one from the list to fill in its numbers, rename it or
delete it. The places are in `teleports.txt` next to `totk.exe`, one a line: east, north, height and the name.

## Bigger dream home

*F1 › Game › Quality of life › Building › Bigger dream home* (`dream_home = 1`, off by default) gives your house in
Tarrey Town room for 32 rooms instead of 15, on game 1.2.1 and 1.4.3. It is part of the port, so no mod is needed.
Restart the game after changing it.

- Buy rooms, take them out of storage and place them as in the game; the shopkeeper says the house is full at 32.
  With more, the game loses rooms or stops while you build. A house that already has more, from a save editor or a
  mod, loads as it is; do not start building on it.
- The shop stocks 99 of most rooms. The racks, the stable and the picture room keep the game's numbers, because what
  you put there is saved separately. A mod that changes the shop keeps its own stock.
- **Keep it on once your house has more than 15 rooms.** With it off, the game reads only the first 15 and the next
  save drops the rest.
- Leave **Unlimited Ultrahand parts** on to attach more than 21 parts. Autobuild has a limit of its own.
- A mod that changes the same game code or the house's save data wins: the row is then grey, says so, and the house
  keeps 15 rooms for that start. Turn that mod off before you load a house with more rooms.

How it works is described at the top of `runtime/dream_home.c`, `runtime/house_schema.c` and `runtime/house_flow.c`.

## Room for 100 weapons, bows and shields

*F1 › Game › Gear › Weapons › Room for 100 weapons, bows and shields* (`pouch_slots = 1`, off by default) opens 80 more places for
weapons and shields and 86 more for bows, up to 100 each, on game 1.2.1 and 1.4.3. It is part of the port, so no mod is
needed. Restart the game after changing it.

- Sorting keeps every item. With only a longer list, the game's sort drops item 33 and later.
- **While items stand in the extra places, load the save only here.** A Switch, an emulator or an older version of this game
  loses them. The Companion does not export such a save. Without items there, the save is the game's own and loads anywhere.
- The save backups keep a copy from before you used the extra places (*Before the extra weapon places* in the Companion).
- Turned off, the items in the extra places stay in the save and come back when you turn it on.
- A mod that changes the same game code or save tables wins: the row is then grey and says so. If a save already has items
  in the extra places, the game says so and does not start until that mod is off.

How it works is described at the top of `runtime/pouch_slots.c`, `runtime/pouch_schema.c` and `runtime/pouch_save.c`.

## Swap when the pouch is full

*F1 › Game › Gear › Weapons › Swap when the pouch is full* (`full_pouch_swap = 1`, off by default) lets you trade for a weapon,
bow or shield on the ground when there is no room for it, on game 1.2.1 and 1.4.3. Restart the game after changing it.

- Pick the thing up as always. Its card says that you cannot carry any more, and then the game's own screen from the treasure
  chests asks which one to drop. Drop one and Link gets the new one; close the screen and it stays on the ground.
- What you drop lies at Link's feet with its modifier, its wear and what is fused to it, so you can trade back.
- The game's rules for dropping hold there too: what it does not let you drop in the quick menu cannot be traded.
- A mod that replaces the event for picking things up wins: the game then refuses as always, and the log says so.

Treasure chests have this screen without the setting, and the quick menu of the game has dropping (X) and sorting (Y).

How it works is described at the top of `runtime/full_pouch.c` and `runtime/full_pouch_flow.c`.

## Install a mod

1. Open the settings menu (F1, Esc, or Minus and Plus together on a controller), go to the Mods tab and choose
   **Open mods folder**. That is the `mods` folder next to `totk.exe`; the menu creates it when it is missing.
2. Make one folder per mod in it and unpack the mod's archive into that folder. The mod's own folders (`romfs`,
   `exefs`, `cheats`) must sit directly inside the mod's folder:

   ```
   mods\
     Better Grass\
       romfs\
         ...
     Fast Travel Anywhere\
       exefs\
         patch.pchtxt
     My cheats\
       cheats\
         277178B7DBA1B6D4.txt
   ```

   An archive laid out for a Switch SD card or an emulator works as it is. Inside the mod's folder the port also finds
   `atmosphere\contents\0100F2C0115B6000\romfs`, `contents\0100F2C0115B6000\romfs` and `0100F2C0115B6000\romfs`, the
   same places for `exefs` and `cheats`, and `atmosphere\exefs_patches\<name>\` for code patches. A TKMM `.tkcl`
   archive is the exception: put the file itself in `mods`, not a folder (see [TKMM archives](#tkmm-archives-tkcl)).
3. Start the game. A mod that patches the game's code makes the game rebuild itself first (see Code patches below).
   From the first picture through the title screen until 10 seconds into the game, the top right corner lists the
   mods in use, top of the order first, with the game files each one serves; a switched-on mod the game could not use
   is listed in amber. **Mods list at start** on the Mods tab (`mods_overlay` in `totk.ini`) switches the list off.
4. Open the Mods tab to check the mod. Each row says how many game files the mod replaces and adds, how many cheats it
   brings, and why a part of it is not used.

## Order and switches

The Mods tab lists every folder in `mods`. Select a mod and press A or Enter to switch it on or off. The top face button
or Ctrl+Up moves it up, the left face button or Ctrl+Down moves it down. Changes apply after a restart.

The order decides every conflict, as in PC mod managers: when two mods change the same game file, the same bytes of the
game's data or the same instruction of the game's code, the higher one wins. Moving a mod and restarting is enough; the
game is not rebuilt for it. Each row lists what the mod wins and loses, by mod: "3 of its files come from X, which is
higher in the list", "It overrides 2 code patch sites of Y, which is lower in the list", and the same for game data.
`logs\totk.log` has the same as `mods: X: overrides Y at 2 code sites` and `mods: Y: 2 code sites overridden by X`, and
one line per contested code site.

The menu saves the order and the switches in `totk.ini`, under `[mods]`, by folder name: `mods_order`,
`mods_disabled` and `mods_no_code`. A folder the list does not name yet, such as a new or renamed one, goes below the
named ones.

### Mods with code the port cannot run

Some mods bring code the port cannot run: their own Switch code (a replaced main, or a subsdk plugin the rebuild
refused, as it refuses UltraCam's) or a code patch in a form the port cannot apply. Such a mod stays off as a whole, because its other files may expect
that code. Under its row the Mods tab then shows **Use <mod> without its code** (off by default). Switched on, the code
the port cannot run is left out and the rest of the mod loads after a restart: its game files, cheats and the code
patches that work. The mod's row says which part is left out and why. If the game misbehaves with it, switch it off
again. `mods_without_code = 1` under `[mods]` holds the switch on for every mod.

### Mods that change the same files

In Companion, open **Mods → Installed → Preview merge** to check the order and switches on screen before saving.
The preview shows up to 100 shared paths, with the highest priority mod first. **Game text** means the setup uses
the game's language archive as a base for mod messages. If an archive or split export still needs preparation,
run setup and preview again. The preview skips loose replacements such as textures.

When installing an archive, you can select separate options even if some contain bare game folders such as
`Pack` or `Voice` and others include a `romfs` wrapper. Install only the variants you want. If you keep your mods
elsewhere, set `mods_dir` under `[mods]` in `totk.ini`. A relative path starts in the game folder.

Mods kept apart in `mods` are combined the way a TKMM merge combines them. When two enabled mods (folders,
`.tkcl` archives or one of each) change the same pack, archive, map unit or data table, the game finds this at
start, logs `mods: A: N pack or data files that another enabled mod changes too; the setup merges them ...` and starts the setup's
merge, the same background merge as for a new archive. The setup combines the changes of every mod to those files;
the higher mod wins only where both change the same value. That includes the game's one table of all sounds
(`SLink2`) and its one table of all effects (`ELink2`), so several mods with sounds or effects of their own work
together; TKMM itself keeps only the highest mod's table, so keep such mods apart in `mods` instead of merging them in
TKMM first. It also includes the player's animation graph (`AS/Player.root.asb.zs`) and animations
(`Model/Player_Animation.anim.bfres.zs`), so a mod with moves of its own, such as a vehicle to ride, keeps them beside
another mod that changes the player, such as ZGW. A change to the graph that the merge can't carry over is named in the
merge's output, and that one action stays as the other mod has it. Files such as audio, other models and textures still
use the higher mod's whole file. After you edit the files inside a folder mod that is already merged, run setup once to merge
it again.
You can also export from [TKMM](https://github.com/TKMM-Team/Tkmm) to an empty folder such as `mods\TKMM`.
The exported folder counts as one mod.

The port merges the resource size table on its own: at every start with mods on, it combines the tables the mods ship
and raises the entries for files a mod made larger or added, the files inside a mod's packs (`Pack\**\*.pack.zs`)
included. A separate RESTBL mod is not needed. The table tells the game how much memory each file needs: a file that
outgrew its entry crashes the game when it loads, which can be long after the start, when the game first needs it. The
log line `RomFS: resource size table: ...` says how many entries were raised and names the first files inside packs.

## Mod patches

A mod patch is a fix the setup makes from your own copy of a mod. Nothing from the mod is shipped: the setup runs a
recipe on your files and keeps the result next to `totk.exe` in `mod-patches/<name>/`, outside the mods folder. The game
loads a patch directly above its mod, whatever the load order, so reordering mods, a TKMM re-merge or adding mods cannot
put it below the mod. The Mods tab shows its switch under the mod (`mod_patches_off` in `totk.ini` lists the patches
switched off).

A mod can have several patches, each with its own switch. A patch can be off by default; `mod_patches_on` lists the
ones you switched on. Two patches of one mod may change the same file: the game then uses the whole file of the patch
shown first and logs the clash (`patches ... and ... both change ...`), so the other patch works only in part.

`patch.txt` holds one `key=value` per line:

| Key | Meaning |
|---|---|
| `target` | The mod's folder name in `mods`. Needed. |
| `source` | A file of the mod the patch was made from: path, size and SHA-256, separated by tabs. At least one is needed. |
| `label` | The name in the Mods tab; the folder's name without it. |
| `desc` | The description in the Mods tab. |
| `default` | `off`: the patch is off until you switch it on. |
| `order` | A whole number, 0 without it. Of two patches with the same file, the higher one's is used; at the same number, the later folder name's. |
| `when` | `cel_off`: used only when the game starts with Cel shading off. |

A patch records the size and SHA-256 of every file of the mod it was made from (`patch.txt`). When the mod updates and
one of those files changes, the game leaves the patch out, logs which file changed, and greys out its switch; the next
setup run makes it again from the new files.

### ZGW poses on the ability wheel

A change to how ZGW plays, built into the port: it needs no files from the setup and works as soon as you switch it on.
It is listed under the mod that holds ZGW's pose menu, which can also be a merged TKMM folder, and is off by default
(`zgw-pose-wheel` in `mod_patches_on`). When several mods hold it, only the one that is used lists it.

The ability wheel's Map slot is then called ZGW and shows ZGW's logo, made at start from the title screen in your own ZGW
files (without one, the first pose picture). Choosing it closes the wheel, keeps your current ability, and opens ZGW's
pose menu, the one that otherwise opens while you hold the whistle button (D-pad down). You do not need to hold
anything: `A` picks the pose and `B` leaves. ZGW's own buttons work as before: ZL and ZR change between poses,
expressions and options, L and R turn the page. ZGW shows a body pose in the Purah Pad's selfie camera only; the next
patch shows it in play too. Where Link cannot whistle, the menu does not open. The map still opens with Minus.

### ZGW poses in normal play

A second change of the same kind (`zgw-pose-play` in `mod_patches_on`), listed in the same places and off by default. Your
character holds the body pose you picked in ZGW's pose menu whenever you stand still with nothing in your hands. Walk, jump,
crouch or draw a weapon and the game's own animations take over; stand still and the pose returns. ZGW keeps a pose
until you pick it again, which ends it here too. It works however you opened the pose menu. An animation started on the
Poses page (*F1 › Camera › Poses*, [poses.md](poses.md)) goes before it.

### More ZGW patches

These are listed in the same places, off by default, and work at once unless noted. The names in brackets are the ones
`mod_patches_on` uses.

- **ZGW expressions in normal play** (`zgw-face-play`): your character keeps the expression you picked in ZGW's pose menu,
  also in conversations and cutscenes. Pick it again to stop.
- **Poses when left alone** (`zgw-idle-poses`): after 20 seconds of standing without a button pressed she takes one of ZGW's
  poses at random, holds it for 12 seconds, and takes another one 15 seconds later. A button or a step ends it.
- **Gear hides by itself** (`zgw-auto-gear`): weapon, bow, shield, sheaths, pouch and battery are not drawn while you explore. They
  return when you draw a weapon, bow or shield or an enemy comes within 20 metres (a chest mimic does not give itself
  away), and hide again 5 seconds after that. What you hid in ZGW's own menu stays hidden, and your choice there is not
  changed. This works with ZGW 1.0.8.
- **Hood follows the weather** (`zgw-auto-hood`): the Hylian Hood goes up in rain and snow and wherever Link is cold
  without protection, and down when that is over. Each change of the weather moves it once, so the hood key
  ([controls.md](controls.md)) keeps its say in between. The change is part of your save, as with the key.
- **Zora Royal Sash climbs waterfalls** (`zgw-zora-waterfall`, applies at the next start): adds waterfall climbing to
  ZGW's Zora Royal Sash across all upgrade ranks, matching the Zora Armor.
- **People notice the Princess' New Clothes** (`zgw-new-clothes`): people react to ZGW's Princess' New Clothes as if you wore
  nothing: they look and step back when you come near, and mention it where they would in conversation. Both halves count, at
  every upgrade, also one of them with the other half bare. The set keeps its defense, effects, set bonus and dyes.
- **Take masks off** (`zgw-no-mask-...`, applies at the next start): opens a list with a switch for each headgear whose mask
  can be left out, so that the face and the hair show. In brackets the end of its name in `mod_patches_on`: Rubber Mask (`rubber`),
  Sheikah Noble Kanzashi (`sheikah-noble`), Sheikah Mask (`sheikah`), Kunoichi Mask (`kunoichi`), Yiga Mask (`yiga`),
  Glide Mask (`glide`), Miner's Mask (`miner`, its goggles and lamps stay), Mask of the Depths (`depths`), Mystic Headpiece (`mystic`), Ancient
  Scholar's Aspect (`scholar`), Majora's Mask (`majora`), Korok Mask (`korok`), Evil Spirit Mask (`evil-spirit`), Vah
  Naboris Divine Helm (`naboris`, the whole helm) and Hornet Mask (`hornet`). Every upgrade level
  follows, defense and effects stay, and the inventory's picture still shows the mask. The monster masks, the Mask of
  Awakening, the Zonaite Helm and the helms of Vah Ruta, Vah Medoh and Vah Rudania are not listed: ZGW's models have no hair or
  no head under them. Shipped is only the change: the game makes it at start in the models of your own ZGW.
- **Chest mimics** (`zgw_mimics` in `totk.ini`, applies at the next start): *Fewer* takes out about half of ZGW's chests
  that turn out to be monsters, *Off* all of them. *More* also turns some plain crates and barrels in the areas that already have
  mimics into them, about a third more in all. Real chests are never touched, so no treasure is lost. Which ones change is the same at every start.

A key or controller combo can also step through ZGW's poses in play, all of them or your favorites:
[poses.md](poses.md#zgws-poses).

### Recomp no-cel-shading changes for ZGW's Zelda

Zelda's model and textures are the work of the ZGW team. With cel shading off, the port lights her from the mesh, so
lines and highlights painted into her textures for the cel look show as pen strokes. These changes fit her to that
lighting. The setup makes them on your PC from your own ZGW files, whether ZGW is a folder mod or a `.tkcl` archive;
nothing from ZGW is downloaded or shipped. The game uses them only when it starts with Cel shading off (Screen tab),
so with cel shading on Zelda looks exactly as ZGW made her; switching Cel shading takes them in or out at the next
start. The setup makes them whenever ZGW is installed: switch them off in the game's
Mods tab under ZGW, or set `zgw_clean_skin = 0` in `totk.ini`.

What changes: Zelda's skin from ZGW without the painted anatomy lines (ribs, hips and the other line groups), with the highlights
painted into the colour map removed, the blush stripes on the cheeks smoothed and mipmaps added to the ZGW maps that
lack them. The eyes are redrawn at 512x512 with clean circle and shape edges, and the face colour is enlarged from 512
to 2048 (its blush mask to 1024) with brows, lashes and lips kept crisp and the painted shading left soft; neither
uses an AI upscaler, and the colours stay ZGW's own. The face occlusion is enlarged the same way, and the teeth,
which ZGW tints along with each skin tone, are painted in ZGW's own eye white. The deep grooves in the nails' normal maps keep a
third of their depth, faint lengthwise ridges as on a healthy nail. The eyelid creases are drawn by the face
occlusion map alone, as one solid line on both eyes. Her face models change too: ZGW bends the face's normals
toward the camera so that cel shading draws it flat, and the patch turns them 60 % of the way toward the face's real
shape (`tools/zgw_face.py --share`), so the nose, cheeks and jaw take light and shade. In the same models the
layout the occlusion map is read through is mended above her left eye, where it was a few texels off the mirror of
the right one and bent the crease. Every ZGW model that carries her face gets this; only floats inside the face's
vertex data change, so each file keeps its size. The setup writes the patch `mod-patches/zgw-clean-skin` with
2048x2048 textures; `zgw_clean_skin = 4096` in `totk.ini` makes 4096x4096 ones, and 0 removes the patch at the next
setup run.

These textures are larger than ZGW's and stream into the same texture heap. The game grows that heap at start by
what the patch's textures unpack to beyond the ZGW files they replace, every skin tone counted (the log says
`mods: patch zgw-clean-skin: its textures unpack to ... KiB more`). This comes on top of a texture pack's heap
and of **Extra texture heap**. Without it, ZGW and the patch filled the heap: outfits kept loading in the inventory
and the panic Blood Moon came back again and again (issue #318).

The same tool writes a standalone mod folder for use without this port (an emulator, or a console with ZGW):

```
python tools/zgw_skin.py --zgw <your ZGW mod folder> --out <new folder> [--size 4096]
```

Put that folder above ZGW in your mod manager.

### Zelda's own right arm for ZGW

ZGW's Zelda wears the Zonai arm of the game. With ZGW installed, the setup also makes her a right arm like her left one,
on your PC from your own ZGW files (the models and textures are the ZGW team's work; nothing from ZGW is downloaded or
shipped): the left arm mirrored onto the right side, the shoulder and elbow joined without a seam, ZGW's nails on the
right hand, and the hand's skin and nails following ZGW's skin and nail dyes as the body does. It comes in four mod
patches: the plain arm (`mod-patches/zgw-arm`), with the Zonai rings (`zgw-arm-rings`), with ZGW's markings
(`zgw-arm-tattoos`) and with both (`zgw-arm-rings-tattoos`). In the menu they are one choice, *Right arm* on the ZGW
patches page (*F1 › Mods › ZGW patches*, also opened from the row under ZGW in the mods list): Off, the default, keeps
the arm as the game and ZGW give it; Plain, With rings, With markings or Rings and markings switch that patch on and the
others off. A change takes effect at the next start. They load with cel shading on and off, and form one group: should
two be switched on (by hand in `totk.ini`), the later one in that list is used whole, so their files never mix. Together they take about 3.2 MB and about 12 s of the setup run, made again
when ZGW's files change. The arm's nail normal map wins over the one in `zgw-clean-skin`.

The same page holds ZGW's other patches and choices, in groups: poses and expressions (the pose wheel, poses and
expressions in photos, idle poses), gear and hood (automatic gear and hood, people noticing the New Clothes), and world
and look (the Zora waterfall, the Zelda patch for cel shading off, the chest mimics). Patches the setup makes for other
mods, such as the 4K pack's ground fix, stay under those mods in the list.

A `zgw_arm` line in `totk.ini` from before (`on`, `rings`, `tattoos`, `rings+tattoos`) keeps that arm on after the
update: its patch is made switched on and lowest in the group, so a choice switched on in the Mods tab wins over it, and
choosing Off there sticks. New installs need no setting.

If the setup does not know your ZGW version, its log and window say that the arm was not made; ZGW then works as
before with its Zonai arm, and the setup tries again when ZGW or the setting changes.

For use without this port:

```
python tools/zgw_arm.py --zgw <your ZGW mod folder> --out <new folder> --romfs <game romfs> [--rings] [--tattoos] [--relaxed-idle]
```

`--tattoos` keeps ZGW's shoulder markings, and `--relaxed-idle` gives the right wrist and fingers the left hand's pose when she stands still.
Put that folder above ZGW in your mod manager.

## TKMM archives (.tkcl)

A mod packaged as a TKMM `.tkcl` archive goes into `mods` as the file itself:

```
mods\
  ZGW-1.0.8.tkcl
```

The Mods tab lists it like a folder mod, with the same switch and the same place in the order. On the first start
after it is added, or after the set or order of enabled archives changes, the setup merges the enabled archives in
the background and shows the progress and an estimate; the game starts after it. The merge takes about a minute for a
large archive (ZGW: about 45 s for 2.7 GB) and uses at most a few GB of memory and disk. The result is kept in
`build-cache\mods-merged\` and reused, so later starts do not merge again.

The TotK Companion's Mods page shows an archive's options before the first start too (**Options…**, see
[the companion's Mod options](companion.md#mod-options)), and packs a TKMM project folder (`.tkproj` or an `options`
folder of option groups) into a `.tkcl` so its options can be chosen; the game reads such a folder only as plain files.

Open **F1 → Mods** after setup prepares an archive. Its choices appear under the archive name, grouped by the
author's labels. Selecting a different item in a single-choice group clears the previous choice. Required groups
keep at least one choice. Use the **default** row below the choices to restore the author's selections.
Restart the game to apply changes.

Setup prepares each archive in `build-cache\mods-prepared\<id>\`, including disabled archives. Changing the game
language or the archive's options prepares it again. To find the ID, look for the archive's `prepared=` line in
`build-cache\mods-merged\merge.stamp`. If the archive offers options, its prepared folder contains `options.tsv`.
Each row starting with `O` lists the group, option ID, default flag, name and description in that order.
Set `mods_options` under `[mods]` in `totk.ini` using `A.tkcl=id1,id2|B.tkcl=id3`, replacing the IDs with those
from the file. List all desired options for that archive. Use `A.tkcl=` to clear optional choices or remove
the entry to restore the author's defaults. Required groups keep a selection.

### Optional TKMM desktop build for Windows

With Git, Python and the .NET 10 SDK installed, run the following from the repository root, substituting the
folder containing your `totk.exe`.

```powershell
py -3.12 tools/tkmm/build_desktop.py "D:\Games\TotK"
```

Open `build\tkmm-desktop\app\Tkmm.exe`. This separate portable build reads the installed RomFS directly.
Import your mods, select a profile and use **Merge & play** on the home page. It writes the profile to
`mods\TKMM-Recomp` and starts the game after the export succeeds. Close the game before exporting again.
Keep that folder enabled and avoid installing the same mods separately in Recomp. The first launch with new
code patches may trigger a rebuild. The ordinary TKMM merge button still uses TKMM's own output setting.

The desktop build keeps the installation path in `recomp-install.txt` beside its executable. Edit that file
while TKMM is closed to switch installs. Keep local edits outside `mods\TKMM-Recomp` because each successful
export replaces the previous export. The exporter refuses to overwrite a folder without its ownership marker.

### TKMM merges in parts (RomfsLiteEX)

For a big profile, such as one with ZGW, TKMM writes the merged game files as `RomfsLiteEX\TKMM001`, `TKMM002`, … instead
of one `romfs` folder. Put that export into a folder of its own in `mods`, with its `exefs` and `cheats`:

```
mods\
  My TKMM merge\
    RomfsLiteEX\
    exefs\
```

The setup joins the parts into `romfs` at the next start, before anything else reads the mod, then builds the mod's code
in as usual. The files are moved, not copied, so this takes seconds and no extra disk space. The export in `mods` changes:
keep TKMM's own copy, or export again. UltraCam and WiiXLaunch, which TKMM adds to such an export and the port cannot run,
go to a `switch-only` folder in the mod. ZGW can be part of the merge; it needs no `.tkcl` of its own.

To update, export again into the same folder: the new parts replace the `romfs` the setup made from the old ones. A merge
is made for one game update, so pick yours in TKMM. Do not link `RomfsLiteEX` to a folder elsewhere: the setup refuses to
move files out of a linked folder.

### Archive load order

The merge follows the Mods tab order: when two archives change the same game file, the same bytes of game data or the
same instruction of game code, the higher one wins; archives the list does not name go below the listed ones, by file
name. It writes the merged game files to `build-cache\mods-merged\romfs\` (read as one more mod at start) and each
archive's code to `build-cache\mods-merged\extracted\<archive>\`: its exefs plugins, ExeFS patches and cheats, with
the same rules and rows as a folder mod's. Switch-only plugins are left out (UltraCam and WiiXLaunch); ZGW's plugin is
kept. An archive with code patches or a plugin therefore needs the first-start rebuild described under Code patches;
an archive with only game files starts without one. Models an archive made for another game update are converted for
the installed update during the merge, as TKMM does.

TKMM's merge also raises the game's shop-parameter limit to 512, which mods that add many armour pieces need; this
merge writes the same patch, so ZGW's added armour list works as it does with a TKMM export. The patch is built into
`totk.exe` by the rebuild.

Notes:

- `mods_merge = off` under `[mods]` stops the setup from merging and makes the game ignore a result merged earlier;
  the archives then stay off and the Mods tab says they are not merged.
- A `.tkcl` file name cannot hold `|`: the order list uses it as the separator. Rename the file.
- Do not keep both an unpacked folder and the archive it came from (`mods\ZGW` and `ZGW.tkcl`): every file would load
  twice. Keep one, or switch one of them off. A plugin that is switched off does not affect the others: each plugin's
  start sees only itself, so ZGW no longer takes a second ZGW for UltraCam and leaves out its heap growth.
- Deleting `build-cache\mods-merged\` is safe; the next start merges again.
- All game languages shipped in the installed update are merged (14 on game 1.2.1; 15 on 1.4.3, including Brazilian
  Portuguese). When an archive ships only English text (such as ZGW), untouched game dialogue stays in the chosen
  language and only the archive's added or edited lines appear in English.
- **A folder mod's text in every language:** the game reads one text archive, the one for its language
  (`Mals/<locale>.Product.<n>.sarc.zs`). A folder mod that ships text archives, none of them for that language (the ZGW
  converter's `mods\ZGW` has `Mals/USen` only), would never be read, so its own menus, such as the dye shop's Advanced
  Customisation, had no text. The setup merges such a folder's message changes onto the game's archive for the
  language, as for a `.tkcl` archive: the game's lines stay in the chosen language, and the mod's added or changed
  lines appear in its closest language. A folder that ships the language's archive itself is served as it is. The game
  asks for the merge at its next start after you change the language (`lang` in `totk.ini`, or the menu) or the mod;
  with no language set the game follows Windows' language, but the setup and that check take US English, so pick
  the language in the menu to get the mod's text in it.
- **Brazilian Portuguese on game 1.2.1:** game 1.2.1 has no `USpt` text of its own, but you can import `Mals/USpt` from
  your own 1.4.3 files either in-game under **F1 → System → Language → Import 1.4.3 Portuguese (Brazil)** (pick
  `USpt.Product.*.sarc.zs`, a 1.4.3 `romfs.bin`, or a 1.4.3 update `.nsp`/`.xci`) or from the command line with
  `python tools/import_ptbr.py --dest "<1.2.1 folder>" --source "<1.4.3 install, USpt.Product.142.sarc.zs, or 1.4.3
  update NSP>"` (add `--keys "<prod.keys>"` for an NSP/XCI; `--remove` undoes it). The port then offers **Português
  (Brasil)** in **F1 → System → Language → Game language** on 1.2.1 and keeps Celsius and English default voices. The imported
  text is a base layer under every mod, as texture packs are: with Portuguese chosen, the setup merges each mod's
  message changes (a `.tkcl` archive or a folder such as `mods\ZGW`, whichever languages it ships) onto the Portuguese
  text. Lines a mod leaves alone stay Portuguese; lines it adds or changes appear as the mod wrote them, in English
  for ZGW (its names, its new menus such as the dye shop's Advanced Customisation, and its rewritten dialogue). The
  game asks for that merge at its next start after you pick Portuguese, add the import or change a mod; in another
  language the mods' text merges onto the game's own text for that language instead (see above).
- The setup's merger (`bin\totk_tkmerge.exe`) is built from
  [TkSharp](https://github.com/TKMM-Team/TkSharp), TKMM's library (MIT licence; see `THIRD_PARTY_NOTICES.md`), with our
  own code for the archive, data and message files (`tools/tkformats`).

## Code patches (ExeFS)

A mod with `.ips` or `.pchtxt` files patches the game's code. A patch is for one game update: an `.ips` file is named
after the build id of the update's code, a `.pchtxt` file names it on its `@nsobid` line. The game's code is compiled
ahead of time, so these patches are built into `totk.exe`:

1. The first start after such a mod is added closes the game and opens the setup's rebuild window. The rebuild takes
   a few minutes (the shaders stay prepared), then the game starts again. Saves and settings are kept.
2. Until the rebuild succeeds, the whole mod stays off, its other files included.
3. After the rebuild the mod switches on and off from the Mods tab like any other, without another rebuild.

The rebuild runs from `build-kit` in the game folder, which the setup put there: the setup folder can be deleted
and the game folder moved. After a move, a game with a code plugin mod rebuilds once at its next start. A game
installed by an older setup (no `build-kit` in its folder) still rebuilds from that setup folder until a newer
setup runs once on it.
`mods_rebuild = off` under `[mods]` in `totk.ini` turns the automatic rebuild off.

A code patch over one of the port's own patches (the 60 FPS patch, the resolution patch and the other entries under
**Built into the port**) turns that built-in patch off while the mod is on. The mod's row names it.

When two mods patch the same instruction, the code of the higher one runs there; the other mod's patches run
everywhere else. The rebuild builds every mod's patch in, so a new order needs only a restart. Two patch files of one
mod that patch the same instruction: the one later by path inside the mod wins, as emulators apply a mod's files in
name order, each over the one before. A cheat that changes the same instruction runs instead of both while it is on.

A patch file may also change the game's data (constants and tables in its `.rodata` and `.data`). Those bytes are
stored into the loaded game at start, before it runs. When two mods write the same bytes, the higher one wins,
as with files.

A patch file may add new code of its own (a "code cave"): instructions written into the unused zero bytes between
the game's functions or after its code, reached by a branch the file writes over one of the game's instructions. The
rebuild compiles that new code into `totk.exe` with the rest of the game, so it runs only while the mod is on. Its
words are also stored into the loaded game at start, as data, because the new code may read constants placed
beside it. Ultimate Ascend (Descend) is such a mod: about 14,000 instructions in the gaps, reached from 48 patched
instructions. A file is refused when its new code runs on into the game's own instructions or branches outside the
game's code.

The port ships Ultimate Ascend built in as Descend (the `descend` setting, [settings.md](settings.md#descend)), so it
needs no mod. Installed as a mod as well, the mod's own copy runs while it is on and the built-in one stays off. The
same happens when any enabled mod patches one of Descend's 48 patched instructions with a patch file, or hooks one
with a hook that never goes on to the game's code: Descend needs all of its instructions. The
Quality of Life tab then shows Descend greyed out as "Off" with the mod's name, and `totk.log` says
`mods: <mod> replaces the built-in Descend; it stays off`.

A code plugin's hook that keeps a way back to the game's code runs together with Descend: the mod's hook comes first,
and its call of the original goes through Descend. Older versions of Master Cycle Zero for 1.2.1 hook Descend's input
poll this way. The rebuild decides it per hook (`tools/exefs_plugins.py`, `goes_on`) and prints `above descend` for
such a plugin.

## Code plugins (exefs subsdk)

Some mods ship their own Switch code as an exlaunch plugin: a file `exefs\subsdk<N>` (The Second Quest's MSFix, Full
Inventory Expansion's sort fixer, Quick Weapon Durability). On the Switch the plugin starts with the game and
redirects some of the game's instructions into its own code. The port does the same with the plugin's code compiled
ahead of time, after the design in [#845](https://github.com/valentderah/totk-pc-recomp/issues/845) by itaskaev2:

1. The rebuild (the same one as for code patches above) compiles the plugins with the game, then starts the game's
   code in a service mode that runs only one plugin's start-up (`totk.exe --plugin-init`), twice per plugin, and
   records every instruction it writes into the game's code. What it wrote is new code there, built into `totk.exe`
   next to the game's own: a one-word redirect of exlaunch's hook shapes becomes a code site of the mod, and any other
   new code (SageWheel's three-word far jumps into its functions) a second copy of the game function that holds it,
   which runs in place of that function while the mod is on. Each
   plugin is judged on its own: one that is refused, or whose start-up crashes or never returns, stays off with its
   reason, and the other plugins are built in.
2. At every start each plugin's start-up runs again, before the game's own start-up code, in the same setting: it
   sees the game's own instructions, as in its service run. Its redirects are compared with the record of the
   rebuild. A value it writes into the game's data that redirects nothing (a size, a counter) only has to land at
   the recorded place, since the game may hold another value there at this start, for example a memory pool that
   grows with `render_scale`. When they match, the mod's code sites go on. When they do not, the plugin stays off for
   this run, the mod's row says why, and the next start runs the rebuild, which runs the plugin's service run again.
3. The plugin keeps what its start-up made (its memory, its tables), so its code works as on the Switch. The start
   costs about 50 ms per plugin; the game runs no differently without a plugin.
4. Removing a plugin mod from the mods folder starts the rebuild at the next start, which builds the game without
   it (half a minute on 12 cores with the lift cache). A plugin mod switched off on the Mods tab only stays off.

The Mods tab order decides between a plugin and another mod's patch on the same instruction, as for code patches. A
plugin site over one of the port's own patches turns that built-in patch off while the mod is on. Where a plugin's new
code takes a second copy of a game function, that copy keeps the other mods' patches in the function; on an
instruction both write, the Mods tab order decides too. When two plugins write new code into the same game function,
the copy of the first one by mod folder name runs there.

The rebuild refuses a plugin when its start-up or the code its redirects reach needs what the port does not give it:
system calls other than the few its start-up needs (memory queries and maps, the heap size, the clock, debug output),
or a library call the game itself never makes and a reviewed list does not hold (memory and string functions, the heap,
text formatting, mutexes, the clock, the system language, the SD card's files), such as network sockets or the module
loader. A library call the game makes (threads, input, time, its files) runs on the path the game runs on. A call to a
function the plugin itself holds counts as its own code, even when it goes through the plugin's import table (C++
library templates such as `std::vector` built into it). A start-up
still gets only the system calls above, so it cannot start a thread or open a service; new code in the game's
instructions that jumps anywhere but the game's code and the plugin's own, into one of exlaunch's hook stubs from
elsewhere, makes a system call outside the few above, or loads a constant from words the start-up wrote (the game
keeps its own instructions in memory, only the built code changes); a write into the game's read-only data or into
another module; two runs of its start-up that differ in code; or a start-up that crashes the service run or does not
return within two minutes.
The row then says **Its plugin ... cannot run in the port** with the reason, and the mod stays off; **Use <mod> without
its code** uses the rest of it, including its other plugins that were built in. UltraCam stays refused: it hooks the graphics API,
reads input and opens sockets.

When a start-up calls into the middle of a game function, the rebuild lifts the game again with that address as a
function start and reruns the start-up, up to four times. A plugin that reads or writes files on the SD card gets
the folder `sdcard` in the game's profile folder in its place.

`plugin_trace = 1` in `totk.ini` logs the first call into each of a plugin's hooks (`plugins: hook entry ... reached`).

## Cheats

A cheat file is part of a mod: `mods\<mod>\cheats\<build id>.txt`, switched cheat by cheat on the Cheats page. Cheats
that change the game's code need the same rebuild as code patches. [cheats.md](cheats.md) explains the file names for
each game update, the rebuild and which cheats cannot run.

## Renaming a mod folder

The port keys a mod by its folder name. A renamed folder counts as a new mod:

- it moves below the mods the list names, and comes back switched on;
- its cheats come back switched off;
- its code patches and code cheats are built again, so the next start runs the rebuild.

Rename mod folders before you set them up in the menu, not after.

## HD texture packs

1. Open **F1 → Mods → Texture packs → Get it on Nexus Mods**. Sign in with a free account and download the full HDPacks
   4K archive. The port links to the official page. It does not download or bundle the textures.
2. Choose **Import a downloaded pack** and select a ZIP, 7z or RAR. Allow 8.1 GiB free for HDPacks v1.0. Windows
   uses its own tar.exe and Linux uses bsdtar. The importer looks for one RomFS with TexToGo textures and a heap
   table that grows TextureHeap. Only that RomFS is installed. A name already in use gets a numbered suffix.
3. Restart to load the pack. The tab recognises HDPacks 4K v1.0 by the texture count, total size and heap growth.
   Other packs have their own switches below it. To disable one, turn it off and restart. To remove an imported
   pack, close the game and move its folder out of the mods folder. Keep the original archive.

**1440p copy.** For a 1440p or smaller screen, or a GPU short of video memory, choose **Make a 1440p copy** under
the 4K pack. It writes `<pack folder> (1440p)` into the mods folder on a thread of its own while you play: each of the
1,920 textures over 1440 pixels is halved, the others stay as they are. No texture is encoded again. A TexToGo
file keeps every mip level in a frame of its own, so the copy drops the largest level and the next one becomes the
full size, byte for byte the 4K pack's own. A texture whose remaining levels the GPU would lay out differently with
a smaller top level would stay at full size and is named in the log; HDPacks v1.0 has none. Every unchanged file is a
hard link to the 4K pack's, so the copy needs about 0.8 GiB of free space (6.5 GB of files if the drive cannot link).
The pack's textures shrink from 6.6 GB to 3.7 GB. When the copy is done the tab switches the 4K pack off; restart to
load the copy, and switch between the two under **Installed texture packs**, keeping one on. The 4K pack itself is
not changed. To make the copy again, delete the `(1440p)` folder first. The copy keeps the 4K pack's heap table.

**Conflicts.** Other mods take priority over packs, even if a pack appears higher in Mods. When another mod supplies
any part of a texture, the pack yields the whole texture. Among packs, the higher one wins. The tab reports files
overridden at startup. See Mods for the other mod's name. Leave **Extra texture heap** at **0** for HDPacks.
On 1.1.0, the game stores texture offsets in 32 bits. To keep the pool below 4 GiB, the port limits the increase to
3584 MiB, or 3072 MiB in a build with a recognised ZGW heap policy. ZGW scales the heap by another 13%. On 1.2.1 the
`pool64` patch set (on by default; the environment variable `TOTK_POOL64_PATCH=0` turns it off) widens those offsets to 64 bits as 1.4.3 has them, and fixes the
texture memory allocator's size classes for blocks of 4 GiB and more. With the patch off, 1.2.1 keeps the 1.1.0 limit. The limit applies
to both the pack and the manual setting, even with ZGW switched off in that build. If the game
stalls or textures appear magenta, disable the pack and restart. If the menu is unavailable, close the game and
move the pack folder out of mods.

Texture packs made for the emulators replace the game's textures with larger ones, so the heap the world's textures
stream into must grow. Such a pack grows it in its own `System/HeapSize/Product.Nin_NX_NVN.HeapDef.byml.zs`, sized for
the emulators' 8 GB memory option. The port reads that file at startup, applies the limits above and grows the game's
memory pool by the applied increase, plus the 13 % ZGW adds to it. It serves the game's own heap table with the new sizes (the log says
`resolution: mod <name> ships a HeapDef with TextureHeap ...`). Nothing needs to be set. For a pack without such a file
that still loops the panic Blood Moon, set **Extra texture heap** on the tab or `tex_heap_extra_mb` under `[mods]` in `totk.ini` (0 to 16384 MiB on 1.2.1 and 1.4.3). Set only what the
pack needs: at 16384 with the 4K pack the game reserved about 29 GB of RAM and page file, against about 15 GB with the pack alone.

On 1.4.3, **Extended** draw distance loads more scenery at once. Some content mods supply a heap table but leave the
texture heap at its original size. To reduce the risk of repeated panic Blood Moons, the port requests 128 MiB extra
when `mod_heap_room` is on and the startup budget permits it. The low-memory guard can reduce this amount. Setting
`app_pool` or any other texture heap increase (a pack, patch, co-op area or manual increase) skips this automatic request.

The Memory group on the tab says how much texture memory the game asked for at this start and how much it got.
A red line means it got less, so the game may loop the panic Blood Moon, and the line under it says why: the
resolution, shadow map and grass range left no room, **Extra texture heap** above 0 cut the pack's own request too
(set it back to 0), game 1.2.1's limit (4 GiB of texture memory with `TOTK_POOL64_PATCH=0`), or this PC's memory. The log says it as `resolution: the texture heap gets ... KiB short`.

**On a PC with less memory** the game holds **Extra texture heap** to what the PC can spare at that start: 14 GiB of the
memory Windows can still hand out stays free for everything else, and the extra textures get at most half of the RAM.
What an enabled pack or ZGW's patch asks for in its own files is never cut; if even that does not fit, the page warns
you and the game starts anyway. `tex_heap_guard = 0` under `[mods]` in `totk.ini` turns the limit off. The log says
`heap guard:` with the numbers.

The next line says how much of that memory textures use now, and the most they used since the start: set
**Extra texture heap** by that number, because the game takes PC memory for the whole heap whether textures fill it or
not. The log has the same numbers as `heap: texture heap at frame ...`. In a problem report, `texture_heap` in
`report.txt` gives the latest sample and the peak even when the last log entry was early in the run.

Tested: **HDPacks.com Tears of the Kingdom 4K Texture Pack v1.0** (`4kTextures`, 10,407 textures, 6.5 GB) on game 1.4.3
and 1.2.1, RTX 4080 SUPER: it loads into the game from a save and runs at the same frame rate, with about 3.3 GB more of
textures in memory (4.5 GB of game memory pools against 1.2 GB without it). Other packs are not tested and come with no
guarantee. Such a pack needs a lot of video memory; on a GPU with less than 8 GB, `astc_bc = 1` under `[performance]`
keeps its textures at a quarter of the size.

### Reddish lines on the ground

HDPacks 4K's ground colours (`TexToGo/MaterialAlb.txtg`, one layer per ground tile) have a faint reddish band along one
edge of 108 of the 121 tiles, about 4 of 255 levels. The tiles repeat every few metres, so the bands join into long
parallel lines across open ground, clearest on snow. The game's own file has none.

The setup corrects this from your own files (step `ground_bands`, `tools/ground_bands.py`): each tile's average colour
offset to the game's tile is taken out row by row and column by column, the pack's detail stays, and the smaller mip
levels are made again. The result is a mod patch, `mod-patches/ground-bands-<id>`, loaded directly above the pack; the
pack is not changed. It takes one to two minutes and about 120 MB, once per pack. The 1440p copy gets a patch of its
own. Another mod's ground is left alone unless most of its tiles have the same band.

**Run the setup again after you import the pack or make the 1440p copy**: the menu does not make the patch. To see the
pack as it was, turn off *Remove the reddish lines from its ground texture* under the pack in the Mods tab and restart.

## What does not work

| On the Mods tab | Why | What to do |
|---|---|---|
| This folder has no romfs, exefs or cheats files. | The archive was unpacked one level too deep (`mods\Mod\Mod\romfs`), or it holds no game files. | Move the folders up so `romfs` sits directly in the mod's folder. |
| This is a packed archive (.zip, .7z or .rar), which the game cannot read. | A mod's download was put into `mods` without unpacking it. The game reads only unpacked folders and TKMM `.tkcl` files. | Unpack it into its own folder in `mods` (`mods\ModName\romfs`), then move the archive out of `mods`. |
| ... files carry another game version in their names. | The files are named for another update (`.Product.<number>.`) and the game's own files have no such name. They are still served under those names, as on a console, because the game sometimes asks for one; another update's resource size table is the exception and only lends its entries. | Nothing if the mod works. If it does nothing, download its release for your game update. |
| Its code patches (exefs) are made for another game version. | The patch files name another update's build id. | Same: get the release for your update. |
| This mod brings its own game code (a subsdk plugin or a replaced main). | The mod replaces the game's main code, which the port cannot load. | The whole mod stays off. **Use <mod> without its code** under its row uses the rest of it, which may expect the missing code (see Mods with code the port cannot run). |
| Its plugin ... cannot run in the port: ... | The rebuild refused the mod's code plugin; the reason follows (see Code plugins). | The whole mod stays off. **Use <mod> without its code** under its row uses the rest of it. |
| Its plugin stays off this time: it started differently from the build. | The plugin redirected other instructions at this start than in the rebuild, for example after the mod was updated in place. | Nothing: the next start runs the rebuild. |
| This mod patches the game code (exefs) in a way the port cannot apply. | The patch changes code in a form the port cannot build, or bytes the port cannot change at start. The reason follows on the row. | The whole mod stays off. **Use <mod> without its code** under its row leaves that patch file out and uses the rest of the mod. |
| This .tkcl mod archive has not been merged yet (or the mod list changed). | The setup has not merged the archive yet: its first start, a changed set or order of enabled archives, or `mods_merge = off`. | The setup merges it on the next start; with `mods_merge = off`, set it to `auto` under `[mods]` in `totk.ini`. |
| TKMM exported this mod in parts (RomfsLiteEX). | The setup has not joined the parts yet, or the last try was stopped. | Start the game again, or use **Rebuild the game now** (see [TKMM merges in parts](#tkmm-merges-in-parts-romfsliteex)). |
| The folder name contains \|. | The mod list uses `\|` between names. | Rename the folder (or the `.tkcl` file). |

A mod never stops the game from starting. Whatever the port cannot use is left out and shown on the Mods tab.

## When something looks wrong

1. Switch the newest mod off on the Mods tab and restart. If the problem goes away, check that the mod is made for your
   game update and does not fight another mod over the same files.
2. `logs\totk.log` next to `totk.exe` names every mod at the start (lines starting with `mods:`), the cheats
   (`cheats:`) and the resource size table (`RomFS: resource size table:`). Open log folder on the Advanced tab of
   the menu shows the logs. A file a mod plugin could not open is logged as `fs: open failed <path>: <result>
   (plugin<N> (<mod>))`, usually a file of the mod's own that is missing from its folder. A crash report names the mod
   of each plugin address (`plugin0 (Zonai Fieldworks)+0xc5420`) and lists the last failed file calls (those of mod
   plugins apart) and the last game files opened, each with the mod that served it or `game`.
3. When reporting a problem, attach `totk.log` and list your mods with the links you downloaded them from.
