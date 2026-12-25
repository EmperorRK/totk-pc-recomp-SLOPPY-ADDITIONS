# Inventory+

## Move and stretch the inventory's panels

Open the inventory, then **F1 → Game → Inventory → Layout → Edit with the mouse**. Every panel you can edit gets a frame.

- Drag a panel to move it. Drag an edge or corner to stretch it. Hold **Shift** to keep its shape.
- **Undo** (or **Ctrl+Z**) takes back the last change. **Reset panel** puts the selected panel back, **Reset all** every panel.
- Type a name and press **Save**. A name that another layout has is only replaced after a question. **Done** or **Esc** leaves the editor. Leaving or picking another layout asks first if something is not saved.
- Pick another layout, or **Game's own**, in the editor or with **Layout** on *Game › Inventory*. It changes at once.

The sort and item menus have a frame while they are open. While the armor browser's set rows are up, the item grid under them is in its own place. Layouts are text files in the `layouts` folder of your save profile, so you can copy or share them. The game's own positions are never overwritten: **Game's own** is the original inventory. Turning **Inventory+** off also shows the original.

## Use set rows in the game

Enable **F1 → Game → Inventory → Armor browser**. Open the game's Armor tab and press **R3** once the model appears. The grouped view overlays the grid. The inventory camera and saved outfit switches can stay off.

- Move with the left stick or D-pad up and down. D-pad left and right move seven rows at a time.
- Each piece shows its inventory icon from the active game or mod. Thumbnails use the default colour. Unsupported or missing icons leave the name visible.
- A shared prefix in item names becomes the row title, so a row like **Fluffy Cat** can list **Cowl**, **Mittens** and **Slippers**. Search in F1 accepts both the displayed title and the original series identifier. Existing favourites keep their identifiers.
- Gold marks pieces currently worn. A dash means no recognized piece for that slot.
- **A** equips the highest-ranked pieces shown for the selected series. The game keeps your other equipment for missing or unverified slots. For duplicate actors, the first pouch copy wins. Use the grid to pick a particular dye.
- **B** or **R3** returns to the grid. L and R switch tabs. While enabled, R3 on this tab opens set rows in place of the usual model view.

### Browse a single slot

Use **ZL / ZR** to cycle between sets, head, body and legs. Each slot view shows four pieces at a time. Left and right move a page. The large icon and **Outfit if equipped** show the selected piece and the projected defence, effects and set bonus with your other two pieces. Your equipment stays as it is until you press **A**, which equips only that slot. These views use verified slot tags. Use the original grid for untagged pieces or specific dyed copies.

Press **Ctrl+F** to filter the current view by item, series or effect. Type letters, digits and spaces. Backspace removes one character and Delete clears the text. **Enter** finishes typing and keeps the filter. **Y** clears it. Shortened words like `clmb bts` can match Climbing Boots. Longer words allow one missing, extra or mistyped letter. Switching views keeps the filter and closing the browser clears it.

The summary describes the selected pieces. The game’s own effect icons follow as soon as the outfit is on.

## Try armour on

Turn on **F1 → Game → Inventory → Try on armor**. On the Armor tab, Link shows the piece under the cursor once the cursor has rested on it for a moment. In the set rows he shows the selected set, and in a slot view the selected piece with the rest of your outfit.

- Nothing is equipped until you choose it. Your defence, effects and save stay as they are.
- Moving to another piece or tab, or closing the inventory, brings your own outfit back.
- **ZL** in the grid pins the piece under the cursor: it stays on Link while you try others, one pin for each of head, body and legs. **ZL** on the pinned piece lets it go, and holding **ZL** lets all go. Pins stay on in the other tabs, so you can match weapons and shields, and end when the inventory closes. The set rows show their own pick without the pins.
- **ZR** equips everything you pinned at once, in the very copies you pinned, dyes included. A slot without a pin keeps its piece. Pinning alone equips nothing, and **A** equips the piece under the cursor, as always. With **Armor sets** on, its *outfit before* key takes the pinned outfit off again. The blue marks of worn pieces in the grid and the effect list follow at once, also when you put a saved set on while the inventory is open.
- Hold **ZR** to save the outfit you built as a set without putting it on (needs **Armor sets**). It takes the pinned pieces and, for a slot without a pin, the piece you wear, and goes to the first empty set. An outfit you saved before is not saved twice: the message names the set that holds it. The pins stay, so you can go on trying. Sets remember pieces, not dyes.
- A costume that fills all three slots covers the pins while the cursor is on it. A pinned costume steps back while you try another piece, but **ZR** equips the costume, which needs all three slots. A costume and pieces cannot be pinned together: the newest pin stays, so what you see on Link is what **ZR** equips or saves. If you wear one yourself, a piece you try on shows over it, though equipping the piece takes the whole costume off. A piece for the same slot as the costume you wear does not show.
- A piece shows in the dye of the copy under the cursor. The set rows use the copy that **A** would equip.

