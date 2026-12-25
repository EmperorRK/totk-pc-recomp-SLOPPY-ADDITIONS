"""Vanilla startup, missing input, isolated recovery and map state. Optional COMPANION_TEST_ROMFS uses real data."""
import collections
import hashlib
import math
import json
import os
import re
import shutil
import subprocess
import struct
import sys
import tempfile
import threading
import time
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from installer.companion import api_map, map_temples, paths, server  # noqa: E402


class MapTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.state = self.root / 'state'
        self.folder = self.root / 'input'
        self.folder.mkdir()
        for name in ('index.json', 'romfs.bin'):
            (self.folder / name).touch()

    def isolated(self):
        from contextlib import ExitStack
        stack = ExitStack()
        self.addCleanup(stack.close)
        self.probes = []

        def guard(fn):
            def checked(path, *args, **kwargs):
                if any(word in str(path).lower() for word in ('zgw', 'app.asar', 'compendium-patcher', 'zelda dungeon')):
                    self.probes.append(path)
                    raise AssertionError('unexpected discovery during vanilla startup')
                return fn(path, *args, **kwargs)
            return checked

        for obj, name in [(Path, 'stat'), (Path, 'open'), (os, 'scandir'), (os, 'listdir')]:
            stack.enter_context(patch.object(obj, name, guard(getattr(obj, name))))
        return server.App(self.state, install=self.root / 'empty')

    def test_isolation_recovery_and_same_version_replacement(self):
        app = self.isolated()
        self.assertEqual(api_map.open_map(app, {}, {})[0], 422)
        self.assertFalse((self.state / 'map-source.json').exists())
        raw = [b'first']

        class Fixture:
            files = {}

            def __init__(self, path):
                self.read = lambda key: raw[0]

            def __enter__(self):
                return self

            def __exit__(self, *exc):
                pass

            def find(self, prefix, suffix=''):
                if prefix.startswith('Mals'):
                    return ['Mals/USen.Product.121.sarc.zs']
                return [f'{prefix}{l}_{x:02}-{y:02}_02_T.bntx.zs'
                        for l in 'GSU' for x in range(12) for y in range(10)]

        with patch.object(api_map.formats, 'Romfs', Fixture), patch.object(api_map.formats, 'sarc'), \
                patch.object(api_map, 'locations', return_value=[{'id': 'a'}]), \
                patch.object(api_map.map_tiles, 'texture', side_effect=lambda d: d), \
                patch.object(api_map.map_tiles, 'decoder'), patch.object(api_map.map_tiles, 'png', side_effect=lambda d: d):
            status, view = api_map.open_map(app, {}, {'folder': str(self.folder)})
            self.assertEqual(status, 200)
            q = {'cell': ['G/2/1/1'], 'v': [view['fingerprint']]}
            self.assertEqual(api_map.tile(app, q, None).data, b'first')
            self.assertEqual(api_map.open_map(app, {}, {'folder': str(self.root / 'missing')})[0], 422)
            self.assertEqual(api_map.tile(app, q, None).data, b'first')
            raw[0] = b'second'
            new = api_map.open_map(app, {}, {})[1]
            self.assertNotEqual(view['fingerprint'], new['fingerprint'])
            self.assertEqual(api_map.tile(app, q, None)[0], 404)
        self.assertFalse(self.probes)

    @unittest.skipUnless(os.environ.get('COMPANION_TEST_ROMFS'), 'no private RomFS specified')
    def test_real_vanilla(self):
        app = self.isolated()
        self.assertEqual(api_map.open_map(app, {}, {})[0], 422)
        status, view = api_map.open_map(app, {}, {'folder': os.environ['COMPANION_TEST_ROMFS']})
        self.assertEqual(status, 200, view.get('error'))
        self.assertTrue(any(p['name'] == 'Lookout Landing' and p['layer'] == 'G' for p in view['markers']))
        atlas = app.data['atlas']
        self.assertEqual(len(atlas.tiles['after']), 360)
        self.assertEqual(len(atlas.tiles['before']), 360)
        self.assertTrue(atlas.image('after', 'G/5/4').startswith(b'\x89PNG'))
        # Zora sludge, the Rito blizzard and the Lightning Temple change with their quests.
        self.assertTrue({'G/8/4', 'S/2/1', 'G/1/8'} <= set(view['stories']))
        self.assertEqual(api_map.tile(app, {'cell': ['S/2/2/1'], 'v': [view['fingerprint']], 'story': ['before']}, None)
                         .ctype, 'image/png')
        self.assertEqual(api_map.tile(app, {'cell': ['S/2/2/1'], 'v': [view['fingerprint']], 'story': ['x']}, None)[0], 404)
        # The closer levels: 420-pixel quarters of the 840-pixel images at zoom 3, 375-pixel cuts of the 3000-pixel
        # ones at zoom 5, and the story state reaches them too.
        for cell, edge in (('G/3/10/8', 420), ('G/4/21/17', 210), ('G/5/42/35', 375), ('U/5/95/79', 375)):
            png = api_map.tile(app, {'cell': [cell], 'v': [view['fingerprint']]}, None).data
            self.assertEqual(struct.unpack('>II', png[16:24]), (edge, edge), cell)
        def piece(story, x, y):
            return api_map.tile(app, {'cell': [f'S/5/{x}/{y}'], 'v': [view['fingerprint']], 'story': [story]}, None).data
        # The Rito blizzard covers part of cell S/2/1, zoom 5 tiles 16 to 23 by 8 to 15.
        self.assertTrue(any(piece('before', x, y) != piece('after', x, y) for x in range(16, 24) for y in range(8, 16)))
        # The game's own table (UI/RelatedLocationListArray2) picks each cell's letters from 7 flags: 8 Surface and
        # 18 Sky cells, every lettered image. A save with every flag set or clear shows the after or before map; a
        # mixed one picks the two-letter Sky images (S/5/6: the first island's water, then the hidden island).
        flags = view['story_flags']
        self.assertEqual(len(flags), 7)
        self.assertIn('SageOfWind_CumulonimbusDel', flags)
        self.assertEqual((sum(k[0] == 'G' for k in atlas.story), sum(k[0] == 'S' for k in atlas.story)), (8, 18))
        self.assertEqual(set(atlas.story), set(atlas.variants['02']))
        self.assertEqual(atlas.story['S/5/6'], ['Connect_FirstIsland_DrawWater', 'FirstSkyIslandReturns_OnDisplayHiddenIsland'])
        def save_tile(cell, letters):
            return api_map.tile(app, {'cell': [cell], 'v': [view['fingerprint']], 'story': [letters]}, None)
        self.assertEqual(save_tile('S/2/2/1', 'save:' + 'B' * 7).data, save_tile('S/2/2/1', 'before').data)
        self.assertEqual(save_tile('S/3/10/2', 'save:' + 'A' * 7).data, save_tile('S/3/10/2', 'after').data)
        mixed = 'save:' + ''.join('A' if f == 'Connect_FirstIsland_DrawWater' else 'B' for f in flags)
        shots = {save_tile('S/2/5/6', st).data for st in (mixed, 'after', 'before')}
        self.assertEqual(len(shots), 3)
        self.assertEqual(save_tile('S/2/5/6', 'save:AB')[0], 404)
        self.assertEqual(save_tile('S/2/5/6', 'save:' + 'C' * 7)[0], 404)
        # A new game: no flag set, the enums at their defaults, so every story flag is clear (the before map).
        class NewGame:
            def get(self, key):
                return None
        self.assertEqual(atlas.story_state(NewGame()), {f: False for f in flags})
        layer = {m['name']: m['layer'] for m in view['markers'] if m['kind'] == 'Shrine'}
        # Sky shrines below 800 and a surface shrine on Death Mountain above it (checked on the Sky tiles).
        for name in ('Taunhiy Shrine', 'Ukoojisi Shrine', 'Joku-u Shrine', 'Ganos Shrine'):
            self.assertEqual(layer[name], 'S', name)
        self.assertEqual(layer['Sitsum Shrine'], 'G')
        # Region labels: the game's regions and areas, placed from the named places that share their location hash.
        regions = {(r['layer'], r['name']): r for r in view['regions']}
        for name in ('Hebra', 'Eldin', 'Akkala', 'Faron', 'Gerudo', 'Central Hyrule', 'Tabantha Frontier', 'Hyrule Ridge'):
            self.assertIn(('G', name), regions)
        self.assertLess(regions['G', 'Tabantha Frontier']['x'], regions['G', 'Hyrule Ridge']['x'])   # Tabantha lies west
        self.assertLess(regions['G', 'Hebra']['z'], regions['G', 'Gerudo']['z'])                      # Hebra lies north
        self.assertTrue(any(layer == 'U' for layer, _ in regions))
        status, reply = api_map.place_list(app, {}, {'v': view['fingerprint']})
        self.assertEqual(status, 200, reply)
        found = reply['places']
        self.assertEqual(len({c['id'] for c in found}), len(found))
        count = lambda cat: sum(1 for c in found if c['cat'] == cat)
        self.assertGreater(sum(1 for c in found if c['kind'] == 'Chest'), 1300)
        self.assertTrue({'S', 'G', 'U'} <= {c['layer'] for c in found if c['kind'] == 'Chest'})
        # The game's own counts: 800 hidden Koroks and 100 pairs of Korok friends, 147 bubbulfrogs, 81 Hudson signs,
        # 20 Sage's Wills, 12 Dragon's Tears, 12 stone tablets and 12 schema stones.
        self.assertEqual(count('Korok Seed'), 900)
        for cat, n in (('Bubbulfrog', 147), ('Hudson Sign', 81), ("Sage's Will", 20), ("Dragon's Tear", 12),
                       ('Stone Tablet', 12), ('Schema Stone', 12)):
            self.assertEqual(count(cat), n, cat)
        self.assertGreater(sum(1 for c in found if c['cat'] == 'Korok Seed' and c.get('path')), 150)
        # 11 town Goddess statues, 3 at the springs and the Forgotten Temple's; 47 Gloom spawn sites; Koltin's 8 spots;
        # the 5 temple bosses and 12 Depths rematches; 7 minigame hosts and mine carts; one-of-a-kind chest weapons.
        for cat, n in (('Goddess Statue', 15), ('Gloom Spawn', 47), ('Koltin Balloon', 8), ('Dungeon Boss', 17),
                       ('Minigame', 7), ('Unique Weapon', 11), ('Zonai Elevator', 8), ('Other Travel Gate', 13)):
            self.assertEqual(count(cat), n, cat)
        unique = {c['name'] for c in found if c['cat'] == 'Unique Weapon'}
        self.assertTrue({"Biggoron's Sword", 'Fierce Deity Sword', 'Hylian Shield', "Royal Guard's Sword"} <= unique, unique)
        towns = {c['sub'] for c in found if c['cat'] == 'Goddess Statue'}
        self.assertTrue({'Kakariko Village', 'Rito Village', 'Lookout Landing', 'Spring of Courage'} <= towns, towns)
        self.assertEqual({c['sub'] for c in found if c['cat'] == 'Dungeon Boss' and c['sub'] != 'Depths rematch'},
                         {'Wind Temple', 'Fire Temple', 'Water Temple', 'Lightning Temple', 'Spirit Temple'})
        deposits = [c for c in found if c['cat'] == 'Zonaite Deposit']
        self.assertTrue(400 < len(deposits) < 1500)                     # over 5,400 deposits grouped by cell
        self.assertEqual(len([m for m in view['markers'] if m['cat'] == 'Bargainer Statue']), 7)
        self.assertEqual(len([m for m in view['markers'] if m['cat'] == 'Tech Lab']), 2)
        # One marker per town, stable and temple; the 14 stables and 2 Mini Stables; 12 Forge and Smithing Constructs
        # and 2 Crystal Refineries among the shops; each of the 36 chasms on the Surface and on the Depths below it.
        def markers(cat, layer=None):
            return [m for m in view['markers'] if m['cat'] == cat and layer in (None, m['layer'])]
        for cat in ('Village', 'Stable', 'Dungeon'):
            names = [(m['layer'], m['location']) for m in markers(cat)]
            self.assertEqual(len(names), len(set(names)), cat)
        self.assertEqual(len(markers('Stable')), 16)
        self.assertEqual(len(markers('Other Shops')), 16)
        self.assertEqual(len(markers('Dungeon')), 6)
        surface, below = markers('Chasm', 'G'), markers('Chasm', 'U')
        self.assertEqual(len(surface), 36)
        self.assertEqual({(m['x'], m['z'], m['track'][1]) for m in surface}, {(m['x'], m['z'], m['track'][1]) for m in below})
        self.assertTrue(all(-1200 < m['y'] < 0 for m in below))
        untracked = ('Lynel', 'Cooking Pot', 'Cherry Tree', 'Goddess Statue', 'Gloom Spawn', 'Koltin Balloon',
                     'Minigame', 'Zonai Elevator', 'Other Travel Gate', 'Zonaite Deposit', 'Temple Lock')
        self.assertTrue(all(c['track'] for c in found if c['cat'] not in untracked))
        # The temples' floor maps: four temples and the castle, each place on one of its temple's floors. The locks the
        # sages open: five in the Wind and Fire Temples, four in the Water and Lightning Temples.
        temples = {t['id']: t for t in view['temples']}
        self.assertEqual(set(temples), {'Wind', 'Fire', 'Water', 'Thunder', 'HyruleCastle'})
        self.assertEqual([f['id'] for f in temples['Thunder']['floors']], ['7F', '6F', '5F', '4F', '3F', '2F', '1F', 'B1F'])
        self.assertEqual(temples['Wind']['name'], 'Wind Temple')
        inside = [c for c in found if c['layer'] == 'T']
        self.assertTrue(all(c['floor'] in {f['id'] for f in temples[c['temple']]['floors']} for c in inside))
        locks = collections.Counter(c['temple'] for c in inside if c['cat'] == 'Temple Lock')
        self.assertEqual(locks, {'Wind': 5, 'Fire': 5, 'Water': 4, 'Thunder': 4})
        self.assertGreater(sum(1 for c in inside if c['kind'] == 'Chest'), 50)
        hatch = [c for c in inside if c['temple'] == 'Wind' and c['cat'] == 'Temple Lock' and c['floor'] == '1F']
        self.assertTrue(hatch and all(abs(c['x']) < 250 and abs(c['z']) < 250 for c in hatch))
        # Where the game loads each temple: the Wind and Fire Temples turned 45 degrees, the Water Temple 160 and the
        # Lightning Temple 90. The castle's one marker does not match its world copy; the castle scene is placed unturned
        # at the offset of its chests that MainField places again.
        geo = api_map.place_list(app, {}, {'v': view['fingerprint']})[1]['temples']
        turns = {k: None if not v['place'] else round(math.degrees(v['place']['yaw'])) for k, v in geo.items()}
        self.assertEqual(turns, {'Wind': 45, 'Fire': 45, 'Water': 160, 'Thunder': 90, 'HyruleCastle': 0})
        castle = geo['HyruleCastle']['place']
        self.assertLess(math.dist((castle['x'], castle['y'], castle['z']), (-214, 215, -1021)), 1, castle)
        hc = [(b[:3], b[3], b[4:7], b[7]) for b in geo['HyruleCastle']['boxes']]
        self.assertEqual({b[3] for b in hc}, {'1F', 'B1F', 'B2F', 'B3F'})
        # A save on the Lightning Temple's entrance floor (world -4523.4, 134.49, 3615.49) is on its 1F.
        place = geo['Thunder']['place']
        x, z = map_temples.turn(-place['yaw'], -4523.4 - place['x'], 3615.49 - place['z'])
        boxes = [(b[:3], b[3], b[4:7], b[7]) for b in geo['Thunder']['boxes']]
        self.assertEqual(map_temples.floor_of([(c, y, h, f) for c, y, h, f in boxes], (x, 134.49 - place['y'], z)), '1F')
        floor = api_map.temple_floor(app, {'v': [view['fingerprint']], 'temple': ['Fire'], 'floor': ['2F']}, None)
        self.assertEqual(floor.data[:8], b'\x89PNG\r\n\x1a\n')
        self.assertEqual(api_map.temple_floor(app, {'v': [view['fingerprint']], 'temple': ['Fire'], 'floor': ['9F']}, None)[0], 404)
        status, book = api_map.catalog_list(app, {}, {'v': view['fingerprint']})
        self.assertEqual(status, 200, book)
        # 253 adventure-log quests: 23 main quests, 60 side adventures, 31 shrine quests, 139 side quests.
        self.assertEqual(len(book['quests']['quests']), 253)
        self.assertEqual(sum(1 for q in book['quests']['quests'] if q['category'] == 'main'), 23)
        pieces = [p for s in book['outfits']['sets'] for p in s['pieces']]
        self.assertGreater(len(pieces), 130)
        hood = next(p for p in pieces if p['id'] == 'Armor_001_Head')
        self.assertEqual((hood['set'], len(hood['levels'])), ('Hylian set', 5))
        self.assertTrue(any(src['type'] == 'shop' for src in hood['sources']))
        # The game's two Hylian Hoods share a name, so the lowered one is listed only when a mod renames it.
        self.assertFalse(any(src['type'] == 'convert' for p in pieces for src in p['sources']))
        by_id = {p['id']: p for p in pieces}
        self.assertEqual([(s['type'], s['name']) for s in by_id['Armor_006_Upper']['sources']], [('quest', 'Restoring the Zora Armor')])
        self.assertIn('RepairArmor', [q['id'] for q in book['quests']['quests']])
        self.assertEqual([(s['type'], s['place']) for s in by_id['Armor_115_Head']['sources']], [('prize', 'Yiga Clan Hideout')])
        self.assertEqual([p['name'] for p in pieces if not p['sources']], [])
        self.assertTrue(any(src['type'] == 'chest' for p in pieces for src in p['sources']))
        objects = api_map.object_route(app, {}, {'v': view['fingerprint']})[1]['objects']
        self.assertGreater(len(objects), 300)              # Hyrule Compendium entries placed on the map
        self.assertGreater(sum(len(o['points']) for o in objects), 40000)
        self.assertEqual({p[2] for o in objects for p in o['points']}, {'S', 'G', 'U'})
        self.assertFalse(self.probes)
        # Widely separated, non-collinear landmarks per layer land on their structure: tan island art on Sky,
        # brown mine or coliseum art on Depths. With z flipped every one of them lands on cloud or bare floor.
        import ctypes
        checks = [('S', 'Ganos Shrine'), ('S', 'Gikaku Shrine'), ('S', 'Joku-usin Shrine'),
                  ('U', 'Corvash Canyon Mine'), ('U', 'Gerudo Canyon Mine'), ('U', 'Daval Canyon Mine'),
                  ('U', 'Lone Island Coliseum')]
        for lay, name in checks:
            m = next(p for p in view['markers'] if p['name'] == name and p['layer'] == lay)
            col, row = int((m['x'] + 6000) // 1000), int((m['z'] + 5000) // 1000)
            px, py = int((m['x'] + 6000) % 1000 * 0.3), int((m['z'] + 5000) % 1000 * 0.3)
            rgba = ctypes.create_string_buffer(300 * 300 * 4)
            api_map.map_tiles.decoder()(atlas.tiles['after'][f'{lay}/{col}/{row}'], 300, 300, 8, 8, True, rgba)
            near = [rgba.raw[((py + dy) * 300 + px + dx) * 4:][:3] for dy in range(-2, 3) for dx in range(-2, 3)
                    if 0 <= px + dx < 300 and 0 <= py + dy < 300]
            self.assertTrue(any(r - b > 20 for r, g, b in near), (name, near))

    def test_same_label_keeps_two_ids(self):
        def spots(kind):
            data = {kind: [{'InstanceID': ['12', '13'], 'Trans': [[1, 2, 3], [4, 5, 6]], 'LocationName': 'place'}]}
            with patch.object(api_map.formats, 'msbt', return_value={'place': 'Town'}), \
                    patch.object(api_map.formats, 'byml', side_effect=[data, {}]):
                return api_map.locations(unittest.mock.Mock(), {'LocationMsg/Location.msbt': b'', 'LocationMsg/Dungeon.msbt': b''},
                                         ground=lambda x, z: None)
        pts = spots('SpotBig')
        self.assertEqual(len(pts), 2)
        self.assertNotEqual(pts[0]['id'], pts[1]['id'])
        self.assertEqual([p['id'] for p in spots('City')], ['MainField/City/12'])   # a town's second spot is the same town

    def test_tile_variants(self):
        base = 'UI/Map/MainField/'
        names = ['G_00-00_02_F', 'G_00-00_02_T', 'S_01-02_02_FT_A', 'S_01-02_02_TT_A', 'S_01-02_02_TT_B',
                 'S_05-06_02_T_A', 'S_05-06_02_T_B', 'S_05-06_02_T_A_A', 'S_05-06_02_T_B_B', 'S_05-06_02_T_A_B',
                 'U_03-04_02', 'U_03-04_00', 'Grid_00']
        chosen = api_map.pick_tiles([f'{base}{n}.bntx.zs' for n in names])
        short = {story: {k: v[len(base):-8] for k, v in c.items()} for story, c in chosen.items()}
        self.assertEqual(short['after'], {'G/0/0': 'G_00-00_02_T', 'S/1/2': 'S_01-02_02_TT_A',
                                          'S/5/6': 'S_05-06_02_T_A_A', 'U/3/4': 'U_03-04_02'})
        self.assertEqual(short['before']['S/1/2'], 'S_01-02_02_TT_B')
        self.assertEqual(short['before']['S/5/6'], 'S_05-06_02_T_B_B')
        self.assertEqual(short['before']['U/3/4'], 'U_03-04_02')
        with self.assertRaises(ValueError):
            api_map.pick_tiles([base + 'S_01-02_02_TT_A.bntx.zs'])

    def test_sky_by_height_above_ground(self):
        def ground(x, z):
            return 500 if x > 0 else None
        self.assertEqual(api_map.layer_of('MainField', 'Shrine', 1, 720, 0, ground), 'S')
        self.assertEqual(api_map.layer_of('MainField', 'Shrine', 1, 690, 0, ground), 'G')
        self.assertEqual(api_map.layer_of('MainField', 'Shrine', -1, 799, 0, ground), 'G')
        self.assertEqual(api_map.layer_of('MainField', 'Shrine', -1, 800, 0, ground), 'S')
        self.assertEqual(api_map.layer_of('MainField', 'SkyArchipelago', 1, 0, 0, ground), 'S')
        self.assertEqual(api_map.layer_of('MinusField', 'CheckPoint', 1, 2000, 0, ground), 'U')

        class Heights:
            files = {'UI/Map/HeightMap/G_06-05.bhtmp.zs'}

            def read(self, path):
                values = [0.0] * 20000
                values[(10 * 100 + 10) * 2:(10 * 100 + 10) * 2 + 2] = [300.0, 1.0]   # 100 units from the cell corner
                values[(12 * 100 + 12) * 2:(12 * 100 + 12) * 2 + 2] = [900.0, 0.0]   # a hole is ignored
                return struct.pack('<4I', 100, 100, 0, 0) + struct.pack('<20000f', *values)

        g = api_map.Ground(Heights())
        self.assertEqual(g.highest(100, 100), 300)
        self.assertIsNone(g.highest(190, 100))
        self.assertIsNone(g.highest(-3000, 0))
        with self.assertRaises(ValueError):
            api_map.Ground(type('Bad', (), {'files': Heights.files, 'read': lambda self, p: b'\0' * 16})()).highest(100, 100)

    @staticmethod
    def footprint(words, head):
        """A footprint.sav in the progress.sav layout: the write head in the int section, the points in uint[]."""
        from installer.companion import saves
        table = []
        for i, name in enumerate(saves.SECTIONS):
            table.append((0, i))
            if name == 'int':
                table.append((api_map.HERO_HEAD, head))
            if name == 'uint[]':
                table.append((api_map.HERO_POINTS, None))
        start = 0x20 + 8 * len(table)
        body = b''.join(struct.pack('<II', h, start if v is None else v) for h, v in table)
        return (struct.pack('<III', saves.MAGIC, 0x47e0f4, start) + bytes(20) + body
                + struct.pack(f'<I{len(words)}I', len(words), *words))

    @staticmethod
    def point(x, z, layer, warp=0, death=0):
        return (abs(z) << 20 | (z < 0) << 19 | abs(x) << 6 | (x < 0) << 5 | layer << 3 | warp << 2 | death << 1)

    def test_hero_path(self):
        pt = self.point
        words = [pt(337, 1752, 0), pt(-4529, -3621, 1, warp=1), pt(10, 20, 2, death=1), 0, 0]
        self.assertEqual(api_map.hero_path(self.footprint(words, 2)),
                         [[337, 1752, 'S', 0, 0], [-4529, -3621, 'G', 1, 0], [10, 20, 'U', 0, 1]])
        # A full buffer: entries after the head are older.
        words = [pt(1, 1, 1), pt(2, 2, 1), pt(3, 3, 1), pt(4, 4, 1)]
        self.assertEqual([p[0] for p in api_map.hero_path(self.footprint(words, 1))], [3, 4, 1, 2])
        self.assertEqual(api_map.hero_path(self.footprint([pt(1, 1, 3)], 0)), [])
        with self.assertRaises(ValueError):
            api_map.hero_path(self.footprint([pt(1, 1, 1)], 5))
        no_head = self.footprint([pt(1, 1, 1)], 0).replace(struct.pack('<I', api_map.HERO_HEAD), struct.pack('<I', 7))
        self.assertIsNone(api_map.hero_path(no_head))

    @unittest.skipUnless(os.environ.get('COMPANION_TEST_FOOTPRINT'), 'no private footprint.sav specified')
    def test_real_hero_path(self):
        points = api_map.hero_path(Path(os.environ['COMPANION_TEST_FOOTPRINT']).read_bytes())
        self.assertGreater(len(points), 1000)
        self.assertEqual(points[0][2], 'S')   # every game starts on Great Sky Island
        self.assertEqual({p[2] for p in points}, {'S', 'G', 'U'})
        self.assertTrue(all(abs(p[0]) <= 6000 and abs(p[1]) <= 5000 for p in points))

    def test_places(self):
        mm = api_map.saves.murmur3
        units = {'Banc/MainField/A-1_Static.bcett.byml.zs': [
                     dict(Gyaml='TBox_Field_Stone', Hash=11, Translate=[1, 900, 2], Dynamic={'Drop__DropActor': 'Weapon_Bow_017'}),
                     dict(Gyaml='TBox_Field_Stone', Hash=12, Translate=[1, 100, 2], Dynamic={'Drop__DropActor': 'Obj_Gem_Ruby'}),
                     dict(Gyaml='TBox_Field_Stone', Hash=17, Translate=[3, 100, 2], Dynamic={'Drop__DropActor': 'Armor_001_Head'}),
                     dict(Gyaml='TBox_Field_Stone', Hash=18, Translate=[4, 100, 2], Dynamic={'Drop__DropActor': 'Obj_SageWill'}),
                     dict(Gyaml='Enemy_Bokoblin', Hash=13, Translate=[0, 0, 0]),
                     dict(Gyaml='Enemy_Giant_Junior', Hash=20, Translate=[5, 5, 5]),
                     dict(Gyaml='Enemy_Giant_Junior', Hash=21, Translate=[6, 5, 5]),   # no defeat flag: not a boss
                     dict(Gyaml='Enemy_Lynel_Dark', Hash=22, Translate=[7, 5, 5]),
                     dict(Gyaml='Npc_CraftSignboard001', Hash=23, Translate=[8, 5, 5]),
                     dict(Gyaml='Npc_HiddenKorokGround', Hash=30, Translate=[9, 5, 5], Dynamic={'HideType': 4}),
                     dict(Gyaml='FldObj_KorokStartingBlock_A_01', Hash=31, Translate=[100, 5, 100])],
                 'Banc/MainField/Sky/X.bcett.byml.zs': [dict(Gyaml='TBox_Field_Wood', Hash=14, Translate=[5, 50, 5])],
                 'Banc/MinusField/B-2_Dynamic.bcett.byml.zs': [dict(Gyaml='TBox_Dungeon', Hash=11, Translate=[9, 9, 9]),
                                                                dict(Gyaml='TBox_Dungeon', Hash=15, Translate=[9, -500, 9])],
                 'Banc/MainField/Other/Y.bcett.byml.zs': [dict(Gyaml='TBox_Field_Wood', Hash=16, Translate=[0, 0, 0])]}
        tables = {'GameData/GameDataList.Product.100.byml.zs': {'Data': {'Bool': [{'Hash': mm('IsDefeatBossEnemy.20')}]}},
                  'Banc/MainField/HiddenKorok/MainField.hiddenkorok.byml.zs': {'HiddenKorok': {'30': [9, 5, 5]}}}

        class Rf:
            def find(self, prefix, suffix=''):
                return sorted(p for p in {**units, **tables} if p.startswith(prefix) and p.endswith(suffix))

            def read(self, path):
                return path

        with patch.object(api_map.formats, 'byml', side_effect=lambda path: tables.get(path) or {'Actors': units[path]}), \
                patch.object(api_map.formats, 'msbt', return_value={'Weapon_Bow_017_Name': 'Great Eagle Bow'}):
            found = {c['id']: c for c in api_map.places(Rf(), {'ActorMsg/PouchContent.msbt': b''}, ground=lambda x, z: 300)}
        self.assertEqual(set(found), {'MainField/TBox/11', 'MainField/TBox/12', 'MainField/TBox/14', 'MinusField/TBox/15',
                                      'MainField/TBox/17', 'MainField/TBox/18', 'MainField/Boss/20', 'MainField/Lynel/22',
                                      'MainField/Sign/23', 'MainField/Korok/30'})
        self.assertEqual((found['MainField/TBox/11']['name'], found['MainField/TBox/11']['layer']), ('Great Eagle Bow', 'S'))
        self.assertEqual((found['MainField/TBox/12']['name'], found['MainField/TBox/12']['layer']), ('Treasure chest', 'G'))
        self.assertEqual(found['MainField/TBox/14']['layer'], 'S')
        self.assertEqual(found['MinusField/TBox/15']['layer'], 'U')
        self.assertEqual([found[k]['cat'] for k in ('MainField/TBox/17', 'MainField/TBox/18', 'MainField/Boss/20')],
                         ['Armor', "Sage's Will", 'Hinox'])
        self.assertEqual(found['MainField/TBox/17']['track'], ['armor', '17', 'IsGet.Armor_001_Head'])
        self.assertEqual(found['MainField/Korok/30']['sub'], 'Race to the goal')
        self.assertEqual(found['MainField/Korok/30']['path'], [[100.0, 100.0], [9.0, 5.0]])
        self.assertEqual(found['MainField/Korok/30']['track'], ['nz', 'IsAppearKorok.30'])

    def test_landmarks_and_unique_weapons(self):
        """Goddess statues named after their town, a temple boss once per temple, one marker per travel gate,
        unique chest weapons and Zonaite deposits grouped by cell."""
        def actor(gyaml, uid, pos, **dyn):
            return dict(Gyaml=gyaml, Hash=uid, Translate=pos, Dynamic=dyn)
        units = {'Banc/MainField/A-1_Static.bcett.byml.zs': [
                     actor('TwnObj_GoddesStatue_A_02', 1, [100, 0, 100]),
                     actor('TwnObj_GoddesStatue_A_01', 2, [100, 0, 100]),               # a decoration, not a statue
                     actor('MiasmaSwarm', 3, [900, 0, 900]),
                     actor('Npc_NushiShop', 4, [120, 0, 100]),
                     actor('Enemy_DungeonBoss_Rito', 5, [2000, 0, 0]),
                     actor('Enemy_DungeonBoss_Rito', 6, [2100, 0, 0]),                  # the same fight's second phase
                     actor('Enemy_DungeonBoss_Rito_Uncleared', 7, [2500, 0, 0]),        # the final battle's copy
                     actor('DgnObj_WarpPoint_Zonau_A_05', 8, [3000, 0, 0]),
                     actor('DgnObj_WarpPoint_Zonau_A_06', 9, [3000, 0, 0]),             # the same gate
                     actor('Npc_MiniGame_Golf', 10, [4000, 0, 0]),
                     actor('TBox_Field_Stone', 11, [0, 0, 10], Drop__DropActor='Weapon_Sword_059'),
                     actor('TBox_Field_Stone', 12, [0, 0, 20], Drop__DropActor='Weapon_Sword_001'),
                     actor('TBox_Field_Stone', 13, [0, 0, 30], Drop__DropActor='Weapon_Sword_001'),
                     actor('TBox_Field_Stone', 14, [0, 0, 40], Drop__DropActor='Weapon_Sword_002'),
                     actor('Enemy_Bokoblin', 15, [0, 0, 50], EquipmentUser_Weapon='Weapon_Sword_002')]
                 + [actor('Obj_Mineral_D_01', 20 + i, [10 + i, 0, 10]) for i in range(3)]
                 + [actor('Obj_Mineral_D_01', 30, [700, 0, 10])]}
        towns = {'Banc/MainField/LocationArea/MainField.locationarea.byml.zs': {
            'City': [{'LocationName': 'Work/Location/TownA.gyml', 'Trans': [[0, 0, 0]]}],
            'Dungeon': [{'LocationName': 'Work/Location/TempleA.gyml', 'Trans': [[2000, 0, 50]]}],
            'ShopInn': [{'LocationName': 'Work/Location/InnA.gyml', 'Trans': [[100, 0, 101]]}]}}
        messages = {'TownA': 'Town A', 'TempleA': 'Temple A', 'InnA': 'Inn', 'Npc_NushiShop_Name': 'Koltin',
                    'Npc_MiniGame_Golf_Name': 'Modar', 'Enemy_DungeonBoss_Rito_Name': 'Colgera',
                    'Weapon_Sword_059_Name': 'Sea-Breeze Boomerang'}

        class Rf:
            def find(self, prefix, suffix=''):
                return sorted(p for p in {**units, **towns} if p.startswith(prefix) and p.endswith(suffix))

            def read(self, path):
                return path

        with patch.object(api_map.formats, 'byml', side_effect=lambda path: towns.get(path) or {'Actors': units[path]}), \
                patch.object(api_map.formats, 'msbt', return_value=messages):
            found = api_map.places(Rf(), {'ActorMsg/PouchContent.msbt': b'', 'ActorMsg/Npc.msbt': b'',
                                         'ActorMsg/PictureBook.msbt': b'', 'LocationMsg/Location.msbt': b''},
                                   ground=lambda x, z: 0)
        by_cat = {}
        for c in found:
            by_cat.setdefault(c['cat'], []).append(c)
        self.assertEqual([(c['name'], c['sub']) for c in by_cat['Goddess Statue']], [('Goddess Statue', 'Town A')])
        self.assertEqual([c['sub'] for c in by_cat['Koltin Balloon']], ['Town A'])        # the inn is skipped
        self.assertEqual(len(by_cat['Gloom Spawn']), 1)
        self.assertEqual([(c['name'], c['sub'], c['track']) for c in by_cat['Dungeon Boss']],
                         [('Colgera', 'Temple A', ['complete', 'Step_SageOfWind'])])
        self.assertEqual(len(by_cat['Other Travel Gate']), 1)
        self.assertEqual([c['sub'] for c in by_cat['Minigame']], ['Host: Modar'])
        self.assertEqual([c['name'] for c in by_cat['Unique Weapon']], ['Sea-Breeze Boomerang'])
        self.assertEqual(sorted(c['name'] for c in by_cat['Zonaite Deposit']), ['3 Zonaite deposits', 'Zonaite deposit'])

    def test_temple_floors(self):
        box = lambda pos, yaw, half, floor=None: map_temples.floor_box(
            {'Gyaml': 'LargeDungeonFloorArea', 'Translate': pos, 'Rotate': [0, yaw, 0], 'Scale': half,
             **({'Dynamic': {'FloorNumber': floor}} if floor is not None else {})})
        self.assertIsNone(map_temples.floor_box({'Gyaml': 'TBox_Field_Stone', 'Translate': [0, 0, 0]}))
        # A long box turned a quarter: 100 along z, 10 along x. FloorNumber left out is 1F (0).
        boxes = [box([0, 0, 0], math.pi / 2, [100, 10, 10]), box([0, 50, 0], 0, [10, 10, 10], 2),
                 box([0, 50, 0], 0, [30, 30, 30], 1)]
        self.assertEqual(map_temples.floor_of(boxes, (0, 0, 80)), 0)
        self.assertEqual(map_temples.floor_of(boxes[:1] + boxes[2:], (80, 0, 0)), 1)  # outside: the nearest box
        self.assertEqual(map_temples.floor_of(boxes, (0, 50, 5)), 2)                  # overlap: the smallest box
        self.assertEqual(map_temples.floor_of([], (0, 0, 0)), 0)
        temple = {'floors': [{'id': '2F', 'number': 1}, {'id': '1F', 'number': 0}, {'id': 'B2F', 'number': -2}]}
        self.assertEqual([map_temples.floor_id(temple, n) for n in (1, 0, -1, -3, 5)], ['2F', '1F', '1F', 'B2F', '2F'])
        # A scene turned a quarter and moved: its markers, shuffled, and one world copy too many.
        yaw, shift = math.pi / 2, (1000.0, 50.0, -2000.0)
        scene = [(0.0, 10.0, -20.0), (-53.0, 101.0, 33.0), (44.5, 112.0, -64.5), (0.0, 203.0, -20.0)]
        world = []
        for x, y, z in scene:
            wx, wz = map_temples.turn(yaw, x, z)
            world.append((wx + shift[0], y + shift[1], wz + shift[2]))
        found = map_temples.placement(scene, world[::-1] + [(0.0, 0.0, 0.0)])
        self.assertAlmostEqual(found['yaw'], yaw, places=4)
        self.assertEqual([round(found[k], 2) for k in 'xyz'], list(shift))
        # Markers on one vertical line fix no turn: the travel gate does (the game's yaws turn the other way).
        line = [(0.0, 0.0, 0.0), (0.0, 10.0, 0.0)]
        gate = (((34.0, 138.0, 34.0), 0.785398), ((1000.0, 188.0, -2000.0 + 34.0 * math.sqrt(2)), 0.0))
        found = map_temples.placement(line, [(1000.0, 50.0, -2000.0), (1000.0, 60.0, -2000.0)], gate)
        self.assertAlmostEqual(found['yaw'], math.pi / 4, places=4)
        self.assertEqual([round(found[k], 2) for k in 'xyz'], [1000.0, 50.0, -2000.0])
        self.assertIsNone(map_temples.placement([(0.0, 0.0, 0.0)], [(5.0, 5.0, 5.0)]))   # one marker proves nothing

    def test_save_states(self):
        """A save's verdict on each track rule; the actor list behind bool64key ends at its first 0."""
        mm, places = api_map.saves.murmur3, api_map.map_places
        values = {mm('IsAppearKorok.1'): 1, mm('DungeonState.A'): places.ENTER, mm('DungeonState.B'): places.CLEAR,
                  mm('ArrivalPointState.C'): places.OPEN, mm('KorokCarryProgress.2'): 7, mm('IsGet.Armor_001_Head'): 0,
                  mm('Step_SageOfWind'): mm('Complete'), mm('Step_SageOfFire'): mm('Ready')}
        progress = SimpleNamespace(get=lambda key: values.get(mm(key)), data=b'\0' * 8 + struct.pack('<3Q', 5, 9, 0),
                                   data_offset=8, index={places.GUID_LIST: ('bool64key', 0)})
        progress.data = struct.pack('<II', 0, 8) + progress.data[8:]
        used = places.guids(progress)
        self.assertEqual(used, {5, 9})
        cases = [(['nz', 'IsAppearKorok.1'], 'done'), (['nz', 'IsAppearKorok.3'], None), (['shrine', 'DungeonState.A'], 'found'),
                 (['shrine', 'DungeonState.B'], 'done'), (['open', 'ArrivalPointState.C'], 'done'),
                 (['clear', 'KorokCarryProgress.2'], 'open'), (['guid', '9'], 'done'), (['guid', '4'], 'open'),
                 (['armor', '4', 'IsGet.Armor_001_Head'], 'open'), (['armor', '5', 'IsGet.Armor_001_Head'], 'done'),
                 (['complete', 'Step_SageOfWind'], 'done'), (['complete', 'Step_SageOfFire'], 'open')]
        for track, want in cases:
            self.assertEqual(places.state(progress, used, track), want, track)
        self.assertIsNone(places.state(progress, None, ['guid', '9']))
        progress.data = progress.data[:16]   # no terminating 0
        self.assertIsNone(places.guids(progress))

    def test_quest_and_outfit_states(self):
        mm, book = api_map.saves.murmur3, api_map.map_catalog
        quests = {'quests': [
            dict(id='A', flag=1, requires=None, steps=[]),
            dict(id='B', flag=2, requires={'kind': 'exp', 'hash': 50}, steps=[]),
            dict(id='C', flag=3, requires={'kind': 'bool', 'hash': 60}, steps=[]),
            dict(id='D', flag=4, requires=None, steps=[{'name': 'Talk', 'hash': mm('Talk')}]),
            dict(id='E', flag=5, requires={'kind': 'exp', 'hash': 51}, steps=[])],
            # 50: flag 70 and (enum 80 later than value 8); 51: not flag 71 (unknown, no default)
            'logic': {'exprs': {'50': [[0, 70], [12, 80], [2, 8], [3]], '51': [[0, 71], [5]]}, 'bools': {'60': 1},
                      'enums': {'80': {'order': [7, 8, 9], 'default': 7}}}}
        values = {1: book.COMPLETE, 2: book.READY, 3: book.READY, 4: mm('Talk'), 5: book.READY, 70: True, 80: 9}
        progress = SimpleNamespace(get=lambda key: values.get(key if isinstance(key, int) else mm(key)))
        self.assertEqual(book.quest_states(progress, quests), {
            'A': ['done', 'Complete', None], 'B': ['available', None, True], 'C': ['available', None, True],
            'D': ['active', 'Talk', None], 'E': ['available', None, None]})
        values[80] = 7
        self.assertEqual(book.quest_states(progress, quests)['B'], ['available', None, False])
        del values[1]
        self.assertEqual(book.quest_states(progress, quests)['A'], ['locked', None, False])

        # Arrays: an offset to a u32 count and the items; SavePos an offset to three floats.
        names = b''.join(n.ljust(64, b'\0') for n in (b'Armor_002_Head', b'Item_Ore_F', b'Item_Ore_F'))
        data = bytearray(8) + struct.pack('<I', 1) + b'Armor_002_Head'.ljust(64, b'\0')    # carried armor at 8
        data += struct.pack('<I', 3) + names[64:] + names[64:128]                          # material names at 76
        data += struct.pack('<4i', 3, 5, 2, 0)                                              # counts at 272
        data += struct.pack('<3f', 10.5, 20, -30)                                           # save position at 288
        entry = lambda at: struct.pack('<II', 0, at)
        index = {book.ARMOR_NAMES: ('str64[]', len(data)), book.MATERIAL_NAMES: ('str64[]', len(data) + 8),
                 book.MATERIAL_COUNTS: ('int[]', len(data) + 16), book.SAVE_POS: ('vec3', len(data) + 24)}
        data += entry(8) + entry(76) + entry(272) + entry(288)
        values = {mm('IsGet.Armor_001_Head'): True}
        save = SimpleNamespace(data=bytes(data), data_offset=8, index=index, get=lambda key: values.get(mm(key)))
        outfits = {'sets': [{'pieces': [{'id': 'Armor_001_Head', 'levels': [{'actor': 'Armor_001_Head'}, {'actor': 'Armor_002_Head'}]},
                                        {'id': 'Armor_005_Upper', 'levels': [{'actor': 'Armor_005_Upper'}]}]}]}
        self.assertEqual(book.outfit_state(save, outfits), {'pieces': {'Armor_001_Head': [1, 1], 'Armor_005_Upper': [-1, -1]},
                                                             'materials': {'Item_Ore_F': 7}})
        self.assertEqual(book.save_position(save), [10.5, 20.0, -30.0])

    def test_renamed_hood_says_who_makes_it(self):
        book = api_map.map_catalog
        row = lambda a, other, **more: {'__RowId': a, 'PouchCategory': 'Armor', 'BuyingPrice': 70, 'ConversionTargetActor': other, **more}
        rows = [row('Armor_001_Head', 'Armor_1152_Head'), row('Armor_1152_Head', 'Armor_001_Head', FakeActorName='Armor_001_Head')]
        rf = SimpleNamespace(files={}, find=lambda *a: [])
        town = {'name': 'Hateno Village', 'kind': 'City', 'x': 0, 'y': 0, 'z': 0}
        for lowered in ('Hylian Royal Hood', 'Hylian Hood'):
            names = {'ActorMsg/PouchContent.msbt': {'Armor_001_Head_Name': 'Hylian Hood', 'Armor_1152_Head_Name': lowered},
                     'ActorMsg/Npc.msbt': {book.CONVERTER + '_Name': 'Cece'}}
            with patch.object(book, '_table', return_value=rows), patch.object(book, '_names', lambda m, path: names.get(path, {})):
                sets = book.outfits(rf, None, [town], {book.CONVERTER: [(10, 0, 10)]})['sets']
            pieces = {p['id']: p for s in sets for p in s['pieces']}
            self.assertEqual((pieces['Armor_001_Head']['price'], pieces['Armor_001_Head']['sources']), (70, []))
            if lowered == 'Hylian Hood':
                self.assertEqual(list(pieces), ['Armor_001_Head'])
                continue
            hood = pieces['Armor_1152_Head']
            self.assertIsNone(hood['price'])
            self.assertEqual(hood['sources'], [{'type': 'convert', 'who': 'Cece', 'place': 'Hateno Village',
                                                'points': [[10.0, 0.0, 10.0]], 'of': 'Armor_001_Head', 'ofName': 'Hylian Hood'}])

    def test_place_cache_follows_map(self):
        app = self.isolated()
        atlas = unittest.mock.Mock(view={'fingerprint': 'f', 'markers': []}, places_key='k1', places=None, folder=self.folder,
                                   messages_path='m', zgw=None)
        app.data['atlas'] = atlas
        (self.state / 'map-cache').mkdir(parents=True)
        (self.state / 'map-cache' / 'chests-old.json').write_text('{}', encoding='utf-8')   # an older companion's
        self.assertEqual(api_map.place_list(app, {}, {'v': 'old'})[0], 409)
        with patch.object(api_map.formats, 'Romfs'), patch.object(api_map.formats, 'sarc'), patch.object(api_map, 'Ground'), \
                patch.object(api_map, 'catalog', return_value={'quests': {}, 'outfits': {}}), \
                patch.object(api_map, 'places', return_value=[{'id': 'a'}]) as built:
            self.assertEqual(api_map.place_list(app, {}, {'v': 'f'}), (200, {'places': [{'id': 'a'}], 'temples': {}}))
            atlas.places = None
            self.assertEqual(api_map.place_list(app, {}, {'v': 'f'})[1]['places'], [{'id': 'a'}])
            self.assertEqual(built.call_count, 1)   # the second open used the cache file
            self.assertEqual(api_map.catalog_list(app, {}, {'v': 'f'}), (200, {'quests': {}, 'outfits': {}}))
            atlas.places, atlas.places_key = None, 'k2'
            api_map.place_list(app, {}, {'v': 'f'})
            self.assertEqual(built.call_count, 2)
        self.assertEqual([p.name for p in (self.state / 'map-cache').iterdir()], ['places-k2.json'])

    def test_zgw_map_writes_the_game_chest_list(self):
        """With ZGW the place list also goes to the install's build-cache/map-chests.txt for the game's map: ZGW's own
        chests outside the temples only. A vanilla map writes nothing there."""
        install = self.root / 'install'
        (install / 'build-cache').mkdir(parents=True)
        app = server.App(self.state, install=install)
        found = [
            {'id': 'ZGW/MainField/TBox/77', 'cat': 'ZGW Custom Chest', 'layer': 'S', 'x': -1897.213, 'y': 1203.9, 'z': 2373.7, 'track': ['guid', '77']},
            {'id': 'ZGW/MinusField/TBox/9', 'cat': 'ZGW Custom Chest', 'layer': 'U', 'x': 1.0, 'y': -900.0, 'z': -2.5, 'track': ['guid', '9']},
            {'id': 'ZGW/LargeDungeon/TBox/5', 'cat': 'ZGW Custom Chest', 'layer': 'T', 'x': 0.0, 'y': 0.0, 'z': 0.0, 'track': ['guid', '5']},
            {'id': 'MainField/TBox/6', 'cat': 'Treasure Chest', 'layer': 'G', 'x': 0.0, 'y': 0.0, 'z': 0.0, 'track': ['guid', '6']}]
        target = install / 'build-cache' / api_map.GAME_CHESTS
        for zgw in (None, 'chosen'):
            atlas = unittest.mock.Mock(view={'fingerprint': 'f', 'markers': []}, places_key='k' + str(zgw), places=None,
                                       folder=self.folder, messages_path='m', zgw=zgw)
            app.data['atlas'] = atlas
            with patch.object(api_map.formats, 'Romfs'), patch.object(api_map, 'Layered'), patch.object(api_map.formats, 'sarc'), \
                    patch.object(api_map, 'Ground'), patch.object(api_map, 'catalog', return_value={}), \
                    patch.object(api_map, 'object_list', return_value=[]), patch.object(api_map, 'places', return_value=found):
                self.assertEqual(api_map.place_list(app, {}, {'v': 'f'})[0], 200)
            self.assertEqual(target.is_file(), bool(zgw))
        self.assertEqual(target.read_text(encoding='utf-8').splitlines()[1:], ['77 -1897.21 2373.70 S', '9 1.00 -2.50 U'])
        self.assertFalse(api_map.write_game_chests(self.root / 'nowhere', found))
        self.assertFalse(api_map.write_game_chests(None, found))

    def tiny_romfs(self, files):
        folder = self.root / 'tiny'
        folder.mkdir()
        blob, index = b'', []
        for path, data in files.items():
            index.append({'path': path, 'offset': len(blob), 'size': len(data)})
            blob += data
        (folder / 'romfs.bin').write_bytes(blob)
        (folder / 'index.json').write_text(__import__('json').dumps({'files': index}))
        return folder

    def test_layered_reads_only_mod_mals_and_banc(self):
        base = self.tiny_romfs({'Mals/USen.Product.121.sarc': b'v-mals', 'Banc/a.byml': b'v-a', 'UI/x': b'v-x'})
        mod = self.root / 'mod'
        for rel, data in {'Mals/USen.Product.121.sarc': b'm-mals', 'Banc/b.byml': b'm-b', 'UI/x': b'm-x'}.items():
            (mod / rel).parent.mkdir(parents=True, exist_ok=True)
            (mod / rel).write_bytes(data)
        with api_map.Layered(base, mod) as rf:
            self.assertEqual(rf.read('Mals/USen.Product.121.sarc'), b'm-mals')
            self.assertEqual(rf.read('Banc/a.byml'), b'v-a')
            self.assertEqual(rf.read('Banc/b.byml'), b'm-b')
            self.assertEqual(rf.read('UI/x'), b'v-x')   # outside Mals and Banc the mod is not read
            self.assertEqual(rf.read_vanilla('Mals/USen.Product.121.sarc'), b'v-mals')
            self.assertIsNone(rf.read_vanilla('Banc/b.byml'))
        (mod / 'Mals/USen.Product.121.sarc').unlink()
        with self.assertRaises(ValueError):
            api_map.Layered(base, mod)

    def test_source_choice_is_explicit_and_failures_keep_the_map(self):
        app = self.isolated()
        zgw = self.root / 'chosen-mod'
        (zgw / 'Mals').mkdir(parents=True)   # a folder with ZGW map files
        built = []

        class Fake:
            def __init__(self, folder, mod=None):
                if mod and 'bad' in str(mod):
                    raise api_map.Mismatch('This ZGW folder has English pack 121 and the game RomFS has 142.')
                built.append(mod)
                self.folder, self.zgw = folder, mod
                self.view = {'source': 'ZGW' if mod else 'vanilla'}

        config = self.state / 'map-source.json'
        with patch.object(api_map, 'Atlas', Fake):
            self.assertEqual(api_map.open_map(app, {}, {'folder': str(self.folder)})[1]['source'], 'vanilla')
            self.assertEqual(built, [None])                       # a fresh profile constructs vanilla only
            self.assertEqual(api_map.open_map(app, {}, {'source': 'zgw'})[0], 422)   # nothing chosen yet
            self.assertEqual(api_map.open_map(app, {}, {'zgw': str(zgw)})[1]['source'], 'ZGW')
            self.assertEqual(paths.read_json(config)['zgw'], str(zgw.resolve()))
            self.assertEqual(api_map.open_map(app, {}, {})[1]['source'], 'ZGW')     # the stored choice is honoured
            working = app.data['atlas']
            bad = self.root / 'bad-mod'
            (bad / 'Mals').mkdir(parents=True)
            status, reply = api_map.open_map(app, {}, {'zgw': str(bad)})
            self.assertEqual((status, reply['vanilla']), (422, True))
            self.assertIs(app.data['atlas'], working)                                # the working map stays
            self.assertEqual(paths.read_json(config)['zgw'], str(zgw.resolve()))    # and so does the choice
            self.assertEqual(api_map.open_map(app, {}, {'source': 'vanilla', 'remember': False})[1]['source'], 'vanilla')
            self.assertEqual(paths.read_json(config)['zgw'], str(zgw.resolve()))
            reply = api_map.open_map(app, {}, {'source': 'vanilla'})[1]
            self.assertEqual((reply['source'], reply['zgw_folder']), ('vanilla', str(zgw.resolve())))
            self.assertIsNone(paths.read_json(config)['zgw'])
            self.assertEqual(api_map.open_map(app, {}, {})[1]['source'], 'vanilla')
            self.assertEqual(api_map.open_map(app, {}, {'source': 'zgw'})[1]['source'], 'ZGW')
            __import__('shutil').rmtree(zgw)
            self.assertEqual(api_map.open_map(app, {}, {})[1]['vanilla'], True)     # a vanished folder: no search

    @unittest.skipUnless(os.environ.get('COMPANION_TEST_ROMFS') and os.environ.get('COMPANION_TEST_ZGW'),
                         'no private RomFS and ZGW romfs specified')
    def test_real_zgw_overlay_round_trip(self):
        app = server.App(self.state, install=None)
        romfs, zgw = os.environ['COMPANION_TEST_ROMFS'], os.environ['COMPANION_TEST_ZGW']
        status, vanilla = api_map.open_map(app, {}, {'folder': romfs})
        self.assertEqual(status, 200, vanilla.get('error'))
        names = {m['id']: m['name'] for m in vanilla['markers']}
        status, mod = api_map.open_map(app, {}, {'zgw': zgw})
        if status == 422 and mod.get('vanilla'):
            self.skipTest(mod['error'])   # a ZGW release for another game version: the mismatch is the result
        self.assertEqual(status, 200, mod.get('error'))
        self.assertNotEqual(mod['fingerprint'], vanilla['fingerprint'])
        self.assertEqual({m['id'] for m in mod['markers']}, set(names))          # places keep their IDs
        renamed = [m for m in mod['markers'] if m['name'] != names[m['id']]]
        self.assertTrue(renamed)
        modded = api_map.place_list(app, {}, {'v': mod['fingerprint']})[1]['places']
        only = [c for c in modded if c['id'].startswith('ZGW/')]
        self.assertTrue(only and all(c['source'] == 'ZGW' for c in only))
        status, back = api_map.open_map(app, {}, {'source': 'vanilla'})
        plain = api_map.place_list(app, {}, {'v': back['fingerprint']})[1]['places']
        self.assertFalse([c for c in plain if c['id'].startswith('ZGW/')])
        self.assertEqual(len(plain), len(modded) - len(only))
        status, again = api_map.open_map(app, {}, {'source': 'zgw'})
        self.assertEqual(again['fingerprint'], mod['fingerprint'])
        self.assertEqual(len(api_map.place_list(app, {}, {'v': again['fingerprint']})[1]['places']), len(modded))

    def test_rapid_switches_keep_the_newest_or_the_working_map(self):
        app = self.isolated()
        zgw = self.root / 'chosen-mod'
        (zgw / 'Mals').mkdir(parents=True)
        gate, entered = threading.Event(), threading.Event()

        class Fake:
            def __init__(self, folder, mod=None):
                if mod and 'slow' in str(mod):
                    entered.set()
                    gate.wait(10)
                if mod and 'bad' in str(mod):
                    raise ValueError('broken')
                self.folder, self.zgw = folder, mod
                self.view = {'source': 'ZGW' if mod else 'vanilla'}

        def late(target):
            replies = []
            thread = threading.Thread(target=lambda: replies.append(api_map.open_map(app, {}, {'zgw': str(target)})))
            thread.start()
            self.assertTrue(entered.wait(10))
            return thread, replies

        slow = self.root / 'slow-mod'
        (slow / 'Mals').mkdir(parents=True)
        with patch.object(api_map, 'Atlas', Fake):
            api_map.open_map(app, {}, {'folder': str(self.folder)})
            # A slow ZGW load answered after a newer vanilla choice is dropped; vanilla stays shown and stored.
            thread, replies = late(slow)
            self.assertEqual(api_map.open_map(app, {}, {'source': 'vanilla'})[1]['source'], 'vanilla')
            gate.set()
            thread.join()
            self.assertEqual(replies[0][0], 409)
            self.assertEqual(app.data['atlas'].view['source'], 'vanilla')
            self.assertIsNone(paths.read_json(self.state / 'map-source.json')['zgw'])
            # A newer choice that fails also drops the older one in flight: the map shown before both stays.
            working = app.data['atlas']
            gate.clear(), entered.clear()
            bad = self.root / 'bad-mod'
            (bad / 'Mals').mkdir(parents=True)
            thread, replies = late(slow)
            self.assertEqual(api_map.open_map(app, {}, {'zgw': str(bad)})[0], 422)
            gate.set()
            thread.join()
            self.assertEqual(replies[0][0], 409)
            self.assertIs(app.data['atlas'], working)

    def test_clean_start_touches_no_mod_files(self):
        """A file-access trace (Python audit hooks) of a fresh companion: start, the map page's calls, and with
        COMPANION_TEST_ROMFS a real vanilla map. Every path opened or listed stays in the state folder, the input
        or the Python installation, and nothing names ZGW, the old map or Zelda Dungeon."""
        romfs = os.environ.get('COMPANION_TEST_ROMFS', '')
        script = r"""
import json, os, sys
seen = []
sys.addaudithook(lambda event, args: seen.append((event, str(args[0]))) if event in (
    'open', 'os.listdir', 'os.scandir', 'glob.glob', 'os.mkdir', 'os.rename', 'os.remove', 'shutil.copyfile') and args
    and isinstance(args[0], (str, bytes, os.PathLike)) else None)
sys.path.insert(0, sys.argv[1])
from pathlib import Path
from installer.companion import api_map, server
state, romfs = Path(sys.argv[2]), sys.argv[3]
app = server.App(state, install=state / 'no-install')
replies = [api_map.open_map(app, {}, {})[0], api_map.prefs(app, {}, None)[0], api_map.marks(app, {}, None)[0]]
if romfs:
    status, view = api_map.open_map(app, {}, {'folder': romfs})
    replies.append(status)
    replies.append(api_map.place_list(app, {}, {'v': view.get('fingerprint')})[0])
print(json.dumps({'replies': replies, 'seen': seen}))
"""
        r = subprocess.run([sys.executable, '-c', script, str(ROOT), str(self.state), romfs], capture_output=True,
                           text=True, timeout=600)
        self.assertEqual(r.returncode, 0, r.stderr[-2000:])
        out = json.loads(r.stdout.strip().splitlines()[-1])
        self.assertEqual(out['replies'], [422, 200, 200] + ([200, 200] if romfs else []))
        # In a release ROOT is the install's build-kit, the setup's own files; the install's mods folder is beside it.
        allowed = [str(self.state), str(ROOT), sys.base_prefix, sys.prefix, tempfile.gettempdir()] + ([romfs] if romfs else [])
        norm = lambda p: os.path.normcase(os.path.abspath(p))
        for event, path in out['seen']:
            if path.isdigit():
                continue   # a file descriptor
            self.assertFalse(re.search(r'zgw|app\.asar|compendium|zelda.?dungeon|map-progress', path, re.I),
                             f'{event} {path}')
            self.assertTrue(any(norm(path).startswith(norm(a)) for a in allowed), f'{event} {path}')
        if os.environ.get('COMPANION_TEST_TRACE'):
            areas = sorted({os.path.relpath(p, ROOT).split(os.sep)[0] if norm(p).startswith(norm(ROOT)) else
                            'state' if norm(p).startswith(norm(self.state)) else 'temp' if norm(p).startswith(norm(tempfile.gettempdir())) else 'romfs' if romfs and
                            norm(p).startswith(norm(romfs)) else 'python' for _, p in out['seen'] if not p.isdigit()})
            print('trace:', len(out['seen']), 'events in', areas, file=sys.stderr)

    def test_package_has_no_developer_paths_or_data(self):
        """The release copies installer/ without __pycache__ (tools/make_release.py build_sources): the companion
        ships only its code, page files and the Leaflet licence, with no absolute paths, data files or fixtures."""
        shipped = [p for p in (ROOT / 'installer' / 'companion').rglob('*') if p.is_file() and '__pycache__' not in p.parts]
        self.assertTrue(shipped)
        for p in shipped:
            self.assertIn(p.suffix, {'.py', '.js', '.css', '.html', '.svg', '.txt'}, p)
            self.assertLess(p.stat().st_size, 300_000, p)
            text = p.read_text(encoding='utf-8')
            self.assertFalse(re.search(r'\b[A-Za-z]:[\\/]+(?:Users|totk|TOTK|Switch)|/home/\w|F:/totk', text), p)

    @unittest.skipUnless(shutil.which('node'), 'needs node')
    def test_positions_read_like_the_minimap(self):
        """The page prints positions as the game's minimap does (two chests read in the game), and a temple's own
        coordinates come back to the world position map_temples.placement's turn and move started from."""
        page = (ROOT / 'installer/companion/web/page-map.js').read_text(encoding='utf-8')
        code = page[page.index('const SEA_LEVEL'):page.index('const MAP_TABS')]
        code += '''
            const place = { yaw: 0.7, x: 100, y: 50, z: -30 }, w = { x: 130.25, y: 294, z: -12.5 };
            const c = Math.cos(place.yaw), s = Math.sin(place.yaw), dx = w.x - place.x, dz = w.z - place.z;
            const local = { x: dx * c + dz * s, y: w.y - place.y, z: -dx * s + dz * c };
            console.log(JSON.stringify([gamePosition({ x: 2850, y: 294, z: -543 }), gamePosition({ x: 3337, y: 125, z: -546 }),
              gamePosition({ x: -10.9, y: 100, z: 20.9 }), gamePosition({ x: 0.4, z: 0.4 }), gamePosition(null),
              gamePosition(templeToWorld(place, local)), templeToWorld(null, local)]));'''
        out = subprocess.run(['node', '-e', code], capture_output=True, text=True, check=True).stdout
        self.assertEqual(json.loads(out), ['2850, 543, 188', '3337, 546, 19', '-10, -20, -5', '0, 0', '',
                                           '130, 12, 188', None])

    def test_story_preference(self):
        app = self.isolated()
        defaults = {'story': 'save', 'hide_done': False, 'chests': False, 'hero': False, 'labels': True,
                    'cats': None, 'collapsed': [], 'paths': True, 'size': 'normal', 'deaths': True}
        self.assertEqual(api_map.prefs(app, {}, None), (200, defaults))
        for bad in ([], {}, {'story': 'later'}, {'other': 1}, {'chests': 1}, {'cats': 'Lynel'}, {'cats': [1]},
                    {'cats': ['a', 'a']}, {'collapsed': [''] }, {'cats': None}, {'size': 'huge'}, {'paths': 'yes'}):
            self.assertEqual(api_map.prefs(app, {}, bad)[0], 400)
        self.assertEqual(api_map.prefs(app, {}, {'story': 'before'}), (200, dict(defaults, story='before')))
        self.assertEqual(api_map.prefs(app, {}, {'chests': True})[1], dict(defaults, story='before', chests=True))
        self.assertEqual(api_map.prefs(app, {}, {'size': 'large'})[1]['size'], 'large')
        api_map.prefs(app, {}, {'size': 'normal'})
        (self.state / 'map-prefs.json').write_text(json.dumps({'story': 'before', 'chests': True}), encoding='utf-8')
        # Only the player's choices are stored, so an import can tell them from defaults.
        self.assertEqual(paths.read_json(self.state / 'map-prefs.json'), {'story': 'before', 'chests': True})
        self.assertEqual(api_map.prefs(app, {}, {'cats': ['Lynel', 'Cave'], 'collapsed': ['zgw']})[1]['cats'],
                         ['Lynel', 'Cave'])
        paths.write_json(self.state / 'map-prefs.json', {'story': 'nonsense'})
        self.assertEqual(api_map.prefs(app, {}, None)[1]['story'], 'save')

    def test_old_map_import(self):
        app = self.isolated()
        chest = 'ZGW/MainField/TBox/' + str(int('000e5b2ba5123e00', 16))
        place = lambda i, loc: dict(id=f'MainField/Village/{i}', location=loc, name=loc, layer='G')
        app.data['atlas'] = SimpleNamespace(view={'markers': [place(1, 'Ganos'), place(2, 'Twin'), place(3, 'Twin')]},
                                            places=[{'id': 'MainField/TBox/5', 'kind': 'Chest'}])
        old = {'manual': {'zgw:000e5b2ba5123e00': True, 'rom:loc:Ganos': True, 'rom:loc:Twin': False,
                          'zd:s:123': True, 'bad': 'yes'},
               'hideCompleted': True, 'enabledCats': ['ZGW Custom Chest'], 'heroKeepVisible': False, 'liveMode': 'auto',
               'showLabels': False, 'collapsedGroups': {'zgw': True, 'travel': False}}
        legacy = self.root / 'map-progress.json'
        legacy.write_text(json.dumps(old), encoding='utf-8')
        api_map.prefs(app, {}, {'hide_done': False})                 # a newer choice than the import
        api_map.marks(app, {}, {'id': chest, 'done': False})
        self.assertEqual(api_map.import_legacy(app, {}, {'path': str(self.root / 'none.json')})[0], 422)
        (self.root / 'other.json').write_text('{"a": 1}', encoding='utf-8')
        self.assertEqual(api_map.import_legacy(app, {}, {'path': str(self.root / 'other.json')})[0], 422)

        status, r = api_map.import_legacy(app, {}, {'path': str(legacy)})
        self.assertEqual((status, r), (200, {'already': False, 'marks': 4, 'prefs': 5, 'pending': 3}))
        self.assertEqual(api_map.prefs(app, {}, None)[1], {'story': 'save', 'hide_done': False, 'chests': True,
                                                          'hero': False, 'labels': False, 'cats': ['ZGW Custom Chest'],
                                                          'collapsed': ['zgw'], 'paths': True, 'size': 'normal',
                                                          'deaths': True})
        self.assertEqual(api_map.marks(app, {}, None)[1], {'marks': {chest: False, 'MainField/Village/1': True},
                                                           'pending': 3})
        kept = self.state / 'map-legacy' / (hashlib.sha256(legacy.read_bytes()).hexdigest() + '.json')
        self.assertEqual(kept.read_bytes(), legacy.read_bytes())       # the original stays as it was
        before = (self.state / 'map-marks.json').read_bytes()
        self.assertEqual(api_map.import_legacy(app, {}, {'path': str(legacy)})[1]['already'], True)
        self.assertEqual((self.state / 'map-marks.json').read_bytes(), before)

        # The ZGW chest appears once ZGW data is open; the player's newer mark on it stays.
        app.data['atlas'].places.append({'id': chest, 'kind': 'Chest'})
        self.assertEqual(api_map.marks(app, {}, None)[1]['pending'], 2)
        self.assertIs(api_map.marks(app, {}, None)[1]['marks'][chest], False)
        api_map.marks(app, {}, {'id': chest, 'done': None})
        self.assertNotIn(chest, api_map.marks(app, {}, None)[1]['marks'])
        # Clearing every mark leaves the imported ones still waiting for their places.
        self.assertEqual(api_map.marks(app, {}, {'clear': 'all'})[1], {'marks': {}, 'pending': 2})

        # An export of the old map's browser storage; repeated IDs are not added twice.
        export = self.root / 'export.json'
        export.write_text(json.dumps({api_map.LEGACY_KEY: json.dumps({'manual': {'rom:loc:Twin': True,
                                                                                    'zd:d:9': False}})}),
                          encoding='utf-8')
        status, r = api_map.import_legacy(app, {}, {'path': str(export)})
        self.assertEqual((r['marks'], r['prefs'], r['pending']), (1, 0, 3))
        stored = paths.read_json(self.state / 'map-marks.json')
        self.assertEqual(len(stored['legacy']['imports']), 2)
        self.assertEqual(stored['legacy']['pending']['rom:loc:Twin'], False)
        for bad in ({'id': 'x'}, {'id': '', 'done': True}, {'id': 'x', 'done': 1}):
            self.assertEqual(api_map.marks(app, {}, bad)[0], 400)
        # A restart (a new companion on the same state folder) keeps the marks, the choices and the import record.
        again = server.App(self.state, install=self.root / 'empty')
        self.assertEqual(api_map.marks(again, {}, None)[1], api_map.marks(app, {}, None)[1])
        self.assertEqual(api_map.prefs(again, {}, None)[1]['chests'], True)
        self.assertEqual(api_map.import_legacy(again, {}, {'path': str(legacy)})[1]['already'], True)

    def test_each_profile_has_its_own_marks(self):
        app = self.isolated()
        install = self.root / 'game'
        for name in ('profile', 'profiles/0a1b2c3d', 'profiles/4e5f6a7b', 'elsewhere/0a1b2c3d'):
            (install / name).mkdir(parents=True)
        (install / 'profiles' / 'profiles.json').write_text('{}', encoding='utf-8')
        app.install, app.profile = install, None
        now = lambda: api_map.marks(app, {}, None)[1]['marks']
        use = lambda folder: (install / 'totk.ini').write_text(f'profile_dir = {folder}\n', encoding='utf-8')
        paths.write_json(self.state / 'map-marks.json', {'marks': {'old': True}})   # marks from before the profiles
        self.assertEqual(now(), {'old': True})
        use('profiles/0a1b2c3d')
        self.assertEqual(now(), {})
        api_map.marks(app, {}, {'id': 'new', 'done': True})
        legacy = self.root / 'map-progress.json'
        legacy.write_text(json.dumps({'manual': {'zd:s:1': True}}), encoding='utf-8')
        self.assertEqual(api_map.import_legacy(app, {}, {'path': str(legacy)})[1]['pending'], 1)
        use('profiles/4e5f6a7b')
        self.assertEqual(api_map.marks(app, {}, None)[1], {'marks': {}, 'pending': 0})
        use('elsewhere/0a1b2c3d')                                  # not one of the Play page's: shares Main's marks
        self.assertEqual(now(), {'old': True})
        use('profiles/0a1b2c3d')
        self.assertEqual(now(), {'new': True})
        api_map.marks(app, {}, {'clear': 'all'})
        use('profile')
        self.assertEqual(now(), {'old': True})
        api_map.copy_marks(self.state, install / 'profile', install / 'profiles' / '4e5f6a7b')
        use('profiles/4e5f6a7b')
        api_map.marks(app, {}, {'id': 'more', 'done': True})
        self.assertEqual(now(), {'old': True, 'more': True})
        use('profile')
        self.assertEqual(now(), {'old': True})

    def test_old_missing_and_stale_feed(self):
        feed = self.root / 'position.json'
        self.assertIsNone(api_map.live_position(feed, time.time()))
        paths.write_json(feed, {'x': 1, 'y': 2, 'z': -3})
        now = feed.stat().st_mtime
        self.assertEqual(api_map.live_position(feed, now)['z'], -3)
        self.assertIsNone(api_map.live_position(feed, now + 6))

    def test_live_requires_opt_in_and_renews_until_last_detach(self):
        app = self.isolated()
        feed = self.root / 'live-position.json'
        request = self.root / 'live-position.json.request'
        first = dict(follow=True, client='a' * 32)
        second = dict(follow=True, client='b' * 32)
        with patch.object(api_map, 'live_paths', return_value=(feed, feed)), \
                patch.object(time, 'monotonic', return_value=10) as clock, \
                patch.object(time, 'time_ns', return_value=1234000000) as wall:
            self.assertEqual(api_map.live(app, {}, None), (200, {'position': None}))
            for bad in [{}, dict(first, follow='yes'), dict(first, client='bad')]:
                self.assertEqual(api_map.live(app, {}, bad)[0], 400)
            self.assertFalse(request.exists())
            self.assertEqual(api_map.live(app, {}, first)[0], 200)
            self.assertEqual(request.read_bytes(), struct.pack('<8sQ', b'TOTKLIV1', 1234))
            wall.return_value += 500000000
            clock.return_value += 0.5
            api_map.live(app, {}, first)
            self.assertEqual(request.read_bytes(), struct.pack('<8sQ', b'TOTKLIV1', 1234))
            wall.return_value += 500000000
            clock.return_value += 0.5
            api_map.live(app, {}, second)
            self.assertEqual(request.read_bytes(), struct.pack('<8sQ', b'TOTKLIV1', 2234))
            api_map.live(app, {}, dict(first, follow=False))
            self.assertTrue(request.exists())
            api_map.live(app, {}, dict(second, follow=False))
            self.assertFalse(request.exists())

    def test_abandoned_client_and_foreign_request(self):
        app = self.isolated()
        feed = self.root / 'live-position.json'
        request = self.root / 'live-position.json.request'
        with patch.object(time, 'monotonic', return_value=10) as clock:
            api_map.renew_live(app, feed, 'a', True)
            clock.return_value += 6
            api_map.renew_live(app, feed, 'b', True)
            api_map.renew_live(app, feed, 'b', False)
            self.assertFalse(request.exists())
            api_map.renew_live(app, feed, 'a', True)
            request.write_bytes(b'another companion')
            api_map.renew_live(app, feed, 'a', False)
            self.assertEqual(request.read_bytes(), b'another companion')

    def test_linux_fallback_does_not_request_in_shared_tmp(self):
        with patch.object(sys, 'platform', 'linux'), patch.dict(os.environ, {'HOME': str(self.root)}, clear=True):
            feed, legacy = api_map.live_paths()
            self.assertEqual(feed, self.root / '.local/state/totk-recomp/live-position.json')
            self.assertEqual(legacy, Path('/tmp/totk-recomp-live-position.json'))
            os.environ['XDG_RUNTIME_DIR'] = str(self.root)
            feed, legacy = api_map.live_paths()
            self.assertEqual(feed, self.root / 'totk-recomp-live-position.json')
            self.assertEqual(feed, legacy)

    def test_malformed_tile_rejected(self):
        with self.assertRaises(ValueError):
            api_map.map_tiles.texture(b'wrong format')
        with self.assertRaises(ValueError):
            api_map.map_tiles.texture(b'BNTX', 1000)

    def test_zoom_tiles_cut_the_closer_levels(self):
        # Zoom 5 tile (9, 2) is in cell (1, 0) and is its piece (1, 2) of 8 x 8; zoom 3 tile (3, 1) is piece (1, 1) of
        # cell (1, 0). Small stand-in images keep the arithmetic visible: 16 pixels a cell at level 00, 8 at level 01.
        atlas = object.__new__(api_map.Atlas)
        atlas.fine = {'00': {'after': {'G/1/0': 'fine00'}}, '01': {'after': {'G/1/0': 'fine01'}}}
        atlas.image = lambda story, key: ('overview', key)
        atlas.reading = threading.Lock()
        atlas.cut = atlas._cut
        pixels = {'fine00': bytes(range(16)) * 64, 'fine01': bytes(range(8)) * 32}
        atlas.pixels = {level: (lambda path, size: pixels[path]) for level in ('00', '01')}
        with patch.dict(api_map.ZOOMS, {3: ('01', 8), 4: ('01', 8), 5: ('00', 16)}), \
                patch.object(api_map.map_tiles, 'encode', side_effect=lambda px, w, h: (px, w, h)):
            px, w, h = atlas.tile('after', 'G/5/9/2')
            self.assertEqual((w, h), (2, 2))
            self.assertEqual(px, pixels['fine00'][(4 * 16 + 2) * 4:][:8] + pixels['fine00'][(5 * 16 + 2) * 4:][:8])
            px, w, h = atlas.tile('after', 'G/3/3/1')
            self.assertEqual(px, b''.join(pixels['fine01'][((4 + j) * 8 + 4) * 4:][:16] for j in range(4)))
            self.assertEqual(atlas.tile('after', 'G/2/1/0'), ('overview', 'G/1/0'))
            for bad in ('G/5/96/0', 'G/5/0/80', 'G/6/0/0', 'G/1/0/0', 'X/2/0/0', 'G/2/0'):
                self.assertIsNone(atlas.tile('after', bad), bad)
            self.assertIsNone(atlas.tile('later', 'G/2/1/0'))

    def test_changed_romfs_stops_serving_closer_tiles(self):
        atlas = object.__new__(api_map.Atlas)
        atlas.folder, atlas.stamp = self.folder, api_map.stamp(self.folder)
        (self.folder / 'romfs.bin').write_bytes(b'replaced')
        with self.assertRaisesRegex(ValueError, 'RomFS changed'):
            atlas._pixels('UI/Map/MainField/G_00-00_00_T.bntx.zs', 3000)

    def test_block_linear_offsets(self):
        # Block (5, 9) of a texture 10 x 10 blocks whose block of GOBs is 1 GOB tall: three GOBs a row, GOB row 1
        # (block rows 8 to 15) and GOB column 1 (blocks 4 to 7), so GOB number 1 * 3 + 1; inside it block column 1, row 1.
        offsets = api_map.map_tiles.offsets(10, 1)
        self.assertEqual(offsets[9 * 10 + 5], 4 * 512 + 0 * 256 + 0 * 64 + 1 * 32 + 1 * 16)
        self.assertEqual(len(set(api_map.map_tiles.offsets(250, 16))), 250 * 250)


class ZgwSourceTest(unittest.TestCase):
    """What a player can choose for "Add ZGW": the romfs folder, the mod folder around it, a TKMM .tkcl (read from
    the setup's prepared merge) or the mods folder holding one, with Linux spellings of folders and paths."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)

    def write(self, path, data=b'x'):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        return path

    def prepared(self, install, archive, locale='USen', name='a1b2'):
        """A prepared merge as installer/steps.py MergeMods leaves it."""
        folder = install / 'build-cache' / 'mods-prepared' / name
        self.write(folder / 'romfs' / 'Mals' / f'{locale}.Product.121.sarc.zs')
        self.write(folder / 'romfs' / 'Banc' / 'MainField' / 'x.bcett.byml.zs')
        (folder / 'prepare.stamp').write_text(f'archive={archive.name}\nsize={archive.stat().st_size}\n'
                                             f'tkmerge_id=1\ngame=1\nlocale={locale}\n', encoding='utf-8')
        return folder / 'romfs'

    def test_romfs_folder_and_the_mod_folder_around_it(self):
        romfs = self.write(self.root / 'ZGW' / 'romfs' / 'Mals' / 'USen.Product.121.sarc.zs').parents[1]
        self.assertEqual(api_map.zgw_overlay(romfs), romfs)
        self.assertEqual(api_map.zgw_overlay(self.root / 'ZGW'), romfs)

    def test_case_of_folder_names(self):
        # Linux tells case apart: a hand-copied mod can have ROMFS/, mals/ or BANC/.
        romfs = self.write(self.root / 'ZGW' / 'ROMFS' / 'mals' / 'USen.Product.121.sarc').parents[1]
        self.write(romfs / 'BANC' / 'b.byml', b'm-b')
        self.write(romfs / 'mals' / 'USen.Product.121.sarc', b'm-mals')
        self.assertEqual(api_map.zgw_overlay(self.root / 'ZGW'), romfs)
        self.assertEqual(set(api_map.overlay_dirs(romfs)), {'Mals/', 'Banc/'})
        base = MapTest.tiny_romfs(SimpleNamespace(root=self.root), {'Mals/USen.Product.121.sarc': b'v', 'Banc/a.byml': b'v-a'})
        with api_map.Layered(base, romfs) as rf:
            self.assertEqual(rf.read('Mals/USen.Product.121.sarc'), b'm-mals')
            self.assertEqual(rf.read('Banc/b.byml'), b'm-b')
            self.assertEqual(rf.read('Banc/a.byml'), b'v-a')

    def test_player_paths(self):
        home = Path.home()
        self.assertEqual(api_map.player_path('~/mods/ZGW'), home / 'mods' / 'ZGW')
        self.assertEqual(api_map.player_path('  "~/mods/ZGW"  '), home / 'mods' / 'ZGW')
        if os.name != 'nt':
            self.assertEqual(api_map.player_path(r'Z:\home\me\mods\ZGW'), Path('/home/me/mods/ZGW'))
            self.assertEqual(api_map.player_path('file:///home/me/My%20Mods'), Path('/home/me/My Mods'))
            with patch.dict(os.environ, {'WINEPREFIX': '/p'}):
                self.assertEqual(api_map.player_path(r'C:\users\me\ZGW'), Path('/p/drive_c/users/me/ZGW'))
        else:
            self.assertEqual(api_map.player_path(r'Z:\mods\ZGW'), Path(r'Z:\mods\ZGW'))   # a real drive here
            self.assertEqual(api_map.player_path('file:///C:/My%20Mods'), Path('C:/My Mods'))

    @unittest.skipIf(os.name == 'nt', 'Wine drive paths are only translated off Windows')
    def test_wine_path_reaches_the_folder(self):
        romfs = self.write(self.root / 'ZGW' / 'romfs' / 'Mals' / 'USen.Product.121.sarc.zs').parents[1]
        wine = 'Z:' + str(self.root / 'ZGW').replace('/', '\\')
        self.assertEqual(api_map.zgw_overlay(wine), romfs)

    def test_tkcl_reads_the_prepared_merge(self):
        install = self.root / 'TotK Recomp'
        tkcl = self.write(install / 'mods' / 'ZGW-1.0.8.tkcl', b'tkcl')
        romfs = self.prepared(install, tkcl)
        self.assertEqual(api_map.zgw_overlay(tkcl), romfs)               # found by the mods folder it sits in
        self.assertEqual(api_map.zgw_overlay(install / 'mods'), romfs)   # the mods folder holding it
        elsewhere = self.write(self.root / 'Downloads' / tkcl.name, b'tkcl')
        self.assertEqual(api_map.zgw_overlay(elsewhere, install), romfs)  # a copy elsewhere: the companion's install
        with self.assertRaisesRegex(ValueError, 'has not merged'):
            api_map.zgw_overlay(elsewhere)
        newer = self.write(install / 'mods' / 'ZGW-1.0.8.tkcl', b'tkcl, updated')   # a new size: merged again first
        with self.assertRaisesRegex(ValueError, 'run TotK Recomp Setup once'):
            api_map.zgw_overlay(newer)
        fresh = self.prepared(install, newer, name='c3d4')
        self.assertEqual(api_map.zgw_overlay(newer), fresh)

    def test_tkcl_merged_for_another_language(self):
        install = self.root / 'game'
        tkcl = self.write(install / 'mods' / 'ZGW.tkcl')
        self.prepared(install, tkcl, locale='EUde')
        with self.assertRaisesRegex(ValueError, 'merged for EUde'):
            api_map.zgw_overlay(tkcl)

    def test_choices_that_hold_no_zgw(self):
        empty = self.root / 'empty'
        empty.mkdir()
        with self.assertRaisesRegex(ValueError, 'no ZGW map files'):
            api_map.zgw_overlay(empty)
        with self.assertRaisesRegex(ValueError, 'does not exist'):
            api_map.zgw_overlay(self.root / 'missing')
        with self.assertRaisesRegex(ValueError, 'romfs folder or its .tkcl'):
            api_map.zgw_overlay(self.write(self.root / 'notes.txt'))
        self.write(self.root / 'two' / 'ZGW-a.tkcl')
        self.write(self.root / 'two' / 'zgw-b.TKCL')
        with self.assertRaisesRegex(ValueError, 'several ZGW'):
            api_map.zgw_overlay(self.root / 'two')

    def test_open_map_keeps_the_tkcl_as_the_choice(self):
        install = self.root / 'game'
        for name in ('index.json', 'romfs.bin'):
            self.write(install / 'romfs' / name, b'')
        tkcl = self.write(install / 'mods' / 'ZGW.tkcl', b'one')
        romfs = self.prepared(install, tkcl)
        app = server.App(self.root / 'state', install=install)
        seen = []

        class Fake:
            def __init__(self, folder, mod=None):
                seen.append(mod)
                self.folder = folder
                self.view = {'source': 'ZGW' if mod else 'vanilla'}

        with patch.object(api_map, 'Atlas', Fake):
            self.assertEqual(api_map.open_map(app, {}, {'zgw': str(tkcl)})[0], 200)
            self.assertEqual(seen, [romfs])
            stored = paths.read_json(self.root / 'state' / 'map-source.json')
            self.assertEqual(stored['zgw'], str(tkcl.resolve()))       # the archive, so a new merge is found again
            tkcl.write_bytes(b'updated')
            status, reply = api_map.open_map(app, {}, {})
            self.assertEqual((status, reply['vanilla']), (422, True))
            self.assertIn('run TotK Recomp Setup once', reply['error'])


class PickTest(unittest.TestCase):
    def test_a_picker_that_cannot_open_says_why(self):
        from installer.companion import api_manager
        p = patch.object(api_manager, 'native_dialogs', return_value=[])   # Tk alone; the desktop dialogs are below
        p.start()
        self.addCleanup(p.stop)
        failed = SimpleNamespace(returncode=1, stdout='', stderr='Traceback ...\n_tkinter.TclError: no display name '
                                 'and no $DISPLAY environment variable\n')
        with patch.object(api_manager.subprocess, 'run', return_value=failed):
            status, reply = api_manager._pick(None, {}, {'kind': 'zgwtkcl'})
        self.assertEqual((status, reply['path']), (200, None))
        self.assertIn('no $DISPLAY', reply['error'])
        with patch.object(api_manager.subprocess, 'run', side_effect=FileNotFoundError('python3')):
            self.assertIn('could not open', api_manager._pick(None, {}, {'kind': 'zgw'})[1]['error'])
        cancelled = SimpleNamespace(returncode=0, stdout='', stderr='')
        with patch.object(api_manager.subprocess, 'run', return_value=cancelled):
            self.assertEqual(api_manager._pick(None, {}, {'kind': 'zgw'})[1], {'path': None})
        chose = SimpleNamespace(returncode=0, stdout='/home/me/mods/ZGW.tkcl\n', stderr='')
        with patch.object(api_manager.subprocess, 'run', return_value=chose) as run:
            self.assertEqual(api_manager._pick(None, {}, {'kind': 'zgwtkcl'})[1]['path'], '/home/me/mods/ZGW.tkcl')
            self.assertEqual(run.call_args[0][0][-1], 'zgwtkcl')

    def test_linux_desktop_dialogs_come_before_tk(self):
        from installer.companion import api_manager
        which = {'zenity': '/usr/bin/zenity', 'kdialog': '/usr/bin/kdialog'}.get
        with patch.object(api_manager.sys, 'platform', 'linux'), \
                patch.object(api_manager.shutil, 'which', side_effect=which):
            with patch.dict(api_manager.os.environ, {'XDG_CURRENT_DESKTOP': 'GNOME'}):
                cmds = api_manager.native_dialogs('zgw')
                self.assertEqual([c[0] for c in cmds], ['/usr/bin/zenity', '/usr/bin/kdialog'])
                self.assertIn('--directory', cmds[0])
                self.assertIn('--getexistingdirectory', cmds[1])
            with patch.dict(api_manager.os.environ, {'XDG_CURRENT_DESKTOP': 'KDE'}):
                cmds = api_manager.native_dialogs('zgwtkcl')
                self.assertEqual(cmds[0][0], '/usr/bin/kdialog')
                self.assertEqual(cmds[0][-1], '*.tkcl *.TKCL|TKMM mod')
                self.assertIn('TKMM mod | *.tkcl *.TKCL', cmds[1])
        with patch.object(api_manager.sys, 'platform', 'win32'):
            self.assertEqual(api_manager.native_dialogs('zgw'), [])
        self.assertEqual(set(api_manager.NATIVE_KINDS), set(api_manager.PICK_KINDS) | {'zip'})

    def test_desktop_dialog_results(self):
        from installer.companion import api_manager
        run = lambda *replies: patch.object(api_manager.subprocess, 'run', side_effect=[
            r if isinstance(r, Exception) else SimpleNamespace(returncode=r[0], stdout=r[1], stderr=r[2]) for r in replies])
        cmds = [['zenity'], ['kdialog']]
        with patch.object(api_manager, 'native_dialogs', return_value=cmds):
            with run((0, '/home/me/mods/ZGW/romfs\n', 'Gtk-Message: mapped without a transient parent')):
                self.assertEqual(api_manager.native_pick('zgw'), {'path': '/home/me/mods/ZGW/romfs'})
            with run((1, '', 'Gtk-Message: mapped without a transient parent')):   # cancelled: no second dialog
                self.assertEqual(api_manager.native_pick('zgw'), {'path': None})
            with run((1, '', 'zenity: cannot open display'), (0, '/x\n', '')):
                self.assertEqual(api_manager.native_pick('zgw'), {'path': '/x'})
            with run(FileNotFoundError('zenity'), (134, '', 'qt.qpa.xcb: could not connect to display')):
                self.assertIsNone(api_manager.native_pick('zgw'))   # Tk next
        with patch.object(api_manager, 'native_pick', return_value={'path': '/y'}), \
                patch.object(api_manager.subprocess, 'run') as tk:
            self.assertEqual(api_manager._pick(None, {}, {'kind': 'zgw'}), (200, {'path': '/y'}))
            tk.assert_not_called()


if __name__ == '__main__':
    unittest.main()
