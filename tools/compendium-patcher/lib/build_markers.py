"""Build the ZGW Complete Map offline datasets on the player's own PC.

Combines:
- The player's stock ZGW 1.0.8 app.asar (159 custom ZGW chests + armor wiki pages)
- The player's Zelda Dungeon maps zip (public/totk/markers + src/totk.ts)
- The player's TotK Recomp romfs folder (romfs.bin + index.json: shrines, lightroots,
  koroks, caves, bubbulfrogs, bosses, chests, 253 quests, 135 vanilla armor pieces & shops)
- Optionally the player's installed ZGW mod Mals/USen.Product.*.sarc.zs (for the 67
  renamed vanilla armor pieces)

Writes the six JSON datasets the map edition reads from /dist/map-app/data/:
  map-markers.json, labels.json, objects.json, quests.json, outfits.json, save-index.json

Uses Python 3.14's built-in compression.zstd (shipped in TotK Recomp's build-kit\\python)
with a fallback to the third-party zstandard package. No Node.js or Pillow required.

RomFS, SARC, MSBT, BYML readers and the TotK map/quest/outfit extraction logic are adapted
from totk-progress (https://github.com/phatnguyen-v1/totk-progress, commit c839387),
licensed under the MIT License:

  MIT License
  Copyright (c) 2026 phatnguyen-v1
  Permission is hereby granted, free of charge, to any person obtaining a copy
  of this software and associated documentation files (the "Software"), to deal
  in the Software without restriction, including without limitation the rights
  to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
  copies of the Software, and to permit persons to whom the Software is
  furnished to do so, subject to the following conditions:
  The above copyright notice and this permission notice shall be included in all
  copies or substantial portions of the Software.
"""
import argparse
import html
import json
import math
import re
import struct
import sys
import time
from pathlib import Path

try:
    from compression import zstd as _stdlib_zstd
except ImportError:
    _stdlib_zstd = None

try:
    import zstandard as _pkg_zstd
except ImportError:
    _pkg_zstd = None


def _zstd_make_dict(raw: bytes):
    if _stdlib_zstd is not None:
        return _stdlib_zstd.ZstdDict(raw)
    if _pkg_zstd is not None:
        return _pkg_zstd.ZstdCompressionDict(raw)
    raise RuntimeError('Python 3.14 (compression.zstd) or the zstandard package is required.')


def _zstd_decompress(data: bytes, dic=None) -> bytes:
    if _stdlib_zstd is not None:
        return _stdlib_zstd.decompress(data, zstd_dict=dic) if dic is not None else _stdlib_zstd.decompress(data)
    if _pkg_zstd is not None:
        dz = _pkg_zstd.ZstdDecompressor(dict_data=dic) if dic is not None else _pkg_zstd.ZstdDecompressor()
        return dz.decompress(data, max_output_size=1 << 28)
    raise RuntimeError('Python 3.14 (compression.zstd) or the zstandard package is required.')


def _zstd_error_types():
    errs = []
    if _stdlib_zstd is not None:
        errs.append(_stdlib_zstd.ZstdError)
    if _pkg_zstd is not None:
        errs.append(_pkg_zstd.ZstdError)
    return tuple(errs) or (ValueError,)


# ---------------------------------------------------------------------------
# Minimal readers for TotK RomFS, SARC, MSBT, BYML (from totk-progress, MIT)
# ---------------------------------------------------------------------------

class Romfs:
    """TotK Recomp keeps the romfs as one romfs.bin plus index.json (path, offset, size)."""

    def __init__(self, folder):
        self.folder = Path(folder)
        index = json.loads((self.folder / 'index.json').read_text(encoding='utf-8'))
        self.files = {f['path']: (f['offset'], f['size']) for f in index['files']}
        self._dicts = None
        self._bin = open(self.folder / 'romfs.bin', 'rb')

    def close(self):
        if self._bin is not None:
            self._bin.close()
            self._bin = None

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()

    def raw(self, path: str) -> bytes:
        off, size = self.files[path]
        self._bin.seek(off)
        return self._bin.read(size)

    def find(self, prefix: str, suffix: str = '') -> list[str]:
        return sorted(p for p in self.files if p.startswith(prefix) and p.endswith(suffix))

    def dicts(self):
        if self._dicts is None:
            pack = sarc(_zstd_decompress(self.raw('Pack/ZsDic.pack.zs')))
            self._dicts = {n: _zstd_make_dict(d) for n, d in pack.items()}
        return self._dicts

    def decompress_bytes(self, data: bytes, path_hint: str = '') -> bytes:
        if path_hint.endswith('.pack.zs'):
            d = self.dicts().get('pack.zsdic')
        elif path_hint.endswith('.bcett.byml.zs'):
            d = self.dicts().get('bcett.byml.zsdic')
        else:
            d = self.dicts().get('zs.zsdic')
        zerrs = _zstd_error_types()
        for dic in (d, None):
            try:
                return _zstd_decompress(data, dic)
            except zerrs:
                continue
        raise ValueError(f'cannot decompress {path_hint or "<bytes>"}')

    def read(self, path: str) -> bytes:
        data = self.raw(path)
        if not path.endswith('.zs'):
            return data
        return self.decompress_bytes(data, path)


def sarc(data: bytes) -> dict[str, bytes]:
    """{name: bytes} of a SARC archive."""
    if data[:4] != b'SARC':
        raise ValueError('not a SARC archive')
    bom = data[6:8]
    e = '<' if bom == b'\xff\xfe' else '>'
    data_start = struct.unpack_from(e + 'I', data, 0x0C)[0]
    sfat = 0x14
    count = struct.unpack_from(e + 'H', data, sfat + 6)[0]
    nodes = [struct.unpack_from(e + 'IIII', data, sfat + 12 + i * 16) for i in range(count)]
    sfnt = sfat + 12 + count * 16
    names_start = sfnt + 8
    out = {}
    for _hash, attr, start, end in nodes:
        if attr & 0x01000000:
            name_off = (attr & 0xFFFF) * 4
            name = data[names_start + name_off:data.index(b'\0', names_start + name_off)].decode('utf-8')
        else:
            name = f'{_hash:08x}'
        out[name] = data[data_start + start:data_start + end]
    return out


def _clean_msbt_text(raw: bytes) -> str:
    """UTF-16LE text with control tags (0x0E group type size data, 0x0F close) removed."""
    out = []
    i = 0
    n = len(raw) // 2
    chars = struct.unpack(f'<{n}H', raw[:n * 2])
    while i < n:
        c = chars[i]
        if c == 0:
            break
        if c == 0x0E:
            size = chars[i + 3] if i + 3 < n else 0
            i += 4 + size // 2
            continue
        if c == 0x0F:
            i += 3
            continue
        out.append(chr(c))
        i += 1
    return ''.join(out)


def msbt(data: bytes) -> dict[str, str]:
    """{label: text} of an MSBT message file."""
    if data[:8] != b'MsgStdBn':
        raise ValueError('not an MSBT file')
    e = '<' if data[8:10] == b'\xff\xfe' else '>'
    sections = struct.unpack_from(e + 'H', data, 0x0E)[0]
    off = 0x20
    labels, texts = {}, []
    for _ in range(sections):
        magic = data[off:off + 4]
        size = struct.unpack_from(e + 'I', data, off + 4)[0]
        body = off + 16
        if magic == b'LBL1':
            groups = struct.unpack_from(e + 'I', data, body)[0]
            for g in range(groups):
                cnt, loff = struct.unpack_from(e + 'II', data, body + 4 + g * 8)
                p = body + loff
                for _ in range(cnt):
                    ln = data[p]
                    name = data[p + 1:p + 1 + ln].decode('utf-8')
                    idx = struct.unpack_from(e + 'I', data, p + 1 + ln)[0]
                    labels[name] = idx
                    p += 1 + ln + 4
        elif magic == b'TXT2':
            cnt = struct.unpack_from(e + 'I', data, body)[0]
            offs = [struct.unpack_from(e + 'I', data, body + 4 + i * 4)[0] for i in range(cnt)] + [size]
            texts = [_clean_msbt_text(data[body + offs[i]:body + offs[i + 1]]) for i in range(cnt)]
        off = body + size
        off = (off + 15) & ~15
    return {name: texts[idx] for name, idx in labels.items() if idx < len(texts)}


def byml(data: bytes):
    """Parse a BYML (v2-v7) document into Python objects."""
    e = '<' if data[:2] == b'YB' else '>'
    _ver, key_off, str_off, root_off = struct.unpack_from(e + 'HIII', data, 2)

    def strtab(off):
        if not off:
            return []
        cnt = int.from_bytes(data[off + 1:off + 4], 'little' if e == '<' else 'big')
        offs = struct.unpack_from(e + f'{cnt}I', data, off + 4)
        return [data[off + o:data.index(b'\0', off + o)].decode('utf-8') for o in offs]

    keys, strings = strtab(key_off), strtab(str_off)

    def value(t, raw):
        if t == 0xA0:
            return strings[raw]
        if t == 0xD0:
            return bool(raw)
        if t == 0xD1:
            return struct.unpack(e + 'i', struct.pack(e + 'I', raw))[0]
        if t == 0xD2:
            return struct.unpack(e + 'f', struct.pack(e + 'I', raw))[0]
        if t == 0xD3:
            return raw
        if t in (0xD4, 0xD5, 0xD6):
            return struct.unpack_from(e + {0xD4: 'q', 0xD5: 'Q', 0xD6: 'd'}[t], data, raw)[0]
        if t == 0xFF:
            return None
        if t in (0xC0, 0xC1, 0x20, 0x21):
            return node(raw)
        return raw

    def node(off):
        t = data[off]
        cnt = int.from_bytes(data[off + 1:off + 4], 'little' if e == '<' else 'big')
        if t == 0xC0:
            types = data[off + 4:off + 4 + cnt]
            vals = off + 4 + ((cnt + 3) & ~3)
            return [value(types[i], struct.unpack_from(e + 'I', data, vals + i * 4)[0]) for i in range(cnt)]
        if t == 0xC1:
            out = {}
            for i in range(cnt):
                p = off + 4 + i * 8
                k = int.from_bytes(data[p:p + 3], 'little' if e == '<' else 'big')
                vt = data[p + 3]
                out[keys[k]] = value(vt, struct.unpack_from(e + 'I', data, p + 4)[0])
            return out
        raise ValueError(f'unsupported BYML node 0x{t:02x}')

    return node(root_off) if root_off else None


