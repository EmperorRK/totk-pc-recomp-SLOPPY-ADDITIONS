"""Vanilla map. Open only an install's RomFS or a folder the player chose explicitly."""
import functools
import itertools
import hashlib
import json
import math
import os
import re
import struct
import sys
import tempfile
import shutil
import threading
import time
from pathlib import Path

from . import manager, map_catalog, map_formats as formats, map_places, map_temples, map_tiles, paths, profiles, save_profiles, saves
from .api_saves import current_profile
from .server import Raw, route

# Map tiles: one image per 1000-unit cell, 12 columns (x + 6000) by 10 rows (z + 5000), at three levels of detail:
# 02 has 300 pixels per cell, 01 has 840 and 00 has 3000. The T/F letters say
# whether each Skyview tower region crossing the cell is revealed; only fully revealed (all T, or none) files match.
# Trailing _A/_B letters are story states of the cell: B shows the region before its quest (the Zora sludge in
# G_08-04, the Rito blizzard in S_02-01, no Lightning Temple in G_01-08), A after it. Two Sky cells also hold
# transparent single-letter overlays next to the full two-letter images, so the deepest set of letters is the base.
# The game picks the letters per save (1.2.1 f_7000b63474 appends them): UI/RelatedLocationListArray2 in the Bootup
# pack lists, for each column then row, the flags a cell depends on (DependFlag) and the layer they apply to
# (DependTargetLayer). A Ground flag gives the Surface and the Sky image one letter each, a Sky flag only the Sky
# image; the Sky's letters are the Ground flags' then the Sky flags'. A set flag gives A, a clear one B.
TILE = re.compile(r'UI/Map/MainField/([GSU])_(\d\d)-(\d\d)_(0[0-2])(?:_T+)?((?:_[AB])*)\.bntx\.zs')
# Leaflet zoom of the map page -> (level, edge in pixels). At zoom 2 one cell is one 250-pixel tile, and each zoom
# step splits a tile in four: zoom 3 and 4 cut the 840-pixel images in 2 x 2 and 4 x 4, zoom 5 the 3000-pixel ones
# in 8 x 8 (375 pixels a tile). The page scales each one to 250 pixels.
ZOOMS = {2: ('02', 300), 3: ('01', 840), 4: ('01', 840), 5: ('00', 3000)}
LAYERS = {'G': 'Surface', 'S': 'Sky', 'U': 'Depths'}
STORIES = {'after': 'A', 'before': 'B'}
STORY_TABLE = ('Pack/Bootup.', '.pack.zs',
               'UI/RelatedLocationListArray2/RelatedLocationListArray2.game__ui__RelatedLocationListArray2.bgyml')
# Places at least this far above the highest ground within REACH units sit on a sky island. On the 1.2.1 and 1.4.3
# data the highest surface place is 151 above it (Tabantha Great Bridge) and the lowest sky place 280 (Ukoojisi Shrine).
SKY_ABOVE, REACH = 200, 80
SKY_STAY = 40       # Link stays in the Sky until he is this far below that line (Atlas.layer_at)


