# Companion map audit

Inspected [the fork](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS) at
`89231f5a9e21ac3a9abd08d7f5b762b7ec2452ab`. The legacy entry point in the README runs
`tools/compendium-patcher/Compendium-Patcher.cmd`. Its PowerShell script unpacks the player's
ZGW 1.0.8 portable executable, checks and patches the files listed by the payload, rebuilds
`resources/app.asar` and installs the patched Electron app. Its parent page, entry links, stock
terrain WebP files and chest data depend on that app. The separate map pack builder
`lib/build_markers.py` opens that archive even with a complete vanilla RomFS.
Neither path is a suitable startup probe for the companion.

The editable code below is in `tools/compendium-patcher/payload/files/dist/map-app/assets/complete-map.js`.
The companion keeps Leaflet 1.9.4 (BSD), the world axes and the stock coordinate transform.
It supplies its own controls in the browser window. Only the player's local files supply map art,
placement records and English labels. No third-party tiles, marker lists or game icons ship.
The companion uses vector circles. The patcher remains separate for existing users.

| Interaction | Existing code and input | Vanilla behavior and verification |
| --- | --- | --- |
| Open, pan and zoom | Shared. init, STOCK_CRS, toLatLng and Leaflet. Stock tiles are coupled to Electron. | Open with no running game, pan across a seam, zoom around a selected position. |
| Change layer | Shared. setLayer and hasTile use the selected tile pack. | Check MainField backgrounds against independent placement records before claiming alignment. |
| Filter | Shared. renderFiltersTab reads categories from the marker pack. | Select a category and compare the markers and results. |
| Search and select | Shared. renderSearchResultsOnly, flyToMarker and renderDetailCard depend on external data. | Use the local LocationArea instance ID and MSBT label. Test equal labels with different IDs. |
| Entry links in both directions | Shared. `#/map?id=<ID>` in page-map.js. | Place and chest IDs open their entry; see Entry links below. External wiki links are not offered. |
| Manual completion and migration | Shared. persistUserState and applyLoadedState use browser storage and parent messages. | Legacy state import and stable cross-source ID mapping remain unverified. Never probe old installs. |
| Saved progress | Shared. Each place carries a save track; map_places.state reads it from a consistent save or backup copy. | See Places and save tracks below. A missing flag stays unknown. |
| Live | Shared. handleLivePosMessage receives a parent message. The port writes live-position.json in runtime/ui/menu.cpp. | Opt in separately. Missing and stale data must leave browsing usable. |
| Hero Path | Shared. The slot's footprint.sav, read by api_map.hero_path. | Drawn per layer, broken after warps. See Hero Path below. |
| Chests and other places | Shared. The player's map units and tables, map_places.scan. | See Places and save tracks below. |
| Interiors | Shared. The temple scenes and floor pictures, map_temples. | Their own layer, one floor at a time. See Dungeon floors below. |
| Optional source | Shared. api_map.Layered over the player's chosen ZGW romfs folder. | An overlay; see Optional ZGW data below. |

## Vanilla tile inventory

The clean 1.2.1 dump contains these files under UI/Map/MainField. The two numbers in
the grid address cover 12 columns by 10 rows. Suffixes select alternate images of the same
cell. For example, at column 4 and row 3, FFF is obscured by a grid and TTT shows terrain.

| Prefix | Files including variants | Distinct cells at level 02 |
| --- | ---: | ---: |
| G | 2770 | 120 |
| S | 3080 | 120 |
| U | 600 | 120 |

The four Grid files are separate. A sampled G tile has widths 3000, 840, 300, 135 and 27
at levels 00 through 04. Coverage counts alone do not prove registration or version compatibility.

Levels 00, 01 and 02 each have all 360 cells, with the same T/F and A/B naming. Level 02 is 8x8 ASTC, as is
level 01 (840 pixels); level 00 (3000 pixels) is 12x12 ASTC. The page's zoom 2 shows level 02 whole, zooms 3 and
4 cut level 01 in 2 x 2 and 4 x 4, and zoom 5 cuts level 00 in 8 x 8 (375 pixels a tile, shown at 250); zoom 6
enlarges zoom 5 (api_map.ZOOMS). Level 02 is read when the map opens. Levels 01 and 00 are read when a tile asks
for them: about 1 MB a cell at level 00. Their RomFS index entries are part of the fingerprint, and a RomFS
whose files changed since the map opened serves no more of them (Atlas._pixels). The first tile of a level 00
cell takes about 0.3 s to decode on the test machine; the other 63 come from the same decode.