def mmh3(text: str, seed: int = 0) -> int:
    key = text.encode('utf-8')
    h = seed
    c1, c2 = 0xCC9E2D51, 0x1B873593
    n = len(key) // 4
    for i in range(n):
        k = struct.unpack_from('<I', key, i * 4)[0]
        k = (k * c1) & 0xFFFFFFFF
        k = ((k << 15) | (k >> 17)) & 0xFFFFFFFF
        k = (k * c2) & 0xFFFFFFFF
        h ^= k
        h = ((h << 13) | (h >> 19)) & 0xFFFFFFFF
        h = (h * 5 + 0xE6546B64) & 0xFFFFFFFF
    tail = key[n * 4:]
    k = 0
    if len(tail) >= 3:
        k ^= tail[2] << 16
    if len(tail) >= 2:
        k ^= tail[1] << 8
    if tail:
        k ^= tail[0]
        k = (k * c1) & 0xFFFFFFFF
        k = ((k << 15) | (k >> 17)) & 0xFFFFFFFF
        k = (k * c2) & 0xFFFFFFFF
        h ^= k
    h ^= len(key)
    h ^= h >> 16
    h = (h * 0x85EBCA6B) & 0xFFFFFFFF
    h ^= h >> 13
    h = (h * 0xC2B2AE35) & 0xFFFFFFFF
    h ^= h >> 16
    return h


# ---------------------------------------------------------------------------
# ASAR reader (reads ZGW chests + wiki pages straight from stock app.asar)
# ---------------------------------------------------------------------------

class AsarReader:
    def __init__(self, path):
        self.path = Path(path)
        self._f = open(self.path, 'rb')
        head = self._f.read(16)
        header_size = struct.unpack('<I', head[4:8])[0]
        json_len = struct.unpack('<I', head[12:16])[0]
        self._base = 8 + header_size
        root = json.loads(self._f.read(json_len).decode('utf-8'))
        self.files = {}

        def walk(node, prefix):
            for name, entry in node.get('files', {}).items():
                p = f'{prefix}/{name}'
                if 'files' in entry:
                    walk(entry, p)
                else:
                    self.files[p] = (int(entry['offset']), int(entry['size']))

        walk(root, '')

    def close(self):
        if self._f is not None:
            self._f.close()
            self._f = None

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()

    def read_text(self, path: str) -> str:
        off, size = self.files[path]
        self._f.seek(self._base + off)
        return self._f.read(size).decode('utf-8')


# ---------------------------------------------------------------------------
# RomFS extractors: map_data, quests, outfits (from totk-progress, MIT)
# ---------------------------------------------------------------------------

SCHEMA_SITES = {
    'Obj_AutoBuilderDraft_00': 'SmeltShopGolem_10', 'Obj_AutoBuilderDraft_01': 'MinusField_Rito',
    'Obj_AutoBuilderDraft_02': 'SmeltShopGolem_01', 'Obj_AutoBuilderDraft_03': 'SmeltShopGolem_03',
    'Obj_AutoBuilderDraft_04': 'MinusField_Hateno', 'Obj_AutoBuilderDraft_05': 'SmeltShopGolem_09',
    'Obj_AutoBuilderDraft_06': 'SmeltShopGolem_06', 'Obj_AutoBuilderDraft_07': 'SmeltShopGolem_02',
    'Obj_AutoBuilderDraft_08': 'SmeltShopGolem_07', 'Obj_AutoBuilderDraft_09': 'MinusField_Goron',
    'Obj_AutoBuilderDraft_10': 'MinusField_StartPoint', 'Obj_AutoBuilderDraft_11': 'MinusField_StartPoint',
}
BOSSES = {
    'Giant': 'hinoxes', 'Golem': 'taluses', 'Sandworm': 'moldugas',
    'Zonau': 'flux_constructs', 'Mogurudo': 'froxes', 'Drake': 'gleeoks',
}
KOROK_ACTORS = ('Npc_HiddenKorokFly', 'Npc_HiddenKorokGround')
HIDE_TYPES = {
    None: 'Lift the rock', 1: 'Glowing light', 2: 'Dive through the light', 3: 'Flower trail', 4: 'Race to the goal',
    5: 'Moving light', 6: 'Complete the rock pattern', 7: 'Offering plate', 8: 'Pinwheel balloons',
    9: 'Shoot the balloon', 10: 'Hanging acorn', 11: 'Land on the target', 12: 'Provide shelter',
    13: 'Repair the roof', 15: 'Block puzzle', 17: 'Catch the light', 18: 'Touch the target', 19: 'Catch the seed',
    20: 'Pull the plug', 23: 'Through the roof', 24: 'Boulder stand', 25: 'Ring the bell',
}
MARKER_PLACES = re.compile(r'^(DemonStatue_\d+|SmallDemonStatue|SmeltShopGolem_\d+|ForgeShopGolem)$')
PLACE_CATEGORIES = re.compile(r'^(City|Dungeon|SkyArchipelago|Stable|SpotBig.*|SpotMiddle\w+)$')
DATA_KEYS = [
    'shrines', 'lightroots', 'hidden_koroks', 'carry_koroks', 'bubbuls', 'locations', 'caves', 'wells', 'chasms',
    'skyview_towers', 'great_fairies', 'hinoxes', 'taluses', 'moldugas', 'flux_constructs', 'froxes', 'gleeoks',
    'lynels', 'old_maps', 'sages_wills', 'addison_signposts', 'schema_stones', 'yiga_schematics', 'dragon_tears',
    'armor_chests', 'treasure_chests',
]
SHOP_ACTORS = ('Npc_', 'TwnObj_DemonStatue', 'FldObj_AmosStatue')

QUEST_CATEGORY = {'Main': 'main', 'ImportantMini': 'side_adventure', 'Sub': 'shrine', None: 'side_quest'}

SLOTS = {'Head': 'head', 'Upper': 'body', 'Lower': 'legs'}
TOWN_CATEGORIES = ('City', 'District', 'Stable')
SETS = {
    'Hylia': 'Hylian set', 'HyliaArmor': "Soldier's set", 'Climb': 'Climbing set', 'Sheikah': 'Stealth set',
    'NightGlow': 'Radiant set', 'Gerudo': 'Desert Voe set', 'Goron': 'Flamebreaker set', 'Rito': 'Snowquill set',
    'Zora': 'Zora set', 'Rubber': 'Rubber set', 'Power': 'Barbarian set', 'Korok': 'Set of the Wild',
    'RoyalGuard': 'Royal Guard set', 'Ancient': 'Divine Helms', 'Dark': 'Dark set', 'Phantom': 'Phantom set',
    'PhantomGanon': 'Evil Spirit set', 'Tingle': "Tingle's set", 'Kishin': 'Fierce Deity set',
    'OcarinaOfTime': 'Set of Time', 'WindWaker': 'Set of the Wind', 'TwilightPrincess': 'Set of Twilight',
    'SkywardSword': 'Set of the Sky', 'Zelda1': 'Set of the Hero', 'Awakening': 'Set of Awakening',
    'ChemicalFire': 'Ember set', 'ChemicalIce': 'Frostbite set', 'ChemicalElectric': 'Charged set',
    'Diving': 'Glide set', 'LightEmission': "Miner's set", 'MagicArmor': 'Mystic set', 'NotSlippy': 'Froggy set',
    'UnderGround': 'Depths set', 'Yiga': 'Yiga set', 'Zonanium': 'Zonaite set', 'Archaic': 'Archaic set',
}
GROUPS = {
    **{n: 'Gerudo jewelry' for n in ('024', '025', '026', '027', '028', '029')},
    **{n: 'Monster masks' for n in ('045', '055', '056', '1125', '022')},
    **{n: 'Archaic set' for n in ('1043', '1044')},
    **{n: 'Boots' for n in ('049', '141')},
}
EFFECTS = {
    'ResistCold': 'Cold resistance', 'ResistHot': 'Heat resistance', 'ResistElectric': 'Shock resistance',
    'ResistBurn': 'Flame guard', 'ResitLightning': 'Lightning proof', 'SwimSpeedUp': 'Swim speed up',
    'QuietnessUp': 'Stealth up', 'ClimbSpeedUp': 'Climb speed up', 'AttackUp': 'Attack up',
    'AttackUpCold': 'Attack up (cold)', 'AttackUpHot': 'Attack up (heat)', 'AttackUpThunderstorm': 'Attack up (storms)',
    'SandMoveUp': 'Sand speed up', 'SnowMoveUp': 'Snow speed up', 'MiasmaGuard': 'Gloom resistance',
    'NightGlow': 'Glows at night', 'LightEmission': 'Glow', 'DivingMobilityUp': 'Skydive mobility up',
    'NotSlippy': 'Slip resistance', 'RupeeGuard': 'Rupee padding', 'DecreaseZonauEnergy': 'Zonaite charge up',
    'EnableUseSwordBeam': 'Master Sword beam up', 'MaskMoriblin': 'Disguise (Moblins)',
    'MaskLizalfos': 'Disguise (Lizalfos)', 'MaskLynel': 'Disguise (Lynels)', 'MaskAll': 'Disguise (monsters)',
    'MaskBokoblin': 'Disguise (Bokoblins)', 'MaskHorablin': 'Disguise (Horriblins)', 'Disguise': 'Disguise',
}


def basename(path: str) -> str:
    return path.rsplit('/', 1)[-1].split('.', 1)[0] if path else ''


def pos(t) -> dict:
    return {'x': round(t[0], 2), 'y': round(t[1], 2), 'z': round(t[2], 2)}


def p3(t) -> list:
    t = t if isinstance(t, (list, tuple)) else [t['x'], t['y'], t['z']]
    return [round(t[0], 1), round(t[1], 1), round(t[2], 1)]


def _dist(a, b) -> float:
    return sum((a[i] - b[i]) ** 2 for i in range(3)) ** 0.5


def _nearest(points, t, within=None):
    best = min(points, key=lambda p: _dist(p, t), default=None)
    return best if best is not None and (within is None or _dist(best, t) <= within) else None


def flower_trails(flowers, link=60):
    n = len(flowers)
    parent = list(range(n))

    def find(i):
        while parent[i] != i:
            parent[i] = parent[parent[i]]
            i = parent[i]
        return i

    for i in range(n):
        for j in range(i + 1, n):
            if _dist(flowers[i][0], flowers[j][0]) < link:
                parent[find(i)] = find(j)
    groups = {}
    for i in range(n):
        groups.setdefault(find(i), []).append(i)
    trails = []
    for idx in groups.values():
        first = [i for i in idx if flowers[i][1] == 1]
        cur = first[0] if first else idx[0]
        order, rest = [cur], set(idx) - {cur}
        while rest:
            cur = min(rest, key=lambda i: _dist(flowers[i][0], flowers[cur][0]))
            order.append(cur)
            rest.remove(cur)
        trails.append([flowers[i][0] for i in order])
    return trails


