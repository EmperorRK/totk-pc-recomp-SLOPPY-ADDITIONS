# Native cheats

The port has always run other people's cheat files: `mods\<mod>\cheats\<build id>.txt`, the Atmosphère format, listed
on the **Cheats** tab ([cheats.md](cheats.md)). Those files are somebody else's list — every entry is a blob of opcodes
whose meaning is only a name, the switches are hashed out of the mod folder and the cheat name, and a cheat that cannot
work is greyed out with a sentence from the tool that tried it. This document and `runtime/native_cheats.c` are the
start of the port's own cheats: a fixed, reviewed set of switches, each with its own key in `totk.ini`, its own row on
the Cheats tab and its own description, built into the game instead of read from a mod.

The first tranche is nine switches: infinite durability, arrows, Zonai devices, food and free shopping, then invincible,
infinite health, stamina and battery. Eight of the nine are the live switches behind the Cheats tab's native rows; the
first four were confirmed in game by the player and the rest by scripted toggles against the same build.
[Invincible](#not-implemented-and-why) is the one this fork's site mechanism cannot express, and the reason is in that
section rather than hidden on a row that does nothing.

**Game versions: 1.2.1 and 1.4.3.** The sites in the tables below are main offsets in 1.2.1, classified from
`9B4E43650501A4D4.txt`. Every switch also carries 1.4.3 sites in `recomp/patches-v143.txt`, listed under
[The 1.4.3 sites](#the-143-sites), [The second tranche on 1.4.3](#the-second-tranche-on-143) and
[The third tranche on 1.4.3](#the-third-tranche-on-143); 1.1.0 still has no `native_*` sets, so every native switch is greyed out there with
"not in this build".

## The file: 84 bracket lines

`mods\Cheats\cheats\9B4E43650501A4D4.txt` holds 84 bracketed lines: 1 title line (`TID=… BID=…`), 7 group labels
(`[-- Link --]` and so on) and **76 cheats**. Of those, **8 are dropped** from this document as redundant — the `56a` to
`56h` resolution cheats, which write the same render size the port already owns through `output_res`, `render_scale`
and `shadow_res` ([settings.md](settings.md)). **68 cheats are classified below.**

## How an entry can run

The game's code is compiled ahead of time, so a cheat file entry runs one of four ways (`tools/cheats.py`,
`runtime/cheats.c`, `recomp/patches.py`):

| Runs as | What the port does | Live switch |
|---|---|---|
| **code site** | The instruction at a fixed main offset is replaced in the lifted C. `rt_patch_on[set]` picks the replacement or the game's own instruction when the site runs. | yes, `rt_patch_switch` |
| **code site, inlined cave** | The cheat writes a code cave in main's zero padding and one or more instructions become a `bl` into it. When the cave contains no branch the setup drops the call and writes the cave's instructions at the hooked instruction itself. | yes |
| **data write** | The cheat VM writes guest memory (a pointer chain into the heap or main's data) **every presented frame** while the switch is on. No code changes. | yes |
| **key** | A code site that is on only while a button combination is held. | yes, follows the buttons |
| **restore** | Writes the game's own instructions back. Switching a cheat off already does that. | greyed out |
| **not implementable** | The cave contains a branch or pc-relative instruction, so the setup cannot prove the branch targets stay inside the cave; or the entry mixes instruction writes with other opcodes. The Cheats tab greys it out with the tool's sentence. | greyed out |

The site addresses are main offsets in 1.2.1. A code site is a hook in the honest sense: it is not a memory write, it
is that one instruction replaced for as long as the switch is on. A data write is the opposite and says so: it writes
the same address again on every frame the game presents, which is why it survives values the game recomputes but cannot
survive a code path that never reads the field.

## The classification

### Link

| # | Cheat | What it does | Runs as | Live |
|---|---|---|---|---|
| 1 | Invincible (Ignore Hits) | Damaging hits are ignored: the damage routine's comparison at `main+0x83E86C` becomes a call into a cave that decides whether the hit applies. | **not implementable** — the cave at `main+0x2B19FD0` contains `tbnz`, `cbnz` and `cbz` | no |
| 2 | Inf. Health | The health update copies the maximum into the current health each time it runs. The file reads the maximum from the place in memory right behind the current value; the native switch asks the life component for it ([The maximum](#the-maximum-of-infinite-durability-and-infinite-health)). | code site, inlined cave, `main+0x64C008` | yes |
| 3 | Inf. Stamina | The stamina drain step adds the drain (`fadd s1, s2, s1`); the replacement only copies (`fmov s1, s2`), so nothing is taken. | code site, `main+0x9F1DC4` | yes |
| 4 | Inf. Stamina (Master Sword quest only) | Forces `6000.0` into the stamina bar (`mov x15, #0x45BB8000; str w15, [x19]`) instead of the computed value. For the Master Sword trials, where the bar must not refill normally. | code site, `main+0xA5DD98`/`0xA5DDA0` | yes |
| 5 | Inf. Battery | The battery store keeps the full charge (`str s9`) instead of the drained one (`str s8`) at both branches of the cell update. | code site, `main+0xB96074` and `0xB960EC` | yes |
| 6 | Inf. Horse Stamina | The horse's stamina countdown (`subs w8, w8, #1`) becomes `nop`. | code site, `main+0x1CADA90` | yes |
| 7 | Stealth Mode | The noise/stealth factor becomes `0.0` at the two places it is computed, so enemies do not notice. | code site, `main+0x695E28` and `0x699360` | yes |
| 8 | Ignore Fall Damage & Reaction | The fall check always takes the branch that skips the damage and the landing reaction. | code site, `main+0x9E442C` (`cbnz` → `b`) | yes |
| 9 | Perfect Goldilocks Thermometer | The "too cold" and "too hot" results become "no" (`mov w0, wzr`), so the thermometer never leaves the comfortable band. | code site, `main+0xB7D13C` and `0xB7D208` | yes |
| 10 | Ignore Gloom Effects | The gloom damage term becomes 0 and the gloom comparison keeps the old value. | code site, `main+0x64C7A8` and `0x64C92C` | yes |
| 11 | Ignore Paralysis & Slow effects | Skipped while the status is applied: the effect function's field load is hooked. | **not implementable** — the cave at `main+0x2B19F98` contains branches | no |
| 12 | Ignore Cold & Freeze effects | The same for cold and freezing. | **not implementable** — the cave at `main+0x2B19F74` contains branches | no |
| 13 | Ignore Fire & Flame effects | The same for fire. | **not implementable** — the cave at `main+0x2B19F50` contains branches | no |

### Combat

| # | Cheat | What it does | Runs as | Live |
|---|---|---|---|---|
| 14 | Instant Companion Skills (no cooldowns) | The skill cooldown compares its timer with itself (`fcmp s1, s1`), which is always "ready". | code site, `main+0xBAA738` and `0xDAB18C` | yes |
| 15 | No Stamina Cost for Weapon Charge | The charge step's stamina cost is skipped. | **not implementable** — the cave at `main+0x2B19F3C` contains branches and mixes a code write with a branch | no |
| 16 | Faster Weapon Charge | The charge step becomes `3.0`. | code site, `main+0x15D7A0C` | yes |
| 17 | Faster Bow Charge | The charge step becomes `2.5`. | code site, `main+0x1D2F89C` | yes |
| 18 | Quickfire Bow | The bow's cooldown is stored as zero bits (`stp w8, w8`), so the next shot needs no wait. | code site, `main+0x1D2FE5C` | yes |
| 19a | Damage Multiplier (2x) | The outgoing damage scale becomes 2 at the two places it is fixed. | code site, `main+0x9FA138` and `0x9FA174` | yes |
| 19b | Damage Multiplier (4x) | The same at 4x. | code site, `main+0x9FA138` and `0x9FA174` | yes |
| 19c | Damage Multiplier (10x) | The same at 10x. | code site, `main+0x9FA138` and `0x9FA174` | yes |
| 19d | Damage Multiplier (30x) | The same at 30x. Only one of 19a–19d makes sense at a time. | code site, `main+0x9FA138` and `0x9FA174` | yes |
| 20 | Master Sword Beam Upgrade | The beam's damage becomes `2.0`. | code site, `main+0x1E36238` | yes |

### Movement

| # | Cheat | What it does | Runs as | Live |
|---|---|---|---|---|
| 21 | Spider-Man Mode (no falling while climbing) | The climb state's "falling" flag becomes 0. | code site, `main+0x1D57248` | yes |
| 22 | Hold (X) Moon Jump | Follows the player pointer chain (`main+0x471DCB0` → `+0xC8` → `+0x178` → `+0x30`) and writes `10.0` to `+0xFC` while X is held. | **data write**, every presented frame | yes |
| 22a | Character Speed x3 (Hold B) | Writes `3.0` to `main+0x3877F34` while B is held, `1.0` otherwise. | data write | yes |
| 23 | Glider Speed x3 (Hold A) | Writes `0.125` to `main+0x3811EAC` while A is held, `0.033333` otherwise. | data write | yes |
| 24a | Glider Speed 1.5x | The glider's final step multiplies by a constant `1.5` instead of selecting the game's own value. | code site, `main+0x1D6EDEC` and `0x1D6EE0C` | yes |
| 25a | Glider Speed 2x | The same at `2.0`. | code site, `main+0x1D6EDEC` and `0x1D6EE0C` | yes |
| 26a | Glider Speed 3x | The same at `3.0`. | code site, `main+0x1D6EDEC` and `0x1D6EE0C` | yes |
| 27 | Climbing Speed 2x | The climb step becomes `2.5` (the game's own 2x factor). | code site, `main+0x65B1C8` | yes |
| 28 | Swimming Speed 3x | The swim step becomes `3.0`; the dive-hold step becomes `4.0`. | code site, `main+0x65B1E8` and `0x171E90C` | yes |
| 29a | Movement Speed 1x | Writes `1.0` to `main+0x3877F34` every frame. | data write | yes |
| 29b | Movement Speed 1.5x | The same at `1.5`. | data write | yes |
| 29c | Movement Speed 2x | The same at `2.0`. | data write | yes |
| 29d | Movement Speed 3x | The same at `3.0`. | data write | yes |
| 30 | Dive Boost | The dive velocity step becomes `3.0`. | code site, `main+0x1D64AA8` | yes |
| 31 | Jump Higher | The jump velocity becomes `2.5`. | code site, `main+0x107EA8C` | yes |
| 31a | Attack Speed 1x | The attack time step becomes `1.0`. | code site, `main+0x62E868` | yes |
| 31b | Attack Speed 1.5x | The same at `1.5`. | code site, `main+0x62E868` | yes |
| 31c | Attack Speed 2x | The same at `2.0`. | code site, `main+0x62E868` | yes |
| 32 | Default Movement is Running | The default gait flag becomes 1. | code site, `main+0x1D6AEF0` | yes |
| 33 | Default Movement is Walking | Writes the game's own instructions back. | **restore** — nothing to do | greyed |
| 33a | Walk through gate (ZL+A) | The collision check is bypassed while ZL+A are held. | **not implementable** — it mixes instruction writes with a button condition and writes a cave with branches | no |

### Inventory

| # | Cheat | What it does | Runs as | Live |
|---|---|---|---|---|
| 34 | Free Shopping | The purchase price becomes 0 (`csel w22, wzr, w24, ne`). | code site, `main+0x1E8B2A0` | yes |
| 35 | Inf. Equipment Durability | The uses left on the equipped weapon, bow and shield, and on what is fused to them, are set to their maximum each time the game copies them into the save data (`main+0x835F58` and `main+0x836440`). The third site is no wear: it takes the cost of a shot from the energy of a rod that shoots gems, and the cost becomes 0 (`msub w8, wzr, w9, w8`). Fire still breaks it, as the name says. | code site, inlined caves, `main+0x1B73A14`, `main+0x835F58`, `main+0x836440` | yes |
| 36 | Inf. Arrows | An arrow use asks to take 0 arrows (`mov w1, wzr` instead of `mov w1, #-1`). | code site, `main+0x15D66C0` | yes |
| 37 | Inf. Zonai Devices | A Zonai device use asks to take 0 (`mov w1, wzr`). | code site, `main+0x1A6949C` | yes |
| 38 | Inf. Zonai Device Duration | The device's life timer is frozen (`fmov s1, wzr`). | code site, `main+0x118E5CC` | yes |
| 39 | Inf. Food Items | A food use asks to take 0 and always takes the branch that skips the removal. | code site, `main+0x1A6D2C0` and `0x1A6D3D0` | yes |
| 40 | Inf. Food Buff Timer | The buff timer is reloaded from its maximum each pass. | code site, inlined cave, `main+0x9E3B7C` | yes |
| 41 | Inf. Materials & Zonai Devices (minimum 500) | Every material stack is raised to 500 while it is touched. | **not implementable** — the cave at `main+0x2B19ED8` contains branches | no |
| 42a | Item Pickup Multiplier 2x | The pickup count argument becomes 2. | code site, `main+0x162A408` | yes |
| 42b | Item Pickup Multiplier 4x | The same at 4. | code site, `main+0x162A408` | yes |
| 42c | Item Pickup Multiplier 8x | The same at 8. | code site, `main+0x162A408` | yes |
| 43 | Inf. Amiibo Usage | Always takes the branch that skips the "already scanned today" path. | code site, `main+0x194C8EC` | yes |
| 44 | Ignore Material Requirements for Upgrades (horse and armor) | Seven sites: the requirement count, the comparison and the two branch gates are neutralised. | code site, `main+0x1B0433C`, `0x204BFC8`, `0x2050788`, `0x12E42C8`, `0x1A5AF78`, `0x1FC757C`, `0x2122D08` | yes |

### Map

| # | Cheat | What it does | Runs as | Live |
|---|---|---|---|---|
| 45 | Show All Shrine and Cave Locations | The "is it discovered" functions return 1 (`mov w0, #1; ret` written over the entry). | code site, inlined caves, `main+0xEC206C` and `0xD23F60` | yes |
| 46 | Show All Korok Seed Locations (zoom in) | Always takes the branch that shows the seed. | code site, `main+0xD25670` | yes |

### Misc

| # | Cheat | What it does | Runs as | Live |
|---|---|---|---|---|
| 47 | Remove the 21 Zonai Device Spawn Limit | The spawn-limit comparison value becomes 1. | code site, `main+0xC6A3CC` | yes |
| 48 | Time Stop | The clock's delta read becomes `nop`, so time stands still. | code site, `main+0xB3920C` | yes |
| 50 | Time RW (hold ZL + right stick left) | While ZL and right stick left are held, the clock delta becomes `-30.0`. | **key** (button-masked code site) | while held |
| 51 | Time FF (hold ZL + right stick right) | While ZL and right stick right are held, the clock delta becomes `30.0`. | **key** | while held |
| 52 | 2x Longer Days | The clock scale becomes `1.0`. | code site, `main+0xB3920C` | yes |
| 53 | 3x Longer Days | The clock scale becomes `0.5`. | code site, `main+0xB3920C` | yes |
| 54 | 4x Longer Days | The clock scale becomes `0.25`. | code site, `main+0xB3920C` | yes |
| 55 | Add 60 Seconds to the Mission Timer (L3+R3) | Adds a minute to a timed mission. | **not implementable** — it mixes instruction writes with a button condition | no |

### Environment

| # | Cheat | What it does | Runs as | Live |
|---|---|---|---|---|
| 57 | Instant Bloodmoon | The blood moon timer becomes `-1.0`, which fires the event at the next check. | code site, `main+0x280A5D8` | yes |

**Totals:** 68 classified (76 less the 8 dropped resolution cheats): **50 code sites** (8 of them with the cave inlined
at the hooked instruction), **7 data writes**, **2 key switches**, **1 restore**, **8 not implementable**.

## The first tranche

Nine switches, each **off by default**, each with a `totk.ini` key under `[cheats]`, a row on the Cheats page and a
description there that names the mechanism. Eight are implemented; Invincible is the ninth and is not.

| Switch | `totk.ini` key | Patch set | Mechanism | Sites (1.2.1) |
|---|---|---|---|---|
| Infinite durability | `cheat_durability` | `native_durability` | code site, own inline | `main+0x835F58`, `0x836440`, `0x1B73A14` |
| Infinite arrows | `cheat_arrows` | `native_arrows` | code site | `main+0x15D66C0` |
| Infinite Zonai devices | `cheat_zonai` | `native_zonai` | code site | `main+0x1A6949C` |
| Infinite food | `cheat_food` | `native_food` | code site | `main+0x1A6D2C0`, `0x1A6D3D0` |
| Free shopping | `cheat_free_shopping` | `native_shopping` | code site | `main+0x1E8B2A0` |
| Infinite health | `cheat_health` | `native_health` | code site, own inline | `main+0x64C008` |
| Infinite stamina | `cheat_stamina` | `native_stamina` | code site | `main+0x9F1DC4` |
| Infinite battery | `cheat_battery` | `native_battery` | code site | `main+0xB96074`, `0xB960EC` |
| Invincible | — | — | **not implementable**, see below | — |

### The 1.4.3 sites

The same eight switches, with the addresses the 1.4.3 cheat file names. The sites live at the end of
`recomp/patches-v143.txt`; each original word was read from the 1.4.3 main (build `277178B7DBA1B6D4`) and matches, so a
wrong address stops the lift instead of patching memory:

| Switch | Patch set | Mechanism | Sites (1.4.3) |
|---|---|---|---|
| Infinite durability | `native_durability` | code site, own inline | `main+0x21ECA9C`, `0x282E58`, `0x2829F4` |
| Infinite arrows | `native_arrows` | code site | `main+0x1B78CD0` |
| Infinite Zonai devices | `native_zonai` | code site | `main+0x20B2A1C` |
| Infinite food | `native_food` | code site | `main+0x20B3ABC`, `0x20B3B98` |
| Free shopping | `native_shopping` | code site | `main+0x250767C` |
| Infinite health | `native_health` | code site, own inline | `main+0x4407D0` |
| Infinite stamina | `native_stamina` | code site | `main+0x31D398` |
| Infinite battery | `native_battery` | code site | `main+0x78251C`, `0x782568` |

Two of these are not a straight copy of the 1.2.1 words:

- **health** `main+0x4407D0` is `ldr x8, [x0]` (`f9400008`) in front of `ldr x8, [x8, #0x10]; blr x8`; the
  replacement stores the maximum before that load. A `site` replacement is lifted into C, so its words are an
  insertion, not a byte overwrite: the two instructions after the site still run.
- **stamina** `main+0x31D398` is `fmadd s0, s0, s8, s2` (`1f080800`), not 1.2.1's `fadd`; the 1.4.3 cheat file's own
  replacement is `fmov s0, s2` (`1e204040`), which is what the set uses. The 1.2.1 replacement does not apply there.

The row and the set name are the same on both versions; only the offsets move. `runtime/native_cheats.c` logs the
version's own offsets, so a 1.4.3 log names 1.4.3 addresses.

Every switch is **live**: `rt_patch_switch` writes the one byte the lifted site reads, so the game does not restart and
does not rebuild to change one. The replacements are the same words `tools/cheats.py` derives from the cheat file for
the same offsets, so a native switch and the mod cheat of the same name run identical code, except infinite durability
and infinite health (next section); the mod's sets stay as they are and the native ones exist without the mod installed.

### The maximum of infinite durability and infinite health

Both cheats set a current value to its maximum: the uses left on an item, or Link's health. The game keeps the current
value and the maximum in two small objects of their own. The cheat file reads the maximum at the current value's address
plus `0x18`, which is past the end of that object and holds the maximum only while its object lies directly behind. The
game asks for the two right after each other, so it usually does, but nothing guarantees it.

The native switches take the maximum from the life component the value belongs to, so they do not depend on where the
objects lie. An actor without a maximum keeps its current value. The sites are the cheat file's, the replacement words
are not, and a cheat file's own durability and health cheats still read behind the object.

Three things follow from how infinite durability works. An item that is already worn goes back to its full uses once it is
equipped, and keeps them when the switch goes off. The extra uses a fuse adds to a weapon still wear off first, as
without the cheat; only then does the switch hold the item's own uses. And the switch covers more than wear: its site at `main+0x1B73A14`
(1.4.3 `main+0x21ECA9C`) makes the shots of rods that shoot gems free. The cheat file has that site in the same cheat,
so the switch keeps it.

The patch sets live at the end of each version's table (`recomp/patches-v121.txt` for 1.2.1, `patches-v143.txt` for
1.4.3), one `set` line and its `site` lines each, and the runtime side is `runtime/native_cheats.c`: it finds each set
by name at start, switches it to the player's setting, and follows the settings while the game runs (`cfg_version`),
logging every change with the set and the mechanism:

```
patches: ..., native_arrows off, native_zonai off, ..., freecam off (page 0x700472b000)
native cheats: infinite arrows on (patch set native_arrows: the game's code at main+0x15D66C0 is replaced)
native cheats: infinite arrows off (the game's own code runs at the site again)
```

**One switch per effect.** A cheat file the player installed may hold the same cheat under its own name — the Cheats mod
ships `# 2. Inf. Health`, `# 3. Inf. Stamina`, `# 35. Inf. Equipment Durability` and `# 36. Inf. Arrow(s)`. Two identical
switches on one tab is a choice the player cannot make correctly, so while a native switch is live the mod's entry of
the same effect is **hidden from the Cheats tab and its switch is turned off**; the boot log names each hidden one and
the count. The match is a name match after the cheat's decoration is stripped (`# 2. Inf. Health` is `inf. health`), so a
cheat file that renumbers its cheats still matches, and a cheat the file does not have stays visible. On a game version
whose build has no native set, nothing is hidden and the mod's copy stays the switch.

### Verified

The first four switches were verified in game by the player, 2026-12-04, in one session, each toggled on and off from the
Cheats tab: arrows, health, durability and stamina all behaved as described above, and the session's log carries the
`native cheats:` lines that prove each mechanism fired.

In a second session the player confirmed the remaining four in game: **Zonai devices, free shopping, battery and
infinite food** behaved as their rows say. Infinite food was switched on in `totk.ini` before that session rather than
toggled from the tab, so the session's log carries no "infinite food on" line: a switch that is on at boot is applied
silently. That is worth knowing when reading these logs — and worth fixing, since a boot-time switch is currently
invisible in them.

The addresses in the table above are the ones the 1.2.1 build was generated from; the 1.4.3 addresses are in its own
table above. The Cheats tab's descriptions stay in player language and hold no address.

The 1.4.3 sites were read from the 1.4.3 main on 2026-12-04: all twelve original words match the 1.4.3 build
(`277178B7DBA1B6D4`), including the health site's `f9400008` and the stamina site's `1f080800`. The in-game gate for
them is the same as for the 1.2.1 rows: each switch on and off in one run, 0 validation errors, on the 1.4.3 install.

### Not implemented, and why

**Invincible (Ignore Hits)** is the one cheat of the tranche this fork's site mechanism cannot express. The cheat
replaces the comparison at `main+0x83E86C` with a call to a cave at `main+0x2B19FD0`. Decoded, that cave is: load
`w1 = [x22+0x30]`; if bit 6 is set (`tbnz`), skip to the game's own `cmp w8, w9`; otherwise follow the pointer chain
`[sp+8]` → `+8` → `+0x70`, load `w3 = [x2+0x60]`, and when that is 0 load `w2 = [x22+0xEC]`; only when `w2` is not 0
does it set `w8 = w9`, faking the comparison the damage routine reads as "do not apply". That is three conditional
branches (`tbnz`, `cbnz`, `cbz`) in twelve instructions, and `tools/cheats.py` refuses a cave with a branch: it cannot
prove the targets stay inside the cave, and a pc-relative word cannot be relocated.

A branch-free rewrite is expressible with `tst`/`cset`/`csel`, and was considered rather than dismissed: the three
conditional jumps exist only to skip setting `w8 = w9`, which a conditional select can do. It is still not safe, because
the cave also *skips the pointer-chain loads* when the type bit is set — a branch-free version would perform them, and
whether that chain is readable on every path through the damage routine is what would have to be proven against the
routine itself. A wrong guess there is a crash in the middle of combat, on the player's save. The cheat stays out until
the damage routine is reverse-engineered far enough to prove the loads safe; **Infinite health** covers the effect
players actually want from it: a hit still lands and flashes, and the bar is full again at the next update.

The other seven not-implementable entries (`11`, `12`, `13`, `15`, `33a`, `41`, `55`) are the same story: branched caves
or entries that mix instruction writes with other opcodes.

## The second tranche (M5): the multi-value switches

Five more effects from the same 1.2.1 cheat file. Three are plain switches (`cheat_timestop`, `cheat_fall_damage`,
`cheat_stealth`); the other two have variants, and each is **one setting** whose values are the variants (D2), drawn
as a selector in the Cheats tab:

| setting | values | sets (1.2.1 sites) |
|---|---|---|
| `cheat_pickup` | `0`, `2`, `4`, `8` | `native_pickup_2`/`_4`/`_8`: main+0x162A408 (the pickup count) |

`runtime/native_cheats.c` switches the set the value names and the others off, so two variants cannot be on together;
the hidden `TOTK_CHEAT_<EFFECT>_<VALUE>` keys exist only for the generated code. The plain switches:

| setting | set | 1.2.1 site |
|---|---|---|
| `cheat_timestop` | `native_timestop` | main+0xB3920C, `bd403e68` → `1e2703e8` (the clock's delta read becomes `fmov s8, wzr`; the cheat file's `nop` leaves the caller's s8 to be added) |
| `cheat_fall_damage` | `native_fall_damage` | main+0x9E442C, `35ffed88` → `17ffff6c` (`cbnz` → `b`: always skip the damage) |
| `cheat_stealth` | `native_stealth` | main+0x695E28 and 0x699360, the noise factor → `1e2703e0` (0.0) |

The climbing, swimming and glider speed cheats (23 to 28 of the 1.2.1 file) were sets with fixed values up to 1.8.0.
They are free multipliers now, together with running, walking and the stamina costs: `runtime/movement.c`, which
describes its sites; [settings.md](settings.md), `speed_run` on.
## Link and enemies (runtime/player_cheats.c)

The top group of the Cheats page. Its patch sets are on only while a row needs them; the module switches them once a
frame (`player_cheats_frame`).

| row | setting | set | 1.2.1 | 1.4.3 |
|---|---|---|---|---|
| Damage dealt | `cheat_damage`, 0.1-100 | `damage_dealt` | main+0x9FA178 | main+0x335CA4 |
| Damage taken | `damage_taken`, 0-10 | `player_life` | main+0x64B490 | main+0x4403A0 |
| Slow healing | `health_regen`, `health_regen_delay` | `player_life` | the same | the same |
| Copies of dropped items | `drop_copies`, 0-20 | `player_drop` | main+0xCD74E8, 0x1A66454, 0x1A66D4C and 0x1A674E0 | main+0x8998DC, 0x20A57F4, 0x20A6190 and 0x20A69BC |
| Hearts now, Heart containers, Heal, Defeat Link, Defeat all enemies nearby | none, they act at once | `player_life` | main+0x64B490 | main+0x4403A0 |
| Stamina now, Stamina wheels, Heal | none | `player_stamina` | main+0x9E6528 | main+0x318B28 |

- **Damage dealt** multiplies the attack multiplier of Link's status effects as the game stores it, so attack meals and
  set bonuses still count. It took the place of the four fixed sets of the cheat file (2x, 4x, 10x, 30x), which
  replaced that multiplier; their values in `totk.ini` still work, and `0` still means the game's own damage.
- **Life** is one component every actor has (on 1.2.1 its update is main+0x64B264, on 1.4.3 main+0x4400B0). The site has
  the sum of the frame's damage in a register. `Player` gets it multiplied; enemies get a deadly sum while "Defeat all
  enemies nearby" runs (1.5 s). Hearts are set in the component's values, which the update then stores in the save's
  data itself.
- **Limits:** heart containers are whole hearts from 3 to 40, never fewer than the hearts gloom has broken plus one;
  stamina is 1 to 3 wheels in fifths; both are values the game itself can reach.
- **Bosses:** the enemies whose names hold `DungeonBoss`, `MiddleBoss`, `Ganon`, `Dragon_` or `Assassin_Boss` are left
  alone: a story step waits for the stages of their fights.

Three plain switches of the native group came with it: `cheat_fairies` (set `native_fairies`, main+0x1701718; 1.4.3
main+0x1CD7FD0), `cheat_no_fairy` (`native_no_fairy`, main+0xE48134; main+0x1D0BF34) and `cheat_arrow_materials`
(`native_arrow_materials`, main+0x1736C68, 0x17370B4, 0x16CE76C and 0x16CE8DC; main+0x1D1FA58, 0x1D1FFD4 and 0x1C95A2C).

Tests: an input script's `CHEAT heal`, `kill`, `enemies`, `life <quarters>`, `max_life <quarters>`, `stamina <n>` and
`max_stamina <n>` lines ask for the same as the rows, and `TOTK_PLAYER_CHEATS_LOG=1` logs Link's hearts and all damage.

## Unlimited amiibo (M14)

`cheat_amiibo` (set `native_amiibo`, also a row on the Amiibo tab) is cheat 43 of the 1.2.1 file, "Inf. Amiibo Usage";
while it is live the mod's row is hidden as for the others. The scan handler asks the cooldown timer first and then the
game-data flag of an amiibo already used today; only the flag's refusal is removed, on both versions:

| version | handler | site | original → replacement |
|---|---|---|---|
| 1.2.1 | main+0x194C8BC | main+0x194C8EC | `36000280` (`tbz w0, #0, 0x194c93c`) → `14000014` (`b 0x194c93c`, state 2: the scan) |
| 1.4.3 | main+0x1F87DD0 | main+0x1F87E4C | `3707fe00` (`tbnz w0, #0, 0x1f87e0c`) → `d503201f` (`nop`: fall through to state 3, the scan) |

The 1.4.3 cheat file patches main+0x1F87E08 instead, the branch on the timer's answer, which skips the timer as well;
the port keeps the timer so both versions behave as the 1.2.1 cheat does.

`cheat_amiibo_drops` (a selector: `0` Normal, `1` Guaranteed, `2` Fabrics only; also on the Amiibo tab) has no cheat
file behind it. It does in code what the data mods "No Loot Boxes" and "Guaranteed Amiibo Fabrics" do to
`AmiiboSetting` in `ResidentCommon.pack`, so it works beside mods that replace that pack (ZGW does). The drop resolution
has four tiers per amiibo (`DropActorInfoListSet`: 0 Normal, 1 SmallHit, 2 BigHit, 3 GreatHit); every paraglider
fabric (`Obj_SubstituteCloth_*`, pouch category `Parasail`) is in GreatHit, beside armour and weapons for 18 of the
figures.

| step | 1.2.1 | 1.4.3 | patch |
|---|---|---|---|
| the GreatHit roll (rate vs 0..99) | main+0x194DA64 in main+0x194D938 | main+0x1F88F14 in main+0x1F88E04 | `b.gt` → `b` to the block that sets bit 3 of `[x19+0x7e0]` (values 1 and 2) |
| the drop picker's entry (tier in w3) | main+0x194E17C in main+0x194E154 | main+0x1F898B4 in main+0x1F89888 | store the tier at patch page +96 (value 2) |
| the fabric check's non-fabric exit | main+0x1950B60 in main+0x1950AC4 | main+0x1F8B954 in main+0x1F8B888 | `mov wN, wzr` → `wN = (tier == 3)`: not eligible in GreatHit (value 2) |

The picker retries up to 1000 times and then calls itself with the next lower tier, so an amiibo whose fabric is owned
(or one without a fabric) gives its BigHit drop under value 2. Each value is one set (`native_amiibo_rare_1`, `_2`); the
roll's site is in both, and native_cheats.c switches only the selected set on.

All 13 sets are verified by `recomp/patches.py` at lift time (the original word must match) and carry the runtime's
`where` line.

### The second tranche on 1.4.3

The same 13 sets in `recomp/patches-v143.txt` (2026-12-10), every original word read from the 1.4.3 main and matching.
Time stop and stealth are the 1.4.3 cheat file's own sites and words. That file has no fall
damage or pickup cheat, and its glider cheat rewrites a constant while A is held instead, so those three were found by
their code:

| setting | 1.4.3 sites | found by |
|---|---|---|
| `cheat_timestop` | main+0x68C15C, `bd403e69` → `1e2703e9` | cheat 54 of the 1.4.3 file, with a zero in place of its `nop` |
| `cheat_stealth` | main+0x4C4D14 (`1e204100`) and 0x4CB9BC (`1e200c20`) → `1e2703e0` | cheat 6 |
| `cheat_pickup` | main+0x209E6FC, `52800021` → `mov w1, #2/4/8` | the same load between the hashes 0x22344481 and 0xe1754905 |
| `cheat_fall_damage` | main+0x313F20, `34000e68` (`cbz w8, 0x3140ec`) → `d503201f` | the fall state byte +0x56d, stored and compared with 1 as on 1.2.1 |

On 1.4.3 the fall check tests the old state with `b.ne` and the new one with `cbz` into the damage block, where 1.2.1
branches into a `cbnz` that skips it; the `cbz` becomes a `nop`, the same effect.

### The third tranche on 1.4.3

The 19 sets that were 1.2.1 only, at the end of `recomp/patches-v143.txt` (2026-12-18), so every earlier set
keeps its number; free upgrades came last, in its own block. Each original word was read from the 1.4.3 main (`277178B7DBA1B6D4`) and matches. Where the 1.4.3
cheat file has the cheat, its site is the one used, after a side-by-side read against the 1.2.1 site; the others were
found by the same instructions around the 1.2.1 site (`xver_match.py`, then by hand).

| setting | 1.4.3 sites | found by |
|---|---|---|
| `cheat_temperature` | main+0x72AE28 (`cset w0, mi`) and 0x72B12C (`cset w0, gt`) → `mov w0, wzr` | the same two checks; the cheat file patches the hot check's load instead |
| `cheat_gloom` | main+0x441520 (`mov w21, #4` → `wzr`) and 0x4414FC (`csel w21, w8, w9, gt` → `csel w21, w9, w9, gt`) | cheat 8 |
| `cheat_sage_cd` | main+0x1B5B2C (`fccmp s0, s8, #0, eq` → `fcmp s8, s8`), 0x6343D0 and 0x1AE99C (`fcmp s0, s1` → `fcmp s1, s1`) | cheat 9; 1.4.3 has a third check |
| `cheat_bow_charge` | main+0x23BBE00, `fmov s0, s8` → `fmov s0, #2.5` | cheat 11 |
| `cheat_quickfire` | main+0x23BCD2C, `2d1f8260` → `291fa268` | cheat 12 |
| `cheat_sword_beam` | main+0x24B9C0C, `ldr s0, [x0]` → `fmov s0, #2.0` | the same twelve instructions after the beam's level lookup |
| `cheat_no_slip` | main+0x23E23B4, `b 0x23e2420` → `b 0x23e23d0` | the climb state 4 path; see below |
| `cheat_dive_boost` | main+0x23F0864, `bl` → `fmov s0, #3.0` | cheat 25 |
| `cheat_jump_higher` | main+0xBD3788, `fcsel s1, s2, s1, ne` → `fmov s1, #2.5` | cheat 26 |
| `cheat_always_run` | main+0x23F6448, `ldrb w8, [x20, #0xad8]` → `mov w8, #1` | cheat 27 |
| `cheat_zonai_duration` | main+0x1CCC718, `fcsel s2, s2, s0, ne` → `fmov s2, wzr` | cheat 34 |
| `cheat_buff_timer` | main+0x3067F4, `ldr s0, [x20, #0x15c]` → `ldr s0, [x20, #0x160]; str s0, [x20, #0x15c]` | cheat 36's cave, inlined as on 1.2.1 |
| `cheat_show_shrines` | main+0x20F6F10 and 0x7362D0 → `mov w0, #1; ret` | cheat 38 |
| `cheat_show_koroks` | main+0x20FC7A4, `ldrb w8, [x20, #0x1d]` → `b 0x20fc85c` | cheat 39 |
| `cheat_zonai_limit` | main+0x1C0BA70, `ldr w8, [x19, #0x10]` → `mov w8, #1` | cheat 53 |
| `cheat_blood_moon` | main+0x1FD39CC, `fmov s1, #1.0` → `fmov s1, #-1.0` | cheat 72 |
| `cheat_free_upgrades` | seven sites in main, see below | the same instructions around each 1.2.1 site; the cheat file has no such cheat |

No slip: on 1.2.1 the state 4 path (climbing, slip flag set) loads `w20 = 1`, which after the shared check stores
state 2 (fall) at `+0x94`; the patch makes it 0, so the stamina test of state 0 decides. 1.4.3 folds `w20` away: the
state 4 path ends in `b 0x23e2420`, the fall store. The patch sends it to 0x23E23D0, the same stamina test, the same
effect.

Swim speed: the `fmul` at main+0x47F63C is also the end of the `+0xad8` bit 19 path, as main+0x65B1E8 is on 1.2.1, so
both versions change the same two cases.

Free upgrades: the seven 1.4.3 sites are main+0x2095330 (`b.lt` → `nop`), 0x272C348 and 0x260CB7C (`tbz w0` after
the material check → `nop`; 1.2.1's 0x2122D08 and 0x1FC757C, in that order), the material count's `cmp w8, w9` at
0xD63684 (in the check itself, main+0xD62B58; → `cmp w9, w9`), 0x2165B68, where 1.2.1's `mvn w8, w0` before
`and w1, w8, #1` became `bic w1, w8, w0` (→ `mov w1, wzr`; the second of two near-identical callers, told apart by the
`add x1, sp, #0x20` before the call), 0x2679080, the `and w1, w20, #1` before the store to `x19 + 0x30` (1.2.1
main+0x204BFC8; → `orr`), and 0x267C404 in `IsExistUpgradableHorse` (1.2.1 main+0x2050788). That last one is the
query's execute function, slot 10 of the vtable whose slot 0 names it (1.2.1 main+0x2050420, 1.4.3 main+0x267BFE4).
Both versions loop over the horses, then over each upgrade's materials, and test the result of the material check
(main+0xD62B58 on 1.4.3) with `tbnz`; the patch turns that `tbnz w20, #0` into `b` to the "an upgradable horse
exists" path at 0x267C4AC, as 1.2.1's `tbnz w25` → `b`.



`56a`–`56h` (handheld 480p through docked 900p) follow a pointer chain to the game's own render size and write it every
frame. The port already decides the render size itself and better: `output_res` and `render_scale` for the picture,
`dynamic_res` for the controller, `shadow_res`/`shadow_scale` for the shadow map, and the upscaler DLSS/FSR for the
display path. Two systems writing the same size is how a menu row starts lying, so these eight are dropped from the
native list; a player who wants the old behaviour still has the mod's cheats on the same tab.

## Zero shield-surf friction

`cheat_shield_surf` is not from the cheat file. It does what vtheabyss's Zero Shield Friction Plus mod does, rebuilt
from the game's own code (the mod's files are not used or shipped): it sets the shared shield-surf friction to zero for
every shield, instead of editing each shield's `ShieldSurfingFriction`.

The shield-surf action (`ExecutePlayerShieldSurf`) asks one function for the friction multiplier of the shield in hand:
1.2.1 main+0x15D8838, 1.4.3 main+0x1B7BBF8. It returns 1.0 without a shield, the shield's `ShieldParam`
`ShieldSurfingFriction` (read through the getter at 1.2.1 main+0x154BEA8, which follows the `$parent` chain), or a fixed
value for one special shield kind. The function has one caller, and that caller stores the result in the state the
action hands to the physics step. The patch replaces that store:

| version | site | word |
|---|---|---|
| 1.2.1 | main+0x1D81A68 | `stur s0, [x29, #-0x18]` (`bc1e83a0`) → `stur wzr, [x29, #-0x18]` (`b81e83bf`) |
| 1.4.3 | main+0x240CBF8 | the same words after the same call (main+0x240CBF0) |

Patching the store instead of the getter keeps it to one site: on 1.4.3 the special shield's path is a separate
function. Only the friction term is removed. Slopes, collisions, gravity and the physics material table
(`Phive/Config/PhiveConfig.byml`, whose `Surfing` row stays as it is) still act on the surf.

## Majora's Mask everywhere (`cheat_mask`)

No cheat file carries this one; it comes from a player's request (monsters that see you but leave you alone until you
start the fight). The game already has that behaviour: Majora's Mask (`Armor_172_Head`, armor effect `MaskAll`) and
the species masks (`MaskBokoblin`, `MaskMoriblin`, `MaskLizalfos`, `MaskLynel`, `MaskHorablin`). Enemies ask the AI
condition `game::bsa::ConditionTargetIsMaskTarget` (type hash `0x4ba62329`) whether the player wears a mask they
honour. Its case in the condition switch returns false for enemy kinds whose table entry says they ignore masks (the
bosses), and otherwise loops over the masks the kind honours, each an armor effect with a required level: having the
effect at that level gives 1 (`cset w8, ge`), not having it gives 0 (`mov w8, wzr`), and the answers are ORed. Both
words become `mov w8, #1` (`52800028`), so every honoured mask counts as worn. What happens after that is the game's own
mask behaviour: an enemy the player hits fights back, and kinds that ignore masks keep attacking.

| version | condition case | sites |
|---|---|---|
| 1.2.1 | main+0xAD99B0 | main+0xAD9AD4 (`1a9fb7e8`) and 0xAD9ADC (`2a1f03e8`) → `52800028` |
| 1.4.3 | main+0x48CB84 | main+0x48ED64 (`1a9fb7e8`) and 0x48ED6C (`2a1f03e8`) → `52800028` |

That condition alone is not enough: with only those two words patched, a Bokoblin camp still attacks. The enemy AI
walks the same honoured-mask list in ten more functions (noticing a target, choosing to attack, alert reactions). Each
walk reads one mask, tests "the player has it" (`tbz w0, #0, next`) and then "its level is high enough"
(`b.ge honoured`). The cheat turns the first test into `nop` (`d503201f`) and the second into an unconditional `b` to
the same target, so the first mask on the list counts as worn. The walks start after the enemy kind's own "honours
masks" test, which stays, so kinds that ignore masks are unchanged.

| version | walks: the `tbz` site, the `b.ge` site 0x14 later (0x18 at 1.4.3 main+0x22D56F8) |
|---|---|
| 1.2.1 | main+0x1327C6C, 0x1327DC0, 0x132BDF0, 0x132D450, 0x132E568, 0x13326D0, 0x1C4DD8C, 0x1F6C39C, 0x20AA1A0, 0x20B6210 |
| 1.4.3 | main+0x185D928, 0x1861758, 0x1862998, 0x1867C14, 0x1879F4C, 0x1C87BB8, 0x22D56F8, 0x25C05B0, 0x26C59B8, 0x26CF598 |

Tested on 1.2.1 and 1.4.3 at the Blue Bokoblin camp in I-7 (`TOTK_MAP_TRAVEL_TEST=3215,2075,190`): with the switch on and no
mask worn, a Bokoblin walks up beside Link and does not attack, as with the real Majora's Mask; when Link swings at it,
it is alerted and fights back.

## Animals ignore Link (`cheat_animals`)

From a player's request (hunting, photos, blupee farming). Stealth is not enough for it: that cheat only silences Link,
and a deer also sees him from 50 m. This is the one switch on the tab that is no patch set; `runtime/animals_calm.c`
changes a table the game has loaded, and the animals' own copies of it.

Every creature has a perception receiver. It asks the physics world what is near it, adds whatever makes a noise in
earshot, and lets its senses judge what it collected. The question carries a filter, a row of `SubLayerHitMaskSensorCollection` in `Phive/Config/PhiveConfig.byml`
with one bit for each kind of thing (`PerceptionPlayer` is bit 1, `PerceptionSage` bit 15). The switch takes those two
bits out of the rows wildlife uses, and puts them back when it goes off:

| row | game | switch on | used for |
|---|---|---|---|
| `PerceptionFilterPrey` | `0xe41f` | `0x641d` | everything the animal can notice |
| `PerceptionFilterPreySight` | `0x8403` | `0x0401` | its sight, on top of that |
| `PerceptionFilterPreyInAlerted` | `0x1e41f` | `0x1641d` | the first row's stand-in once it is alarmed |

The game reads the row at every question (1.2.1 main+0x67E01C, 1.4.3 near main+0x27A6B3C). That alone hides only a
silent Link: noises are added without the question. Each sense has a mask of its own too, checked against everything
collected (1.2.1 main+0x64DC30, 1.4.3 main+0x451FFC) and copied from its row when the animal is made. Hearing and
intuition use `PerceptionFilterNone`, which monsters share, so that row stays, and the two bits come out of the masks in
the sight, hearing and intuition of the animals themselves (receiver: component +0x380, row at +0x38, senses from +0x40,
mask at +0x18 of a sense), ten times a second for animals that are new. The switch therefore works at once and for
animals already there. The sense for terrors is left alone.

The table is reached from main+0x462E038 on 1.2.1 and main+0x3AD27C8 on 1.4.3; the rows
are found by their names, and a table that does not look like this one is left alone (the log says so).

The rows belong to deer, boar, foxes, squirrels, blupees, birds, fish, sand seals and wild cattle, and also to cows,
goats, sheep and dogs, which then ignore Link too. No monster uses them. Bears and wolves (`PerceptionFilterPredator`),
horses (`PerceptionFilterHorse`) and cuccos (`PerceptionFilterKokko`) have rows of their own and act as usual. Fire,
blasts and other scares go through `TerrorFilterTable`, which stays as it is.

To test it, use animals the game places itself. Those made with the actor spawner walk off by themselves, with the
switch on or off. Does near 2416 -425 (minimap numbers): with the switch off the two nearest ran from 10 m to 50 m
(1.2.1) and from 10 m to 30 m (1.4.3); with it on they stayed where they were while Link walked past.

## Verifying a switch in one run

The switch row can be clicked, and a scripted run can do the same without input through the menu's test hook
([settings.md](settings.md#automated-tests-and-test-hooks)):

```
totk.exe --seconds 60            TOTK_INPUT_SCRIPT=continue-only.txt
   TOTK_MENU_TEST_SET="4500:cheat_arrows=1;6500:cheat_arrows=0"
```

`TOTK_MENU_TEST_SET` calls `cfg_set` on the key at that presented frame, and the runtime logs the change the same way
the menu does. The frames have to be past the loading screen: the world clock starts around presented frame 3000 to 3400
on the test install (the log's `frame step: world clock starts at present …` line says where), so a frame before that
toggles a switch the game is not running yet. A run that goes `on` and then `off` with the game still presenting frames
is the gate for every switch here; the log lines above are what to look for, plus `validation errors 0` in the
`boot: frames … presented` line at the end of a `TOTK_VK_VALIDATION=1` run.