With **Inventory camera** on, the camera frames the piece Link has on by its own size: closer for a circlet, further back for a long robe. The slot views show their piece at once. **Head**, **Body** and **Leg armor zoom** and **height** adjust each kind of piece to taste. If a piece cannot be measured, the camera falls back to a fixed shot of that part of the body.

## Dye your outfit from the menu

Load a save, open **F1 → Game → Gear** and go to **Dye outfit**. Pick a dye for the **Whole outfit**, or for **Head**, **Body** and **Legs** apart. **Default** takes the dye off.

- It is free and needs no materials or dye shop.
- The dye belongs to the very copy Link wears and is saved with your game, like one from the shop in Hateno Village. The shop shows it and can change it again.
- A row says so when nothing is worn there or the game has no dyes for the piece.

With ZGW, **ZGW colors** below it changes skin, hair, eyes and nails. These are the colours of ZGW's Advanced Customisation in the dye shop, in the same place in the save, so both menus show the same choice. **Change for** picks who gets the colour:

- **All outfits** sets the colour every outfit shares. If the clothes you wear had a colour of their own, they go back to the shared one.
- **This outfit only** gives the pieces worn now a colour of their own. ZGW keeps one per piece for all its upgrade levels.
- **Use the shared colors** takes the own colours of the worn pieces off again.

## Browse your armour

Load a save, then open **F1 → Game → Inventory** and turn on **Armor browser**. The browser works independently of **Armor sets**. If the game is paused before the first read, resume play briefly and reopen the menu.

- Each series has one row. The count includes duplicates. The second line shows the highest-ranked head, body and leg pieces in that order. A dash means the browser could not identify a piece for that slot.
- Select a row to see every copy, upgrade stars, defence and effects. **Favorite** pins it above the alphabetical list. The profile stores pins in `armor-favorites.txt`.
- **Find armor** searches the name, actor, series and effects. Use **Clear search** to reset it. **Complete sets only** requires three recognized slots. Use left and right on **Page** to move eight rows at a time.
- Pieces without a series get their own row by actor. The browser groups pieces by the game's series identifiers and reads slot assignments from RSDB pouch sorting tags. The suffixes `_Head`, `_Upper` and `_Lower` are display hints only when a tag is missing. Custom items with other names still appear. The complete-series count covers owned items only.

The browser and saved outfits read the active GameData armour list, up to 600 entries. Clean 1.2.1 defines 150 slots per copy. The tested ZGW data for both versions defines 600. The reader falls back to 150 if the table is unavailable. Browsing leaves equipment untouched. Equipping a row uses the same equipment update as saved outfits. Neither feature changes the save format. A saved outfit is a separate shortcut to pieces you already own. You can save 50 outfits and cycle the first nine.

## Planned work

1. **Armour storage and layout.** Verify the GameData arrays, game-side bounds, save round trips and behaviour when disabling expanded storage on both supported versions. Add mod filters, collection totals, missing-piece icons, dye-aware stacking and selectable classic, set, compact and wardrobe views.
2. **Equipment.** Remember each quick-select position. Add durability bars, damage and fuse breakdowns, comparisons, sorting, favourites, locks, junk marking and optional replacement on breakage.
3. **Camera.** Armour shots by the size of the piece are done. Add mouse and stick pan, zoom and rotation memory, poses, frame freeze, lighting, backgrounds, blur, grid and icon sizes, UI hiding and transparent capture.
4. **Wardrobe.** Trying a piece or a set on is done. Pinning pieces and equipping all pins is done. Save trial outfits, preview dyes and add random outfits, thumbnails, cosmetic presets, transmog and per-item visibility.
5. **Automatic outfits.** Add priorities, delays and manual overrides for weather, temperature, movement, combat, riding and towns. Restore previous equipment when conditions end.
6. **Materials and cooking.** Add search, favourites, recent items, recipe repetition and counts, meal sorting, upgrade reservations and bulk selling.

Keep features individually configurable under Inventory+. Preserve preferences when the master switch is off.