def carry_routes(carry):
    out = []
    for g, t, links in carry.values():
        if g != 'KorokCarryPassenger_Pair':
            continue
        for d in links:
            dest = carry.get(d)
            if dest and dest[0] == 'KorokCarry_Destination':
                out.append((t, dest[1]))
                break
    return out


def extract_map_data(rf: Romfs, mals: dict, gd: dict, pouch_rows: list, log):
    def msgs(name):
        f = f'{name}.msbt'
        return msbt(mals[f]) if f in mals else {}

    names = {**msgs('LocationMsg/Location'), **msgs('LocationMsg/Dungeon')}
    drafts = msgs('ActorMsg/AutoBuilderDraft')
    items = msgs('ActorMsg/PouchContent')
    npcs = msgs('ActorMsg/Npc')
    creatures = msgs('ActorMsg/PictureBook')
    data = {k: [] for k in DATA_KEYS}
    placed = {}

    def item_name(actor):
        parts = actor.split('_')
        while parts:
            n = items.get('_'.join(parts) + '_Name')
            if n:
                return n
            parts.pop()
        return ''

    log('  Reading game locations and placement data ...')
    places, tear_areas = {}, {}
    for field in ('MainField', 'MinusField'):
        la = byml(rf.read(f'Banc/{field}/LocationArea/{field}.locationarea.byml.zs')) or {}
        for cat, entries in la.items():
            for e in entries or []:
                name = basename(e['LocationName'])
                trans = e.get('Trans') or []
                if not trans:
                    continue
                places[name] = trans[0]
                display = names.get(name, name)
                if cat == 'Shrine':
                    data['shrines'].append({
                        'internal_name': name, 'display_name': display,
                        'completion_hash': mmh3(f'DungeonState.{name}'), 'position': pos(trans[0]),
                    })
                elif cat == 'CheckPoint':
                    data['lightroots'].append({
                        'internal_name': name, 'display_name': display,
                        'completion_hash': mmh3(f'ArrivalPointState.{name}'), 'position': pos(trans[0]),
                    })
                elif cat in ('CaveEntranceNormal', 'CaveEntranceSpecial', 'CaveEntranceWell'):
                    key = {'CaveEntranceNormal': 'caves', 'CaveEntranceSpecial': 'chasms', 'CaveEntranceWell': 'wells'}[cat]
                    if key == 'caves' and name.startswith('DeepHole'):
                        key = 'chasms'
                    for t in trans:
                        data[key].append({
                            'internal_name': name, 'display_name': display,
                            'completion_hash': mmh3(f'IsVisitLocation.{name}'), 'position': pos(t),
                        })
                    markers = e.get('CaveMarkerInfo') or []
                    if markers and not any(b['internal_name'] == name for b in data['bubbuls']):
                        data['bubbuls'].append({
                            'internal_name': name, 'display_name': display,
                            'completion_hash': mmh3(f'IsGetCaveMasterMedal.{name}'),
                            'position': pos(markers[0]['Trans']),
                        })
                elif cat == 'Tower':
                    data['skyview_towers'].append({
                        'internal_name': name, 'display_name': display,
                        'completion_hash': mmh3(f'IsOpenCannon.{name}'), 'position': pos(trans[0]),
                    })
                elif cat == 'DragonTears':
                    tear_areas[name] = (
                        names.get(name) or f"Dragon's Tear {int(name[-2:])}" if name[-2:].isdigit() else display,
                        trans[0],
                    )
                elif PLACE_CATEGORIES.match(cat):
                    data['locations'].append({
                        'display_name': display, 'completion_hash': mmh3(f'IsVisitLocation.{name}'),
                        'position': pos(trans[0]), 'kind': cat,
                    })
        rb = byml(rf.read(f'Banc/{field}/RecycleBox/{field}.recyclebox.byml.zs')) or {}
        for iid, e in rb.items():
            data['locations'].append({
                'display_name': 'Device Dispenser', 'completion_hash': mmh3(f'RecycleBoxData.{iid}.IsVisit'),
                'position': pos(e['Trans']), 'kind': 'Dispenser',
            })

    hk = byml(rf.read('Banc/MainField/HiddenKorok/MainField.hiddenkorok.byml.zs'))

    rx = re.compile(
        r'Banc/(MainField|MinusField)/([A-J]-\d_(Static|Dynamic)|Sky/.*|Cave/.*|DeepHole/.*|LargeDungeon/.*|Castle/.*)\.bcett\.byml\.zs$'
    )
    korok_kind, seen = {}, set()
    flowers, start_blocks, landing_blocks, vine_pots, carry, markers, frogs = [], [], [], [], {}, {}, {}
    tears, fairies = [], {}
    bool_flags = {x['Hash'] for x in (gd.get('Bool') or [])}
    treasure_maps = {}
    for row in pouch_rows:
        if row.get('TreasureMapContent'):
            treasure_maps[row['__RowId']] = basename(row['TreasureMapContent'])

    for path in rf.find('Banc/'):
        if not rx.match(path):
            continue
        for a in (byml(rf.read(path)) or {}).get('Actors') or []:
            g, h, t = a.get('Gyaml') or '', a.get('Hash'), a.get('Translate')
            if not h or not t or h in seen:
                continue
            if g.startswith(SHOP_ACTORS):
                placed.setdefault(g, []).append(t)
            if g in KOROK_ACTORS:
                korok_kind[h] = (g, (a.get('Dynamic') or {}).get('HideType'))
            elif g == 'Obj_Plant_Korok_A_01':
                flowers.append((t, (a.get('Dynamic') or {}).get('TrackingFlowerType')))
            elif g.startswith('Enemy_CaveMaster'):
                frogs.setdefault((a.get('Dynamic') or {}).get('LocationName', ''), t)
            elif g == 'LocationMarker':
                loc = (a.get('Dynamic') or {}).get('Location', '')
                if MARKER_PLACES.match(loc):
                    markers.setdefault(loc, t)
            elif g == 'FldObj_KorokStartingBlock_A_01':
                start_blocks.append(t)
            elif g == 'FldObj_KorokGoalBlock_A_02':
                landing_blocks.append(t)
            elif g == 'Obj_KorokPotFixedVine_A_01':
                vine_pots.append(t)
            elif g in ('KorokCarry_Destination', 'KorokCarryPassenger_Pair'):
                carry[h] = (g, t, [l.get('Dst') for l in a.get('Links') or []])
            elif g == 'FldObj_DragonTears_01':
                tears.append(t)
            elif re.match(r'Npc_DressFairy_\d\d$', g):
                fairies.setdefault(g, t)

            if g.startswith('Enemy_Lynel'):
                seen.add(h)
                data['lynels'].append({
                    'display_name': creatures.get(g.replace('_Boss', '') + '_Name') or 'Lynel',
                    'position': pos(t), 'actor': g,
                })
            elif g.startswith('Enemy_'):
                kind = g.split('_')[1]
                if kind in BOSSES and mmh3(f'IsDefeatBossEnemy.{h}') in bool_flags:
                    seen.add(h)
                    data[BOSSES[kind]].append({
                        'completion_hash': mmh3(f'IsDefeatBossEnemy.{h}'), 'position': pos(t), 'actor': g,
                    })
            elif g == 'Npc_CraftSignboard001':
                seen.add(h)
                data['addison_signposts'].append({'guid_hash': str(h), 'position': pos(t)})
            elif g.startswith('TBox_'):
                drop = (a.get('Dynamic') or {}).get('Drop__DropActor', '')
                if drop == 'Obj_SageWill':
                    seen.add(h)
                    data['sages_wills'].append({'guid_hash': str(h), 'position': pos(t)})
                elif drop in treasure_maps:
                    seen.add(h)
                    data['old_maps'].append({
                        'completion_hash': mmh3(f'IsFindTreasureMap.{treasure_maps[drop]}'),
                        'position': pos(t), 'display_name': f'Old map ({drop[-2:]})',
                    })
                elif drop.startswith('Obj_AutoBuilderDraftAssassin_'):
                    seen.add(h)
                    data['yiga_schematics'].append({
                        'completion_hash': mmh3(f'ReadyMadeAutoBuilderDraft.{drop}.IsOwned'),
                        'display_name': drafts.get(f'{drop}_Name', drop), 'position': pos(t),
                    })
                else:
                    seen.add(h)
                    key = 'armor_chests' if drop.startswith('Armor_') else 'treasure_chests'
                    data[key].append({
                        'guid_hash': str(h), 'position': pos(t),
                        **({'drop': drop} if key == 'armor_chests' else {}),
                        'display_name': item_name(drop) or ('Armor' if key == 'armor_chests' else 'Treasure chest'),
                    })

    trails = flower_trails(flowers)
    pairs = carry_routes(carry)
    for iid, t in (hk.get('HiddenKorok') or {}).items():
        _, hide = korok_kind.get(int(iid), ('', None))
        o = {
            'completion_hash': mmh3(f'IsAppearKorok.{iid}'), 'position': pos(t),
            'type': HIDE_TYPES.get(hide, 'Korok seed'), 'internalHash': hex(int(iid)),
        }
        if hide == 10 and _nearest(vine_pots, t, 30):
            o['type'] = 'Acorn in a hole'
        elif hide == 3 and trails:
            trail = min(trails, key=lambda tr: _dist(tr[-1], t))
            o['path'] = {'flowers': [{'position': pos(f)} for f in trail]}
        elif hide == 4 and start_blocks:
            o['path'] = {'start': pos(_nearest(start_blocks, t)), 'end': pos(t)}
        elif hide == 11 and start_blocks and landing_blocks:
            o['path'] = {'start': pos(_nearest(start_blocks, t)), 'end': pos(_nearest(landing_blocks, t))}
        data['hidden_koroks'].append(o)

    for iid, t in (hk.get('CarryKorok') or {}).items():
        o = {
            'completion_hash': mmh3(f'KorokCarryProgress.{iid}'), 'position': pos(t),
            'type': 'Korok friends', 'internalHash': hex(int(iid)),
        }
        start = min(pairs, key=lambda p: _dist(p[1], t)) if pairs else None
        if start and _dist(start[1], t) < 5:
            o['path'] = {'start': pos(start[0]), 'end': pos(t)}
        data['carry_koroks'].append(o)

    known = {o['internal_name'] for o in data['bubbuls']}
    for loc, t in sorted(frogs.items()):
        flag = mmh3(f'IsGetCaveMasterMedal.{loc}')
        if loc and loc not in known and flag in bool_flags:
            data['bubbuls'].append({
                'internal_name': loc, 'display_name': names.get(loc, loc),
                'completion_hash': flag, 'position': pos(t),
            })

    shown = {o['completion_hash'] for o in data['locations']}
    for loc, t in sorted(markers.items()):
        flag = mmh3(f'IsVisitLocation.{loc}')
        if flag in bool_flags and flag not in shown:
            data['locations'].append({
                'display_name': names.get(loc, loc), 'completion_hash': flag,
                'position': pos(t), 'kind': 'Marker',
            })

    for name, (display, t) in sorted(tear_areas.items()):
        flag = mmh3(f'Complete_{name}')
        if flag in bool_flags:
            spot = _nearest(tears, t, 600) or t
            data['dragon_tears'].append({
                'internal_name': name, 'display_name': display,
                'completion_hash': flag, 'position': pos(spot),
            })

    for g, t in sorted(fairies.items()):
        flag = mmh3(f'IsAppear_{g[4:]}')
        if flag in bool_flags:
            data['great_fairies'].append({
                'display_name': npcs.get(f'{g}_Name', 'Great Fairy'),
                'completion_hash': flag, 'position': pos(t),
            })

    for draft, site in SCHEMA_SITES.items():
        if site in places:
            data['schema_stones'].append({
                'completion_hash': mmh3(f'ReadyMadeAutoBuilderDraft.{draft}.IsOwned'),
                'display_name': drafts.get(f'{draft}_Name', draft), 'position': pos(places[site]),
            })

    return data, placed


