# Actor spawner

The *Game › Cheats* page's **Spawn** group makes actors in front of Link, at the free camera or at map coordinates: enemies, weapons, bows and arrows, shields, roasted
and frozen food, materials, Zonai devices, animals and horses, and objects. Armor goes straight into your inventory. Game 1.2.1 and 1.4.3.

## Using it

1. Load a save. Spawning needs Link in the world.
2. Open the settings menu (F1), *Game › Cheats*, **Spawn** group.
3. Pick a **Category** and an **Actor**. The names are the ones the game shows, read from your own game files and mods.
4. Set **How many** (1 to 100, in rows of ten) and **Size** (10 to 1000 % of the actor's own).
5. **Where** chooses the place:
   - **In front of Link**, at the **Distance** you set (1 to 30 m).
   - **At the free camera**: the same distance along the camera's view. While the camera is off, in front of Link.
   - **At coordinates**: type the three numbers the game's map shows (east, north, height), or press **Use Link's
     position**. Only the land around Link is loaded, so actors far away fall or vanish.

   **Move right**, **Move up** and **Move forward** shift the place by up to 100 m each way. At coordinates they mean east,
   up and north.
6. **Health** sets how much a spawned enemy or animal has (up to 99999; 0 leaves its own).
7. For enemies, pick a **Weapon**, **Shield**, **Bow** and a **Fuse** for the weapon. A spawned weapon takes the fuse
   itself. **Drops** is the material a defeated enemy leaves in place of its usual loot. **None** leaves the actor's own.
8. Choose **Spawn now**. The actors appear facing you a moment later; a large group takes a second or two.

**Armor** cannot be picked up off the ground, so for that category the button is **Add to inventory**: the piece is in your
inventory a moment later, as if you had found it, and saved with your game. It works for the armor your mods add too. A
piece you already carry is not added twice, and the group's last line says when the inventory has no room. The rows for
number, size, place, health and gear do not apply.

**Insert** in play repeats the last spawn with the same settings and gear (Keybinds: *Spawn again*; a controller shortcut
is off by default). **Take away spawned actors** removes the ones the spawner made that are still in the world. The
group's last line counts them and says what the last spawn did.

**Actor name** takes any actor by name: type its internal name (such as `Enemy_Lynel_Dark`; Shift gives capitals,
Shift and minus the underscore) or the name the game shows, and press Enter. Names outside the list are spawned as
typed. Many such actors are placement helpers, event props or test objects that do nothing on their own, misbehave or
crash the game; save first.

What the game does with a spawn is the game's own: an enemy keeps the weapon it is given only if its kind can hold
one, spawned actors unload when Link goes far away as the world's own do, and a spawn is not kept in the save.

### Custom values

**Custom value** takes any other value the game's own placed actors carry in the map files, typed as `Name=Value`; press
Enter to add it. Up to 12 are listed under the row and go with every spawn until you clear them. `Name=` takes one out. `true` and
`false` are switches, a whole number is a number, a number with a point a decimal, and anything else a name. Some that work:

| Value | What it does |
|---|---|
| `Drop__DropTable=NoDrop` | a defeated enemy leaves no loot from its table |
| `EquipmentUser_Attachment_Shield=<actor>` | what is fused to an enemy's shield |
| `EquipmentUser_Helmet=<actor>` | an enemy's helmet |

A value the actor does not know does nothing. A wrong one can make it misbehave or crash the game, so save first.

### Saved setups

**Save this setup** keeps everything chosen in the group as a text file in the `spawns` folder of your profile; **Save
under a name** does it under a name you type. **Load a setup** fills the rows in again, and **Delete the setup** deletes the
one shown there. The files are small and can be shared or edited:

```
totk-spawn 1
# Three big Bokoblins that leave apples
actor = Enemy_Bokoblin_Junior
count = 3
size = 200
place = link
distance = 6
health = 300
weapon = Weapon_Sword_001
drop = Item_Fruit_A
value = Drop__DropTable=NoDrop
```

Other lines: `shield`, `bow`, `fuse`, `spot = <east> <north> <height>` with `place = spot` (`place = camera` is the free
camera) and `offset = <right> <up> <forward>`. A file with a line the game cannot use is refused as a whole, and the menu
names the line.

## The list

The game makes the list the first time the menu needs it (`runtime/spawn_list.c`), from its files with your mods on top:

- **The game's own actors:** every actor the game names in its item, Hyrule Compendium and horse messages that has an
  actor pack. Cooked meals have no actor of their own (the cooking pot makes them), so food is the roasted, frozen and
  boiled items. Zonai devices are listed by their capsule's name and spawn as the device.
- **Your mods' actors:** every new actor pack a mod that is on adds, when the game's actor table (`RSDB/ActorInfo`) has a
  row for it; the game cannot make one without. That goes for any mod: the code knows none by name. The line under the
  Actor row shows the internal name and the mod it comes from. An actor that fits none of the categories is under
  **Other actors from mods**.

Names are in the game's language, and an actor a mod renames has the mod's name. When the game's text has no name for a
mod's actor, the mod's own text is searched (the game's language, then US English, then any other); without one there
either, the internal name is shown. Turning a mod on or off changes the list at the next start, as it does everything
else of the mod.

A mod's actor may need the rest of its mod to work: its code when it has some, or an event that sets it up. When two mods
change the same tables, the setup merges them; before it has, only the higher mod's new actors can be listed.

## How it works

`runtime/spawner.c` queues each request; the next game pad reads (`runtime/ov_input.c` npad_states) make the actors, four at a time, on
the game's own thread with ActorMgr::requestCreateActorAsync, and takes them away with BaseProc::requestDelete. The
gear and fuse go in the same property-override table that carries a placed actor's values in the map files
(`EquipmentUser_Weapon`, `EquipmentUser_Shield`, `EquipmentUser_Bow`, `EquipmentUser_Attachment_Weapon`,
`Equipment_Attachment`, `Drop__DropActor` and the custom values). The size goes in the create call. Health has no such value
(the game's `Life_AddMaxLife` only adds), so the spawner writes the maximum and the current life of the new actor itself.
The setups' file format is in `runtime/spawn_setup.h`, checked by `tests/spawn_setup.c`. The addresses and the layouts are in the comment at the top of `runtime/spawner.c`.

For a piece of armor `spawner_frame` instead calls, between two frames, the function every pickup, chest and event of the
game ends in. It finds a free place, marks the piece as obtained and writes the save's lists. A piece Link has, or one
there is no room for, is left out.

The create call, its arguments and the 1.2.1 delete call come from the MIT-licensed
[totk-mods](https://github.com/afiaka87/totk-mods) by HanSoloBlaster and afiaka87 (Bivouac and Cryonis spawn actors
the same way). The 1.4.3 addresses of the create call and the actor manager come from the per-version symbol table in
Dream Home Limit++ 2.0; the 1.4.3 delete call was matched through its callers and checked by hand.

The input script's `SPAWN` line ([controls.md](controls.md#scripted-input)) asks for a spawn by name with its options.
`SPAWN setup <name>` spawns a saved setup, `SPAWN remove` takes the actors away, `SPAWN report` logs where they are with
their size and life, and `SPAWN hurt <n>` takes life off them, for tests:

```
@3000 SPAWN Enemy_Bokoblin_Junior weapon=Weapon_Sword_024 shield=Weapon_Shield_001 count=2 size=150 health=300
@4000 SPAWN Item_Fruit_A place=spot spot=-215,435,22 offset=0,5,0 count=100
@15000 SPAWN remove
@16000 SPAWN Armor_001_Head                 # into the inventory
```