class Ground:
    """UI/Map/HeightMap/<layer>_<col>-<row>.bhtmp: four u32 (100, 100, 0, 0), then 100 x 100 rows of (height, valid)
    floats, one sample every 10 units of the cell. Chasms and holes have valid = 0. G is the Surface, U the Depths."""

    def __init__(self, rf, layer='G'):
        self.rf, self.layer, self.cells = rf, layer, {}

    def cell(self, col, row):
        if (col, row) not in self.cells:
            path = f'UI/Map/HeightMap/{self.layer}_{col:02}-{row:02}.bhtmp.zs'
            values = None
            if path in self.rf.files:
                data = self.rf.read(path)
                if struct.unpack_from('<2I', data) != (100, 100) or len(data) != 16 + 100 * 100 * 8:
                    raise ValueError('Unexpected map height data.')
                values = struct.unpack_from('<20000f', data, 16)
            self.cells[col, row] = values
        return self.cells[col, row]

    def at(self, x, z):
        """The ground height at (x, z) from the nearest sample, or None where there is none (a chasm, no data)."""
        i, j = int((x + 6000) // 10), int((z + 5000) // 10)
        values = 0 <= i < 1200 and 0 <= j < 1000 and self.cell(i // 100, j // 100)
        k = (j % 100 * 100 + i % 100) * 2
        return values[k] if values and values[k + 1] else None

    def highest(self, x, z):
        """Highest valid ground within REACH of (x, z), or None without height data there."""
        ci, cj, step = int((x + 6000) // 10), int((z + 5000) // 10), REACH // 10
        best = None
        for j in range(cj - step, cj + step + 1):
            for i in range(ci - step, ci + step + 1):
                values = 0 <= i < 1200 and 0 <= j < 1000 and self.cell(i // 100, j // 100)
                if values:
                    k = (j % 100 * 100 + i % 100) * 2
                    if values[k + 1] and (best is None or values[k] > best):
                        best = values[k]
        return best


def layer_of(field, category, x, y, z, ground):
    if field == 'MinusField':
        return 'U'
    if category == 'SkyArchipelago':
        return 'S'
    floor = ground(x, z)
    # Without height data fall back to the height every sky island clears.
    return 'S' if (y - floor >= SKY_ABOVE if floor is not None else y >= 800) else 'G'


# The map page's category of each LocationArea kind (the categories of the old ZGW map, web/map-icons.js). Kinds not
# listed are named places without a marker of their own: Discovered Location.
CATEGORIES = {'Shrine': 'Shrine of Light', 'Tower': 'Skyview Tower', 'CheckPoint': 'Lightroot', 'City': 'Village',
              'Stable': 'Stable', 'Dungeon': 'Dungeon', 'CaveEntranceNormal': 'Cave', 'CaveEntranceSpecial': 'Cave',
              'CaveEntranceWell': 'Well', 'ShopArmor': 'Armor Shop', 'ShopGeneral': 'General Store', 'ShopInn': 'Inn',
              'ShopDye': 'Other Shops', 'ShopJewelry': 'Other Shops'}
# Places of a kind of their own among the spots of LocationArea, by location name: the two Ancient Tech Labs, the
# Bargainer statues (the Cliff and Plains Bargainer Statue areas name the land around two of them, not a statue), the
# two Mini Stables (HorseStableBranchOffice_*), and the shops that are spots: the Forge and Smithing Constructs
# (SmeltShopGolem_*, ForgeShopGolem) and the Crystal Refineries (BatteryExchangeShop_*).
NAMED = {'HatenoLabo': 'Tech Lab', 'AncientLabo': 'Tech Lab', 'SmallDemonStatue': 'Bargainer Statue'}
NAMED_KINDS = ((re.compile(r'DemonStatue_\d+'), 'Bargainer Statue'), (re.compile(r'HorseStableBranchOffice_\w+'), 'Stable'),
               (re.compile(r'(SmeltShopGolem|BatteryExchangeShop)_\d+|ForgeShopGolem'), 'Other Shops'))
# A town, stable or temple whose area has several spots is one place: its first spot marks it.
ONE_SPOT = ('City', 'Stable', 'Dungeon')
# How a save says a place is done (map_places.state): a shrine is cleared, a lightroot lit, a tower unlocked; every
# other named place is visited.
TRACKS = {'Shrine': ('shrine', 'DungeonState'), 'CheckPoint': ('open', 'ArrivalPointState'), 'Tower': ('nz', 'IsOpenCannon')}


def locations(rf, messages, ground=None):
    """Named places of LocationArea. Each Surface chasm also gets a Depths marker straight below it, on the Depths
    ground (UI/Map/HeightMap/U_*), where the fall through it lands."""
    ground = ground or Ground(rf).highest
    depths = Ground(rf, 'U').highest
    labels = {}
    for name in ('Location', 'Dungeon'):
        labels.update(formats.msbt(messages[f'LocationMsg/{name}.msbt']))
    found = {}
    for field in ('MainField', 'MinusField'):
        areas = formats.byml(rf.read(f'Banc/{field}/LocationArea/{field}.locationarea.byml.zs'))
        for category, entries in areas.items():
            for e in entries:
                name = e['LocationName'].rsplit('/', 1)[-1].split('.')[0]
                if not labels.get(name):
                    continue
                special = NAMED.get(name) or next((cat for kind, cat in NAMED_KINDS if kind.fullmatch(name)), None)
                for n, (uid, (x, y, z)) in enumerate(zip(e['InstanceID'], e['Trans'], strict=True)):
                    if (special or category in ONE_SPOT) and n:
                        continue   # one marker per place; a second spot marks the same one
                    if not all(math.isfinite(v) for v in (x, y, z)):
                        raise ValueError('Invalid map coordinates.')
                    layer = layer_of(field, category, x, y, z, ground)
                    key = f'{field}/{category}/{uid}'
                    rule, flag = TRACKS.get(category, ('nz', 'IsVisitLocation'))
                    cat = CATEGORIES.get(category, 'Discovered Location')
                    if category == 'CaveEntranceSpecial' or category.startswith('CaveEntrance') and name.startswith('DeepHole'):
                        cat = 'Chasm'
                    cat = special or cat
                    found[key] = dict(id=key, name=labels[name], kind=category, layer=layer, location=name, cat=cat,
                                      track=[rule, f'{flag}.{name}'], x=round(x, 2), y=round(y, 2), z=round(z, 2))
                    if cat == 'Chasm' and layer == 'G' and (below := depths(x, z)) is not None:
                        found[key + '/Depths'] = dict(found[key], id=key + '/Depths', layer='U', y=round(below, 2))
    if not found:
        raise ValueError('The map has no named locations.')
    return sorted(found.values(), key=lambda p: (p['name'], p['id']))


# Region names for the overview. The messages name the regions (MapRegion_*) and their areas (MapArea_*), and
# RSDB/Location gives every location a DependenceLocationHash shared by a region, its areas and the named places
# in it, but no region has a position. So each group of named places is labelled at its median: with its region's
# name, or its one area's name. On the Surface a group of two areas is split in two by distance: a sea area (RSDB
# category SpotSmallWater) takes the lower half, otherwise each half takes the area whose name shares the most words
# with the names of the places in it (Tabantha Frontier holds Tabantha Bridge Stable). The Depths take only whole
# groups: their halves do not follow the Surface's.
REGION_MIN_PLACES = 15     # smaller groups are single landmarks with a dependence of their own


def _median(values):
    values = sorted(values)
    return values[len(values) // 2]


def _words(text):
    return {w for w in re.findall(r'\w+', text.lower()) if len(w) >= 4}


def _split(points):
    """Two groups by distance (two-means, seeded by the two farthest points along the wider axis)."""
    axis = 0 if (max(p[0] for p in points) - min(p[0] for p in points) >= max(p[1] for p in points) - min(p[1] for p in points)) else 1
    centres = [min(points, key=lambda p: p[axis]), max(points, key=lambda p: p[axis])]
    for _ in range(12):
        halves = ([], [])
        for p in points:
            halves[0 if math.dist(p[:2], centres[0][:2]) <= math.dist(p[:2], centres[1][:2]) else 1].append(p)
        if not halves[0] or not halves[1]:
            return None
        centres = [(sum(p[0] for p in h) / len(h), sum(p[1] for p in h) / len(h)) for h in halves]
    return halves


def regions(rf, messages):
    """[{name, x, z, layer}] region labels for the Surface and the Depths."""
    labels = formats.msbt(messages['LocationMsg/Location.msbt'])
    hits = rf.find('RSDB/Location.', '.byml.zs')
    if not hits:
        return []
    dep, named, water = {}, {}, set()
    for row in formats.byml(rf.read(hits[-1])) or []:
        name = row['__RowId'].rsplit('/', 1)[-1].split('.')[0]
        if row.get('DependenceLocationHash'):
            dep[name] = row['DependenceLocationHash']
        if name.startswith(('MapRegion_', 'MapArea_')) and row.get('DependenceLocationHash'):
            named.setdefault(row['DependenceLocationHash'], []).append(name)
        if row.get('Category') == 'SpotSmallWater':
            water.add(name)
    out = []
    for field, layer, suffix in (('MainField', 'G', ''), ('MinusField', 'U', '_Underground')):
        areas = formats.byml(rf.read(f'Banc/{field}/LocationArea/{field}.locationarea.byml.zs')) or {}
        groups = {}
        for rows in areas.values():
            for row in rows or []:
                name = row['LocationName'].rsplit('/', 1)[-1].split('.')[0]
                for x, y, z in (row.get('Trans') or [])[:1]:
                    if dep.get(name) and labels.get(name) and (field == 'MinusField' or y < 800) and math.isfinite(x + z):
                        groups.setdefault(dep[name], []).append((x, z, labels[name], y))
        for h, points in groups.items():
            if len(points) < REGION_MIN_PLACES:
                continue
            def title(stem):
                return labels.get(stem + suffix) or labels.get(stem)
            names = named.get(h, [])
            region = next((title(n) for n in sorted(names) if n.startswith('MapRegion_') and not n.endswith(('_Sky', '_Underground'))), None)
            stems = sorted(n for n in names if n.startswith('MapArea_') and not n.endswith(('_Sky', '_Underground')) and title(n))
            parts = [title(n) for n in stems]
            if region or len(parts) == 1:
                out.append(dict(name=region or parts[0], x=round(_median(p[0] for p in points)),
                                z=round(_median(p[1] for p in points)), layer=layer))
            elif len(parts) == 2 and layer == 'G' and (halves := _split(points)):
                if (stems[0] in water) != (stems[1] in water):
                    low = 0 if _median(p[3] for p in halves[0]) < _median(p[3] for p in halves[1]) else 1
                    sea = 0 if stems[0] in water else 1
                    first, second = (parts[sea], parts[1 - sea]) if low == 0 else (parts[1 - sea], parts[sea])
                else:
                    score = lambda a, b: (sum(len(_words(a) & _words(p[2])) for p in halves[0]) +
                                          sum(len(_words(b) & _words(p[2])) for p in halves[1]))
                    if score(*parts) == score(parts[1], parts[0]):
                        continue                   # the names do not tell the halves apart
                    first, second = parts if score(*parts) > score(parts[1], parts[0]) else parts[::-1]
                for name, half in zip((first, second), halves):
                    out.append(dict(name=name, x=round(_median(p[0] for p in half)), z=round(_median(p[1] for p in half)), layer=layer))
    return sorted(out, key=lambda r: (r['layer'], r['name']))


PLACES_FORMAT = 11  # 3: every place of map_places.scan with its save track; 4: quests and outfits; 5: objects;
                    # 6: Goddess statues, Gloom spawn, Koltin, temple bosses, gates, elevators, minigames, Zonaite;
                    # 7: temple boss tracks; 8: temple chests and locks;
                    # 9: temple placements and floor boxes; 10: the castle placed by its repeated chests;
                    # 11: armor pieces that are made from another, a quest's reward or a prize


# The optional ZGW source: the player's own ZGW romfs folder laid over the vanilla RomFS. Measured on ZGW's 1.2.1
# files it is an overlay: it replaces 218 map units, the English messages and GameDataList, and adds 159 chests,
# renames the contents of 41 and one place (Link's House); no place or chest moves or disappears, and LocationArea
# is untouched. Shared records keep their vanilla IDs; chests only ZGW places carry a ZGW/ prefix.
OVERLAY = ('Mals/', 'Banc/')


def overlay_dirs(folder):
    """The Mals and Banc folders directly in folder, by their RomFS names. Linux file systems tell case apart, and
    unpacked or hand-copied mods there can carry mals/ or BANC/; the game's RomFS names are Mals/ and Banc/."""
    found = {}
    try:
        children = list(Path(folder).iterdir())
    except OSError:
        return found
    for child in children:
        for top in OVERLAY:
            if child.name.lower() == top[:-1].lower() and child.is_dir() and top not in found:
                found[top] = child
    return found


def player_path(text):
    """A path as the player typed, pasted or picked it: quotes and a file:// prefix dropped, ~ expanded, and off
    Windows a Wine or Proton drive path (Z:\\home\\me\\mods, C:\\users\\...) turned into the Linux path it
    names: Z: is the root, other drives the Wine prefix's drive_<letter> folder ($WINEPREFIX, else ~/.wine)."""
    text = str(text).strip().strip('"\'')
    if text.startswith('file://'):
        from urllib.parse import unquote
        text = unquote(text[len('file://'):])
        if os.name == 'nt' and re.match(r'^/[A-Za-z]:', text):
            text = text[1:]
    m = re.match(r'^([A-Za-z]):[\\/](.*)$', text)
    if m and os.name != 'nt':
        rest = m.group(2).replace('\\', '/')
        drive = m.group(1).lower()
        if drive == 'z':
            text = '/' + rest
        else:
            prefix = Path(os.environ.get('WINEPREFIX') or Path.home() / '.wine')
            text = str(prefix / f'drive_{drive}' / rest)
    return Path(os.path.expanduser(text))


# ZGW as TKMM packs it: one .tkcl file, with no loose romfs folder anywhere. The setup merges each .tkcl alone onto
# the game into build-cache/mods-prepared/<id>/romfs (installer/merge.py, installer/core/modparts.py Merge), which holds
# ZGW's Banc map units and its messages merged onto the game's: the same overlay a loose ZGW romfs folder gives.
ZGW_NAMES = ('zgw', 'zelda gone wild', 'zelda-gone-wild', 'zelda_gone_wild')


def prepared_romfs(tkcl, install=None):
    """The prepared merge of a .tkcl archive: the newest build-cache/mods-prepared/<id> whose prepare.stamp names this
    archive at its current size, in the given install or the one whose mods folder holds the archive."""
    tkcl = Path(tkcl)
    roots = []
    if tkcl.parent.name.lower() == 'mods':
        roots.append(tkcl.parent.parent)
    if install:
        roots.append(Path(install))
    size = str(tkcl.stat().st_size)
    best = None
    for root in roots:
        for stamp in (root / 'build-cache' / 'mods-prepared').glob('*/prepare.stamp'):
            try:
                fields = dict(line.split('=', 1) for line in stamp.read_text(encoding='utf-8').splitlines() if '=' in line)
            except (OSError, ValueError):
                continue
            if fields.get('archive') != tkcl.name or fields.get('size') != size:
                continue
            when = stamp.stat().st_mtime_ns
            if best is None or when > best[0]:
                best = (when, stamp.parent / 'romfs', fields.get('locale', 'USen'))
    if best is None:
        raise ValueError(f'TOTK: Unbound has not merged {tkcl.name} yet. Put it in the mods folder of your TOTK: Unbound '
                         'install, run TOTK: Unbound Setup once so it merges the mod, then choose it again.')
    romfs, locale = best[1], best[2]
    mals = overlay_dirs(romfs).get('Mals/')
    if not mals or not any(f.name.startswith('USen.Product.') for f in mals.iterdir()):
        raise ValueError(f'The merged {tkcl.name} has no English messages (it was merged for {locale}). The map reads '
                         'ZGW in English: set the game language to English, run TOTK: Unbound Setup once, then choose '
                         'it again.')
    return romfs


def zgw_overlay(choice, install=None):
    """The folder whose Mals/ and Banc/ hold ZGW's files, from what the player chose: the ZGW romfs folder itself,
    the mod folder around it (romfs, RomFS or romfslite, as the game finds a folder mod), a ZGW .tkcl, or a folder
    holding one (the install's mods folder). Raises ValueError with what to choose instead."""
    from .. import merge
    path = player_path(choice)
    if path.is_file():
        if path.suffix.lower() == '.tkcl':
            return prepared_romfs(path, install)
        raise ValueError('Choose the ZGW mod\'s romfs folder or its .tkcl file.')
    if not path.is_dir():
        raise ValueError(f'{path} does not exist.')
    if overlay_dirs(path):
        return path
    inner = merge.resolve_folder_romfs(path)
    if inner is None:
        inner = next((c for c in sorted(path.iterdir()) if c.is_dir() and c.name.lower() in ('romfs', 'romfslite')), None)
    if inner is not None and overlay_dirs(inner):
        return inner
    archives = sorted(c for c in path.iterdir() if c.is_file() and c.suffix.lower() == '.tkcl'
                      and any(n in c.stem.lower() for n in ZGW_NAMES))
    if len(archives) == 1:
        return prepared_romfs(archives[0], install)
    if len(archives) > 1:
        raise ValueError('This folder has several ZGW .tkcl files. Choose the one you play with.')
    raise ValueError('This folder has no ZGW map files (Mals/ and Banc/). Choose the romfs folder inside the ZGW '
                     'mod, or its .tkcl file if TKMM packed it.')


class Layered(formats.Romfs):
    """The vanilla RomFS with a mod's loose Mals and Banc files over it; only these two folders are looked at."""

    def __init__(self, folder, mod):
        super().__init__(folder)
        self.mod = Path(mod)
        self.base = dict(self.files)
        self.modded = {}
        for top, base in overlay_dirs(self.mod).items():
            for path in sorted(base.rglob('*')):
                if path.is_file():
                    rel = top + path.relative_to(base).as_posix()
                    st = path.stat()
                    self.modded[rel] = path
                    self.files[rel] = ('mod', st.st_size, st.st_mtime_ns)
        if not any(p.startswith('Mals/USen.Product.') for p in self.modded):
            raise ValueError('This folder has no English ZGW messages (Mals/USen.Product.*.sarc.zs). '
                             'Choose the romfs folder inside the ZGW mod.')

    def read(self, path):
        mod = self.modded.get(path)
        if mod is None:
            return super().read(path)
        raw = mod.read_bytes()
        return self.decompress_bytes(raw, path) if path.endswith('.zs') else raw

    def raw(self, path):
        offset, length = self.base[path]
        self._fp.seek(offset)
        return self._fp.read(length)

    def read_vanilla(self, path):
        return super().read(path) if path in self.base else None


def places(rf, messages, ground=None, shops=None, objects=None, temples=None):
    """Chests, koroks, bosses and the other places of the map units (map_places.scan). The 43,000 compendium
    placements (objects) take their layer from the single nearest height sample instead of the highest ground around."""
    heights = Ground(rf)
    ground = ground or heights.highest

    def layer(field, kind, x, y, z):
        return layer_of(field, kind, x, y, z, heights.at if kind == 'Object' else ground)
    return map_places.scan(rf, messages, layer, shops=shops, objects=objects, temples_out=temples)


def object_list(messages, objects):
    """[{actor, name, group, points}] for the Objects tab, by name."""
    book = formats.msbt(messages['ActorMsg/PictureBook.msbt']) if 'ActorMsg/PictureBook.msbt' in messages else {}
    groups = {'Animal': 'Creatures', 'Enemy': 'Monsters', 'Item': 'Materials', 'Weapon': 'Equipment'}
    return sorted(({'actor': a, 'name': book.get(a + '_Name') or a, 'group': groups.get(a.split('_')[0], 'Other'),
                    'points': pts} for a, pts in objects.items()), key=lambda o: (o['name'], o['actor']))


# Quest destinations carry no field: below this height they are in the Depths (the Depths floor lies far lower, the
# surface's deepest ground a little above it; the old map used the same line).
DEPTHS_BELOW = -120


def catalog(rf, messages, found, shops, ground=None):
    """The quest log and the outfits (map_catalog) of the open map."""
    ground = ground or Ground(rf).highest
    layer = lambda x, y, z: 'U' if y < DEPTHS_BELOW else layer_of('MainField', 'Quest', x, y, z, ground)
    return {'quests': map_catalog.quests(rf, messages, layer),
            'outfits': map_catalog.outfits(rf, messages, found, shops)}


# footprint.sav, the Hero Path: the progress.sav layout (saves.Progress) with an int write head (HERO_HEAD), a uint[]
# of 153600 points (HERO_POINTS), oldest first. Each point: bit 31-20 |z|, 19 z < 0, 18-6 |x|, 5 x < 0, 4-3 layer
# (0 Sky, 1 Surface, 2 Depths), 2 warp (the last point before fast travel: all 67 jumps over 600 units in a
# 1.2.1 save follow one), 1 death, in whole world units. The layer codes were matched on 1.2.1 and
# 1.4.3 saves: every Sky run begins within a few units of a Skyview Tower and every Depths run at a chasm.
HERO_HEAD, HERO_POINTS = 149471811, 636271612
HERO_LAYERS = {0: 'S', 1: 'G', 2: 'U'}


def hero_path(data):
    """[[x, z, layer, warp, death], ...] oldest first; None when the file holds no readable path."""
    fp = saves.Progress(data)
    head = fp.get(HERO_HEAD)
    where = fp.index.get(HERO_POINTS)
    if not fp.known or head is None or not where or where[0] != 'uint[]':
        return None
    at = struct.unpack_from('<I', fp.data, where[1] + 4)[0]
    count = struct.unpack_from('<I', fp.data, at)[0]
    if count > 1 << 20 or at + 4 + count * 4 > len(fp.data) or not 0 <= head < count:
        raise ValueError('Damaged Hero Path.')
    words = struct.unpack_from(f'<{count}I', fp.data, at + 4)
    # A full buffer keeps writing at head: the points after it are older (inferred; no wrapped save was seen).
    order = list(range(head + 1, count)) + list(range(head + 1)) if any(words[head + 1:]) else range(head + 1)
    out = []
    for i in order:
        w = words[i]
        if not w or (w >> 3) & 3 not in HERO_LAYERS:
            continue
        out.append([-(w >> 6 & 0x1fff) if w >> 5 & 1 else w >> 6 & 0x1fff,
                    -(w >> 20) if w >> 19 & 1 else w >> 20, HERO_LAYERS[(w >> 3) & 3], w >> 2 & 1, w >> 1 & 1])
    return out


def story_cells(rf):
    """{'G/x/y' or 'S/x/y': [flag, ...]}: the flags that choose each cell's letters, in the order of the letters."""
    prefix, suffix, name = STORY_TABLE
    packs = rf.find(prefix, suffix)
    if not packs:
        return {}
    table = formats.byml(formats.sarc(rf.read(packs[-1]))[name])
    out = {}
    for x, column in enumerate(table['RelatedLocationListArray2']):
        for y, cell in enumerate(column.get('LocationListArray') or []):
            deps = cell.get('DependFlagSet') or []
            ground = [d['DependFlag'] for d in deps if d.get('DependTargetLayer') == 'Ground']
            sky = [d['DependFlag'] for d in deps if d.get('DependTargetLayer') == 'Sky']
            if ground:
                out[f'G/{x}/{y}'] = ground
            if ground or sky:
                out[f'S/{x}/{y}'] = ground + sky
    return out


def tile_variants(paths, level):
    """{layer/col/row: {letters: path}} of the cells with story letters, one fully revealed image each."""
    cells = {}
    for path in paths:
        m = TILE.fullmatch(path)
        if m and m.group(4) == level and m.group(5):
            layer, x, y, _, letters = m.groups()
            cells.setdefault(f'{layer}/{int(x)}/{int(y)}', {})[letters.replace('_', '')] = path
    return cells


def pick_tiles(paths, level='02'):
    """{story: {layer/col/row: path}} with one fully revealed image per cell and story at one level of detail."""
    cells = {}
    for path in paths:
        m = TILE.fullmatch(path)
        if m and m.group(4) == level:
            layer, x, y, _, letters = m.groups()
            cells.setdefault(f'{layer}/{int(x)}/{int(y)}', {})[letters.replace('_', '')] = path
    chosen = {story: {} for story in STORIES}
    for key, files in cells.items():
        depth = max(map(len, files))
        for story, letter in STORIES.items():
            path = files.get(letter * depth)
            if path is None:
                raise ValueError(f'The map tile set lacks a story state for {key}.')
            chosen[story][key] = path
    return chosen


class Atlas:
    def __init__(self, folder, zgw=None):
        self.folder, self.zgw = folder, zgw
        self.tiles = {story: {} for story in STORIES}
        with (Layered(folder, zgw) if zgw else formats.Romfs(folder)) as rf:
            versions = [p for p in rf.find('Mals/USen.Product.', '.sarc.zs') if not zgw or p in rf.base]
            if not versions:
                raise ValueError('The English location messages are missing.')
            # Language packs can retain an earlier revision than the installed game.
            version = versions[-1].split('.')[2]
            self.messages_path = versions[-1]
            source = ('vanilla',)
            if zgw:
                # The mod's messages must be the same pack revision as the game's, or names and flags mismatch.
                theirs = sorted(p for p in rf.modded if p.startswith('Mals/USen.Product.') and p.endswith('.sarc.zs'))
                if theirs[-1] != self.messages_path:
                    raise Mismatch(f'This ZGW folder has English pack {theirs[-1].split(".")[2]} and the game '
                                   f'RomFS has {version}. Use the ZGW release for this game version.')
                content = hashlib.sha256()
                for rel in sorted(rf.modded):
                    content.update(rel.encode() + b'\0' + rf.modded[rel].read_bytes())
                source = ('ZGW', content.hexdigest())
            messages = formats.sarc(rf.read(versions[-1]))
            markers = locations(rf, messages)
            try:
                region_labels = regions(rf, messages)
            except (KeyError, ValueError, TypeError, IndexError, AttributeError, struct.error):
                region_labels = []         # names on the overview are a nicety; the map opens without them
            try:
                temples = map_temples.temples(rf)
                titles = {m.get('location'): m.get('name') for m in markers}
                temple_view = [dict(id=t['id'], location=t['location'], name=titles.get(t['location']) or t['id'],
                                    floors=[dict(id=f['id'], number=f['number']) for f in t['floors']], outline=bool(t['outline']))
                               for t in temples.values()]
                # Floor 'Outline' is the whole temple's outline, drawn faintly under the chosen floor.
                self.floor_pictures = {(t['id'], f['id']): f"UI/Map/LargeDungeon/{f['picture']}.bntx.zs"
                                       for t in temples.values()
                                       for f in t['floors'] + [{'id': 'Outline', 'picture': t['outline']}] if f['picture']}
                pictures = [(p, rf.files[p]) for p in sorted(self.floor_pictures.values())]
            except (KeyError, ValueError, TypeError, IndexError, AttributeError, struct.error):
                temple_view, self.floor_pictures, pictures = [], {}, []   # the world map opens without the floors
            # The place list is built on request (seconds); its cache follows the index entries of the files it reads.
            units = sorted((p, rf.files[p]) for p in rf.files if map_places.UNITS.fullmatch(p) or
                           p.startswith(map_places.TABLES))
            digest = hashlib.sha256(repr((source, version, markers, region_labels, temple_view, pictures)).encode())
            # Freeze every chosen tile in memory before publishing a new map. A replacement
            # with the same game version cannot reuse the previous map's images.
            blocks = {}
            ui = rf.find('UI/Map/MainField/')
            for story, chosen in pick_tiles(ui).items():
                for key, path in sorted(chosen.items()):
                    if path not in blocks:
                        blocks[path] = map_tiles.texture(rf.read(path))
                        digest.update(path.encode())
                        digest.update(blocks[path])
                    self.tiles[story][key] = blocks[path]
            # The closer levels are read when a tile is asked for (about 1 MB a cell at level 00). Their index entries
            # join the fingerprint, and the RomFS files' size and time must still match at read time.
            self.fine = {level: pick_tiles(ui, level) for level in ('01', '00')}
            # Each lettered cell's other images (A and B mixed) are read when asked for, like the closer levels.
            self.variants = {level: tile_variants(ui, level) for level in ('02', '01', '00')}
            try:
                cells = story_cells(rf)
            except (KeyError, ValueError, TypeError, IndexError, AttributeError, struct.error):
                cells = {}                 # without the table the player picks the story state for the whole map
            # A cell follows the save only when it has an image for every letter combination of its flags.
            self.story = {k: v for k, v in cells.items() if k in self.variants['02'] and
                          all(''.join(c) in self.variants['02'][k] for c in itertools.product('AB', repeat=len(v)))}
            digest.update(repr(sorted(self.story.items())).encode())
            for level in sorted(self.fine):
                for path in sorted({p for chosen in self.fine[level].values() for p in chosen.values()}):
                    digest.update(f'{path}:{rf.files[path]}'.encode())
        self.stamp = stamp(folder)
        if set(self.tiles['after']) != {f'{layer}/{x}/{y}' for layer in LAYERS for x in range(12) for y in range(10)}:
            raise ValueError('The map needs all three MainField tile sets.')
        map_tiles.decoder()
        self.image = functools.lru_cache(maxsize=96)(lambda story, key: map_tiles.png(self.tiles[story][key]))
        self.cut = functools.lru_cache(maxsize=192)(self._cut)
        self.pixels = {'02': functools.lru_cache(maxsize=6)(self._pixels),
                       '01': functools.lru_cache(maxsize=12)(self._pixels),
                       '00': functools.lru_cache(maxsize=3)(self._pixels)}
        self.reading = threading.Lock()
        self.heights = {}           # the Surface height cells read for the live position (layer_at)
        self.floor = functools.lru_cache(maxsize=4)(self._floor)
        before = sorted(k for k in self.tiles['after'] if self.tiles['before'][k] is not self.tiles['after'][k])
        self.view = dict(version=version, fingerprint=digest.hexdigest(), markers=markers, regions=region_labels, temples=temple_view, layers=LAYERS,
                         stories=before, story_flags=sorted({f for v in self.story.values() for f in v}), source=source[0])
        self.story_logic = None
        # The place list's format version is part of the key, so a cache written by an older companion is rebuilt.
        self.places_key = hashlib.sha256(repr((PLACES_FORMAT, self.view['fingerprint'], units)).encode()).hexdigest()[:32]
        self.places = None
        self.temples = None
        self.book = None


    def _pixels(self, path, size):
        if stamp(self.folder) != self.stamp:
            raise ValueError('The RomFS changed since the map opened.')
        with formats.Romfs(self.folder) as rf:
            data = rf.read(path)
        return map_tiles.rgba(map_tiles.texture(data, size), size)

    def _floor(self, temple, floor):
        """PNG of one temple floor (map_temples), or None for a floor the map does not have."""
        path = self.floor_pictures.get((temple, floor))
        if not path:
            return None
        if stamp(self.folder) != self.stamp:
            raise ValueError('The RomFS changed since the map opened.')
        with (Layered(self.folder, self.zgw) if self.zgw else formats.Romfs(self.folder)) as rf:
            data = rf.read(path)
        with self.reading:
            pixels, edge = map_tiles.picture(data)
        return map_tiles.encode(pixels, edge, edge)

    def _cut(self, story, layer, zoom, x, y):
        level, size = ZOOMS[zoom]
        n = 1 << (zoom - 2)
        key = f'{layer}/{x // n}/{y // n}'
        if story in STORIES and level == '02':
            return self.image(story, key)
        path = self.fine[level][story][key] if story in STORIES else self.variants[level][key][story]
        with self.reading:   # one decode per image while the page asks for its tiles in parallel
            pixels = self.pixels[level](path, size)
        edge = size // n
        return map_tiles.encode(map_tiles.crop(pixels, size, x % n * edge, y % n * edge, edge), edge, edge)

    def tile(self, story, cell):
        """PNG of one page tile, cell 'layer/zoom/x/y', or None outside the map. story is 'after', 'before' or
        'save:' with one letter (A set, B clear) for each of view['story_flags'], as the chosen save has them."""
        m = re.fullmatch(r'([GSU])/(\d)/(\d{1,3})/(\d{1,3})', cell)
        if not m or int(m[2]) not in ZOOMS:
            return None
        layer, zoom, x, y = m[1], int(m[2]), int(m[3]), int(m[4])
        n = 1 << (zoom - 2)
        if x >= 12 * n or y >= 10 * n:
            return None
        if story.startswith('save:'):
            states = dict(zip(self.view['story_flags'], story[5:]))
            if len(story) - 5 != len(self.view['story_flags']) or set(story[5:]) - {'A', 'B'}:
                return None
            letters = ''.join(states[f] for f in self.story.get(f'{layer}/{x // n}/{y // n}', ()))
            story = 'after' if set(letters) <= {'A'} else 'before' if set(letters) == {'B'} else letters
        elif story not in STORIES:
            return None
        return self.cut(story, layer, zoom, x, y)

    def layer_at(self, x, y, z, before=None):
        """The layer of a moving position by the place rule. before is its last layer: leaving the Sky takes a lower
        height than entering it, so a glide at the line does not switch the map back and forth."""
        if y < DEPTHS_BELOW:
            return 'U'
        with self.reading:
            ground = Ground(None)
            ground.cells = self.heights
            cells = {(int((a + 6000) // 1000), int((b + 5000) // 1000))
                     for a in (x - REACH, x + REACH) for b in (z - REACH, z + REACH)}
            missing = {(i, j) for i, j in cells if 0 <= i < 12 and 0 <= j < 10} - self.heights.keys()
            if missing:
                if stamp(self.folder) != self.stamp:
                    raise ValueError('The RomFS changed since the map opened.')
                with formats.Romfs(self.folder) as rf:   # the height maps are vanilla files in either source
                    ground.rf = rf
                    for cell in missing:
                        ground.cell(*cell)
            return layer_of('MainField', 'Live', x, y + (SKY_STAY if before == 'S' else 0), z, ground.highest)

    def story_state(self, data):
        """{flag: True, False or None} of view['story_flags'] in a save's progress."""
        if self.story_logic is None:
            with (Layered(self.folder, self.zgw) if self.zgw else formats.Romfs(self.folder)) as rf:
                self.story_logic = map_catalog.flag_logic(rf, self.view['story_flags'])
        return {f: map_catalog.flag_value(data, self.story_logic, f) for f in self.view['story_flags']}


def stamp(folder):
    """Size and modification time of the RomFS files: a replaced RomFS no longer serves this map's tiles."""
    return tuple((st.st_size, st.st_mtime_ns) for st in (Path(folder, n).stat() for n in ('index.json', 'romfs.bin')))


class Mismatch(ValueError):
    pass


def _has_romfs(folder):
    return bool(folder) and (Path(folder) / 'index.json').is_file() and (Path(folder) / 'romfs.bin').is_file()


@route('POST', '/api/map/open')
def open_map(app, query, body):
    """Open the vanilla map, or vanilla with ZGW over it. ZGW is only ever read from a folder the player chose:
    body.zgw (a new choice), body.source 'zgw' (the folder chosen before) or a stored, earlier successful choice.
    body.source 'vanilla' opens vanilla; with remember false it leaves the stored ZGW choice alone while still saving
    a newly chosen or recovered RomFS folder. A failure keeps the previous map and the stored choice."""
    body = body or {}
    with app.lock:
        request = app.data['map_request'] = object()
    config = app.state / 'map-source.json'
    stored = paths.read_json(config) or {}
    chosen = str(player_path(body['folder'])) if body.get('folder') else None
    folder = chosen or stored.get('folder')
    stale_folder = not chosen and bool(folder) and not _has_romfs(folder)
    if (not folder or stale_folder) and app.install and _has_romfs(app.install / 'romfs'):
        folder = app.install / 'romfs'
    source = body.get('source')
    zgw = body.get('zgw') or (stored.get('zgw_folder') if source == 'zgw' else
                              None if source == 'vanilla' else stored.get('zgw'))
    if source == 'zgw' and not zgw:
        return 422, {'error': 'Choose the ZGW romfs folder first.'}
    if not _has_romfs(folder):
        return 422, {'error': 'Choose the vanilla romfs folder containing index.json and romfs.bin.'}
    overlay = None
    if zgw:
        # The stored choice is what the player picked (a folder or a .tkcl), so a re-merged .tkcl is found again.
        try:
            overlay = zgw_overlay(zgw, app.install)
        except (OSError, ValueError) as e:
            return 422, {'error': f'Cannot load ZGW from {zgw}. {e}', 'vanilla': True}
    try:
        candidate = Atlas(Path(folder), overlay)
    except Mismatch as e:
        return 422, {'error': str(e), 'vanilla': True}
    except (OSError, ValueError, KeyError, IndexError, TypeError, RuntimeError, struct.error, OverflowError, AttributeError) as e:
        if zgw:
            return 422, {'error': f'Cannot load ZGW from this folder. {e}', 'vanilla': True}
        return 422, {'error': f'Cannot load this vanilla RomFS. {e}'}
    with app.lock:
        if request is not app.data['map_request']:
            return 409, {'error': 'A newer map was requested.'}
        remember = body.get('remember', True)
        save_source = bool(body.get('zgw')) or (source in ('vanilla', 'zgw') and remember)
        if chosen or stale_folder or save_source:
            resolved_zgw = str(player_path(zgw).resolve()) if zgw else None
            used = resolved_zgw if (zgw or save_source) else stored.get('zgw')
            stored = {'folder': str(candidate.folder.resolve()), 'zgw': used,
                      'zgw_folder': resolved_zgw or stored.get('zgw_folder')}
            paths.write_json(config, stored)
        app.data['atlas'] = candidate
    return 200, dict(candidate.view, zgw_folder=stored.get('zgw_folder'))


@route('GET', '/api/map/tile')
def tile(app, query, body):
    atlas = app.data.get('atlas')
    if not atlas or query.get('v', [''])[0] != atlas.view['fingerprint']:
        return 404, {'error': 'Map tile unavailable.'}
    try:
        data = atlas.tile(query.get('story', ['after'])[0], query.get('cell', [''])[0])
    except (OSError, ValueError, KeyError, struct.error) as e:
        return 404, {'error': f'Map tile unavailable. {e}'}
    if data is None:
        return 404, {'error': 'Map tile unavailable.'}
    # The fingerprint in the address names this exact image, so the page may keep it while the map is open.
    return Raw(data=data, ctype='image/png', cache='private, max-age=3600')


@route('GET', '/api/map/temple')
def temple_floor(app, query, body):
    """The picture of one temple floor: temple the temple's scene, floor its floor (the open map's view lists both). The
    page's token is t."""
    atlas = app.data.get('atlas')
    if not atlas or query.get('v', [''])[0] != atlas.view['fingerprint']:
        return 404, {'error': 'Floor map unavailable.'}
    try:
        data = atlas.floor(query.get('temple', [''])[0], query.get('floor', [''])[0])
    except (OSError, ValueError, KeyError, struct.error) as e:
        return 404, {'error': f'Floor map unavailable. {e}'}
    if data is None:
        return 404, {'error': 'Floor map unavailable.'}
    return Raw(data=data, ctype='image/png', cache='private, max-age=3600')


PREFS = 'map-prefs.json'
# Display choices and their defaults. The file holds only what the player chose, so an import of the old map's
# preferences can fill in the rest without overwriting a newer choice.
# cats: the shown categories (None: the page's defaults); collapsed: the filter groups folded shut.
PREF_DEFAULTS = {'story': 'save', 'hide_done': False, 'chests': False, 'hero': False, 'labels': True, 'cats': None,
                 'collapsed': [], 'paths': True, 'size': 'normal', 'deaths': True}
SIZES = ('small', 'normal', 'large')
LIST_PREFS = {'cats', 'collapsed'}


def valid_pref(key, value):
    if key in LIST_PREFS:
        return (isinstance(value, list) and len(value) <= 200 and len(set(value)) == len(value)
                and all(isinstance(v, str) and 0 < len(v) <= 60 for v in value))
    if key == 'size':
        return value in SIZES
    # 'save': each cell as the chosen save has it (after the regional quests while no save is chosen).
    return (value in STORIES or value == 'save') if key == 'story' else type(value) is bool


def chosen_prefs(state):
    data = paths.read_json(state / PREFS) or {}
    return {k: v for k, v in data.items() if k in PREF_DEFAULTS and valid_pref(k, v)}


def read_prefs(state):
    return dict(PREF_DEFAULTS, **chosen_prefs(state))


@route('GET', '/api/map/prefs')
@route('POST', '/api/map/prefs')
def prefs(app, query, body):
    """Map display choices kept in the companion state folder, never in the game profile."""
    with app.lock:
        if body is not None:
            if not isinstance(body, dict) or not body or any(k not in PREF_DEFAULTS or not valid_pref(k, v)
                                                             for k, v in body.items()):
                return 400, {'error': 'Invalid map preference.'}
            paths.write_json(app.state / PREFS, dict(chosen_prefs(app.state), **body))
        return 200, read_prefs(app.state)


LAYER_NAMES = {'S': 'Sky', 'G': 'Surface', 'U': 'Depths'}      # as web/page-map.js MAP_LAYERS


def live_position(path, now):
    try:
        if not 0 <= now - path.stat().st_mtime <= 5:
            return None
        pos = paths.read_json(path)
        coords = {k: float(pos[k]) for k in ('x', 'y', 'z')}
        if all(math.isfinite(v) for v in coords.values()):
            return dict(coords, layer=pos.get('layer'))
    except (OSError, ValueError, TypeError, KeyError, OverflowError):
        pass
    return None


def live_layer(app, pos):
    """The name of the layer Link is on: the game's feed holds only his position. None while no map is open or its
    height data cannot be read; the page then keeps the layer it shows."""
    atlas = app.data.get('atlas')
    if not atlas:
        return None
    try:
        key = atlas.layer_at(pos['x'], pos['y'], pos['z'], app.data.get('live_layer'))
    except (OSError, ValueError, KeyError, struct.error):
        return None
    app.data['live_layer'] = key
    return LAYER_NAMES[key]


def live_paths():
    """Temporary feed and the game's persistent setting. Keep the legacy /tmp file read-only here."""
    if sys.platform == 'win32':
        base = os.environ.get('LOCALAPPDATA')
        if not base:
            raise OSError('LOCALAPPDATA is unavailable.')
        feed = Path(base) / 'TotK Recomp' / 'live-position.json'
        return feed, feed
    runtime = os.environ.get('XDG_RUNTIME_DIR')
    feed = Path(runtime or '/tmp') / 'totk-recomp-live-position.json'
    if runtime:
        return feed, feed
    if not os.environ.get('HOME'):
        raise OSError('No user directory is available for Live.')
    return Path(os.environ['HOME']) / '.local/state/totk-recomp/live-position.json', feed


def renew_live(app, feed, client, follow):
    # Each open map renews its own interest. The game checks the timestamp independently, so no timer
    # in the server can keep tracking alive after a browser crash. Only remove our own last request.
    path = feed.with_suffix('.json.request')
    with app.lock:
        now = time.monotonic()
        clients = app.data.setdefault('live_clients', {})
        for old in [k for k, seen in clients.items() if now - seen >= 5]:
            del clients[old]
        if not follow:
            clients.pop(client, None)
            if not clients:
                last = app.data.pop('live_request', None)
                if last and path.is_file() and path.read_bytes() == last[1]:
                    path.unlink(missing_ok=True)
            return
        clients[client] = now
        last = app.data.get('live_request')
        if last and now - last[0] < 1:
            return
        data = struct.pack('<8sQ', b'TOTKLIV1', time.time_ns() // 1_000_000)
        path.parent.mkdir(parents=True, exist_ok=True)
        fd, tmp = tempfile.mkstemp(dir=path.parent, prefix='.live-')
        try:
            with os.fdopen(fd, 'wb') as out:
                out.write(data)
            os.replace(tmp, path)
            app.data['live_request'] = (now, data)
        finally:
            Path(tmp).unlink(missing_ok=True)


@route('GET', '/api/map/live')
@route('POST', '/api/map/live')
def live(app, query, body):
    try:
        feed, legacy = live_paths()
        if body is not None:
            if not isinstance(body, dict) or type(body.get('follow')) is not bool or not isinstance(body.get('client'), str) \
                    or not re.fullmatch('[a-f0-9]{32}', body['client']):
                return 400, {'error': 'Invalid Live request.'}
            renew_live(app, feed, body['client'], body['follow'])
            if not body['follow']:
                return 200, {'position': None}
        now = time.time()
        pos = live_position(feed, now)
        if pos is None and feed != legacy:
            pos = live_position(legacy, now)
        if pos and not pos['layer']:
            pos['layer'] = live_layer(app, pos)
        return 200, {'position': pos}
    except OSError as e:
        return 503, {'error': f'Cannot request a live position. {e}'}


def slot_file(app, body, name, tmp):
    """(path of <name> in the chosen slot, slots) from the current save or a backup; (status, reply) on refusal."""
    profile = current_profile(app)[0]
    user, backup, slot = body.get('user'), body.get('backup'), body.get('slot')
    if not profile or (slot is not None and not re.fullmatch(r'slot_[0-9]{2}', slot)):
        return 422, {'error': 'Choose a save slot.'}
    if backup:
        if not saves.parse_backup_name(backup):
            return 422, {'error': 'Invalid backup.'}
        root = profile / 'save-backup' / backup
        manager.check_backup(root)
    elif re.fullmatch('[a-f0-9]{32}', user or ''):
        root = saves.snapshot(profile, user, tmp / 'copy', only=lambda p: p.endswith(('/progress.sav', '/' + name)))
    else:
        return 422, {'error': 'Choose a user.'}
    slots = sorted(p.parent.name for p in root.glob('slot_*/progress.sav')
                   if re.fullmatch(r'slot_[0-9]{2}', p.parent.name))
    if not slots:
        return 422, {'error': 'This save has no slots.'}
    return root / (slot or slots[0]) / name, slots


def saved_at(atlas, where):
    """[x, y, z, layer] of a save position, the layer by the place rule; None without one."""
    if not where:
        return None
    x, y, z = where
    if y < DEPTHS_BELOW:
        return [x, y, z, 'U']
    with formats.Romfs(atlas.folder) as rf:   # the height maps are vanilla files in either source
        return [x, y, z, layer_of('MainField', 'Save', x, y, z, Ground(rf).highest)]


@route('POST', '/api/map/progress')
def progress(app, query, body):
    """What the chosen save says of every place: done (true or false) and the shrines found but not cleared. A place
    whose flag the save lacks is left out: a missing flag says nothing about it."""
    atlas = app.data.get('atlas')
    if not atlas or body.get('v') != atlas.view['fingerprint']:
        return 409, {'error': 'Reopen the map.'}
    tmp = saves.temp_dir(app.state)
    try:
        found = slot_file(app, body, 'progress.sav', tmp)
        if isinstance(found[0], int):
            return found
        path, slots = found
        data = saves.read_progress(path)
        if not data.known:
            return 422, {'error': 'Unknown save layout.'}
        used = map_places.guids(data)
        flags, seen = {}, []
        for m in atlas.view['markers'] + (atlas.places or []):
            if m.get('track'):
                state = map_places.state(data, used, m['track'])
                if state:
                    flags[m['id']] = state == 'done'
                    if state == 'found':
                        seen.append(m['id'])
        reply = {'flags': flags, 'found': seen, 'slots': slots, 'places': atlas.places is not None,
                 'position': saved_at(atlas, map_catalog.save_position(data)), 'story': atlas.story_state(data)}
        if atlas.book:
            reply['quests'] = map_catalog.quest_states(data, atlas.book['quests'])
            reply['outfits'] = map_catalog.outfit_state(data, atlas.book['outfits'])
        return 200, reply
    except (OSError, ValueError, struct.error, saves.Unavailable, manager.Refused):
        return 422, {'error': 'Progress unavailable for this slot.'}
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


@route('POST', '/api/map/hero')
def hero(app, query, body):
    """The slot's Hero Path. A slot without footprint.sav, or with an unknown layout, has none to show."""
    tmp = saves.temp_dir(app.state)
    try:
        found = slot_file(app, body, 'footprint.sav', tmp)
        if isinstance(found[0], int):
            return found
        path, slots = found
        if not path.is_file():
            return 200, {'points': None, 'slots': slots}
        return 200, {'points': hero_path(path.read_bytes()), 'slots': slots}
    except (OSError, ValueError, struct.error, saves.Unavailable, manager.Refused):
        return 422, {'error': 'The Hero Path of this slot is unavailable.'}
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def load_places(app, atlas):
    """The open map's places, quests and outfits, read once per map and kept in map-cache/ under the map and the
    files they come from. The first read takes a few seconds."""
    with app.data.setdefault('places_lock', threading.Lock()):
        if atlas.places is None:
            cache = app.state / 'map-cache' / f'places-{atlas.places_key}.json'
            stored = paths.read_json(cache) or {}
            if not all(isinstance(stored.get(k), t) for k, t in (('places', list), ('book', dict), ('temples', dict))):
                with (Layered(atlas.folder, atlas.zgw) if atlas.zgw else formats.Romfs(atlas.folder)) as rf:
                    messages = formats.sarc(rf.read(atlas.messages_path))
                    ground = Ground(rf).highest
                    shops, objects, temples = {}, {}, {}
                    found = places(rf, messages, ground, shops, objects, temples)
                    book = catalog(rf, messages, found + atlas.view['markers'], shops, ground)
                    book['objects'] = object_list(messages, objects)
                stored = {'places': found, 'book': book, 'temples': temples}
                cache.parent.mkdir(parents=True, exist_ok=True)
                for old in cache.parent.glob('*.json'):
                    if old.name.startswith(('places-', 'chests-')):
                        old.unlink(missing_ok=True)
                paths.write_json(cache, stored)
            atlas.book = stored['book']
            atlas.temples = stored['temples']
            atlas.places = stored['places']
            write_game_hints(app.install, atlas.view.get('markers') or [], atlas.places)
            if atlas.zgw:
                write_game_chests(app.install, atlas.places)
    return atlas.places


# ZGW's own chests for the game's map (runtime/map_chests.c, the setting "ZGW chests on the map"): one line per chest,
# its actor hash (the save's opened-actor list holds it once the chest is opened), x, z and layer (G surface, S sky,
# U Depths). Temple interiors have maps of their own and stay out. Written into the install whenever the companion's
# map opens with the player's ZGW, so the game shows nothing until the player has given the companion their ZGW.
GAME_CHESTS = 'map-chests.txt'
GAME_HINTS = 'map-hints.txt'

_HINT_CATS = {
    'Korok Seed': 'K',
    'Shrine of Light': 'S',
    'Cave': 'C',
    'Well': 'C',
    'Hinox': 'B',
    'Stone Talus': 'B',
    'Molduga': 'B',
    'Flux Construct': 'B',
    'Frox': 'B',
    'Gleeok': 'B',
    'Treasure Chest': 'T',
    'ZGW Custom Chest': 'T',
}


def _track_hash(key):
    if isinstance(key, int):
        return key & 0xFFFFFFFFFFFFFFFF
    s = str(key)
    if s.isdigit():
        return int(s) & 0xFFFFFFFFFFFFFFFF
    return saves.murmur3(s) & 0xFFFFFFFF


def write_game_hints(install, markers, places):
    """build-cache/map-hints.txt for the in-game Purah Pad map hints overlay (runtime/map_hints.c)."""
    folder = Path(install) / 'build-cache' if install else None
    if not folder or not folder.is_dir():
        return False
    towers = []
    for m in markers or ():
        if m.get('cat') == 'Skyview Tower' and m.get('track'):
            towers.append((len(towers), float(m['x']), float(m['z']), _track_hash(m['track'][1]),
                           str(m.get('name') or f'Region {len(towers) + 1}').replace('\n', ' ').strip()))
    lines = ['# Collectible hints for the in-game Purah Pad map: kind layer region x y z rule hash name']
    for rid, tx, tz, thash, tname in towers:
        lines.append(f"# REGION {rid} {tx:.2f} {tz:.2f} {thash} {tname}")
    for p in list(markers or ()) + list(places or ()):
        kind = _HINT_CATS.get(p.get('cat'))
        layer = p.get('layer')
        track = p.get('track')
        if not kind or layer not in ('G', 'S', 'U') or not track or len(track) < 2:
            continue
        rule = track[0]
        if rule in ('guid', 'armor'):
            rcode, hval = 'G', _track_hash(track[1])
        elif rule == 'nz':
            rcode, hval = 'B', _track_hash(track[1])
        elif rule in ('shrine', 'clear'):
            rcode, hval = 'C', _track_hash(track[1])
        elif rule == 'open':
            rcode, hval = 'O', _track_hash(track[1])
        else:
            continue
        px, py, pz = float(p['x']), float(p['y']), float(p['z'])
        rid = min(towers, key=lambda t: (t[1] - px) ** 2 + (t[2] - pz) ** 2)[0] if towers else 0
        name = str(p.get('name') or p.get('cat') or '').replace('\n', ' ').replace('\t', ' ').strip()[:64]
        lines.append(f"{kind} {layer} {rid} {px:.2f} {py:.2f} {pz:.2f} {rcode} {hval} {name}")
    text = '\n'.join(lines) + '\n'
    path = folder / GAME_HINTS
    try:
        if path.read_text(encoding='utf-8') == text:
            return True
    except OSError:
        pass
    tmp = path.with_name(path.name + '.tmp')
    try:
        tmp.write_text(text, encoding='utf-8', newline='\n')
        os.replace(tmp, path)
    except OSError:
        return False
    return True


def write_game_chests(install, places):
    """build-cache/map-chests.txt in the install, when it changed; False when there is no install to write to."""
    folder = Path(install) / 'build-cache' if install else None
    if not folder or not folder.is_dir():
        return False
    lines = ['# ZGW chests for the game map, written by the companion: hash x z layer']
    for p in places:
        if p.get('cat') == 'ZGW Custom Chest' and p.get('layer') in ('G', 'S', 'U') and (p.get('track') or [''])[0] == 'guid':
            lines.append(f"{int(p['track'][1])} {p['x']:.2f} {p['z']:.2f} {p['layer']}")
    text = '\n'.join(lines) + '\n'
    path = folder / GAME_CHESTS
    try:
        if path.read_text(encoding='utf-8') == text:
            return True
    except OSError:
        pass
    tmp = path.with_name(path.name + '.tmp')
    try:
        tmp.write_text(text, encoding='utf-8', newline='\n')
        os.replace(tmp, path)
    except OSError:
        return False
    return True


@route('POST', '/api/map/places')
def place_list(app, query, body):
    """Chests, koroks, bosses and the other places from the open map's RomFS, and where each temple's floors lie in
    the world (map_places.scan temples_out), for the live position."""
    atlas = app.data.get('atlas')
    if not atlas or (body or {}).get('v') != atlas.view['fingerprint']:
        return 409, {'error': 'Reopen the map.'}
    try:
        return 200, {'places': load_places(app, atlas), 'temples': atlas.temples}
    except (OSError, ValueError, KeyError, IndexError, TypeError, struct.error) as e:
        return 422, {'error': f'Cannot read the places. {e}'}


@route('POST', '/api/map/catalog')
def catalog_list(app, query, body):
    """The quest log and the outfits of the open map."""
    atlas = app.data.get('atlas')
    if not atlas or (body or {}).get('v') != atlas.view['fingerprint']:
        return 409, {'error': 'Reopen the map.'}
    try:
        load_places(app, atlas)
    except (OSError, ValueError, KeyError, IndexError, TypeError, struct.error) as e:
        return 422, {'error': f'Cannot read the quests and outfits. {e}'}
    return 200, {k: v for k, v in atlas.book.items() if k != 'objects'}


@route('POST', '/api/map/objects')
def object_route(app, query, body):
    """Where each Hyrule Compendium entry is placed on the open map."""
    atlas = app.data.get('atlas')
    if not atlas or (body or {}).get('v') != atlas.view['fingerprint']:
        return 409, {'error': 'Reopen the map.'}
    try:
        load_places(app, atlas)
    except (OSError, ValueError, KeyError, IndexError, TypeError, struct.error) as e:
        return 422, {'error': f'Cannot read the objects. {e}'}
    return 200, {'objects': atlas.book.get('objects') or []}


# The player's own marks: place or chest ID -> done (True) or not done (False). A mark overrides what the save says.
# A profile the Play page made (play.py: <install>/profiles/<id>, a random id) has a file of its own. A save profile
# (save_profiles.py) keeps MARKS in its folder, so a copy, a new name and a removal take the marks along. Main and any
# other save folder use MARKS in the state folder.
MARKS = 'map-marks.json'


def marks_file(state, profile):
    """The file with the marks of a save folder."""
    p = Path(profile) if profile else None
    if p and re.fullmatch(r'[0-9a-f]{8}', p.name) and (p.parent / 'profiles.json').is_file():
        return state / f'map-marks-{p.name}.json'
    if p and p.parent.name == save_profiles.PROFILES_DIR:
        return p / MARKS
    return state / MARKS


def _marks_now(app):
    # current_profile's order; with a profile or install given, the other installs on this PC are not looked at
    known = app.data.get('profile') or app.profile or (profiles.profile_of(app.install) if app.install else None)
    return marks_file(app.state, known or current_profile(app)[0])


def copy_marks(state, source, dest):
    """Give the profile folder dest, whose saves were copied from source, the marks of source."""
    old, new = marks_file(state, source), marks_file(state, dest)
    if old != new and old.is_file():
        paths.write_json(new, read_marks(old))
# The old ZGW-based map (tools/compendium-patcher) keeps its state in map-progress.json beside its app settings, the
# same object it stores in localStorage under this key. An export of that storage holds the object as a string.
LEGACY_KEY = 'zgw-complete-map:state:v1'
LEGACY_MAX = 4 * 1024 * 1024


def read_marks(file):
    data = paths.read_json(file) or {}
    clean = lambda d: {k: v for k, v in d.items() if isinstance(k, str) and type(v) is bool} \
        if isinstance(d, dict) else {}
    legacy = data.get('legacy') if isinstance(data.get('legacy'), dict) else {}
    imports = legacy.get('imports') if isinstance(legacy.get('imports'), list) else []
    done = legacy.get('resolved') if isinstance(legacy.get('resolved'), dict) else {}
    return {'marks': clean(data.get('marks')),
            'legacy': {'pending': clean(legacy.get('pending')), 'imports': [i for i in imports if isinstance(i, dict)],
                       'resolved': {k: v for k, v in done.items() if isinstance(k, str) and isinstance(v, str)}}}


def legacy_target(old, markers, found):
    """Our ID for an old map's marker ID, or None while it does not resolve on the open map.

    ZGW chests (zgw:<actor hash in hex>) match a chest by its actor hash. Discovered locations
    (rom:loc:<location name>) match only when one place carries that location name: the old map numbered repeats
    (_2, _3) in its own order, which says nothing about ours, so those stay unresolved. Every other old marker came
    from Zelda Dungeon's data or the old map's quest lists and has no counterpart here."""
    m = re.fullmatch(r'zgw:([0-9a-f]{16})', old)
    if m:
        uid = str(int(m.group(1), 16))
        hits = [c['id'] for c in found or () if c.get('kind') == 'Chest' and c['id'].rsplit('/', 1)[-1] == uid]
        return hits[0] if len(hits) == 1 else None
    m = re.fullmatch(r'rom:loc:([A-Za-z0-9_]+)', old)
    if m:
        hits = [p['id'] for p in markers if p.get('location') == m.group(1)]
        return hits[0] if len(hits) == 1 else None
    return None


def resolve_legacy(file, atlas):
    """Move imported old marks whose places are on the open map into the player's marks. A mark the player set
    here is newer and wins. Returns the marks as stored."""
    data = read_marks(file)
    pending = data['legacy']['pending']
    if not atlas or not pending:
        return data
    changed = False
    for old, done in list(pending.items()):
        new = legacy_target(old, atlas.view['markers'], atlas.places)
        if new:
            data['marks'].setdefault(new, done)
            data['legacy']['resolved'][old] = new
            del pending[old]
            changed = True
    if changed:
        paths.write_json(file, data)
    return data


@route('GET', '/api/map/marks')
@route('POST', '/api/map/marks')
def marks(app, query, body):
    """GET: the marks, after resolving imported ones against the open map. POST {id, done: true|false|null} sets or
    clears one mark; POST {clear: 'all'} removes every mark the player set (imported ones still waiting stay). The
    marks are those of the profile in use."""
    with app.lock:
        file = _marks_now(app)
        if isinstance(body, dict) and body.get('clear') == 'all':
            data = read_marks(file)
            data['marks'] = {}
            paths.write_json(file, data)
        elif body is not None:
            if not isinstance(body, dict) or not isinstance(body.get('id'), str) or not 0 < len(body['id']) <= 200 \
                    or 'done' not in body or body['done'] is not None and type(body['done']) is not bool:
                return 400, {'error': 'Invalid mark.'}
            data = read_marks(file)
            if body['done'] is None:
                data['marks'].pop(body['id'], None)
            else:
                data['marks'][body['id']] = body['done']
            paths.write_json(file, data)
        data = resolve_legacy(file, app.data.get('atlas'))
        return 200, {'marks': data['marks'], 'pending': len(data['legacy']['pending'])}


def legacy_state(raw):
    """The old map's state object from map-progress.json or from an export of its browser storage."""
    data = json.loads(raw.decode('utf-8-sig'))
    if isinstance(data, dict) and isinstance(data.get(LEGACY_KEY), str):
        data = json.loads(data[LEGACY_KEY])
    if not isinstance(data, dict) or not isinstance(data.get('manual', {}), dict) or \
            not any(k in data for k in ('manual', 'enabledCats', 'hideCompleted')):
        raise ValueError('This file holds no state of the old map.')
    return data


def legacy_prefs(old):
    """Our display choices that the old map's state expresses. Everything else stays in the kept copy."""
    out = {}
    if type(old.get('hideCompleted')) is bool:
        out['hide_done'] = old['hideCompleted']
    if isinstance(old.get('enabledCats'), list):
        out['chests'] = any(c in ('ZGW Custom Chest', 'Treasure Chest') for c in old['enabledCats'])
        cats = list(dict.fromkeys(c for c in old['enabledCats'] if isinstance(c, str)))
        if valid_pref('cats', cats):
            out['cats'] = cats
    if isinstance(old.get('collapsedGroups'), dict):
        folded = [k for k, v in old['collapsedGroups'].items() if v is True]
        if valid_pref('collapsed', folded):
            out['collapsed'] = folded
    if type(old.get('heroKeepVisible')) is bool:
        out['hero'] = old['heroKeepVisible']
    if type(old.get('showLabels')) is bool:
        out['labels'] = old['showLabels']
    return out


@route('POST', '/api/map/legacy')
def import_legacy(app, query, body):
    """Import the old map's progress and preferences from a file the player chose; never searched for.

    The original file is kept as it was in the companion's state folder. Marks for places this map lacks stay
    pending and resolve when they appear (for example once ZGW map data is added). Importing the same file again
    changes nothing; another file adds only marks and preferences the player has not set. The marks go to the profile
    in use. The import counts only after the written file reads back the same."""
    path = Path((body or {}).get('path') or '')
    if not path.name or not path.is_file():
        return 422, {'error': 'Choose the old map\'s map-progress.json.'}
    try:
        if path.stat().st_size > LEGACY_MAX:
            raise ValueError('This file is too large for the old map\'s state.')
        raw = path.read_bytes()
        old = legacy_state(raw)
    except (OSError, UnicodeDecodeError, ValueError) as e:
        return 422, {'error': f'Cannot import this file. {e}'}
    digest = hashlib.sha256(raw).hexdigest()
    with app.lock:
        file = _marks_now(app)
        data = read_marks(file)
        legacy = data['legacy']
        if any(i.get('sha256') == digest for i in legacy['imports']):
            return 200, {'already': True, 'marks': 0, 'prefs': 0, 'pending': len(legacy['pending'])}
        kept = app.state / 'map-legacy' / f'{digest}.json'
        kept.parent.mkdir(parents=True, exist_ok=True)
        kept.write_bytes(raw)
        added = 0
        for old_id, done in old.get('manual', {}).items():
            if isinstance(old_id, str) and type(done) is bool and old_id not in legacy['pending'] \
                    and old_id not in legacy['resolved']:
                legacy['pending'][old_id] = done
                added += 1
        chosen = chosen_prefs(app.state)
        new_prefs = {k: v for k, v in legacy_prefs(old).items() if k not in chosen}
        paths.write_json(file, data)
        if new_prefs:
            paths.write_json(app.state / PREFS, dict(chosen, **new_prefs))
        if read_marks(file) != data or any(read_prefs(app.state)[k] != v for k, v in new_prefs.items()):
            return 500, {'error': 'The imported state did not read back the same. Nothing was marked as imported.'}
        legacy['imports'].append({'sha256': digest, 'file': path.name, 'marks': added, 'prefs': sorted(new_prefs),
                                  'at': time.strftime('%Y-%m-%dT%H:%M:%S')})
        paths.write_json(file, data)
        data = resolve_legacy(file, app.data.get('atlas'))
        return 200, {'already': False, 'marks': added, 'prefs': len(new_prefs),
                     'pending': len(data['legacy']['pending'])}
