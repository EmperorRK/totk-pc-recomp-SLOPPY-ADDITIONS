# Game tab

**F1** opens the menu. A row marked ↳ belongs to the setting above it and shows only while that one is on.

[← previous tab](graphics.md) · [All tabs](../settings-menu.md) · [next tab →](controls.md)

## Quality of life

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| **Travel** | | | | |
| Quick fast travel | [`quick_travel`](../settings.md#quick_travel) | on/off | 0 | Quick fast travel: the animations before and after a fast travel's load play about five times shorter, so Link leaves and arrives in about a second each instead of about five. |
| Travel to map stamps | [`map_travel`](../settings.md#map_travel) | on/off | 0 | Travel to map stamps: on the map, hold the left stick click (Left Ctrl) and press A on a stamp or pin to fast-travel there with the game's own warp; Link is set down on the ground below it (a sky island's top, the surface or the Depths floor, by the stamp's map layer). |
| ZGW chests on the map | [`map_zgw_chests`](../settings.md#map_zgw_chests) | on/off | 0 | ZGW chests on the map: while the Purah Pad's world map is open, a chest is drawn at each of ZGW's own chests the save has opened, on the layer the map shows. |
| Descend | [`descend`](../settings.md#descend) | on/off | 1 | Descend: while aiming Ascend, a click of the left stick aims down instead, through the roof, floor or ground under Link to the open space below it (Depths over a route down to the Depths). |
| Walking speed | [`walk_scale`](../../totk.ini.example#L1230) | slider | 0.51 | The keyboard's sticks are all or nothing, so the game only sees a full tilt from them; while this key is held the keyboard-driven stick values shrink and the keyboard can walk instead of run. |
| **Building** | | | | |
| Unlimited Ultrahand parts | [`ultrahand_parts`](../../totk.ini.example#L1830) | on/off | 1 | Ultrahand part unlimited: keeps taking parts past 21 (the cap is 128). |
| Free Autobuild | [`free_autobuild`](../../totk.ini.example#L1834) | on/off | 0 | Free Autobuild: supplies missing blueprint parts with zero Zonaite cost, even when you have 0 Zonaite. |
| Normal colors on Autobuild parts | [`autobuild_normal_look`](../../totk.ini.example#L1838) | on/off | 0 | Normal colors on Autobuild parts: parts Autobuild makes from Zonaite show their own colors instead of green; the glue between them stays green. |
| Bigger dream home | [`dream_home`](../settings.md#dream_home) | on/off | 0 | Bigger dream home: the house in Tarrey Town holds 128 rooms instead of 15, and the shop there stocks 99 of most rooms. |
| **Menus** | | | | |
| Faster quick menus | [`fast_quick_menu`](../settings.md#fast_quick_menu) | on/off | 0 | Faster quick menus: the weapon, bow, shield and material menus open without their opening animation, and they and the ability wheel close as soon as the d-pad is let go, without waiting for the equip to finish, close to Breath of the Wild's speed. |
| Exit to Desktop in the game's menus | [`exit_buttons`](../settings.md#input) | on/off | 0 | Exit to Desktop in the game's own menus, 1.4.3 only. |
| **Less clutter** | | | | |
| Sparkle on items | [`hide_item_sparkle`](../../totk.ini.example#L1939) | on/off | 0 | Hide item sparkle: the glint on items lying on the ground goes (1 = hidden); the items stay and can still be picked up. |
| Quest hint in speech bubbles | [`hide_dialogue_hint`](../../totk.ini.example#L1948) | on/off | 0 | Hide the red quest icon and its shadow in NPC speech bubbles. |

## Teleport

_This page's rows are actions or are built at run time, so there are no ini keys to list._

## Gear

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| **Weapons** | | | | |
| Weapon durability | [`durability_mult`](../settings.md#durability_mult) | slider | 1 | Weapon durability: weapons, bows and shields wear out this many times slower (1 to 10; the menu slider moves in steps of 0.5) and still break. |
| Durability numbers | [`durability_numbers`](../settings.md#durability_numbers) | on/off | 0 | Durability numbers: while the weapon, bow or shield quick-select is open, the hovered item's remaining uses are drawn above the selection frame (hidden while the strip slides). |
| Auto-attach to arrows | [`auto_attach`](../settings.md#auto_attach) | on/off | 0 | Auto-attach to arrows: after a shot, the material last attached goes on the next arrow too, and again when the bow comes out. |
| Hide what is fused to weapons | [`fuse_hide_weapon`](../../totk.ini.example#L1858) | on/off | 0 | Hidden fuses: what is fused to the weapon or the shield Link carries is not drawn, so they keep their own look. |
| Hide what is fused to shields | [`fuse_hide_shield`](../../totk.ini.example#L1859) | on/off | 0 | Hidden fuses: what is fused to the weapon or the shield Link carries is not drawn, so they keep their own look. |
| **Armor** | | | | |
| Set bonus needs | [`full_set_bonus`](../settings.md#full_set_bonus) | choice | 0 | Set bonus needs: how far each of the three pieces of a series must be upgraded for its set bonus. |
| Armor sets | [`armor_sets`](../settings.md#armor_sets) | on/off | 0 | Armor sets: what Link wears (head, body, legs) is saved as one of up to 50 sets in the menu (Inventory+ > Armor). |

## Inventory

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| Inventory+ | [`inventory_plus`](../../totk.ini.example#L1797) | on/off | 1 | Inventory+ (menu page Inventory+): one switch over the inventory options below (inv_cam, durability_numbers, fast_quick_menu, mute_pouch_full_cue, full_set_bonus, armor_sets, armor_browser, armor_preview). |
| Try on armor | [`armor_preview`](../settings.md#gameplay-and-inventory) | on/off | 0 | Try on armour: on the armour tab the inventory's Link shows the piece under the cursor, or the set or piece picked in the armor browser's rows, before it is equipped. |
| Layout | [`ui_layout`](../settings.md#gameplay-and-inventory) | choice |  | Layout of the game's own menus (game 1.2.1 and 1.4.3): the name of a preset, a file <name>.txt in the folder layouts of the save profile, that moves and resizes panels such as the inventory's item grid. |
| **Item camera** | | | | |
| Inventory camera | [`inv_cam`](../../totk.ini.example#L1803) | on/off | 0 | Inventory camera (game 1.2.1 and 1.4.3): frames the inventory's Link by the item under the cursor: the middle of the weapon, bow or shield he holds or carries, or the armour piece he has on in that slot, by its own size. |
| ↳ Show item after | [`inv_cam_hover_delay`](../../totk.ini.example#L1809) | slider | 10 | Seconds an item stays under the cursor before the camera shows it (0: only on L3). |
| ↳ Show items at once | [`inv_cam_auto`](../../totk.ini.example#L1807) | on/off | 0 | Show the item's shot as soon as the cursor reaches it, without L3 or the delay. |
| ↳ Camera glide time | [`inv_cam_transition_ms`](../../totk.ini.example#L1805) | slider | 350 | Time a change of shot takes, in milliseconds (0 cuts at once). |
| **Camera position per armor part** (closed until opened) | | | | |
| Head armor zoom | [`inv_cam_head_zoom`](../../totk.ini.example#L1812) | slider | 100 | Armour shots: zoom in percent (50 to 200, higher is closer) and how far above or below the middle of the piece the camera points, in centimetres (-40 to 40), for head, body and leg armour. |
| Head armor height | [`inv_cam_head_height`](../../totk.ini.example#L1813) | slider | 0 | Armour shots: zoom in percent (50 to 200, higher is closer) and how far above or below the middle of the piece the camera points, in centimetres (-40 to 40), for head, body and leg armour. |
| Body armor zoom | [`inv_cam_body_zoom`](../../totk.ini.example#L1814) | slider | 100 | Armour shots: zoom in percent (50 to 200, higher is closer) and how far above or below the middle of the piece the camera points, in centimetres (-40 to 40), for head, body and leg armour. |
| Body armor height | [`inv_cam_body_height`](../../totk.ini.example#L1815) | slider | 0 | Armour shots: zoom in percent (50 to 200, higher is closer) and how far above or below the middle of the piece the camera points, in centimetres (-40 to 40), for head, body and leg armour. |
| Leg armor zoom | [`inv_cam_legs_zoom`](../../totk.ini.example#L1816) | slider | 100 | Armour shots: zoom in percent (50 to 200, higher is closer) and how far above or below the middle of the piece the camera points, in centimetres (-40 to 40), for head, body and leg armour. |
| Leg armor height | [`inv_cam_legs_height`](../../totk.ini.example#L1817) | slider | 0 | Armour shots: zoom in percent (50 to 200, higher is closer) and how far above or below the middle of the piece the camera points, in centimetres (-40 to 40), for head, body and leg armour. |
| **Find armor** | | | | |
| Armor browser | [`armor_browser`](../settings.md#gameplay-and-inventory) | on/off | 0 | Armor browser groups owned pieces by series in Inventory+ and searches names and effects. |

## Outfits

_This page's rows are actions or are built at run time, so there are no ini keys to list._

## HUD

| Row | ini key | Control | Default | What it does | GPU cost |
|---|---|---|---|---|---|
| **On screen** | | | | | |
| Hearts | [`hud_hide_hearts`](../../totk.ini.example#L357) | on/off | 0 | Hide the heart gauge in the top-left corner. |  |
| Minimap | [`hud_hide_minimap`](../../totk.ini.example#L351) | on/off | 0 | Hide the minimap. |  |
| Clock | [`hud_hide_clock`](../../totk.ini.example#L347) | on/off | 0 | Hide the clock (time of day) in the bottom-right corner. |  |
| Weather | [`hud_hide_weather`](../../totk.ini.example#L349) | on/off | 0 | Hide the weather forecast icons next to the clock. |  |
| Temperature gauge | [`hud_hide_temperature`](../../totk.ini.example#L359) | on/off | 0 | Hide the temperature gauge. |  |
| Noise meter | [`hud_hide_noise`](../../totk.ini.example#L353) | on/off | 0 | Hide the noise meter, the gauge of how much noise Link makes. |  |
| Sensor | [`hud_hide_sensor`](../../totk.ini.example#L355) | on/off | 0 | Hide the Purah Pad sensor icon and its pulse. |  |
| Gear icons | [`hud_hide_gear`](../../totk.ini.example#L361) | on/off | 0 | Hide the d-pad weapon, shield and material icons in the top-left corner. |  |
| Power icon | [`hud_hide_ability`](../../totk.ini.example#L363) | on/off | 0 | Hide the current ability (power) icon by the L button in the top-left corner. |  |
| **Extra readouts** | | | | | |
| Enemy health | [`enemy_health`](../../totk.ini.example#L1868) | choice | 0 | Enemy health on the screen, above every enemy near Link: 0 off, bar, number or both. |  |
| ↳ Enemy health distance | [`enemy_health_range`](../../totk.ini.example#L1869) | slider | 40 | Enemy health on the screen, above every enemy near Link: 0 off, bar, number or both. |  |
| Damage per second | [`damage_meter`](../settings.md#damage_meter) | on/off | 0 | Damage per second: in a fight, how much health the enemies near Link lose per second, with the total and the last hit. |  |
| Stamina bar | [`stamina_bar`](../settings.md#stamina_bar) | choice | 0 | Stamina bar: Link's stamina always at the left of the screen: 0 off, bar, number or both. |  |
| Durability always visible | [`durability_hud`](../settings.md#durability_hud) | on/off | 0 | Durability always visible: the uses left on the weapon, bow and shield Link carries, on the screen all the time. |  |
| Actor watcher | [`actor_watcher`](../settings.md#actor_watcher) | on/off | 0 | Actor watcher (menu page Game, Actors): a live list of every actor the game has loaded, with a search, a type filter and sorting by name, distance, type or health. |  |
| **Popups** | | | | | |
| Rupees | [`hide_rupee_popup`](../../totk.ini.example#L371) | on/off | 0 | 1 = the rupee counter does not pop up in the top-right corner when your rupees change. |  |
| Poes | [`hide_poe_popup`](../../totk.ini.example#L373) | on/off | 0 | 1 = the Poe counter does not pop up in the top-right corner when your Poes change, as for rupees. |  |
| Picked up items | [`hud_hide_pickup`](../../totk.ini.example#L365) | on/off | 0 | Hide the item name and picture shown after a pickup. |  |
| Item counter | [`hud_hide_counter`](../../totk.ini.example#L367) | on/off | 0 | Hide the top-right counter for everything: rupees, Poes, Korok seeds, keys, points and minigame scores, also in shops. |  |
| **Layout** | | | | | |
| HUD width | [`hud_width`](../settings.md#hud_width) | choice | full | HUD width on a game resolution wider than 16:9: full, the default, puts the HUD at the screen's left and right edges; 21:9 keeps it within the middle 21:9 of the screen and 16:9 within the middle 16:9 (the game's own HUD), so the corners of a 32:9 screen stay clear. | GPU cost: none — constrains HUD width on ultrawide screens without changing 3D rendering. |

## Saves

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| Quick save and load | [`quicksave`](../settings.md#quicksave) | on/off | 0 | Quick save and quick load, 1.4.3 only. |
| Save commit backups | [`save_backups`](../../totk.ini.example#L1481) | slider | 3 | Automatic save commit backups kept in <profile>/save-backup/ (1 to 50; default 3). |
| Save boot snapshots | [`save_boot_backups`](../../totk.ini.example#L1484) | slider | 10 | Automatic boot save snapshots kept in <profile>/save-backup/ (0 to 50; default 10, 0 turns them off). |

## Cheats

_This page's rows are actions or are built at run time, so there are no ini keys to list._

## Amiibo

_This page is a browser of its own, not a list of settings._

## Autobuild

_This page is a browser of its own, not a list of settings._

## Actors

_This page is a browser of its own, not a list of settings._

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