def extract_quests(rf: Romfs, mals: dict, gd: dict, log):
    log('  Reading quests and prerequisites ...')
    table_path = rf.find('RSDB/Challenge.Product.', '.rstbl.byml.zs')[-1]
    rows = byml(rf.read(table_path))

    def msgs(name):
        f = f'{name}.msbt'
        return msbt(mals[f]) if f in mals else {}

    npc_names = msgs('ActorMsg/Npc')
    loc_names = {**msgs('LocationMsg/Location'), **msgs('LocationMsg/Dungeon')}

    bool_def = {x['Hash']: int(bool(x.get('DefaultValue', 0))) for x in gd.get('Bool', [])}
    enum_def = {x['Hash']: {'order': list(x['Values']), 'default': x.get('DefaultValue')} for x in gd.get('Enum', [])}
    exp_def = {x['Hash']: [list(i) for i in x['Values']] for x in gd.get('BoolExp', [])}
    step_enum_to_quest = {mmh3(f'Step_{basename(r["__RowId"])}'): basename(r['__RowId']) for r in rows}
    logic = {'exprs': {}, 'bools': {}, 'enums': {}}

    def collect(h, seen_quests):
        if str(h) in logic['exprs'] or h not in exp_def:
            return
        prog = exp_def[h]
        logic['exprs'][str(h)] = prog
        for ins in prog:
            op, arg = ins[0], (ins[1] if len(ins) > 1 else None)
            if op == 0 and arg in bool_def:
                logic['bools'][str(arg)] = bool_def[arg]
            elif op in (1, 12) and arg in enum_def:
                logic['enums'][str(arg)] = enum_def[arg]
                if arg in step_enum_to_quest:
                    seen_quests.add(step_enum_to_quest[arg])
            elif op == 10:
                collect(arg, seen_quests)

    def requirement(flag_name):
        h = mmh3(flag_name)
        needs = set()
        if h in exp_def:
            collect(h, needs)
            stack, seen_e = [h], set()
            while stack:
                e = stack.pop()
                if e in seen_e:
                    continue
                seen_e.add(e)
                for ins in exp_def.get(e, []):
                    if ins[0] in (1, 12) and len(ins) > 1 and ins[1] in step_enum_to_quest:
                        needs.add(step_enum_to_quest[ins[1]])
                    elif ins[0] == 10 and len(ins) > 1:
                        stack.append(ins[1])
            return {'kind': 'exp', 'hash': h, 'name': flag_name, 'quests': sorted(needs)}
        if h in bool_def:
            logic['bools'][str(h)] = bool_def[h]
            return {'kind': 'bool', 'hash': h, 'name': flag_name, 'quests': []}
        return {'kind': 'unknown', 'hash': h, 'name': flag_name, 'quests': []}

    def dest_points(dest):
        found = []

        def walk(o):
            if isinstance(o, dict):
                if {'X', 'Y', 'Z'} <= o.keys():
                    found.append([round(o['X'], 1), round(o['Y'], 1), round(o['Z'], 1)])
                    return
                for v in o.values():
                    walk(v)
            elif isinstance(o, list):
                for v in o:
                    walk(v)

        walk(dest)
        uniq = []
        for p in found:
            if p not in uniq:
                uniq.append(p)
        return uniq

    def tidy(text):
        return re.sub(r'\n{3,}', '\n\n', text.replace('\r', '')).strip()

    quests = []
    for row in rows:
        qid = basename(row['__RowId'])
        info = msgs(f'ChallengeMsg/Info_{qid}')
        if row.get('IsListAdventureLog') is False or 'Name' not in info:
            continue
        giver = basename(row.get('RequestActor'))
        region = basename(row.get('RequestLocation'))
        steps = []
        for s in row['Steps']:
            steps.append({
                'name': s['Name'],
                'hash': mmh3(s['Name']),
                'text': tidy(info.get(s['Name'], '')),
                'points': dest_points(s.get('DestinationPoint')),
            })
        if not any(s['name'] == 'Complete' for s in steps) and 'Complete' in info:
            steps.append({'name': 'Complete', 'hash': mmh3('Complete'), 'text': tidy(info['Complete']), 'points': []})

        giver_pts = []
        for s in row['Steps']:
            for dpt in s.get('DestinationPoint') or []:
                if isinstance(dpt, dict) and dpt.get('Actor') == row.get('RequestActor'):
                    for p in dest_points(dpt):
                        if p not in giver_pts:
                            giver_pts.append(p)
        exact = bool(giver_pts)
        if not giver_pts:
            giver_pts = next((s['points'] for s in steps if s['points']), [])
        dep = row.get('DependFlagName')
        quests.append({
            'id': qid,
            'name': info['Name'],
            'category': QUEST_CATEGORY.get(row.get('Category'), 'side_quest'),
            'sort': row.get('SortIndex', 99999),
            'giver': npc_names.get(f'{giver}_Name', ''),
            'region': loc_names.get(region, region),
            'flag': mmh3(f'Step_{qid}'),
            'giver_actor': giver,
            'start': {'points': giver_pts[:4], 'exact': exact},
            'requires': requirement(dep) if dep else None,
            'steps': steps,
        })

    quests.sort(key=lambda q: (q['category'], q['sort'], q['name']))
    by_actor = {}
    for q in quests:
        a = q['giver_actor'].lower()
        if a.startswith(('npc_', 'subchallnpc')):
            by_actor.setdefault(q['giver_actor'], []).append(q)
    for group in by_actor.values():
        group.sort(key=lambda q: q['sort'])
        for prev, q in zip(group, group[1:]):
            if q['sort'] - prev['sort'] == 1:
                q['after'] = prev['id']

    return {'quests': quests, 'logic': logic}


