"""The port's changes to the game's data, for TotK 1.1.0, 1.2.1 or 1.4.3: made on the player's PC from the player's own files.

A run writes one folder, romfs-patches and what follows in its name. It holds the changed files under their RomFS paths
and manifest.tsv: path, size, SHA-256, SHA-256 of the game's file and, where a setting turns the change off without a new
run, that setting's name. totk.exe picks the folder that fits its settings and gives the game those files instead of its own.

In every folder
- The quick menus of weapons, shields and materials and Autobuild take a picture of the world for their background when a
  pane becomes visible, one step into the opening animation. Above 30 fps an animation needs more than one picture for that
  step, and by then the world is no longer drawn: the background turns black. The pane now shows at step 0.
- 1.2.1, ai_turn_fix: Colgera multiplies its turning speed by the time of a picture twice, so at 60 fps it turns half as
  fast and never comes close enough for its tornado. The speed is read from where 1.4.3 reads it.
- 1.2.1, shutter_fix: the two launchers of the Tenbez Shrine get a speed one step above 1.0. The code patch shutter
  (recomp/patches-v121.txt) knows them by it and keeps their speed the same at every frame rate.
- 1.2.1 and 1.4.3, fast_quick_menu: quick menus that open and close at once (fast_quick_menu.py).
--ai-turn-fix, --shutter-fix and --fast-quick-menu 0 leave one out.

--aspect 3440x1440: the menus laid out for a screen of another shape than 16:9 (ultrawide_layout.py); --hud 21:9 or 16:9
keeps the HUD nearer to the middle of a wide one. Folder: -<w>x<h> and -hud21x9 or -hud16x9.

--prompts: the buttons of another controller in the game's prompts, drawn from the game's own fonts (button_icons.py).
Three things show a button: a font of button signs, pictures in the layout archive, and the diamond of four around the
action prompt, whose letters come from the message files. Which style goes with which pad_layout:
  xbox, playstation                  nintendo: the button in Switch A's place is labelled B on an Xbox pad, so the letters
                                     of A and B, and of X and Y, trade places
  xbox-label, playstation-xbox       xbox and auto: the letters are right and the diamond turns: A at the bottom
  xbox-western, playstation-western  western: A and B as in the second, X and Y as in the first
  pc                                 the keyboard and mouse; --binds <totk.ini> for the player's own keys
The fonts grow, and with them their entries in the game's table of file sizes: it stops at a file larger than its entry.

--archive and --mals make the changes on a mod's layout archive and message files. What the mod changed itself stays as it
is and is listed under "skipped".

--reuse <folder>: files that would come out the same are linked from there. The strong compression takes most of the time.
--background: the game started this run for a folder it lacks. It gives way to other programs and never touches a folder
that is complete, since a running game may be reading it.

The work is done in <out>.part-<process>, which becomes <out> by its name when everything is in it.
Python 3.14 (compression.zstd). The last line printed is a summary in JSON.
"""
import argparse
import compression.zstd as zstd
import contextlib
import ctypes
import hashlib
import json
import os
import re
import shutil
import struct
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))       # the tool runs with -I, which leaves its folder out

PROMPTS = ('xbox', 'xbox-label', 'xbox-western', 'playstation', 'playstation-xbox', 'playstation-western', 'pc')
HUD = {'full': None, '21:9': 21 / 9, '16:9': 16 / 9}
MANIFEST = 'manifest.tsv'
PAUSES = 0.1, 0.3, 1, 2, 4      # seconds between tries to rename: a virus scanner may hold the new files for a moment
ABANDONED = 3600        # seconds without a change after which a .part folder has no one working on it


