# Actor randomizer

The *Game › Cheats* page's **Randomizer** group fills Hyrule with other enemies, bosses, items, weapons and sizes. Game 1.2.1 and
1.4.3, all off by default. The switches count from the next start.

**Use a save you do not mind losing.** The game saves which enemy, plant or chest is gone, and it has no idea that they
were different ones. Turning the switches off again gives the game's own world back at the next start, but what
you defeated and picked up in the meantime stays gone.

## The switches

| Switch | What changes |
|---|---|
| **Random enemies** | An ordinary enemy becomes another ordinary one (Bokoblins, Moriblins, Lizalfos, Soldier Constructs, Chuchus, Wizzrobes, Gibdos, small Taluses, Stal enemies), a flyer another flyer. In camps only Bokoblins, Moriblins and Lizalfos trade places. |
| **Random bosses** | A roaming Hinox, Talus, Frox or Lynel becomes another of them. |
| **Random items** | Mushrooms and plants trade places, fruit with fruit, and the ores, monster parts, rupees and arrows in chests and crates. |
| **Random weapons** | Weapons, bows and shields lying around, in chests and in enemies' hands become others of the same kind. |
| **Random sizes** | Enemies, bosses, mushrooms, plants and fruit are half to double their size. |
| **Seed** | The same number gives the same world at every start. |

A common enemy stays more common than a rare one.

## What stays the game's own

- Everything in shrines, temples, the castle's story fights and other places outside the overworld and the Depths.
- Actors a quest or an event uses: those with a name or a condition in the map files, those linked to others, and those a
  logic file controls. Ordinary camps and the boss spots are the exceptions.
- Special versions of an enemy: lookouts, riders, ambushes, the Yiga clan, armies and story bosses.
- What the maps place fewer than three times, so no unique weapon, armor or treasure is lost.

## How it works

At start `runtime/romfs.c` (randomizer_overlay) reads the placement files of `Banc/MainField` and `Banc/MinusField`, a
mod's copy first. `runtime/randomizer.c` counts what they place, then writes changed copies: another actor name, another
weapon or content in the actor's own values, another `Scale`. The copies go to the `randomizer` folder of the profile, and
the game loads them in place of its own. No game code changes. The choice depends on the seed and on the
actor's fixed number in the map files alone, which is also what the save remembers. The start takes about two seconds longer.

`tests/randomizer.c` checks the core on a small made-up file.