def extract_outfits(rf: Romfs, mals: dict, pouch_rows: list, map_data: dict, placed: dict, lang: str, log):
    log('  Reading armor sets, upgrades and shops ...')

    def msgs(name):
        f = f'{name}.msbt'
        return msbt(mals[f]) if f in mals else {}

    def effect_label(kind):
        return EFFECTS.get(kind, re.sub(r'(?<=[a-z])(?=[A-Z])', ' ', kind)) if kind and kind != 'None' else ''

    def pack_params(actor):
        path = f'Pack/Actor/{actor}.pack.zs'
        if path not in rf.files:
            return {}, {}
        files = sarc(rf.read(path))
        armor = next((byml(d) for n, d in files.items() if n.startswith('Component/ArmorParam/')), {})
        table = next((byml(d) for n, d in files.items() if n.startswith('GameParameter/GameParameterTable/')), {})
        ref = ((table or {}).get('Components') or {}).get('EnhancementMaterial', '').lstrip('?')
        enh = byml(files[ref]) if ref in files else {}
        return armor or {}, enh or {}

    def shop_lists():
        out = {}
        for path in rf.find('Pack/Actor/', '.pack.zs'):
            actor = basename(path)
            if not actor.startswith(('Npc_', 'TwnObj_DemonStatue', 'FldObj_AmosStatue')):
                continue
            try:
                files = sarc(rf.read(path))
            except Exception:
                continue
            param = next((d for n, d in files.items() if n.startswith('Component/ShopParam/')), None)
            if param is None:
                continue
            items = []
            for g in byml(param).get('GoodsList') or []:
                item = basename(g.get('Actor', ''))
                if item.startswith('Armor_'):
                    req = g.get('ReleaseRequirements') or {}
                    later = bool(req.get('IsCheckReleaseGameData') and req.get('ReleaseGameData'))
                    items.append((
                        item, bool(req.get('IsCheckGetFlag')) and not later, later,
                        g.get('PriceOffset') or 0, g.get('Currency') or 'Rupee',
                    ))
            if items:
                out[actor] = items
        return out

    items, npcs = msgs('ActorMsg/PouchContent'), msgs('ActorMsg/Npc')
    pouch = {r['__RowId']: r for r in pouch_rows}
    armor = {a: r for a, r in pouch.items() if r.get('PouchCategory') == 'Armor'}

    def name(actor):
        return (items.get(f'{actor}_Name') or '').strip()

    def item_id(actor):
        alt = re.sub(r'^(?:Item|Animal)_([A-Za-z]+)_', r'Item_\1Get_', actor)
        return alt if not name(actor) and name(alt) else actor

    loc_names = {**msgs('LocationMsg/Location'), **msgs('LocationMsg/Dungeon')}
    towns = []
    for field in ('MainField', 'MinusField'):
        la = byml(rf.read(f'Banc/{field}/LocationArea/{field}.locationarea.byml.zs')) or {}
        for cat in TOWN_CATEGORIES:
            for e in la.get(cat) or []:
                loc = basename(e['LocationName'])
                if e.get('Trans') and loc_names.get(loc):
                    towns.append((loc_names[loc], p3(e['Trans'][0])))
    markers = [
        (o['display_name'], p3(o['position']))
        for k in ('locations', 'caves', 'wells', 'chasms', 'shrines')
        for o in map_data.get(k, []) if o.get('display_name')
    ]

    def place(pt, shop=False):
        d2 = lambda m: (m[1][0] - pt[0]) ** 2 + (m[1][2] - pt[2]) ** 2 + (m[1][1] - pt[1]) ** 2
        near = [m for m in towns if d2(m) < 300 ** 2] if shop else []
        best = min(near or markers, key=d2, default=None)
        return best[0] if best else ''

    nxt = {a: basename(r.get('ArmorNextRankActor', '')) for a, r in armor.items()}
    upgraded = set(filter(None, nxt.values()))
    pieces, by_actor, seen_names = [], {}, set()
    for base in sorted(
        armor,
        key=lambda a: (int(re.match(r'Armor_(\d+)', a).group(1)) if re.match(r'Armor_\d+', a) else 1e9, a),
    ):
        nm = name(base)
        slot = SLOTS.get(base.rsplit('_', 1)[-1])
        if base in upgraded or not nm or not slot or nm in seen_names:
            continue
        seen_names.add(nm)
        chain = [base]
        while nxt.get(chain[-1]) in armor and len(chain) < 6:
            chain.append(nxt[chain[-1]])
        params = [pack_params(a) for a in chain]
        levels = []
        for i, act in enumerate(chain):
            mats, rupees = [], None
            if i:
                enh = params[i - 1][1]
                for m in enh.get('Items') or []:
                    item = item_id(basename(m.get('Actor', '')))
                    mats.append([item, name(item) or item, m.get('Number', 1)])
                rupees = enh.get('Price') or None
            levels.append({'actor': act, 'flag': mmh3(f'IsGet.{act}'), 'mats': mats, 'rupees': rupees})
        series = params[0][0].get('SeriesName') or ''
        num = re.match(r'Armor_(\d+)', base).group(1)
        set_name = SETS.get(series) or GROUPS.get(num) or nm
        piece = {
            'id': base, 'name': nm, 'slot': slot, 'set': set_name, 'series': series, 'sort': len(pieces),
            'effect': effect_label(armor[base].get('ArmorEffectType')),
            'price': armor[base].get('BuyingPrice') if (armor[base].get('BuyingPrice') or 0) > 0 else None,
            'levels': levels, 'sources': [],
        }
        pieces.append(piece)
        for act in chain:
            by_actor[act] = piece

    def add(actor, src):
        p = by_actor.get(actor)
        if p is None:
            return
        key = (src['type'], src.get('who'), src.get('place'), tuple(src.get('points', [[]])[0]))
        if all((s['type'], s.get('who'), s.get('place'), tuple(s.get('points', [[]])[0])) != key for s in p['sources']):
            p['sources'].append(src)

    shops, statue_goods, statue_pts = shop_lists(), {}, []
    for actor in [a for a in shops if not a.startswith('Npc_')]:
        for g in shops.pop(actor):
            statue_goods.setdefault(g[0], g)
        statue_pts += [p3(t) for t in placed.get(actor, [])[:1]]
    entries = [
        (
            name(a) or npcs.get(f'{a}_Name') or npcs.get(re.sub(r'_[A-Za-z]+\d*$', '', a) + '_Name') or '',
            None,
            [p3(t) for t in placed.get(a, [])[:4]],
            goods,
        )
        for a, goods in shops.items()
    ]
    entries.append(('Bargainer Statue', '', statue_pts, list(statue_goods.values())))
    for who, where, pts, goods in entries:
        if not who:
            continue
        if where is None:
            where = ' · '.join(dict.fromkeys(w for w in (place(p, shop=True) for p in pts) if w))
        for item, only_found, later, offset, currency in goods:
            price = (armor.get(item, {}).get('BuyingPrice') or 0) + offset
            add(item, {
                'type': 'shop', 'who': who, 'place': where, 'points': pts,
                'price': price if price > 0 else None,
                'currency': 'poe' if currency == 'MinusRupee' else 'rupee',
                'rebuy': only_found, 'later': later,
            })

    for o in map_data.get('armor_chests', []):
        if o.get('drop'):
            pt = p3(o['position'])
            add(o['drop'], {'type': 'chest', 'place': place(pt), 'points': [pt]})

    for p in pieces:
        p['sources'].sort(key=lambda s: {'chest': 0, 'shop': 1}[s['type']] + (2 if s.get('rebuy') else 0))

    sets = {}
    for p in pieces:
        sets.setdefault(p['set'], []).append(p)
    return {
        'lang': lang,
        'built': int(time.time()),
        'sets': [{'name': k, 'pieces': v} for k, v in sorted(sets.items(), key=lambda kv: kv[1][0]['sort'])],
    }


# ---------------------------------------------------------------------------
# Unified dataset builder (ZGW + Zelda Dungeon + RomFS)
# ---------------------------------------------------------------------------

def norm_name(s: str) -> str:
    return (s or '').replace('\u2019', "'").replace('\u2018', "'").strip().lower()


def layer_from_y(y: float) -> str:
    if y >= 700:
        return 'sky'
    if y < -120:
        return 'depths'
    return 'surface'


def extract_zgw_armor_diff(rf: Romfs, vanilla_mals: dict, zgw_romfs: Path | None, lang: str, log) -> dict:
    """Compare vanilla ActorMsg/PouchContent.msbt against ZGW's mod Mals (when installed)."""
    if not zgw_romfs or not zgw_romfs.is_dir():
        log('  ZGW mod folder not found; armor pieces keep their vanilla names.')
        return {}
    mals_dir = zgw_romfs / 'Mals'
    if not mals_dir.is_dir():
        log('  No Mals folder in ZGW mod; armor pieces keep their vanilla names.')
        return {}
    cands = sorted(mals_dir.glob(f'{lang}.Product.*.sarc.zs'))
    if not cands:
        cands = sorted(mals_dir.glob('USen.Product.*.sarc.zs'))
    if not cands:
        log('  No ZGW message archive found; armor pieces keep their vanilla names.')
        return {}
    zgw_mals_path = cands[-1]
    try:
        zgw_mals = sarc(rf.decompress_bytes(zgw_mals_path.read_bytes(), zgw_mals_path.name))
    except Exception as exc:
        log(f'  Could not read {zgw_mals_path.name} ({exc}); armor pieces keep their vanilla names.')
        return {}
    v_items = msbt(vanilla_mals['ActorMsg/PouchContent.msbt']) if 'ActorMsg/PouchContent.msbt' in vanilla_mals else {}
    z_items = msbt(zgw_mals['ActorMsg/PouchContent.msbt']) if 'ActorMsg/PouchContent.msbt' in zgw_mals else {}
    by_actor = {}
    renamed_count = 0
    for k, v_val in v_items.items():
        if not k.startswith('Armor_') or not k.endswith('_Name'):
            continue
        actor = k[:-5]
        z_val = z_items.get(k, v_val)
        is_ren = norm_name(v_val) != norm_name(z_val)
        if is_ren:
            renamed_count += 1
        by_actor[actor] = {'vanilla': v_val, 'zgw': z_val, 'renamed': is_ren}
    log(f'  Read ZGW armor names from {zgw_mals_path.name} ({renamed_count} renamed entries).')
    return by_actor


def build_armor_catalog(asar: AsarReader, outfits_raw: dict, mals_by_actor: dict):
    """Map vanilla armor pieces from actor IDs + optional ZGW MSBT diff + ZGW wiki pages."""
    cat_html = asar.read_text('/dist/wiki/armor/catalog/index.html')
    slug_to_title = {}
    for m in re.finditer(r'href="/wiki/armor/([^/"]+)/"[^>]*>(.*?)</a>', cat_html):
        slug_to_title[m.group(1)] = html.unescape(re.sub(r'<[^>]+>', '', m.group(2))).strip()

    wiki_by_name = {}
    wiki_base_by_name = {}
    wiki_sets = {}

    prefix = '/dist/wiki/armor/'
    slugs = sorted({
        p[len(prefix):].split('/', 1)[0]
        for p in asar.files
        if p.startswith(prefix) and p.endswith('/index.html') and p.count('/') == 5
    })
    for slug in slugs:
        if slug == 'catalog':
            continue
        p = f'{prefix}{slug}/index.html'
        txt = asar.read_text(p)
        set_title = slug_to_title.get(slug, slug)
        m_img = re.search(r'(/assets/wiki/armor/[^"\']+)', txt)
        thumb = m_img.group(1) if m_img else None
        ws = {'slug': slug, 'set': set_title, 'thumb': thumb, 'url': f'/wiki/armor/{slug}/'}
        wiki_sets[slug] = ws

        m_art = re.search(r'<article[^>]*>(.*?)</article>', txt, re.S)
        art = re.sub(r'<script[^>]*>.*?</script>', '', m_art.group(1) if m_art else txt, flags=re.S)
        m_pt = re.search(r'id="parts".*?</table>', art, re.S)
        if m_pt:
            for tr in re.findall(r'<tr[^>]*>(.*?)</tr>', m_pt.group(0), re.S)[1:]:
                tds = [
                    html.unescape(re.sub(r'<[^>]+>', '', td)).strip()
                    for td in re.findall(r'<td[^>]*>(.*?)</td>', tr, re.S)
                ]
                if not tds:
                    continue
                item = tds[0]
                loc = tds[2] if len(tds) > 2 else '(Base Game)'
                wiki_by_name[norm_name(item)] = ws
                if loc.lower() != 'map':
                    wiki_base_by_name[norm_name(item)] = ws

    renames = {}
    for s in outfits_raw['sets']:
        for p in s['pieces']:
            aid = p['id']
            v = p['name'].strip()
            m_info = mals_by_actor.get(aid)
            z = m_info['zgw'].strip() if m_info else v
            nv = norm_name(v)
            nz = norm_name(z)
            w = wiki_base_by_name.get(nz) or wiki_base_by_name.get(nv) or wiki_by_name.get(nz) or wiki_by_name.get(nv)
            note = None
            if aid == 'Armor_001_Head' and any(
                k.startswith('Armor_115') and v_m.get('renamed') for k, v_m in mals_by_actor.items()
            ):
                note = 'Hood-Down variant renamed: Hylian Royal Hood'
            renames[nv] = {
                'actor': aid,
                'vanilla': v,
                'zgw': z,
                'renamed': nv != nz,
                'note': note,
                'wikiUrl': w['url'] if w else None,
                'setTitle': w['set'] if w else s['name'],
                'thumb': w['thumb'] if w else None,
            }

    return renames, wiki_by_name, wiki_sets