Place names come from the same LocationArea places, tiered by kind (labelZoom in page-map.js). Region names
(MapRegion_*, MapArea_* in the messages) have no position of their own. RSDB/Location gives every row a
DependenceLocationHash, which the MapRegion/MapArea rows share with the named places of their region (roughly a
Skyview tower region). api_map.regions groups the LocationArea places by that hash, per layer, and puts the
region's name at the median of its places: the MapRegion name when the group has one, else its single MapArea
name (on the Depths the `_Underground` one). A surface group with two area names is split in two: a
SpotSmallWater area (Necluda Sea) takes the southern half, otherwise each place goes to the name sharing more
words with it. Groups under 15 places are skipped. 1.2.1 and 1.4.3 each give 17 surface and 8 Depths names.
Ecosystem/FieldMapArea/*.beco holds an area grid whose numbers are not tied to names and is not used.

## First vanilla checkpoint

On Windows the private setup-kit test ran the bundled Python 3.14 and Clang against both the 1.2.1
and 1.4.3 RomFS. Each yielded 360 validated level 02 images and 1,585 named positions. The English
message packs identify themselves as 121 and 142 respectively. The label reports the pack revision.
Two variant decodes agreed with independently rendered references to one byte level per color channel.

The position in a 300-pixel cell is 0.3 times the remainder of (x + 6000, z + 5000) modulo 1000.
On 1.2.1, the visual check accepts a town label within 25 pixels of its settlement center because
the label and the center of the buildings are different inputs.

| Surface landmark | Expected from placement, pixels in cell | Approximate visual center |
| --- | --- | --- |
| Lookout Landing | 224, 270 | 223, 270 |
| Rito Village | 114, 60 | 116, 52 |
| Goron City | 197, 168 | 197, 161 |

The Helium browser check started without a map folder, retried with the private vanilla folder via
the picker response, searched Lookout Landing and selected the city. The copied save changed its
detail from unknown to visited. Great Sky Island and Stakijat Lightroot opened on separate layers.
A Python audit hook observed zero legacy app or third-party map probes. The native picker was simulated.
The file and import checks do not replace a clean-machine OS trace.

The browser left the live request absent until **Follow live position** was selected, renewed it
while selected and removed it on deselection or navigation. In a separate Windows 1.2.1 gameplay
check with ZGW active and a copied profile, the game ignored malformed, expired and future requests.
With the permanent feed disabled, renewing for 7.5 seconds produced four position updates. Writes
stopped after expiry, resumed on reattachment and stopped again on explicit release. With the
permanent feed enabled, writes continued after release. Another game ran during part of the check,
so these runs verify behavior only.

## Sky and Depths

The three layers share one transform: the pixel in a 300-pixel cell is 0.3 times the remainder of
(x + 6000, z + 5000) modulo 1000, with z pointing south. The Sky and Depths art is checked against
LocationArea positions the same way as the Surface. Three or more widely separated places per layer,
not on one line, land on their structure in the level 02 art of 1.2.1 and of 1.4.3 (identical positions
and tiles in both). Tolerance: 5 pixels (17 units), measured on 3x crops with the expected point marked.

| Sky landmark | Position (x, z) | Cell | Expected pixel | Observed |
| --- | --- | --- | --- | --- |
| Ganos Shrine | -3370, -467 | 2, 4 | 189, 159 | on the shrine at the east tip of its island, within 2 px |
| Gikaku Shrine | 4506, -2166 | 10, 2 | 151, 250 | on the island west of the Sky Mine, within 2 px |
| Joku-usin Shrine | 1075, 3348 | 7, 8 | 22, 104 | centre of the round shrine shape in the Thunderhead Isles, within 1 px |

| Depths landmark | Position (x, z) | Cell | Expected pixel | Observed |
| --- | --- | --- | --- | --- |
| Corvash Canyon Mine | -3337, -2329 | 2, 2 | 198, 201 | on the mine's dark disc, within 2 px |
| Desert Coliseum | -4313, 3850 | 1, 8 | 205, 254 | centre of the ring of pillars, within 3 px |
| Lone Island Coliseum | 4563, 3604 | 10, 8 | 168, 181 | centre of the coliseum disc, within 1 px |

`tests/companion_map_test.py` (real input) decodes the art under seven points (the Sky three, Corvash, Gerudo and Daval Canyon Mines and Lone Island Coliseum) and requires
island or structure colour; with z flipped all seven land on cloud or bare floor. Some labels are anchors
beside their structure rather than its centre: Lomei Depths Labyrinth sits about 18 pixels south of the
building. Such labels were not used as alignment points.

Sky membership comes from the game's ground heights (UI/Map/HeightMap, 100 by 100 heights per cell).
A place is on the Sky when its category is SkyArchipelago or it is at least 200 units above the highest
ground within 80 units. On both versions the highest Surface place is 151 above the ground (Tabantha
Great Bridge) and the lowest Sky place 280 (Ukoojisi Shrine). The earlier rule, height 800 or more,
put Taunhiy, Ukoojisi and Joku-u Shrines on the Surface and Sitsum Shrine (on Death Mountain) on the Sky;
the Sky art confirms the new result for all four. Where no height data exists the old rule remains.

## Map art variants

Each level 02 file is named `<layer>_<col>-<row>_02[_<T/F letters>][_<A/B letters>]`. The T/F letters
are one per Skyview tower region crossing the cell: F draws the unrevealed grid for that region, T the
terrain. RSDB/Location gives each place a parent tower region, so a later step can reveal by the save.
The companion always uses the fully revealed files.

The A/B letters mark a story state. B is the region before its quest and A after it: G_08-04 B has the
Zora sludge in the river, S_02-01 B the Rito blizzard, G_01-08 B no Lightning Temple. 26 cells have both
(the same 26 on 1.2.1 and 1.4.3). S_05-06 and S_09-04 also hold single-letter files that are transparent
overlays beside full two-letter images; the companion uses the deepest set of letters.

The game picks the letters per save. `UI/RelatedLocationListArray2` in the Bootup pack lists, for each column
and row, the Skyview towers that reveal the cell and the flags it depends on (`DependFlag` with
`DependTargetLayer` Ground or Sky). A Ground flag gives the Surface and the Sky image a letter, a Sky flag only
the Sky image, the Ground flags' letters first; a set flag gives A (1.2.1 `f_7000b63474` appends the letters,
`f_7000f60cf0` builds the name). The table names 7 flags for 8 Surface and 18 Sky cells, exactly the lettered
files: SageOfWind_CumulonimbusDel (the Rito blizzard), SageOfZora_IsAfter_TouchSecretStone_Exp (the sludge),
SageOfGerudo_IsAfter_DungeonFind_Exp (the Lightning Temple), RitoBridgeRepair_FinishRepair,
Connect_FirstIsland_DrawWater, FirstSkyIslandReturns_OnDisplayHiddenIsland and
GotoFironeZonauRemains_ZonauRemains_AppearsSkyIsland. Three are BoolExps, evaluated like the quests'
prerequisites (map_catalog.flag_value). The table was confirmed against the game's own cell list read from a
running 1.2.1 build. On copies of a 1.2.1 save the Zora flag is set and the Rito blizzard is not; the slot saved
inside the Lightning Temple has that temple found.

**Map as the chosen save shows it** is the default: the page asks for tiles with one letter per flag from the
chosen save (`story=save:` + letters), and the after-map while no save is chosen. **Map after the regional
quests** and **Map before** apply one letter to every cell. The choice is stored in `map-prefs.json` in the
companion state folder, not in the game profile.

## Hero Path

Each slot's `footprint.sav` uses the progress.sav layout: an int write head (hash 149471811) and a uint[]
of 153600 points (hash 636271612), oldest first. A point packs |z| in bits 31-20 with its sign in bit 19,
|x| in bits 18-6 with its sign in bit 5, the layer in bits 4-3, a warp flag in bit 2 and a death flag
in bit 1, in whole world units. Checked on copies of a 1.2.1 save (13076 points) and of 1.4.3 saves in
both save layouts (12409 to 12509 points):

- Layer 0 is the Sky, 1 the Surface, 2 the Depths. Every save starts with layer 0 at Great Sky Island.
  In the 1.2.1 save each early Sky run begins within 11 units of a Skyview Tower and each Depths run at
  a chasm (Hyrule Castle Chasm, Naydra Snowfield Chasm). In a 1.4.3 save 5 of 7 Depths runs start within
  7 units of a chasm and 28 of 58 Sky runs within 30 units of a tower; the rest begin at other entrances.
- The warp flag marks the last point before fast travel: every one of the 67 jumps over 600 units in the
  1.2.1 save follows a warp point. The companion breaks the line there.
- How a full buffer wraps is inferred, not seen: the companion reads the points after the head first.

**Hero Path** draws the selected slot's path on the selected layer, with a dot at the newest point. A slot
without footprint.sav reports that it has no Hero Path. Deaths are drawn as red crosses and listed.

Playback treats the points as evenly spaced, about 6 seconds of play each: 153,600 points fill the old map's
256 hours, and a 1.2.1 test save's 13,076 points (21.8 hours at 6 seconds) sit close to its recorded play time,
21.1 hours (the uint at hash 0xe573f564). The head interpolates
between two points of one layer and never across a warp. The slot's save position is PlayerStatus.SavePos (a
vec3), placed by the place rule, below -120 in the Depths.

## Places and save tracks

`map_places.scan` reads the MainField and MinusField map units (the grid units, Sky, Cave, DeepHole,
LargeDungeon and Castle) once per actor hash, plus LocationArea, RecycleBox, HiddenKorok, GameDataList and
RSDB/PouchActorInfo. It ports the romfs part of our own builder for the old map
(tools/compendium-patcher/lib/build_markers.py, extract_map_data) without its Zelda Dungeon matching. On
1.2.1 it finds 1347 chests (by contents: Armor, Sage's Will, Old Map, Yiga Schematic, Unique
Weapon, Treasure Chest), 800 hidden Koroks and 100 Korok friends, 147 bubbulfrogs, 81 Hudson signs, 12 Dragon's Tears, 12
stone tablets, 12 schema stones, 30 device dispensers, the four Great Fairies and Malanya, 249 overworld bosses
(those with an IsDefeatBossEnemy flag in GameDataList), 34 Lynels, 170 cooking pots and 8 cherry trees.

The landmarks besides, each named after the nearest LocationArea place (shops left out, a town preferred for a
Goddess statue, the temple for its boss):

| Category | Actors | 1.2.1 |
| --- | --- | --- |
| Goddess Statue | TwnObj_GoddesStatue_A_02 in towns, the three spring statues, TwnObj_SuperGoddesStatue_A_01 | 15 |
| Gloom Spawn | MiasmaSwarm | 47 |
| Koltin Balloon | Npc_NushiShop | 8 |
| Dungeon Boss | Enemy_DungeonBoss_<tribe> once per temple, and the _Underground Depths rematches | 5 + 12 (tracked) |
| Other Travel Gate | DgnObj_WarpPoint_Zonau_A_02/03/05/06, FieldObj_WarpPoint_A_01, Obj_ZonauContainer_WarpPoint | 13 |
| Zonai Elevator | Obj_Zonau_DeepElevator_* | 8 |
| Minigame | Npc_MiniGame_*, Npc_*_Minigame and the mine carts (*_MiniGame) | 7 |
| Unique Weapon | a chest weapon in no other chest of the map units, not placed loose nor carried by an enemy | 11 |
| Zonaite Deposit | Obj_Mineral_D_01 grouped into 300-unit cells | 743 cells of 5437 |
| Tech Lab, Bargainer Statue | LocationArea HatenoLabo, AncientLabo, SmallDemonStatue, DemonStatue_NN | 2, 7 |

The named places come from LocationArea, one marker per spot of each place, except that a town, stable or
temple marks only its first spot (Gerudo Town has three spots, the Lightning Temple nine). The two Mini Stables
(HorseStableBranchOffice_*) count as stables. The Forge and Smithing Constructs (SmeltShopGolem_*, ForgeShopGolem)
and the Crystal Refineries (BatteryExchangeShop_*) count among Other Shops. Each of the 36 chasms has a second
marker on the Depths straight below it, at the Depths ground height (UI/Map/HeightMap/U_*), where the fall lands.

The old map's Ascend Point and Large Zonaite Deposit came from Zelda Dungeon's lists; the game has no such
actors, so the companion shows Zonai elevators and every deposit instead. The final battle's _Uncleared boss
copies are left out. In all, 1.2.1 and 1.4.3 each have 3865 places. The scan takes about
eight seconds and is cached in `map-cache/` under a key of the map fingerprint
and the index entries of the files it reads.

Every place carries a track, `[rule, flag]`, evaluated by `map_places.state` against the chosen slot's
progress.sav:

| Places | Flag | Done when |
| --- | --- | --- |
| Shrines | DungeonState.<location> | Clear; Open or Enter is "found" |
| Lightroots | ArrivalPointState.<location> | Open |
| Skyview Towers | IsOpenCannon.<location> | not 0 |
| Other named places | IsVisitLocation.<location> | not 0 |
| Chests, Hudson signs | the actor hash in the bool64key list | listed |
| Armor chests | as chests, or IsGet.<armor> | either |
| Koroks / Korok friends | IsAppearKorok.<id> / KorokCarryProgress.<id> | not 0 / Clear |
| Bosses, bubbulfrogs | IsDefeatBossEnemy.<hash>, IsGetCaveMasterMedal.<cave> | not 0 |
| Old maps, schematics, schema stones | IsFindTreasureMap.<target>, ReadyMadeAutoBuilderDraft.<draft>.IsOwned | not 0 |
| Dragon's Tears, Great Fairies, tablets, dispensers | Complete_<tear>, IsAppear_<fairy>, <tablet>_Generation, RecycleBoxData.<id>.IsVisit | not 0 |
| Temple bosses | Step_<quest> of the temple's main quest (SageOfWind, SageOfFire, SageOfZora, SageOfGerudo, SageOfSoul) | Complete |
| Depths boss rematches | IsDefeatBossEnemy.<hash> | not 0 |

The bool64key entry 0xa3db7114 holds the offset of a list of u64 actor hashes that ends at the first 0: on a
1.2.1 test save 503 entries, of which 74 match the save's opened chests and fixed signs. Lynels, cooking pots,
cherry trees and the other landmarks of the table above have no flag and are only marked by hand: candidate
names (IsMeetNushiShop and the like) hashed against GameDataList matched nothing for Koltin, statues, Gloom
spawns, gates, elevators or minigames.

## Quests, outfits and objects

`map_catalog` ports our own `extract_quests` and `extract_outfits` (tools/compendium-patcher) and the old map's
save reader, without the Zelda Dungeon and ZGW wiki matching. Quests are the RSDB/Challenge rows listed in the
adventure log (253 on 1.2.1: 23 main, 60 side adventures, 31 shrine quests, 139 side quests) with their
ChallengeMsg texts and step destinations. The save's enum Step_<quest> is NotReady (locked), Ready (can start),
Complete, or the hash of the current step's name. Whether a Ready quest can start is its DependFlagName: a
GameDataList Bool, or a BoolExp program (0 bool, 10 sub-expression, 1 or 12 then 2 enum equal or later, 3 and,
4 or, 5 not) evaluated with three-valued logic. Quest destinations carry no field; below -120 they are Depths.

Outfits: 135 armor pieces in 52 sets on 1.2.1, with upgrade ranks (ArmorNextRankActor), each upgrade's
EnhancementMaterial, the ShopParam goods of the NPCs and Bargainer statues the map units place, and the armor
chests. The save gives IsGet.<armor> per rank, the carried pieces (Pouch.Armor.Content.Name, a str64[]) and the
pouch materials (Pouch.Material.Content.Name and StockNum). Set names are our own English labels by SeriesName.

Objects: every placement of an actor with a PictureBook name, 42,970 on 1.2.1 over 333 entries. Their layer
comes from the nearest height sample (`Ground.at`) instead of the highest ground around, which would take
seconds. All three are built with the places and kept in the same cache file.

## Dungeon floors

`UI/Map/LargeDungeon/LargeDungeon<name>_data.byml` lists each temple's floors (FloorNumber, Hidden and Opened
textures) and an outline (Type 1). The temple interiors are scenes of their own, `Banc/LargeDungeon/LargeDungeon<scene>_
{Static,Dynamic}`, in their own coordinates: none of their actors is in the MainField units, so their chests were
missing from the world map. The UI's Electric is the scene Thunder; the Spirit Temple has a table but no pictures.

The floor pictures are 3000-pixel ASTC 4x4 squares (format 0x2d06, `map_tiles.picture`) centred on the scene's origin
at 6 pixels a unit, 500 units across. Measured: the Wind Temple's hatch at (9, 9) with its six gears falls on the
drawn hatch, the Fire Temple's boss on the centre of its arena, and the chests of the Water and Lightning Temples in
their rooms. The `_L` pictures are the same drawings at 2100 pixels.

The scene's `LargeDungeonFloorArea` boxes say which floor a place is on, as the game uses them to pick the floor it
shows: centre, yaw, half extents in Scale and FloorNumber (0 when absent). Half extents with the yaw as written
hold the most actors (913 of 1099 in the Wind Temple, against 580 with the yaw reversed and 259 as full sizes).
`map_temples.floor_of` takes the smallest box holding a place and the nearest box when none does.

From these scenes the scan takes the chests (with contents and save tracking, as on the world map) and the locks the
sages open (`DgnObj_<tribe>SwitchBlock_A_01`: five in the Wind and Fire Temples, four in the Water and Lightning
Temples), as layer T with their temple and floor; the bosses and travel gates are on the world map already. The
Hyrule Castle scene repeats 4 of its 21 chests in MainField at one shared offset; those copies are dropped. A castle
chest adds the Royal Guard's Sword to the unique weapons (11). **Temples** beside the layer switch shows one floor
over the faint outline, with a temple picker and floor buttons that count what is not done on each floor; a temple's
place on the world map has **Floor map**. The world's categories do not filter a floor: it shows all of its places.

In the game a temple's scene is loaded into the world around its exterior (`Banc/{MainField,MinusField}/LargeDungeon/`,
whose `GameDataForLoadLargeDungeon` actor sets InLargeDungeon<temple>), turned and moved, and the player's position stays
in world coordinates. `map_temples.placement` finds the turn and move: the scene's LocationArea and the world's both list
the temple's markers under LargeDungeon<scene>, and its travel gate (`DgnObj_WarpPoint_*` named LargeDungeon<scene>)
stands in both with its rotation. Every pair of markers matched to an equally distant world pair, and the gate, proposes
a placement; the one that puts the most markers on a world marker (within 2 units) wins, the gate on a tie. A scene
with no such placement but at least three chests repeated in MainField at one offset (Hyrule Castle) is placed
unturned at that offset (map_places.place_temples).

| Temple | Turn | Move | Markers that agree |
| --- | --- | --- | --- |
| Wind | 45° | (-2859.5, 1485.4, -3005.5) | 3, all on one vertical line: the gate fixes the turn; the ship then runs north-south as on the Sky map |
| Fire | 45° | (1348.8, -618.0, -2822.8) | 2, and the gate gives the same |
| Water | 160° | (3382.4, 1827.4, -732.2) | 3; the gate's position agrees, its model is turned 180° |
| Lightning | 90° | (-4538.6, 28.7, 3611.6) | 8 of 9; the seven GerudoPyramidDungeon spots agree too |
| Hyrule Castle | 0° | (-214.0, 214.8, -1021.4) | its one marker does not match its world copy; the move is the shared offset of the 4 chests MainField repeats, and the castle chests fall inside its floor boxes |

The same on 1.2.1 and 1.4.3. A save on the Lightning Temple's entrance floor (world -4523.4, 134.49, 3615.49) maps to
its 1F and onto the drawn entrance room; another slot's save maps onto the drawn 5F walkway.

/api/map/places returns each temple's placement and floor boxes with the places (`temples`), and the page maps a world
position into a temple and floor with them (page-map.js `templeAt`). The live position and the save position show on
the floor that holds them, and following the layer follows Link onto the temple's floor map and out again. Hero's Path
points carry no height, so they cannot be given a floor and stay on the world map.

## Entry links

Every place has a stable ID: `<field>/<category>/<instance>` for named places, `<field>/TBox/<actor
hash>` for chests (`LargeDungeon/TBox/<hash>` inside a temple) and `<field>/<kind>/<actor hash or table key>` for the
other scanned places, the same on
1.2.1 and 1.4.3. **Link to this place** gives `#/map?id=<ID>`. Opening it
selects that entry and its layer; a link to a scanned place waits for the scan. A link to a mod-only chest
(`ZGW/...`) on the vanilla map says the place comes from ZGW and loads nothing. A link that resolves to
nothing says the place is unavailable. A selection survives a change of source when its ID exists in
the new data; otherwise the panel says it is not on this map. Two places with the same name keep separate
IDs (test_same_label_keeps_two_ids).

The old patcher's external wiki links opened ZGW's own pages. The companion offers no external link: the
map stays self-contained (the user's decision of 2026-12-16).

## Optional ZGW data

ZGW is read only from a folder the player chooses (**Add ZGW from its romfs folder…**) and only after that
choice: never searched for, never taken from the install's mods folder. A fresh profile builds vanilla
only (test_source_choice_is_explicit_and_failures_keep_the_map). The companion lays the chosen folder's
`Mals/` and `Banc/` over the vanilla RomFS; nothing else in the mod is read.

The choice can also be the mod folder around the romfs folder, or a TKMM `.tkcl` (**Add ZGW from its .tkcl file
(TKMM)…**), or a folder holding one ZGW `.tkcl` (api_map.zgw_overlay). The companion cannot read a `.tkcl` itself:
it takes the archive's prepared merge, `build-cache/mods-prepared/<id>/romfs`, whose `prepare.stamp` names the
archive at its current size (installer/core/modparts.py Merge). That folder holds ZGW's `Banc/` files and its messages
merged onto the game's, which is the same overlay. The stored choice is the `.tkcl`, so an update merged by the
setup is found again; an archive not merged yet, or merged for another language, is refused with what to do. Folder
names match in any case, and typed paths take `~` and Wine drive paths (api_map.player_path). Tests:
ZgwSourceTest and PickTest in tests/companion_map_test.py.

Measured on ZGW's 1.2.1 and 1.4.3 files the result is an overlay, not a replacement. It replaces 218 map
units, the English messages and GameDataList. It adds 159 chests, renames the contents of 41 chests and
one place (Link's House becomes Zelda's House). No place or chest moves or disappears, and LocationArea is
unchanged. Shared records keep their vanilla IDs. A chest found only in a ZGW unit is `ZGW/<vanilla-style
ID>` and is labelled **Added by ZGW**. The names come from ZGW's messages while it is on.

A successful explicit choice is stored in `map-source.json` (`zgw`, plus `zgw_folder` for the list) and
honoured at the next start. **Vanilla map data** switches back and keeps the folder for **Vanilla + ZGW**.
The fingerprint, and so the tile and chest caches, include the mod files' content. A ZGW pack whose
English messages differ from the game's revision (a 1.2.1 ZGW on a 1.4.3 RomFS) is refused with the two
revisions named. Like a missing or unreadable folder, it leaves the working map and the stored choice,
and offers **Open vanilla map** for the session.

Map tiles, places and visit flags come from vanilla in both modes. Marks on mod-only chests stay stored
by their `ZGW/` IDs while vanilla is shown and return with **Vanilla + ZGW**.

## Marks and the old map's progress

**Mark as done** and **Mark as not done** set the player's own mark on a place or chest; **Clear my mark**
removes it. A mark wins over the save's visit flag, and **Hide done places** hides marked-done and visited
entries (a selected place stays shown). Marks live in `map-marks.json` and the display choices (story,
chests, hide done, Hero Path) in `map-prefs.json`, both in the companion's state folder. `map-prefs.json`
holds only what the player chose.

The old ZGW-based map (`tools/compendium-patcher`) keeps its state in `map-progress.json` beside its own
settings (`%APPDATA%\<its app name>\`), the same object it stores in browser storage under
`zgw-complete-map:state:v1`. **Import old map progress…** reads that file, or an export of the browser
storage holding the key, only after the player picks it: nothing is searched for. The import:

- keeps the original file unchanged under `map-legacy/<sha256>.json`;
- maps `hideCompleted` to **Hide done places**, a chest category in `enabledCats` to **Treasure chests** and
  `heroKeepVisible` to **Hero Path**, only where the player has not chosen here yet;
- takes every `manual` mark as pending and resolves it against the open map: `zgw:<actor hash hex>` to the
  chest with that hash, `rom:loc:<location>` to the one place with that location name. The old map
  numbered repeated location names in its own order, so those (174 of 1319 names on 1.2.1) stay pending,
  as do Zelda Dungeon markers, quests and other kinds this map lacks. A mark the player set here wins.
- counts only after `map-marks.json` and `map-prefs.json` read back as written; importing the same file
  again changes nothing, and another file adds only IDs not yet seen.

The old map's links still open: `#/map?chest=<hash>`, `?marker=<ID>`, `?layer=surface|sky|depths` and the
view `?x=&y=&z=`. Live and window-capture settings have no counterpart and stay in the kept copy. The old
patcher is untouched and keeps working (PLAN-companion section 7 item 4).

Checked with test_old_map_import and on a copy of a real 1.0.8 map edition's `map-progress.json` with
marks added: the ZGW chest and Kakariko resolved, the Zelda Dungeon marker stayed pending, a second
import changed nothing.

## Side by side with the old map

The old map's category counts (its 1.0.8 map edition, vanilla, read from its own category list) set against the
companion's on the 1.2.1 romfs, layer by layer, Hyrule Castle's interior left out. 33 of its 53 categories match.
The others:

| Category | Old | Companion | Why |
| --- | --- | --- | --- |
| ZGW Custom Chest | 159 | with **Vanilla + ZGW** | read from the player's ZGW folder |
| Main Quest, Side Adventure, Shrine Quest, Side Quest | 252 | Quests panel | quests are listed, not placed |
| Large Zonaite Deposit, Ascend Point | 98, 16 | Zonaite Deposit 743, Zonai Elevator 8 | Zelda Dungeon lists; the game's actors instead |
| Village | 18 | 10 | the game's towns (City); Kara Kara Bazaar, Yiga Clan Hideout, YunoboCo HQ and five more are Discovered Locations |
| General Store | 29 | 18 | the same 18 shopkeepers; the old map also filed the Forge Constructs here |
| Other Shops | 20 | 16 | Dye and Jewelry shops, Forge and Smithing Constructs, Crystal Refineries; the old map added Zelda Dungeon's restaurants, rentals and races |
| Discovered Location | 354 | 887 | every named LocationArea spot; the old map took Zelda Dungeon's list |
| Treasure Chest, Unique Weapon | 1161, 6 | 1167, 10 | a weapon found in one chest only counts as unique |
| Goddess Statue, Gloom Spawn, Minigame, Other Travel Gate, Dungeon Boss, Tech Lab | 18, 49, 16, 2, 12, 1 | 15, 47, 7, 13, 17, 2 | the actors in the table under Places and save tracks |

Checked with `test_real_vanilla` on 1.2.1 and 1.4.3.

## Open

The release checks and what they did not cover are in [map-release-checks.md](map-release-checks.md). The
map's tests pass on Linux with the 1.5.1 Linux release's Python, and the page served from that copy draws
the Surface and a temple floor; the Linux desktop app itself was not opened.