def arguments(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    switch = dict(choices=('0', '1'), default='1')
    ap.add_argument('--version', choices=('v110', 'v121', 'v143'), default='v121')
    ap.add_argument('--romfs', type=Path, help='folder with romfs.bin and index.json (build/extracted/<version>/romfs)')
    ap.add_argument('--out', type=Path, help='folder to write (build/<version>/romfs-patches...)')
    ap.add_argument('--aspect', help='lay the menus out for this resolution, <w>x<h>')
    ap.add_argument('--hud', choices=HUD, default='full', help='with --aspect: how far apart the HUD may be')
    ap.add_argument('--prompts', choices=PROMPTS, help='button prompts of another controller or the keyboard')
    ap.add_argument('--xbox-prompts', dest='prompts', action='store_const', const='xbox', help='--prompts xbox')
    ap.add_argument('--binds', type=Path, help='with --prompts pc: the totk.ini with the player\'s keys')
    ap.add_argument('--ai-turn-fix', **switch, help='1.2.1: Colgera\'s turning speed')
    ap.add_argument('--shutter-fix', **switch, help='1.2.1: the launchers of the Tenbez Shrine')
    ap.add_argument('--fast-quick-menu', **switch, help='1.2.1 and 1.4.3: quick menus without waiting')
    ap.add_argument('--reuse', type=Path, help='a folder made before, to link equal files from')
    ap.add_argument('--background', action='store_true', help='started by the game: give way, keep a complete folder')
    ap.add_argument('--archive', type=Path, help='a mod\'s UI/LayoutArchive/Common archive to change instead')
    ap.add_argument('--mals', type=Path, action='append', default=[], help='with --prompts: a mod\'s Mals file, repeatable')
    a = ap.parse_args(argv)

    a.size = None
    if a.aspect:
        numbers = re.fullmatch(r'0*([1-9]\d*)x0*([1-9]\d*)', a.aspect.lower(), re.ASCII)
        if not numbers:
            ap.error('--aspect: give two whole numbers above 0, <w>x<h>')
        a.size = w, h = tuple(map(int, numbers.groups()))
        a.aspect = f'{w}x{h}'
        if w * 9 == h * 16:
            ap.error('--aspect: 16:9 is the shape the game has already')
    a.widest = HUD[a.hud]
    if a.widest:
        if not a.size:
            ap.error('--hud goes with --aspect')
        if a.widest >= a.size[0] / a.size[1] * 0.99:
            ap.error(f'--hud {a.hud}: a {a.aspect} screen is not wider than that')
    if a.mals and not a.prompts:
        ap.error('--mals goes with --prompts')
    for option, files in (('--archive', [a.archive] if a.archive else []), ('--mals', a.mals)):
        for file in files:
            if not file.is_file():
                ap.error(f'{option} {file}: there is no such file')
    build = HERE.parent / 'build'
    a.romfs = a.romfs or build / 'extracted' / a.version / 'romfs'
    if not a.out:       # the names the game looks for
        ends = (a.prompts, a.aspect, a.widest and 'hud' + a.hud.replace(':', 'x'))
        a.out = build / a.version / '-'.join(['romfs-patches', *filter(None, ends)])
    return a


# ---- the game's files ----

def words(data, at, form):
    return struct.unpack_from('<' + form, data, at)


def text_at(data, at, most=None):
    end = data.find(b'\0', at, None if most is None else at + most)
    return bytes(data[at:end if end >= 0 else at + most]).decode()


class Sarc:
    """An archive: files with names, each in a table of 16 bytes: hash, where the name is, start, end."""

    def __init__(self, data, what='archive'):
        self.data = data
        if data[:4] != b'SARC' or words(data, 6, 'H') != (0xFEFF,):
            raise SystemExit(f'{what}: not a SARC archive')
        table, size, self.start = words(data, 4, 'H2x2I')
        if size != len(data):
            raise SystemExit(f'{what}: {len(data)} bytes instead of {size}')
        count, = words(data, table + 6, 'H')
        names = table + 12 + 16 * count + 8
        self.entries = {}       # name -> (its place in the table, start, end)
        for at in range(table + 12, table + 12 + 16 * count, 16):
            name, start, end = words(data, at + 4, '3I')
            self.entries[text_at(data, names + 4 * (name & 0xFFFFFF))] = at, self.start + start, self.start + end

    @property
    def spans(self):
        return {name: (start, end) for name, (_, start, end) in self.entries.items()}

    def __contains__(self, name):
        return name in self.entries

    def __getitem__(self, name):
        _, start, end = self.entries[name]
        return self.data[start:end]

    def replaced(self, name, contents):
        """The archive with another file in it. What follows moves, and stays as well aligned as it was."""
        out = bytearray(self.data[:self.start])
        for each, (at, start, end) in sorted(self.entries.items(), key=lambda entry: entry[1][1]):
            step = min(start & -start, 0x2000)
            out.extend(bytes(-len(out) % step))
            first = len(out) - self.start
            out += contents if each == name else self.data[start:end]
            struct.pack_into('<2I', out, at + 8, first, len(out) - self.start)
        struct.pack_into('<I', out, 8, len(out))
        return bytes(out)


class Game:
    """The RomFS and its dictionaries. A packed file names the dictionary it was packed with."""

    def __init__(self, folder):
        index = json.loads((folder / 'index.json').read_text())
        if index['status'] != 'pass':
            raise SystemExit(f'{folder}: the game data is not complete')
        self.places = {f['path']: (f['offset'], f['size']) for f in index['files']}
        self.image, self.stored = open(folder / 'romfs.bin', 'rb'), {}
        packs = Sarc(zstd.decompress(self.raw('Pack/ZsDic.pack.zs')), 'Pack/ZsDic.pack.zs')
        self.dictionaries = {d.dict_id: d for d in (zstd.ZstdDict(bytes(packs[name])) for name in packs.entries)}

    def raw(self, path):
        """A file as it is stored. use() puts a mod's in its place."""
        if path not in self.stored:
            if path not in self.places:
                raise SystemExit(f'no {path} in the RomFS')
            offset, size = self.places[path]
            self.image.seek(offset)
            self.stored[path] = self.image.read(size)
            if len(self.stored[path]) != size:
                raise SystemExit(f'{path}: romfs.bin ends in it')
        return self.stored[path]

    def use(self, path, file):
        self.stored[path] = file.read_bytes()

    def dictionary(self, packed):
        number = zstd.get_frame_info(packed).dictionary_id
        if number and number not in self.dictionaries:
            raise SystemExit(f'packed with dictionary {number}, which the game does not have')
        return self.dictionaries.get(number)

    def open(self, path):
        return zstd.decompress(self.raw(path), zstd_dict=self.dictionary(self.raw(path)))

    def newest(self, pattern):
        """{group 1: path} of the files that match, those with the highest number (group 2) where several do."""
        found = {}
        for path in self.places:
            if match := re.fullmatch(pattern, path):
                found.setdefault(match[1], []).append((int(match[2] or 0), path))
        return {name: max(paths)[1] for name, paths in found.items()}


# ---- layouts, animations, pictures and messages ----

def sections(data, start):
    """(kind, place) of the parts of a layout (FLYT) or an animation (FLAN)."""
    if data[start:start + 4] not in (b'FLYT', b'FLAN') or words(data, start + 4, 'H') != (0xFEFF,):
        raise SystemExit('neither a layout nor an animation')
    at = start + words(data, start + 6, 'H')[0]
    for _ in range(words(data, start + 16, 'H')[0]):
        yield bytes(data[at:at + 4]), at
        at += words(data, at + 4, 'I')[0]


def offsets(data, base, table, count):
    return [base + offset for offset in words(data, table, f'{count}I')]


def visibility(data, start):
    """(pane, place of the keys, [(step, shown)]) of every visibility track of an animation."""
    for kind, part in sections(data, start):
        if kind != b'pai1':
            continue
        count, table = words(data, part + 14, 'HI')
        for pane in offsets(data, part, part + table, count):
            for tag in offsets(data, pane, pane + 32, data[pane + 28]):
                if data[tag:tag + 4] != b'FLVI':
                    continue
                for track in offsets(data, tag, tag + 8, data[tag + 4]):
                    count, keys = words(data, track + 4, 'H2xI')
                    keys += track
                    yield text_at(data, pane, 28), keys, [words(data, keys + 8 * n, 'fH') for n in range(count)]


CAPTURES = {'anim/ShortCutBG_00_In.bflan': {'C_CaptureBG_00', 'C_CaptureClearBG_00', 'P_CaptureClearBG_00'},
            'anim/AutoBuilder_00_In.bflan': {'C_CaptureBG_00'}}


def capture_at_once(data, spans, strange):
    """The panes that take the picture of the world show at step 0. {animation: panes changed}"""
    done = {}
    for name, panes in CAPTURES.items():
        if name not in spans:
            strange(f'{name}: missing')
            continue
        done[name] = []
        for pane, keys, steps in visibility(data, spans[name][0]):
            if pane not in panes:
                continue
            if steps != [(0.0, 0), (1.0, 1)]:
                strange(f'{name} {pane}: keys {steps}')
                continue
            struct.pack_into('<f', data, keys + 8, 0.0)
            done[name].append(pane)
        if set(done[name]) != panes or len(done[name]) != len(panes):
            strange(f'{name}: changed {sorted(done[name])}, not {sorted(panes)}')
    return done


def swap_pictures(data, start, pairs):
    """Trade the pixels of two pictures of a BNTX. Both must be stored alike."""
    if data[start:start + 4] != b'BNTX':
        raise SystemExit('the layout archive holds no pictures')
    count, table = words(data, start + 0x24, 'IQ')
    place = {}
    for info in words(data, start + table, f'{count}Q'):
        info += start
        name, = words(data, info + 0x60, 'Q')
        length, = words(data, start + name, 'H')
        name = bytes(data[start + name + 2:start + name + 2 + length]).decode().partition('^')[0]
        size, = words(data, info + 0x50, 'I')
        levels, = words(data, info + 0x70, 'Q')
        first = start + words(data, start + levels, 'Q')[0]
        place[name] = bytes(data[info + 0x10:info + 0x3C]), slice(first, first + size)
    for one, other in pairs:
        if one not in place or other not in place or place[one][0] != place[other][0] \
                or len(data[place[one][1]]) != len(data[place[other][1]]):
            raise SystemExit(f'{one} and {other} are missing or not stored alike')
        a, b = place[one][1], place[other][1]
        data[a], data[b] = data[b], data[a]


LETTER = re.compile(r'T_([ABXY])_\d+')      # a pane, and the message that fills it, with the letter of one button


def new_letter(data, at, size, name, letters):
    """Write the letter that goes with a pane or message of one letter (and the 0 after it); whether it was one."""
    if size != 4 or not LETTER.fullmatch(name):
        return False
    new = letters.get(bytes(data[at:at + 2]).decode('utf-16-le', 'replace'))
    if new:
        data[at:at + 2] = new.encode('utf-16-le')
    return bool(new)


def layout_letters(data, start, letters):
    """The names of the panes that got another letter."""
    done = []
    for kind, pane in sections(data, start):
        if kind == b'txt1':
            name, (size,), (text,) = text_at(data, pane + 12, 24), words(data, pane + 0x56, 'H'), words(data, pane + 0x64, 'I')
            if text and new_letter(data, pane + text, size, name, letters):
                done.append(name)
    return done


def message_letters(data, letters):
    """The same in a message file (MSBT): its LBL1 names the texts, its TXT2 holds them."""
    if data[:8] != b'MsgStdBn' or data[12] != 1:
        raise SystemExit('not a message file with 16-bit letters')
    at, part = 32, {}
    for _ in range(words(data, 14, 'H')[0]):
        size, = words(data, at + 4, 'I')
        part[bytes(data[at:at + 4])] = at + 16, size
        at += (16 + size + 15) // 16 * 16
    names, (base, _) = {}, part[b'LBL1']
    for group in range(words(data, base, 'I')[0]):
        count, at = words(data, base + 4 + 8 * group, '2I')
        at += base
        for _ in range(count):
            end = at + 1 + data[at]
            names[words(data, end, 'I')[0]] = bytes(data[at + 1:end]).decode()
            at = end + 4
    base, size = part[b'TXT2']
    starts = [*words(data, base + 4, f'{words(data, base, "I")[0]}I'), size]
    return [names[n] for n, (first, end) in enumerate(zip(starts, starts[1:]))
            if n in names and new_letter(data, base + first, end - first, names[n], letters)]


# ---- the diamond around the action prompt ----
# DoCommand_00 has a diamond for each button the prompt can name, and in it the button with its bar, the letters of the
# other three and a picture that lights one side. On an Xbox pad A sits where a Switch has B, and X where it has Y. So
# each piece takes over place and looks from the same piece of its partner; where the game has more pieces for one than
# for the other, from the one the partner has. The fields of a pane, as (offset, size):
ORIGIN, PLACE, TURN, TEXT_ORIGIN = (0x09, 1), (0x2C, 8), (0x38, 20), (0x5C, 1)
WHOLE = (0x2C, 32)      # place, turn and scale
PARTNER = {'A': 'B', 'B': 'A', 'X': 'Y', 'Y': 'X'}
CORNER = {'A': (39, 1), 'B': (2, -39), 'X': (1, 39), 'Y': (-38, 0)}     # where the diamond has each letter
MOVED = {'A': ('N_BtnA_00', 'N_BtnA_01', 'N_CompanionBtnA_00'), 'B': ('N_BtnB_00',), 'X': ('N_BtnX_00',), 'Y': ('N_BtnY_00',)}
LIT = {'A': ('P_BaseA_00', 'P_BaseA_01'), 'B': ('P_BaseB_00',), 'X': ('P_BaseX_00',), 'Y': ('P_BaseY_00',)}
# X's bar reaches to the right and Y's to the left, so these trade more than their places
SIDES = ('P_Capture{}_00', 'N_Capture{}_00', 'P_CaptureKey{}_00', 'W_Base{}_00', 'T_Guide{}_00', 'T_Guide{}_TW',
         'T_CaptureGuide{}_00', 'T_CaptureGuide{}_TW')


def turn_diamond(data, start, buttons):
    """Lay the diamond out as an Xbox pad's for these buttons, ABXY or AB. Returns the panes changed."""
    pane, material, pictures = {}, [], []
    for kind, at in sections(data, start):
        if kind in (b'pan1', b'pic1', b'txt1', b'wnd1', b'bnd1', b'prt1', b'ali1', b'scr1'):
            pane[text_at(data, at + 12, 24)] = at
        elif kind == b'mat1':
            material = offsets(data, at, at + 12, words(data, at + 8, 'H')[0])
        elif kind == b'txl1':
            pictures = [text_at(data, n) for n in offsets(data, at + 12, at + 12, words(data, at + 8, 'H')[0])]
    before, changed = bytes(data), []

    def take(name, other, *fields):
        for offset, size in fields:
            data[pane[name] + offset:pane[name] + offset + size] = before[pane[other] + offset:pane[other] + offset + size]
        changed.append(name)

    def place(name):
        return words(before, pane[name] + PLACE[0], '2f')

    for name, at in pane.items():
        letter = LETTER.fullmatch(name)
        if letter and letter[1] in buttons:
            struct.pack_into('<2f', data, at + PLACE[0], *CORNER[PARTNER[letter[1]]])
            changed.append(name)
    for button in buttons:
        partner = PARTNER[button]
        for name in MOVED[button]:
            take(name, MOVED[partner][0], PLACE)
        for flash in ('01', '02', '03'):        # a button pressed again and again
            take(f'P_Capture{button}_{flash}', f'P_Capture{partner}_{flash}', PLACE)
        for name in LIT[button]:                # and the picture that is lit on the partner's side
            other = LIT[partner][0]
            take(name, other, TURN)
            mine, theirs = (material[words(before, pane[n] + 0x64, 'H')[0]] + 0x2C for n in (name, other))
            data[mine:mine + 2] = before[theirs:theirs + 2]
            if not pictures[words(data, mine, 'H')[0]].startswith('Nt_KeyBtnSubBase'):
                raise SystemExit(f'{name} does not show the diamond')
    # the flash of a button held down has its own diamond, as far from it as the flash of repeated presses
    (x, y), (ax, ay), (bx, by) = map(place, ('N_LoopA_03', 'P_CaptureA_01', 'P_CaptureB_01'))
    struct.pack_into('<2f', data, pane['N_LoopA_03'] + PLACE[0], x + bx - ax, y + by - ay)
    changed.append('N_LoopA_03')
    for name in SIDES if 'X' in buttons else ():
        x, y = name.format('X'), name.format('Y')
        fields = (ORIGIN, WHOLE, *([TEXT_ORIGIN] if before[pane[x]:pane[x] + 4] == b'txt1' else []))
        take(x, y, *fields)
        take(y, x, *fields)
    return changed


# ---- small changes of known files ----

def dictionary_entry(key, kind, value):
    return key.to_bytes(3, 'little') + bytes([kind]) + value


# BYML: 0xC1 a dictionary, 0xD2 a number, 0xC0 a list
LAUNCHER = b'\xC1' + (2).to_bytes(3, 'little') + dictionary_entry(0x0F, 0xD2, struct.pack('<f', 3.0)) \
    + dictionary_entry(0x1D, 0xD2, struct.pack('<I', 0x3F800001))      # {MoveDis: 3.0, Speed: the mark}
ROTATION = b'\xC0' + (3).to_bytes(3, 'little') + b'\xD2\xD2\xD2\0' + struct.pack('<3I', 0x40490FDA, 0x80000000, 0x40490FDA)


def number(value):
    return struct.pack('<I', value)


def edited(data, digest, changes, what):
    """The file with (place, old bytes, new bytes) changed, once it is sure to be the one these places are for."""
    seen = hashlib.sha256(data).hexdigest()
    if seen != digest:
        raise SystemExit(f'{what}: not the file of 1.2.1 (SHA-256 {seen})')
    out = bytearray(data)
    for at, old, new in changes:
        if out[at:at + len(old)] != old or len(old) != len(new):
            raise SystemExit(f'{what}: other data at {at:#x}')
        out[at:at + len(new)] = new
    return bytes(out)


def colgera(game):
    # An input of an AINB node: the node it reads (-1: none), that node's output, and flags: 0x80000001 is the module's
    # parameter 1, CurRotSpeed. Node 77 is CurRotSpeed times the length of a picture.
    member = 'AI/DungeonBossRito.MoveControlCct.module.ainb'
    change = 0x62A4, struct.pack('<2hI', 77, 0, 0), struct.pack('<2hI', -1, 0, 0x80000001)
    for name in ('Enemy_DungeonBoss_Rito', 'Enemy_DungeonBoss_Rito_Uncleared', 'Enemy_DungeonBoss_Rito_Underground',
                 'DungeonBoss_Rito_EventStarter'):
        path = f'Pack/Actor/{name}.pack.zs'
        pack = Sarc(game.open(path), path)
        if member not in pack:
            raise SystemExit(f'no {member} in {path}')
        yield path, pack.replaced(member, edited(
            pack[member], '2066ed41d4d64970122a453daa8bd80481ab5b7084c028ca2e22a7d7634fd81a', [change], f'{path}: {member}'))


def launchers(game):
    # The rotation of one actor is stored twice. It reads the other copy, and the 20 bytes that come free hold the mark.
    path, free, copy = 'Banc/SmallDungeon/Dungeon034_Static.bcett.byml.zs', 0x13F4, 0x136C
    yield path, edited(game.open(path), '338bd7e48f079c18685d4714d513cd5381758bc0e05ad3bc1703a55fe001fd35', [
        (0x13BC, number(free), number(copy)), (free, ROTATION, LAUNCHER),
        (0x1C64, number(0x1C98), number(free)), (0x1F0C, number(0x1F40), number(free))], path)


def quick_menus(game):
    import fast_quick_menu
    for path in fast_quick_menu.EDITS:
        yield path, fast_quick_menu.edit(path, game.raw(path))


def fixes(a):
    """(setting, what makes its files)"""
    if a.archive:
        return []
    return [(setting, make) for setting, wanted, versions, make in (
        ('ai_turn_fix', a.ai_turn_fix, ('v121',), colgera), ('shutter_fix', a.shutter_fix, ('v121',), launchers),
        ('fast_quick_menu', a.fast_quick_menu, ('v121', 'v143'), quick_menus)) if wanted == '1' and a.version in versions]


# ---- the layout archive and the prompts ----

class Style:
    """What a style of prompts changes: letters that trade places, buttons whose corner of the diamond moves, new signs."""

    def __init__(self, a, icons):
        family, _, pads = a.prompts.partition('-')
        self.icons, self.family, self.binds = icons, family, a.binds
        self.pads = {'': 'nintendo', 'label': 'xbox'}.get(pads, pads)
        self.traded = {'nintendo': 'ABXY', 'western': 'XY'}.get(self.pads, '') if family == 'xbox' else ''
        self.turned = '' if family == 'pc' else {'xbox': 'ABXY', 'western': 'AB'}.get(self.pads, '')
        self.relettered = bool(self.traded) or family != 'xbox'

    def pairs(self, form):
        return tuple((form(a), form(b)) for a, b in ('AB', 'XY') if a in self.traded)

    def draw(self, signs, widths):
        """The signs for the pictures and the font, and the letters of the diamond. signs: the shapes of the game's text."""
        icons = self.icons
        if self.family == 'xbox':
            self.pictures = self.font = icons.xbox_icons(signs)
            self.letters = {letter: PARTNER[letter] for letter in self.traded}
            self.hud = icons.HUD_TEXTURES
        elif self.family == 'playstation':
            self.pictures = self.font = icons.playstation_icons(signs, widths, self.pads)
            self.letters, self.hud = icons.PS_FACE[self.pads], icons.PS_HUD_TEXTURES
            for shape in self.letters.values():
                signs.outline(shape)        # stops when the text font lacks it
        else:
            ini = self.binds.read_text(encoding='utf-8', errors='replace') if self.binds else None
            keys = icons.pc_binds(ini)
            self.pictures = icons.pc_icons(signs, widths, keys)
            self.font = icons.pc_icons(signs, widths, icons.pc_binds(ini, text=True))   # in text Y is a key, not a click
            self.letters, self.hud = {letter: icons.pc_letter(keys[letter]) for letter in 'ABXY'}, icons.PC_HUD_TEXTURES


COMMAND = 'DoCommand_00'        # the action prompt


def prompts(a, game, path, blarc, spans):
    """Change the layout archive (in place) for a style of prompts. Returns the other files and a summary."""
    import button_icons as icons
    style = Style(a, icons)
    fonts = sorted(p for p in game.places if re.fullmatch(r'Font/Font(_\w+)?\.Nin_NX_NVN\.bfarc\.zs', p))
    if icons.TEXT_ARCHIVE not in fonts:
        raise SystemExit(f'no {icons.TEXT_ARCHIVE} in the RomFS')
    mals = sorted(game.newest(r'Mals/(\w+)\.Product\.(\d+)\.sarc\.zs').values()) if style.relettered else []
    if style.relettered and not mals:
        raise SystemExit('no message files (Mals) in the RomFS')
    own = {f'Mals/{file.name}': file for file in a.mals}
    if strange := sorted(own.keys() - mals):
        raise SystemExit(f'--mals: {", ".join(strange)} is not a message file these prompts change')
    for name, file in own.items():
        game.use(name, file)
    sizes = game.newest(r'(System/Resource/ResourceSizeTable\.Product)\.(\d+)\.(?:.+\.)?rsizetable\.zs')
    if not sizes:
        raise SystemExit('no table of file sizes (ResourceSizeTable) in the RomFS')
    table, = sizes.values()

    archives = {name: Sarc(game.open(name), name) for name in fonts}
    text = archives[icons.TEXT_ARCHIVE]
    if missing := [name for name in icons.TEXT_FONTS if name not in text]:
        raise SystemExit(f'no {", ".join(missing)} in {icons.TEXT_ARCHIVE}')
    style.draw(icons.text_glyphs(text[name] for name in icons.TEXT_FONTS), icons.font_advances(text[icons.FONT]))

    pictures = spans['timg/__Combined.bntx'][0]
    traded = style.pairs('Nt_KeyTex{}_00'.format)
    if traded:
        swap_pictures(blarc, pictures, traded)
    turned = turn_diamond(blarc, spans[f'blyt/{COMMAND}.bflyt'][0], style.turned) if style.turned else []
    letters = {}
    if style.relettered:
        for name, (start, _) in spans.items():
            if name.endswith('.bflyt') and (panes := layout_letters(blarc, start, style.letters)):
                letters[name] = panes
        if f'blyt/{COMMAND}.bflyt' not in letters:
            raise SystemExit(f'no letters in the layout {COMMAND}')
    hud = icons.bntx_redraw(blarc, pictures, style.hud, style.pictures)

    out, grown, drawn, messages = {}, {}, {}, {}
    glyphs = style.pairs(lambda letter: 0xE040 + 'ABXY'.index(letter))
    for name, archive in archives.items():
        packed = archive[icons.FONT]
        font, key = icons.bfotf_decode(packed)
        if font not in drawn:           # the same one can be in several archives
            drawn[font] = icons.redraw_font(font, style.font, glyphs)
        out[name] = archive.replaced(icons.FONT, icons.bfotf_encode(drawn[font], key, packed))
        if len(out[name]) > len(archive.data):
            grown[name] = len(out[name]) - len(archive.data)
    for name in mals:
        archive = Sarc(bytearray(game.open(name)), name)
        start, end = archive.spans[f'LayoutMsg/{COMMAND}.msbt']
        file = archive.data[start:end]
        changed = message_letters(file, style.letters)
        if len(changed) != sum(map(len, letters.values())):
            raise SystemExit(f'{name}: other letters than in the layouts: {changed}')
        archive.data[start:end] = file
        out[name], messages[name] = bytes(archive.data), len(changed)
    if grown:
        out[table] = icons.grow_restbl(game.open(table), grown)
    return out, dict(style=a.prompts, textures=traded, letters=letters, diamond=len(turned), messages=messages, hud=hud,
                     icons=len(style.pictures), fonts=fonts, grown=grown)


def layouts(a, game):
    """{path: contents} of the layout archive and what goes with it, and a summary."""
    path = f'UI/LayoutArchive/Common.Product.{"140" if a.version == "v143" else "110"}.Nin_NX_NVN.blarc.zs'
    skipped = []
    if a.archive:
        game.use(path, a.archive)

    def strange(what):
        if not a.archive:
            raise SystemExit(f'{path}: {what}')
        skipped.append(what)

    before = game.open(path)
    blarc, spans = bytearray(before), Sarc(before, a.archive or path).spans
    captures, laid_out = capture_at_once(blarc, spans, strange), []
    if a.size:
        import ultrawide_layout
        laid_out = ultrawide_layout.apply(blarc, spans, *a.size, a.widest, skipped if a.archive else None)
    changed = 0
    for name, (start, end) in spans.items():
        if before[start:end] != blarc[start:end]:
            if name not in captures and name not in laid_out:
                raise SystemExit(f'{path}: {name} changed too')
            changed += sum(x != y for x, y in zip(before[start:end], blarc[start:end]))
    others, shown = prompts(a, game, path, blarc, spans) if a.prompts else ({}, None)
    shape = dict(aspect=a.aspect, hud=a.hud, members=len(laid_out)) if a.size else None
    return {path: bytes(blarc), **others}, dict(path=path, members=captures, changed_bytes=changed, ultrawide_layout=shape,
                                                prompts=shown, **(dict(archive=str(a.archive), skipped=skipped) if a.archive else {}))


# ---- writing ----

def give_way():
    """Run below the game that started this."""
    with contextlib.suppress(OSError, AttributeError):
        if os.name == 'nt':
            process = ctypes.windll.kernel32
            process.SetPriorityClass(process.GetCurrentProcess(), 0x4000)
        else:
            os.nice(10)


def complete(folder):
    return (folder / MANIFEST).is_file()


def last_change(folder):
    times = [folder.stat().st_mtime]
    for path in folder.rglob('*'):
        with contextlib.suppress(OSError):
            times.append(path.stat().st_mtime)
    return max(times)


def clear_abandoned(out):
    for other in list(out.parent.iterdir()):
        with contextlib.suppress(OSError):
            if other.name.startswith(out.name + '.part-') and other.is_dir() and time.time() - last_change(other) > ABANDONED:
                shutil.rmtree(other, ignore_errors=True)


def put(work, out, sizes, keep):
    """Give the finished folder its name. keep: one that is complete stays, and this one goes. Whether it got the name."""
    for path, size in sizes.items():        # someone may have cleaned up under this run
        if not (work / path).is_file() or (work / path).stat().st_size != size:
            raise SystemExit(f'{work / path} is missing or was changed')
    for pause in (*PAUSES, None):
        if not keep and out.exists():
            shutil.rmtree(out)
        if keep and complete(out):
            break
        if out.exists():
            # Half a folder. Another run can finish at any moment, so it is looked at again once it is out of the way
            aside = out.with_name(f'{out.name}.part-stale-{os.getpid()}')
            with contextlib.suppress(OSError):
                out.rename(aside)
                if complete(aside):
                    aside.rename(out)
                    break
                shutil.rmtree(aside, ignore_errors=True)
        try:
            work.rename(out)
            return True
        except OSError:         # held, or the name was taken since: look again
            if pause is None:
                raise
            time.sleep(pause)
    shutil.rmtree(work, ignore_errors=True)
    return False


class Writer:
    def __init__(self, game, work, reuse):
        self.game, self.work, self.reuse = game, work, reuse

    def ready_made(self, path, contents, dictionary):
        """The packed file of the --reuse folder, if that is what packing would give."""
        try:
            data = (self.reuse / path).read_bytes()
            if not path.endswith('.zs'):
                return data if data == contents else None
            number = zstd.get_frame_info(data).dictionary_id
            same = number == (dictionary.dict_id if dictionary else 0) and zstd.decompress(data, zstd_dict=dictionary) == contents
            return data if same else None
        except (OSError, zstd.ZstdError):
            return None

    def write(self, path, contents):
        """The file as the game stores it: packed, or as it is. Returns (its bytes, whether it was linked)."""
        dictionary = self.game.dictionary(self.game.raw(path)) if path.endswith('.zs') else None
        target = self.work / path
        target.parent.mkdir(parents=True, exist_ok=True)
        data = self.ready_made(path, contents, dictionary) if self.reuse else None
        if data is not None:
            try:
                os.link(self.reuse / path, target)
            except OSError:     # another disk, or one without links
                target.write_bytes(data)
            return data, True
        data = contents
        if path.endswith('.zs'):
            data = zstd.compress(contents, level=19, zstd_dict=dictionary)
            if zstd.decompress(data, zstd_dict=dictionary) != contents:
                raise SystemExit(f'{path}: packing it went wrong')
        target.write_bytes(data)
        return data, False


def write_all(a, game, files, setting):
    """Write the folder. Returns the paths that were linked, and whether the folder got its name."""
    work = a.out.with_name(f'{a.out.name}.part-{os.getpid()}')
    shutil.rmtree(work, ignore_errors=True)
    writer = Writer(game, work, a.reuse)
    threads = min(len(files), os.cpu_count() or 1, 2 if a.background else 4)     # each takes about 100 MB
    rows, linked, sizes = [f'# path\tsize\tsha256\toriginal_sha256[\tsetting] (tools/{Path(__file__).name})'], [], {}
    try:
        with ThreadPoolExecutor(threads) as pool:
            for path, (data, was_linked) in zip(files, pool.map(writer.write, files, files.values())):
                sizes[path] = len(data)
                linked += [path] if was_linked else []
                rows.append('\t'.join([path, str(len(data)), *(hashlib.sha256(b).hexdigest() for b in (data, game.raw(path))),
                                       *([setting[path]] if path in setting else [])]))
        (work / MANIFEST).write_text('\n'.join(rows) + '\n')
        return linked, put(work, a.out, sizes, a.background)
    except BaseException:
        shutil.rmtree(work, ignore_errors=True)
        raise


def main(argv=None):
    a = arguments(argv)
    if a.background:
        if complete(a.out):
            return dict(status='pass', kept=str(a.out))
        give_way()
    a.out.parent.mkdir(parents=True, exist_ok=True)
    clear_abandoned(a.out)
    game = Game(a.romfs)
    files, summary = layouts(a, game)
    setting = {}
    for name, make in fixes(a):
        for path, contents in make(game):
            files[path], setting[path] = contents, name
    linked, ours = write_all(a, game, files, setting)
    return dict(status='pass', **summary, settings=setting, reused=linked, **({} if ours else dict(kept=str(a.out))))


if __name__ == '__main__':
    print(json.dumps(main()))