def parse_compendium_groups(totk_ts_path: Path) -> list:
    """Parse the Hyrule Compendium `groupings: [...]` array from Zelda Dungeon's src/totk.ts in pure Python."""
    ts = totk_ts_path.read_text(encoding='utf-8')
    idx = ts.find('groupings:')
    if idx < 0:
        raise RuntimeError(f'Could not locate groupings in {totk_ts_path}')
    start = ts.index('[', idx)
    depth = 0
    in_str = None
    esc = False
    end = None
    for i in range(start, len(ts)):
        ch = ts[i]
        if in_str:
            if esc:
                esc = False
            elif ch == '\\':
                esc = True
            elif ch == in_str:
                in_str = None
            continue
        if ch in ('"', "'"):
            in_str = ch
        elif ch == '[':
            depth += 1
        elif ch == ']':
            depth -= 1
            if depth == 0:
                end = i + 1
                break
    if end is None:
        raise RuntimeError(f'Unterminated groupings array in {totk_ts_path}')
    raw = ts[start:end]

    # Convert JS/TS object/array literal to strict JSON: normalize quotes, strip comments, quote bare keys, drop trailing commas.
    out = []
    i, n = 0, len(raw)
    while i < n:
        ch = raw[i]
        if ch in ('"', "'"):
            q = ch
            buf = ['"']
            i += 1
            while i < n:
                c = raw[i]
                if c == '\\' and i + 1 < n:
                    nx = raw[i + 1]
                    buf.append("'" if nx == "'" else '\\' + nx)
                    i += 2
                elif c == q:
                    buf.append('"')
                    i += 1
                    break
                elif c == '"' and q == "'":
                    buf.append('\\"')
                    i += 1
                else:
                    buf.append(c)
                    i += 1
            out.append(''.join(buf))
        elif ch == '/' and i + 1 < n and raw[i + 1] == '/':
            i = raw.find('\n', i)
            if i < 0:
                break
        elif ch == '/' and i + 1 < n and raw[i + 1] == '*':
            j = raw.find('*/', i + 2)
            i = j + 2 if j >= 0 else n
        else:
            out.append(ch)
            i += 1
    cleaned = ''.join(out)

    toks = re.findall(r'"(?:\\.|[^"\\])*"|[A-Za-z_$][A-Za-z0-9_$]*|\s+|.', cleaned)
    for k, tok in enumerate(toks):
        if re.match(r'^[A-Za-z_$][A-Za-z0-9_$]*$', tok) and tok not in ('true', 'false', 'null'):
            m = k + 1
            while m < len(toks) and toks[m].isspace():
                m += 1
            if m < len(toks) and toks[m] == ':':
                toks[k] = f'"{tok}"'
    cleaned = ''.join(toks)

    toks = re.findall(r'"(?:\\.|[^"\\])*"|,|\s+|[^\s,"]+', cleaned)
    for k, tok in enumerate(toks):
        if tok == ',':
            m = k + 1
            while m < len(toks) and toks[m].isspace():
                m += 1
            if m < len(toks) and toks[m] and toks[m][0] in (']', '}'):
                toks[k] = ''
    return json.loads(''.join(toks))


TRACK_MAP = {
    'Shrine of Light': (['shrines'], 'shrine', True),
    'Lightroot': (['lightroots'], 'open', True),
    'Skyview Tower': (['skyview_towers'], 'nonzero', True),
    'Korok Seed': (['hidden_koroks', 'carry_koroks'], 'korok', False),
    'Cave': (['caves'], 'nonzero', True),
    'Well': (['wells'], 'nonzero', True),
    'Chasm': (['chasms'], 'nonzero', True),
    "Dragon's Tear": (['dragon_tears'], 'nonzero', False),
    "Sage's Will": (['sages_wills'], 'guid', False),
    'Old Map': (['old_maps'], 'nonzero', False),
    'Armor': (['armor_chests'], 'armor', True),
    'Unique Weapon': (['treasure_chests'], 'guid', False),
    'Treasure Chest': (['treasure_chests'], 'guid', False),
    'Yiga Schematic': (['yiga_schematics'], 'nonzero', True),
    'Hudson Sign': (['addison_signposts'], 'guid', False),
    'Great Fairy': (['great_fairies'], 'nonzero', False),
    'Hinox': (['hinoxes'], 'nonzero', False),
    'Stone Talus': (['taluses'], 'nonzero', False),
    'Frox': (['froxes'], 'nonzero', False),
    'Flux Construct': (['flux_constructs'], 'nonzero', False),
    'Gleeok': (['gleeoks'], 'nonzero', False),
    'Molduga': (['moldugas'], 'nonzero', False),
}

MINIGAMES = [
    ('mg_flight_range', 'surface', -3794.4, 269.1, -2319.5, "Kaneli's Flight Training", 'Flight Range · Aerial Ring Course'),
    ('mg_shield_surf', 'surface', -2952.3, 677.6, -3141.9, "Selmie's Shield Surfing", 'Hebra Mountains · Beginner & Advanced Courses'),
    ('mg_minecart_south', 'surface', 1827.4, 427.3, -2079.3, 'Mine-Cart Land (Southern Mine)', 'Beginner & Quickshot Courses'),
    ('mg_minecart_death', 'surface', 2363.5, 932.8, -2598.0, 'Mine-Cart Land (Death Mountain)', 'Expert Course'),
    ('mg_tarrey_rally', 'surface', 3725.7, 214.2, -1659.5, 'Tarrey Town Rally', 'Zonai Vehicle Race'),
    ('mg_lurelin_rally', 'surface', 2971.5, 106.6, 3674.9, 'Lurelin Water Rally', 'Boat / Watercraft Race'),
    ('mg_bell_ring', 'surface', 3781.0, 212.0, -1618.0, 'Bell-Ringing Minigame', 'Tarrey Town Construction Site · Test of Strength'),
    ('mg_ball_haul', 'surface', -1440.0, 145.0, -1265.0, 'Ball-Haul Minigame', 'Hyrule Ridge · Zonai Vehicle Transport'),
    ('mg_ultraball', 'surface', 4460.0, 120.0, 3440.0, 'Eventide Island Gliding', 'Paraglider Target Landing'),
    ('mg_yiga_blade', 'surface', -3540.0, 326.0, 1345.0, 'Yiga Clan Training', 'Yiga Clan Hideout · Combat Trial'),
    ('mg_sand_seal', 'surface', -3810.0, 42.0, 2990.0, 'Sand-Seal Rally', 'Gerudo Desert'),
    ('mg_dive_courage', 'sky', -2224.0, 1520.0, -900.0, 'Courage Island Dive Ceremony', 'Skydiving Ring Trial'),
    ('mg_dive_bravery', 'sky', 225.0, 1730.0, -2010.0, 'Bravery Island Dive Ceremony', 'Skydiving Ring Trial'),
    ('mg_dive_valor', 'sky', 4450.0, 1510.0, -760.0, 'Valor Island Dive Ceremony', 'Skydiving Ring Trial'),
    ('mg_lanayru_surf', 'surface', 3958.7, 571.0, 1359.9, 'Mount Lanayru Shield Surfing', 'High Spring & Light Rings'),
    ('mg_lucky_clover_treasure', 'surface', 2845.0, 14.0, 3455.0, 'Lurelin Lucky Treasure Shop', 'Daily Chest Minigame'),
]


