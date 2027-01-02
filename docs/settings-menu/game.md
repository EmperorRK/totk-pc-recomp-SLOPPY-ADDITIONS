# Game tab

**F1** opens the menu. A row marked ↳ belongs to the setting above it and shows only while that one is on.

[← previous tab](graphics.md) · [All tabs](../settings-menu.md) · [next tab →](online.md)

## Quality of life

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| **Travel** | | | | |
| Quick fast travel | [`quick_travel`](../settings.md#quick_travel) | on/off | 0 | Quick fast travel: the animations before and after a fast travel's load play about five times shorter, so Link leaves and arrives in about a second each instead of about five. |
| Travel to map stamps | [`map_travel`](../settings.md#map_travel) | on/off | 0 | Travel to map stamps: on the map, hold the left stick click (Left Ctrl) and press A on a stamp or pin to fast-travel there with the game's own warp; Link is set down on the ground below it (a sky island's top, the surface or the Depths floor, by the stamp's map layer). |
| Fog of war on the map | [`map_fog`](../settings.md#map_fog) | slider | 0 | Fog of war on the map: the parts of the Purah Pad's map you have never been near are shaded, also where a Skyview Tower has already revealed them; going there clears them. |
| ZGW chests on the map | [`map_zgw_chests`](../settings.md#map_zgw_chests) | on/off | 0 | ZGW chests on the map: while the Purah Pad's world map is open, a chest is drawn at each of ZGW's own chests the save has opened, on the layer the map shows. |
| Map hints | [`map_hints`](../settings.md#map_hints) | choice | off | Map hints: hold D-pad Down on the Purah Pad's map to see the places not found yet: fuzzy (a circle around each) or exact (a dot on it), with a count for the region under the cursor. |
| Koroks | [`map_hints_koroks`](../../totk.ini.example) | on/off | 1 | Map hints: hold D-pad Down on the Purah Pad's map to see the places not found yet: fuzzy (a circle around each) or exact (a dot on it), with a count for the region under the cursor. |
| Shrines | [`map_hints_shrines`](../../totk.ini.example) | on/off | 1 | Map hints: hold D-pad Down on the Purah Pad's map to see the places not found yet: fuzzy (a circle around each) or exact (a dot on it), with a count for the region under the cursor. |
| Caves and wells | [`map_hints_caves`](../../totk.ini.example) | on/off | 1 | Map hints: hold D-pad Down on the Purah Pad's map to see the places not found yet: fuzzy (a circle around each) or exact (a dot on it), with a count for the region under the cursor. |
| Mini-bosses | [`map_hints_bosses`](../../totk.ini.example) | on/off | 1 | Map hints: hold D-pad Down on the Purah Pad's map to see the places not found yet: fuzzy (a circle around each) or exact (a dot on it), with a count for the region under the cursor. |
| Chests | [`map_hints_chests`](../../totk.ini.example) | on/off | 0 | Map hints: hold D-pad Down on the Purah Pad's map to see the places not found yet: fuzzy (a circle around each) or exact (a dot on it), with a count for the region under the cursor. |
| Descend | [`descend`](../settings.md#descend) | on/off | 1 | Descend: while aiming Ascend, a click of the left stick aims down instead, through the roof, floor or ground under Link to the open space below it (Depths over a route down to the Depths). |
| Walking speed | [`walk_scale`](../../totk.ini.example) | slider | 0.51 | The keyboard's sticks are all or nothing, so the game only sees a full tilt from them; while this key is held the keyboard-driven stick values shrink and the keyboard can walk instead of run. |
| Mirrored world | [`mirror_world`](../settings.md#mirror_world) | on/off | 0 | Mirrored world: all of Hyrule left for right, with the map, the minimap and the marks over enemies and items. |
| **Building** | | | | |
| Unlimited Ultrahand parts | [`ultrahand_parts`](../../totk.ini.example) | on/off | 1 | Ultrahand part unlimited: keeps taking parts past 21 (the cap is 128). |
| More dropped items | [`more_dropped_items`](../../totk.ini.example) | on/off | 0 | More dropped items: up to 63 materials and 63 weapons, bows and shields you dropped stay on the ground, and up to 63 pieces of loot and 31 weapons from enemies. |
| Free Autobuild | [`free_autobuild`](../../totk.ini.example) | on/off | 0 | Free Autobuild: supplies missing blueprint parts with zero Zonaite cost, even when you have 0 Zonaite. |
| Normal colors on Autobuild parts | [`autobuild_normal_look`](../../totk.ini.example) | on/off | 0 | Normal colors on Autobuild parts: parts Autobuild makes from Zonaite show their own colors instead of green; the glue between them stays green. |
| Hide Ultrahand glue | [`glue_hide`](../../totk.ini.example) | on/off | 0 | Hide Ultrahand glue: the green glue between the parts of a build is not drawn; the parts hold and come apart as before. |
| Show glue while using Ultrahand | [`glue_in_ultrahand`](../../totk.ini.example) | on/off | 1 | Hide Ultrahand glue: the green glue between the parts of a build is not drawn; the parts hold and come apart as before. |
| Bigger dream home | [`dream_home`](../settings.md#dream_home) | on/off | 0 | Bigger dream home: the house in Tarrey Town holds 32 rooms instead of 15, and the shop there stocks 99 of most rooms. |
| **Menus** | | | | |
| Faster quick menus | [`fast_quick_menu`](../settings.md#fast_quick_menu) | on/off | 0 | Faster quick menus: the weapon, bow, shield and material menus open without their opening animation, and they and the ability wheel close as soon as the d-pad is let go, without waiting for the equip to finish, close to Breath of the Wild's speed. |
| Exit to Desktop in the game's menus | [`exit_buttons`](../settings.md#input) | on/off | 0 | Exit to Desktop in the game's own menus, 1.4.3 only. |
| Dialogue text speed | [`text_speed`](../../totk.ini.example) | choice | 1 | How fast the words appear when someone speaks: 1 = the game's own speed, 2 or 4 times as fast, or instant, which shows each page at once (pages are still turned with the button, and lines whose timing belongs to a scene keep it). |
| **Less clutter** | | | | |
| Skip the Blood Moon cutscene | [`skip_blood_moon`](../settings.md#skip_blood_moon) | on/off | 0 | Skip the Blood Moon cutscene: its movie ends right after it starts. |
| Sparkle on items | [`hide_item_sparkle`](../../totk.ini.example) | on/off | 0 | Hide item sparkle: the glint on items lying on the ground goes (1 = hidden); the items stay and can still be picked up. |
| Quest hint in speech bubbles | [`hide_dialogue_hint`](../../totk.ini.example) | on/off | 0 | Hide the red quest icon and its shadow in NPC speech bubbles. |

## Teleport

_This page's rows are actions or are built at run time, so there are no ini keys to list._

## Gear

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| **Weapons** | | | | |
| Room for 100 weapons, bows and shields | [`pouch_slots`](../settings.md#pouch_slots) | on/off | 0 | Room for 100 weapons, bows and shields: 80 more places for weapons and shields and 86 more for bows than the save has, up to 100 each. |
| Weapon durability | [`durability_mult`](../settings.md#durability_mult) | slider | 1 | Weapon durability: weapons, bows and shields wear out this many times slower (1 to 10; the menu slider moves in steps of 0.5) and still break. |
| Master Sword recharge | [`sword_recharge`](../settings.md#sword_recharge) | slider | 600 | Master Sword recharge: the seconds the Master Sword needs to get its energy back after it runs out (5 to 600; the menu slider moves in steps of 5, and takes any whole number typed). |
| Durability numbers | [`durability_numbers`](../settings.md#durability_numbers) | on/off | 0 | Durability numbers: while the weapon, bow or shield quick-select is open, the hovered item's remaining uses are drawn above the selection frame (hidden while the strip slides). |
| Auto-attach to arrows | [`auto_attach`](../settings.md#auto_attach) | on/off | 0 | Auto-attach to arrows: after a shot, the material last attached goes on the next arrow too, and again when the bow comes out. |
| Hide what is fused to weapons | [`fuse_hide_weapon`](../../totk.ini.example) | on/off | 0 | Hidden fuses: what is fused to the weapon or the shield Link carries is not drawn, so they keep their own look. |
| Hide what is fused to shields | [`fuse_hide_shield`](../../totk.ini.example) | on/off | 0 | Hidden fuses: what is fused to the weapon or the shield Link carries is not drawn, so they keep their own look. |
| **Armor look** | | | | |
| Show other armor | [`armor_look`](../settings.md#armor_look) | on/off | 0 | Armor look: Link shows the pieces picked in the menu (Gear > Armor look) for head, body and legs, and keeps the defense, effects and set bonus of the armor he wears. |
| **Armor** | | | | |
| Set bonus needs | [`full_set_bonus`](../settings.md#full_set_bonus) | choice | 0 | Set bonus needs: how far each of the three pieces of a series must be upgraded for its set bonus. |
| Armor sets | [`armor_sets`](../settings.md#armor_sets) | on/off | 0 | Armor sets: what Link wears (head, body, legs) is saved as one of up to 50 sets in the menu (Inventory+ > Armor). |

## Inventory

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| Inventory+ | [`inventory_plus`](../../totk.ini.example) | on/off | 1 | Inventory+ (menu page Inventory+): one switch over the inventory options below (inv_cam, durability_numbers, fast_quick_menu, mute_pouch_full_cue, full_set_bonus, armor_sets, armor_browser, armor_preview, armor_look, armor_delete). |
| Try on armor | [`armor_preview`](../settings.md#gameplay-and-inventory) | on/off | 0 | Try on armour: on the armour tab the inventory's Link shows the piece under the cursor of the game's grid before it is equipped (armor_browser does so by itself). |
| Layout | [`ui_layout`](../settings.md#gameplay-and-inventory) | choice |  | Layout of the game's own menus (game 1.2.1 and 1.4.3): the name of a preset, a file <name>.txt in the folder layouts of the save profile, that moves and resizes panels such as the inventory's item grid. |
| **Item camera** | | | | |
| Inventory camera | [`inv_cam`](../../totk.ini.example) | on/off | 0 | Inventory camera (game 1.2.1 and 1.4.3): frames the inventory's Link by the item under the cursor: the middle of the weapon, bow or shield he holds or carries, or the armour piece he has on in that slot, by its own size. |
| ↳ Show item after | [`inv_cam_hover_delay`](../../totk.ini.example) | slider | 10 | Seconds an item stays under the cursor before the camera shows it (0: only with X in Look mode). |
| ↳ Show items at once | [`inv_cam_auto`](../../totk.ini.example) | on/off | 0 | Show the item's shot as soon as the cursor reaches it, without the delay. |
| ↳ Camera glide time | [`inv_cam_transition_ms`](../../totk.ini.example) | slider | 350 | Time a change of shot takes, in milliseconds (0 cuts at once). |
| **Camera position per armor part** (closed until opened) | | | | |
| Head armor zoom | [`inv_cam_head_zoom`](../../totk.ini.example) | slider | 100 | Armour shots: zoom in percent (50 to 200, higher is closer) and how far above or below the middle of the piece the camera points, in centimetres (-40 to 40), for head, body and leg armour. |
| Head armor height | [`inv_cam_head_height`](../../totk.ini.example) | slider | 0 | Armour shots: zoom in percent (50 to 200, higher is closer) and how far above or below the middle of the piece the camera points, in centimetres (-40 to 40), for head, body and leg armour. |
| Body armor zoom | [`inv_cam_body_zoom`](../../totk.ini.example) | slider | 100 | Armour shots: zoom in percent (50 to 200, higher is closer) and how far above or below the middle of the piece the camera points, in centimetres (-40 to 40), for head, body and leg armour. |
| Body armor height | [`inv_cam_body_height`](../../totk.ini.example) | slider | 0 | Armour shots: zoom in percent (50 to 200, higher is closer) and how far above or below the middle of the piece the camera points, in centimetres (-40 to 40), for head, body and leg armour. |
| Leg armor zoom | [`inv_cam_legs_zoom`](../../totk.ini.example) | slider | 100 | Armour shots: zoom in percent (50 to 200, higher is closer) and how far above or below the middle of the piece the camera points, in centimetres (-40 to 40), for head, body and leg armour. |
| Leg armor height | [`inv_cam_legs_height`](../../totk.ini.example) | slider | 0 | Armour shots: zoom in percent (50 to 200, higher is closer) and how far above or below the middle of the piece the camera points, in centimetres (-40 to 40), for head, body and leg armour. |
| **Look of the inventory screens** | | | | |
| Inventory theme | [`inv_theme`](../settings.md#gameplay-and-inventory) | choice | default | The colors of the new inventory screens: default (the game's cream on dark green), light (dark text on near white), menu (follows menu_theme, your own menu_colors included) or custom, which takes three #RRGGBB colors from inv_colors: background, text, accent. |
| Background image | [`inv_bg`](../settings.md#gameplay-and-inventory) | choice | off | A picture of your own behind Link and the items on those screens: the name of a PNG, JPG, BMP or TGA file in the backgrounds folder next to totk.exe, or off. |
| ↳ Fade the picture | [`inv_bg_fade`](../settings.md#gameplay-and-inventory) | slider | 60 | A picture of your own behind Link and the items on those screens: the name of a PNG, JPG, BMP or TGA file in the backgrounds folder next to totk.exe, or off. |
| **Find armor** | | | | |
| New inventory screens | [`armor_browser`](../settings.md#gameplay-and-inventory) | on/off | 0 | The new inventory screens: turns the Armor tab into a fitting room where Link stands in the middle and wears what you flip to (piece by piece or as whole outfits, with a search for names and effects), and gives weapons, bows, shields, materials, food, Zonai devices, key items and System matching full-screen layouts with 3D item previews and in-place holding. |
| Allow removing armor | [`armor_delete`](../settings.md#gameplay-and-inventory) | on/off | 0 | Removing armor: each piece in the menu's armor list (armor_browser) gets a Remove choice, which takes this one copy out of the inventory for good after a second press. |

## Outfits

_This page's rows are actions or are built at run time, so there are no ini keys to list._

## Achievements

_This page's rows are actions or are built at run time, so there are no ini keys to list._

## HUD

| Row | ini key | Control | Default | What it does | GPU cost |
|---|---|---|---|---|---|
| **On screen** | | | | | |
| Dynamic HUD | [`dynamic_hud`](../../totk.ini.example) | on/off | 0 | Dynamic HUD (1 = on): the hearts, the minimap, the quick menu icons and the corner's clock, weather, temperature, noise meter and sensor fade out after dynamic_hud_delay seconds (1 to 60) in which nothing happened. |  |
| ↳ Fade out after | [`dynamic_hud_delay`](../../totk.ini.example) | slider | 5 | Dynamic HUD (1 = on): the hearts, the minimap, the quick menu icons and the corner's clock, weather, temperature, noise meter and sensor fade out after dynamic_hud_delay seconds (1 to 60) in which nothing happened. |  |
| Hearts | [`hud_hide_hearts`](../../totk.ini.example) | on/off | 0 | Hide the heart gauge in the top-left corner. |  |
| Minimap | [`hud_hide_minimap`](../../totk.ini.example) | on/off | 0 | Hide the minimap. |  |
| Clock | [`hud_hide_clock`](../../totk.ini.example) | on/off | 0 | Hide the clock (time of day) in the bottom-right corner. |  |
| Weather | [`hud_hide_weather`](../../totk.ini.example) | on/off | 0 | Hide the weather forecast icons next to the clock. |  |
| Temperature gauge | [`hud_hide_temperature`](../../totk.ini.example) | on/off | 0 | Hide the temperature gauge. |  |
| Noise meter | [`hud_hide_noise`](../../totk.ini.example) | on/off | 0 | Hide the noise meter, the gauge of how much noise Link makes. |  |
| Sensor | [`hud_hide_sensor`](../../totk.ini.example) | on/off | 0 | Hide the Purah Pad sensor icon and its pulse. |  |
| Gear icons | [`hud_hide_gear`](../../totk.ini.example) | on/off | 0 | Hide the d-pad weapon, shield and material icons in the top-left corner. |  |
| Power icon | [`hud_hide_ability`](../../totk.ini.example) | on/off | 0 | Hide the current ability (power) icon by the L button in the top-left corner. |  |
| **Extra readouts** | | | | | |
| Enemy health | [`enemy_health`](../../totk.ini.example) | choice | 0 | Enemy health on the screen, above every enemy near Link: 0 off, bar, number or both. |  |
| ↳ Enemy health distance | [`enemy_health_range`](../../totk.ini.example) | slider | 40 | Enemy health on the screen, above every enemy near Link: 0 off, bar, number or both. |  |
| Damage per second | [`damage_meter`](../settings.md#damage_meter) | on/off | 0 | Damage per second: in a fight, how much health the enemies near Link lose per second, with the total and the last hit. |  |
| Health bar | [`health_bar`](../settings.md#health_bar) | choice | 0 | Health bar: Link's exact health always at the left of the screen: 0 off, bar, number or both. |  |
| Stamina bar | [`stamina_bar`](../settings.md#stamina_bar) | choice | 0 | Stamina bar: Link's stamina always at the left of the screen: 0 off, bar, number or both. |  |
| Durability always visible | [`durability_hud`](../settings.md#durability_hud) | on/off | 0 | Durability always visible: the uses left on the weapon, bow and shield Link carries, on the screen all the time. |  |
| Actor watcher | [`actor_watcher`](../settings.md#actor_watcher) | on/off | 0 | Actor watcher (menu page Game, Actors): a live list of every actor the game has loaded, with a search, a type filter and sorting by name, distance, type or health. |  |
| **Popups** | | | | | |
| Rupees | [`hide_rupee_popup`](../../totk.ini.example) | on/off | 0 | 1 = the rupee counter does not pop up in the top-right corner when your rupees change. |  |
| Poes | [`hide_poe_popup`](../../totk.ini.example) | on/off | 0 | 1 = the Poe counter does not pop up in the top-right corner when your Poes change, as for rupees. |  |
| Picked up items | [`hud_hide_pickup`](../../totk.ini.example) | on/off | 0 | Hide the item name and picture shown after a pickup. |  |
| Item counter | [`hud_hide_counter`](../../totk.ini.example) | on/off | 0 | Hide the top-right counter for everything: rupees, Poes, Korok seeds, keys, points and minigame scores, also in shops. |  |
| **Layout** | | | | | |
| HUD width | [`hud_width`](../settings.md#hud_width) | choice | 16:9 keeps the HUD on the middle one of three. Exclusive fullscreen always has one monitor. Changes while | Monitors the borderless window (fullscreen = 1) covers, on Windows: one (the default), the monitor the game is on; all; or their numbers, such as 1,2. | GPU cost: none — constrains HUD width on ultrawide screens without changing 3D rendering. |

## Saves

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| Quick save and load | [`quicksave`](../settings.md#quicksave) | on/off | 0 | Quick save and quick load, 1.4.3 only. |
| Save commit backups | [`save_backups`](../../totk.ini.example) | slider | 3 | Automatic save commit backups kept in <profile>/save-backup/ (1 to 50; default 3). |
| Save boot snapshots | [`save_boot_backups`](../../totk.ini.example) | slider | 10 | Automatic boot save snapshots kept in <profile>/save-backup/ (0 to 50; default 10, 0 turns them off). |
| Retain manual saves | [`save_manual_history`](../../totk.ini.example) | on/off | 0 | Retain every unique manual save in a -manual-history archive beside the save folder, separate from rotating autosaves. |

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