def build_all(stock_asar: Path, zd_root: Path, romfs_dir: Path, out_dir: Path,
              zgw_romfs: Path | None = None, lang: str = 'USen', log=print):
    out_dir.mkdir(parents=True, exist_ok=True)
    with Romfs(romfs_dir) as rf, AsarReader(stock_asar) as asar:
        mals_cands = rf.find(f'Mals/{lang}.Product.', '.sarc.zs') or rf.find('Mals/USen.Product.', '.sarc.zs')
        if not mals_cands:
            raise RuntimeError(f'No Mals/{lang}.Product.*.sarc.zs found in {romfs_dir}')
        mals = sarc(rf.read(mals_cands[-1]))
        gd = byml(rf.read(rf.find('GameData/GameDataList.Product.', '.byml.zs')[-1]))['Data']
        pouch_rows = byml(rf.read(rf.find('RSDB/PouchActorInfo.', '.byml.zs')[-1]))

        map_data, placed = extract_map_data(rf, mals, gd, pouch_rows, log)
        quests_raw = extract_quests(rf, mals, gd, log)
        outfits_raw = extract_outfits(rf, mals, pouch_rows, map_data, placed, lang, log)
        mals_by_actor = extract_zgw_armor_diff(rf, mals, zgw_romfs, lang, log)

        log('  Matching Zelda Dungeon markers and building datasets ...')
        renames, wiki_by_name, _wiki_sets = build_armor_catalog(asar, outfits_raw, mals_by_actor)
        zgw_chests = json.loads(asar.read_text('/dist/map-app/data/chests.json'))

    # Enrich outfits with ZGW renames and collect shop stock
    shop_stock = []
    for s in outfits_raw['sets']:
        set_titles = set()
        for p in s['pieces']:
            vn = p['name']
            info = renames.get(norm_name(vn))
            zgw_name = info['zgw'] if info else vn
            renamed = bool(info and info['renamed'])
            wiki_url = info['wikiUrl'] if info else None
            p['zgwName'] = zgw_name
            p['vanillaName'] = vn
            p['renamed'] = renamed
            if info and info.get('note'):
                p['note'] = info['note']
            if wiki_url:
                p['wikiUrl'] = wiki_url
            if info and info.get('setTitle'):
                p['zgwSet'] = info['setTitle']
                set_titles.add(info['setTitle'])
            for src in p.get('sources', []):
                if src.get('type') == 'shop':
                    for pt in src.get('points', []):
                        if len(pt) >= 3:
                            shop_stock.append({
                                'pos': {'x': pt[0], 'y': pt[1], 'z': pt[2]},
                                'shop': src.get('who') or src.get('place') or '',
                                'zgw': zgw_name,
                                'vanilla': vn,
                                'renamed': renamed,
                                'price': src.get('price'),
                                'currency': src.get('currency', 'rupee'),
                                'rebuy': bool(src.get('rebuy')),
                                'pieceId': p['id'],
                                'wikiUrl': wiki_url,
                            })
        s['zgwName'] = next(iter(set_titles)) if len(set_titles) == 1 else s['name']

    rom_pools = {
        key: list(map_data.get(key, []))
        for key in (
            'shrines', 'lightroots', 'skyview_towers', 'hidden_koroks', 'carry_koroks',
            'caves', 'bubbuls', 'wells', 'chasms', 'dragon_tears', 'sages_wills',
            'old_maps', 'armor_chests', 'treasure_chests', 'yiga_schematics',
            'addison_signposts', 'great_fairies', 'hinoxes', 'taluses', 'froxes',
            'flux_constructs', 'gleeoks', 'moldugas', 'schema_stones', 'locations',
        )
    }
    bubbul_by_cave = {b.get('internal_name'): b for b in rom_pools['bubbuls'] if b.get('internal_name')}

    def match_romfs(cat_name, x, y, z, zd_name):
        if cat_name not in TRACK_MAP:
            return None
        rkeys, rule, allow_name = TRACK_MAP[cat_name]
        pool = [(rk, o) for rk in rkeys for o in rom_pools[rk]]

        nzd = norm_name(zd_name)
        if allow_name and nzd:
            same = [(rk, o) for rk, o in pool if norm_name(o.get('display_name', '')) == nzd]
            if len(same) == 1:
                return same[0][0], rule, same[0][1]
            if len(same) > 1:
                best = min(
                    same,
                    key=lambda item: math.hypot(
                        item[1]['position']['x'] - x,
                        item[1]['position']['z'] - z,
                        (item[1]['position']['y'] - y) * 0.5,
                    ),
                )
                return best[0], rule, best[1]

        best_item = None
        best_d = 1e18
        for rk, o in pool:
            p = o['position']
            if cat_name == 'Chasm':
                d = math.hypot(p['x'] - x, p['z'] - z)
            else:
                dy_scale = 0.35 if cat_name in (
                    'Korok Seed', 'Cave', 'Well', 'Shrine of Light', 'Armor',
                    'Treasure Chest', 'Unique Weapon', 'Old Map', "Sage's Will",
                ) else 0.25
                d = math.sqrt((p['x'] - x) ** 2 + (p['z'] - z) ** 2 + ((p['y'] - y) * dy_scale) ** 2)
                if o.get('path'):
                    for pk in ('start', 'end'):
                        if pk in o['path']:
                            p2 = o['path'][pk]
                            d2 = math.sqrt((p2['x'] - x) ** 2 + (p2['z'] - z) ** 2 + ((p2['y'] - y) * dy_scale) ** 2)
                            if d2 < d:
                                d = d2
            if d < best_d:
                best_d = d
                best_item = (rk, o)

        tol = 220.0 if cat_name in (
            'Hinox', 'Stone Talus', 'Frox', 'Flux Construct', 'Gleeok', 'Molduga', 'Cave', 'Chasm', 'Great Fairy',
        ) else 110.0
        if best_item and best_d <= tol:
            return best_item[0], rule, best_item[1]
        return None

    markers = []
    labels = {'surface': [], 'sky': [], 'depths': []}
    save_tracks = {}
    used_ids = set()

    def unique_id(base_id: str) -> str:
        cid = base_id
        n = 2
        while cid in used_ids:
            cid = f'{base_id}_{n}'
            n += 1
        used_ids.add(cid)
        return cid

    # 1) ZGW's 159 custom chests
    for ch in zgw_chests['chests']:
        mid = f"zgw:{ch['id']}"
        used_ids.add(mid)
        r = ch['reward']
        w = wiki_by_name.get(norm_name(r['name']))
        markers.append({
            'id': mid,
            'zgwChestId': ch['id'],
            'cat': 'ZGW Custom Chest',
            'layer': ch['layer'],
            'x': round(ch['position']['x'], 2),
            'y': round(ch['position']['y'], 2),
            'z': round(ch['position']['z'], 2),
            'name': r['name'],
            'sub': f"{r['slot']} · {ch['mapUnit']}",
            'desc': r.get('caption', ''),
            'actor': r.get('actor', ''),
            'slot': r.get('slot', ''),
            'mapUnit': ch.get('mapUnit', ''),
            'wikiUrl': w['url'] if w else None,
            'thumb': w['thumb'] if w else None,
            'track': 'zgw',
        })
        save_tracks[mid] = {'t': 'guid', 'g': ch['id']}

    # 2) Zelda Dungeon static markers & place labels
    zd_markers_dir = zd_root / 'public' / 'totk' / 'markers'
    if not zd_markers_dir.is_dir():
        raise RuntimeError(f'Missing Zelda Dungeon markers folder: {zd_markers_dir}')
    for layer in ('surface', 'sky', 'depths'):
        layer_dir = zd_markers_dir / layer
        if not layer_dir.is_dir():
            continue
        for fn in sorted(layer_dir.glob('*.json')):
            data = json.loads(fn.read_text(encoding='utf-8'))
            if not data or 'layers' not in data[0]:
                continue
            for cat in data:
                cname = cat['name']
                for lyr in cat['layers']:
                    icon_url = (lyr.get('icon') or {}).get('url', '')
                    min_zoom = lyr.get('minZoom', 0)
                    max_zoom = lyr.get('maxZoom', 6)
                    for m in lyr.get('markers', []):
                        lat, lng = m['coords']
                        x = round(float(lng), 2)
                        z = round(float(-lat), 2)
                        y = round(float(m.get('elv', 0) or 0), 2)

                        if cname == 'Location':
                            labels[layer].append({
                                'id': m.get('id', ''),
                                'name': m.get('name', ''),
                                'x': x, 'z': z,
                                'minZ': min_zoom,
                                'maxZ': max_zoom,
                            })
                            continue

                        raw_id = m.get('id') or f'{cname}_{layer}_{x}_{z}'
                        mid = unique_id(f'zd:{layer[0]}:{raw_id}')
                        name = (m.get('name') or cname).strip()
                        sub = ''
                        wiki_url = None
                        thumb = None
                        vanilla_name = None
                        path_pts = None

                        if m.get('path'):
                            path_pts = [[round(pt[1], 1), round(-pt[0], 1)] for pt in m['path']]

                        track_kind = None
                        matched = match_romfs(cname, x, y, z, name)
                        if matched:
                            rk, rule, ro = matched
                            if rule == 'shrine':
                                save_tracks[mid] = {'t': 'shrine', 'h': ro['completion_hash']}
                                track_kind = 'shrine'
                                if not name or name == 'Shrine of Light':
                                    name = ro.get('display_name', name)
                            elif rule == 'open':
                                save_tracks[mid] = {'t': 'open', 'h': ro['completion_hash']}
                                track_kind = 'auto'
                            elif rule == 'korok':
                                if rk == 'carry_koroks':
                                    save_tracks[mid] = {'t': 'clear', 'h': ro['completion_hash']}
                                else:
                                    save_tracks[mid] = {'t': 'nz', 'h': ro['completion_hash']}
                                track_kind = 'auto'
                                ktype = ro.get('type', '')
                                if ktype:
                                    sub = ktype
                                if not path_pts and ro.get('path'):
                                    p0 = ro['path'].get('start')
                                    p1 = ro['path'].get('end')
                                    if p0 and p1:
                                        path_pts = [[round(p0['x'], 1), round(p0['z'], 1)], [round(p1['x'], 1), round(p1['z'], 1)]]
                            elif rule == 'guid':
                                ghex = format(int(ro['guid_hash']), '016x')
                                save_tracks[mid] = {'t': 'guid', 'g': ghex}
                                track_kind = 'auto'
                                if cname == 'Treasure Chest' and (not name or name == 'Treasure Chest') and ro.get('display_name'):
                                    name = ro['display_name']
                            elif rule == 'armor':
                                ghex = format(int(ro['guid_hash']), '016x')
                                tr = {'t': 'armor', 'g': ghex}
                                if ro.get('drop'):
                                    tr['h'] = mmh3(f"IsGet.{ro['drop']}")
                                save_tracks[mid] = tr
                                track_kind = 'auto'
                            elif rule == 'nonzero':
                                save_tracks[mid] = {'t': 'nz', 'h': ro['completion_hash']}
                                track_kind = 'auto'
                                if cname == 'Cave':
                                    bub = bubbul_by_cave.get(ro.get('internal_name'))
                                    if bub:
                                        sub = 'Has Bubbulfrog'
                        elif cname == 'Great Fairy' and 'malanya' in name.lower():
                            save_tracks[mid] = {'t': 'nz', 'h': mmh3('IsAppear_HorseGod')}
                            track_kind = 'auto'
                        elif cname == 'Stone Tablet':
                            m_num = re.search(r'(\d+)$', raw_id)
                            if m_num:
                                num = int(m_num.group(1))
                                note_idx = num - 1 if num >= 2 else num
                                if 1 <= note_idx <= 12:
                                    save_tracks[mid] = {'t': 'nz', 'h': mmh3(f'Obj_ResearcherNotes_A_{note_idx:02d}_Generation')}
                                    track_kind = 'auto'
                                    sub = f'Sky Tablet #{note_idx}'

                        rinfo = renames.get(norm_name(name))
                        if rinfo and cname in ('Armor', 'Treasure Chest'):
                            if rinfo['renamed']:
                                vanilla_name = rinfo['vanilla']
                                name = rinfo['zgw']
                                sub = f'Vanilla: {vanilla_name}' + (f' · {sub}' if sub else '')
                            wiki_url = rinfo['wikiUrl']
                            thumb = rinfo['thumb']

                        shop_items = None
                        if cname in ('Armor Shop', 'Bargainer Statue', 'Other Shops'):
                            nearby = []
                            seen_s = set()
                            for si in shop_stock:
                                if cname == 'Bargainer Statue' and si['currency'] != 'poe':
                                    continue
                                if cname != 'Bargainer Statue' and si['currency'] == 'poe':
                                    continue
                                sp = si['pos']
                                if math.hypot(sp['x'] - x, sp['z'] - z) < 28:
                                    key = si['pieceId']
                                    if key not in seen_s:
                                        seen_s.add(key)
                                        nearby.append({
                                            'zgw': si['zgw'],
                                            'vanilla': si['vanilla'],
                                            'renamed': si['renamed'],
                                            'price': si['price'],
                                            'currency': si['currency'],
                                            'rebuy': si['rebuy'],
                                            'pieceId': si['pieceId'],
                                            'wikiUrl': si['wikiUrl'],
                                        })
                            if nearby:
                                nearby.sort(key=lambda it: (it['rebuy'], it['zgw'].lower()))
                                shop_items = nearby
                                prim = sum(1 for it in nearby if not it['rebuy'])
                                sub = f"{prim} armor piece{'s' if prim != 1 else ''}" + (
                                    f' (+{len(nearby) - prim} rebuy)' if len(nearby) > prim else ''
                                )

                        if cname == 'Hudson Sign' and (not name or name == 'Hudson Sign'):
                            name = "Addison's Sign"
                        if cname == 'Device Dispenser' and m.get('link') and m['link'] != name:
                            sub = m['link']
                        if not sub and m.get('link') and norm_name(m['link']) != norm_name(name) and not vanilla_name:
                            sub = m['link']

                        mobj = {
                            'id': mid,
                            'cat': cname,
                            'layer': layer,
                            'x': x, 'y': y, 'z': z,
                            'name': name,
                        }
                        if sub:
                            mobj['sub'] = sub
                        if vanilla_name:
                            mobj['vanilla'] = vanilla_name
                        if wiki_url:
                            mobj['wikiUrl'] = wiki_url
                        if thumb:
                            mobj['thumb'] = thumb
                        if path_pts:
                            mobj['path'] = path_pts
                        if track_kind:
                            mobj['track'] = track_kind
                        if shop_items:
                            mobj['shopItems'] = shop_items
                        if icon_url:
                            mobj['icon'] = icon_url
                        markers.append(mobj)

    # 3) Bubbulfrogs from RomFS
    for idx, b in enumerate(rom_pools['bubbuls']):
        p = b['position']
        mid = unique_id(f"rom:bubbul:{b.get('internal_name', idx)}")
        markers.append({
            'id': mid,
            'cat': 'Bubbulfrog',
            'layer': layer_from_y(p['y']),
            'x': round(p['x'], 2), 'y': round(p['y'], 2), 'z': round(p['z'], 2),
            'name': f"{b.get('display_name', 'Cave')} — Bubbulfrog",
            'sub': 'Bubbul Gem',
            'track': 'auto',
        })
        save_tracks[mid] = {'t': 'nz', 'h': b['completion_hash']}

    # 4) Schema Stones from RomFS
    for idx, s in enumerate(rom_pools['schema_stones']):
        p = s['position']
        mid = unique_id(f'rom:schema:{idx}')
        markers.append({
            'id': mid,
            'cat': 'Schema Stone',
            'layer': layer_from_y(p['y']),
            'x': round(p['x'], 2), 'y': round(p['y'], 2), 'z': round(p['z'], 2),
            'name': s.get('display_name', f'Schema Stone {idx + 1}'),
            'sub': 'Autobuild Schema Stone',
            'track': 'auto',
        })
        save_tracks[mid] = {'t': 'nz', 'h': s['completion_hash']}

    # 5) All 253 Quests from RomFS
    qcat_map = {
        'main': 'Main Quest',
        'side_adventure': 'Side Adventure',
        'shrine': 'Shrine Quest',
        'side_quest': 'Side Quest',
    }
    quests_clean = []
    for q in quests_raw['quests']:
        qcat = qcat_map.get(q['category'], 'Side Quest')
        start = q.get('start') or {}
        pts = start.get('points') or []
        q_steps = [
            {
                'name': st['name'],
                'hash': st['hash'],
                'text': st.get('text', ''),
                'points': st.get('points', []),
            }
            for st in q.get('steps', [])
        ]
        quests_clean.append({
            'id': q['id'],
            'name': q['name'],
            'cat': qcat,
            'giver': q.get('giver', ''),
            'region': q.get('region', ''),
            'flag': q['flag'],
            'requires': q.get('requires'),
            'start': pts[0] if pts else None,
            'startExact': bool(start.get('exact')),
            'steps': q_steps,
        })

        pt = pts[0] if pts else next((st['points'][0] for st in q_steps if st['points']), None)
        if pt:
            qx, qy, qz = round(pt[0], 2), round(pt[1], 2), round(pt[2], 2)
            mid = unique_id(f"q:{q['id']}")
            sub_parts = [p for p in (q.get('giver'), q.get('region')) if p]
            if not start.get('exact'):
                sub_parts.append('approx. location')
            markers.append({
                'id': mid,
                'cat': qcat,
                'layer': layer_from_y(qy),
                'x': qx, 'y': qy, 'z': qz,
                'name': q['name'],
                'sub': ' · '.join(sub_parts),
                'questId': q['id'],
                'track': 'quest',
            })

    # 6) Minigames
    for mg_id, ly, x, y, z, nm, sub in MINIGAMES:
        markers.append({
            'id': unique_id(f'mg:{mg_id}'), 'cat': 'Minigame', 'layer': ly,
            'x': x, 'y': y, 'z': z, 'name': nm, 'sub': sub,
        })

    # 7) Discovered Locations from RomFS
    for idx, loc in enumerate(rom_pools['locations']):
        p = loc['position']
        mid = unique_id(f"rom:loc:{loc.get('internal_name', idx)}")
        markers.append({
            'id': mid,
            'cat': 'Discovered Location',
            'layer': layer_from_y(p['y']),
            'x': round(p['x'], 2), 'y': round(p['y'], 2), 'z': round(p['z'], 2),
            'name': loc.get('display_name', loc.get('internal_name', 'Location')),
            'sub': loc.get('kind', 'Map Location'),
            'track': 'auto',
        })
        save_tracks[mid] = {'t': 'nz', 'h': loc['completion_hash']}

    # 8) Hyrule Compendium Objects from Zelda Dungeon
    comp_groupings = parse_compendium_groups(zd_root / 'src' / 'totk.ts')
    objects_by_layer = {'surface': {}, 'sky': {}, 'depths': {}}
    for layer in ('surface', 'sky', 'depths'):
        for fn in ('creatures.json', 'monsters.json', 'materials.json', 'treasure.json'):
            p = zd_markers_dir / layer / fn
            if not p.exists():
                continue
            arr = json.loads(p.read_text(encoding='utf-8'))
            for grp in arr:
                oname = grp['name']
                pts = grp.get('markerCoords', [])
                if not pts:
                    continue
                comp_pts = [[round(pt[1], 1), round(-pt[0], 1)] for pt in pts]
                objects_by_layer[layer].setdefault(oname, []).extend(comp_pts)

    # 9) Outfits dataset (vanilla sets with ZGW renames + ZGW custom sets)
    zgw_custom_sets = {}
    for ch in zgw_chests['chests']:
        r = ch['reward']
        w = wiki_by_name.get(norm_name(r['name']))
        skey = w['slug'] if w else r['actor'].rsplit('_', 1)[0]
        sname = w['set'] if w else skey
        zgw_custom_sets.setdefault(skey, {
            'id': f'zgw:{skey}',
            'name': sname,
            'isZgw': True,
            'wikiUrl': w['url'] if w else None,
            'thumb': w['thumb'] if w else None,
            'pieces': [],
        })['pieces'].append({
            'id': f"zgw:{ch['id']}",
            'zgwChestId': ch['id'],
            'name': r['name'],
            'slot': r['slot'],
            'actor': r['actor'],
            'caption': r.get('caption', ''),
            'layer': ch['layer'],
            'x': round(ch['position']['x'], 2),
            'y': round(ch['position']['y'], 2),
            'z': round(ch['position']['z'], 2),
            'mapUnit': ch['mapUnit'],
        })

    outfits_out = {
        'vanillaSets': outfits_raw['sets'],
        'materials': outfits_raw.get('materials', {}),
        'zgwSets': sorted(zgw_custom_sets.values(), key=lambda s: s['name'].lower()),
    }

    # 10) Save index for Electron main process
    outfit_save_index = [
        {
            'id': p['id'],
            'levels': [{'a': lv['actor'], 'f': lv['flag']} for lv in p['levels']],
        }
        for s in outfits_raw['sets']
        for p in s['pieces']
    ]
    quest_save_index = [
        {
            'id': q['id'],
            'flag': q['flag'],
            'requires': q['requires'],
            'steps': [{'name': st['name'], 'hash': st['hash']} for st in q['steps']],
        }
        for q in quests_clean
    ]
    save_index = {
        'zgwChestIds': [c['id'] for c in zgw_chests['chests']],
        'tracks': save_tracks,
        'quests': quest_save_index,
        'questLogic': quests_raw.get('logic', {}),
        'outfits': outfit_save_index,
    }

    def dump(filename: str, obj):
        (out_dir / filename).write_text(
            json.dumps(obj, separators=(',', ':'), ensure_ascii=False),
            encoding='utf-8',
        )

    dump('map-markers.json', {'markers': markers})
    dump('labels.json', labels)
    dump('objects.json', {'groupings': comp_groupings, 'layers': objects_by_layer})
    dump('quests.json', {'quests': quests_clean})
    dump('outfits.json', outfits_out)
    dump('save-index.json', save_index)

    n_labels = sum(len(v) for v in labels.values())
    n_objects = sum(sum(len(pts) for pts in d.values()) for d in objects_by_layer.values())
    log(
        f'  Built {len(markers)} markers, {n_labels} place labels, {len(quests_clean)} quests, '
        f'{len(outfit_save_index)} vanilla outfits, {n_objects} compendium points.'
    )


def main(argv=None):
    if argv is None:
        argv = sys.argv[1:]
    if '--check-env' in argv:
        return 0 if (_stdlib_zstd is not None or _pkg_zstd is not None) else 1
    ap = argparse.ArgumentParser(description='Build ZGW Complete Map offline datasets from local files.')
    ap.add_argument('--stock-asar', required=True, help='Stock ZGW 1.0.8 resources/app.asar')
    ap.add_argument('--zd-dir', required=True, help='Extracted Zelda Dungeon maps root (holds public/totk and src/totk.ts)')
    ap.add_argument('--romfs', required=True, help='TotK Recomp romfs folder (holds romfs.bin and index.json)')
    ap.add_argument('--zgw-romfs', help='Optional mods/ZGW/romfs folder for ZGW armor renames')
    ap.add_argument('--out-dir', required=True, help='Directory for the six generated JSON files')
    ap.add_argument('--lang', default='USen', help='Game message language (default: USen)')
    args = ap.parse_args(argv)

    t0 = time.monotonic()
    build_all(
        stock_asar=Path(args.stock_asar),
        zd_root=Path(args.zd_dir),
        romfs_dir=Path(args.romfs),
        out_dir=Path(args.out_dir),
        zgw_romfs=Path(args.zgw_romfs) if args.zgw_romfs else None,
        lang=args.lang,
    )
    print(f'  Done in {time.monotonic() - t0:.1f} s.')
    return 0


if __name__ == '__main__':
    sys.exit(main())
