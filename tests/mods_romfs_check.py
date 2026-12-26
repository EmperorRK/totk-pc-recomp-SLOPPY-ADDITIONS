"""Mod folders over the game's RomFS, checked on a built totk.exe.

    python tests/mods_romfs_check.py --exe <build>/totk.exe --version v121|v143 [--romfs <folder with index.json, romfs.bin>]

Every case fills a temporary mods folder, starts `totk.exe --probe-fs` on it and reads the log. The probe itself compares
what the game would read with the mod files, so its exit code says whether the right file won; the log says how the
start counted them. The cases:
  winners   load order, added files, letter case, a non-Latin folder name, files of other game versions, TKMM's romfslite
  textures  which mod owns a texture that comes in several files, and the texture heap a pack asks for
  sizes     the resource size table the start merges from the mods and writes to the profile
  kept      that table kept for the next start, and every reason to build it again
Needs the RomFS of the version (its index.json gives real paths; the default is build/extracted/<version>/romfs).
"""
import argparse
import itertools
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path

import zstandard

HERE = Path(__file__).resolve().parent
TABLES = 'System/Resource/ResourceSizeTable.'


class Report:
    def __init__(self):
        self.passed = self.failed = 0

    def __call__(self, good, what, log=''):
        self.passed += bool(good)
        self.failed += not good
        if not good:
            print(f'FAIL {what}')
            shown = [l for l in log.splitlines() if 'mods: ' in l or 'resource size' in l or 'HeapDef' in l]
            print('\n'.join('     ' + l[:240] for l in shown[-20:]))
        return bool(good)


class Bench:
    """One mods folder with a profile of its own, and the program that reads both."""

    def __init__(self, exe, folder):
        self.exe, self.mods, self.profile = exe, folder / 'mods', folder / 'profile'
        self.mods.mkdir(parents=True)

    def file(self, mod, path, data, part='romfs'):
        target = self.mods / mod / part / path
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(data)
        return target

    def start(self, order, off=(), keep='0', **more):
        """(exit code, log). keep: the setting restbl_cache, None for its default; more: environment."""
        env = {k: v for k, v in os.environ.items() if k != 'TOTK_RESTBL_CACHE'}
        env.update(TOTK_MODS_DIR=str(self.mods), TOTK_MODS_ORDER='|'.join(order), TOTK_MODS_DISABLED='|'.join(off),
                   TOTK_BACKGROUND_WINDOW='1', TOTK_ASSUME_FOCUS='1', **more)
        if keep is not None:
            env['TOTK_RESTBL_CACHE'] = keep
        done = subprocess.run([self.exe, '--profile', self.profile, '--probe-fs'], env=env, timeout=600,
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        return done.returncode, done.stdout.decode('utf-8', 'replace')


class RomFS:
    def __init__(self, folder):
        self.folder = folder
        listing = json.loads((folder / 'index.json').read_text(encoding='utf-8'))
        self.files = {f['path']: (f['offset'], f['size']) for f in listing['files']}

    def read(self, path, size=None):
        at, whole = self.files[path]
        with open(self.folder / 'romfs.bin', 'rb') as image:
            image.seek(at)
            return image.read(whole if size is None else size)


def served(mod, replaced=0, added=0, lost=0, foreign=0):
    return (f'mods: {mod}: {replaced + added} files served ({replaced} replaced, {added} added), '
            f'0 merged with other archives, {lost} overridden, {foreign} for another game version')


def has(log, line):
    """The log holds the line and it ends there, so that a longer one does not pass for it."""
    return any(l.endswith(line) for l in log.splitlines())


# ---- winners

def other_case(path, taken):
    """The path with one letter of its file name in the other case."""
    start = path.rfind('/') + 1
    for i in range(start, len(path)):
        twin = path[:i] + path[i].swapcase() + path[i + 1:]
        if twin != path and twin not in taken:
            return twin
    return None


def winners(exe, version, romfs, folder, check):
    small = (p for p, (_, size) in romfs.files.items() if 1024 <= size <= 65536 and other_case(p, romfs.files))
    first, second = itertools.islice(small, 2)
    flipped = other_case(first, romfs.files)
    b, far = Bench(exe, folder), 'Ж мод'
    contents = [('Top', first), ('Top', 'New/added.bin'),
                ('Low', first), ('Low', second), ('Low', 'New/added.bin'),
                ('Low', TABLES + 'Product.999.rsizetable.zs'),        # no game has version 999: counted, never served
                ('Case', flipped), ('Case', 'Sound/Resource/Named.Product.999.bars'),   # served, under this very name
                (far, second)]
    for n, (mod, path) in enumerate(contents):
        b.file(mod, path, b'%s file %d;' % (mod.encode(), n) * (40 + n))
    b.file('Lite', 'Lite/added.bin', b'lite' * 90, part='romfslite')
    order = ['Top', 'Low', far, 'Case']

    code, log = b.start(order)
    check(code == 0, 'winners: the probe reads every winner\'s bytes', log)
    for line in (served('Top', replaced=1, added=1), served('Low', replaced=1, lost=2, foreign=1),
                 served('Case', added=1, lost=1, foreign=1), served(far, lost=1), served('Lite', added=1),
                 'mods: Top: overrides Low at 2 files', 'mods: Low: 2 files overridden by Top',
                 'mods: Top: overrides Case at 1 files', f'mods: {far}: 1 files overridden by Low'):
        check(has(log, line), f'winners: {line}', log)
    check(flipped not in log, 'winners: a path in another case is the game\'s own path', log)

    code, log = b.start(order, off=['Top'])
    check(code == 0, 'winners: the probe passes with the first mod off', log)
    check(has(log, served('Low', replaced=2, added=1, foreign=1)), 'winners: the next mod takes over', log)
    about = [l for l in log.splitlines() if 'mods: Top: ' in l and 'mods: Top: off' not in l]
    check(not about, 'winners: a mod that is off serves nothing', log)


# ---- textures

def heap_def(kib):
    """A BYML file with one number in it: {Heaps: {TextureHeap: {Size: kib}}}."""
    names = [b'Heaps', b'Size', b'TextureHeap']
    text, offsets, at = b'', [], 4 + 4 * (len(names) + 1)
    for name in names:
        offsets.append(at + len(text))
        text += name + b'\0'
    offsets.append(at + len(text))
    strings = struct.pack(f'<I{len(offsets)}I', 0xc2 | len(names) << 8, *offsets) + text
    strings += b'\0' * (-len(strings) % 4)
    root = 16 + len(strings)

    def one_entry(name, kind, value):
        return struct.pack('<III', 0xc1 | 1 << 8, names.index(name) | kind << 24, value)
    body = (one_entry(b'Heaps', 0xc1, root + 12) + one_entry(b'TextureHeap', 0xc1, root + 24) +
            one_entry(b'Size', 0xd1, kib))
    return zstandard.compress(struct.pack('<2sHIII', b'YB', 2, 16, 0, root) + strings + body)


def textures(exe, version, romfs, folder, check):
    b = Bench(exe, folder)
    heap = 'System/HeapSize/Product.Nin_NX_NVN.HeapDef.byml.zs'
    # A folder with a heap definition is a texture pack. A texture is one .txtg file or several numbered ones, and all of
    # it has to come from one mod.
    for mod, names, part in (('High', ('Armor', 'Boots.0'), 'RomFS'), ('Low', ('Boots', 'Armor.3'), 'RomFS'),
                             ('Outfit', ('Armor.0',), 'romfs'), ('Second', ('Armor.1',), 'romfs'),
                             ('.texpack-import-123', ('Boots.2',), 'RomFS')):
        for name in names:
            b.file(mod, f'TexToGo/Probe.{name}.txtg', f'{mod} {name} '.encode() * 50, part)
        if part == 'RomFS' and mod[0] != '.':
            b.file(mod, heap, heap_def(600000), part)
    order = ['High', 'Low', 'Outfit', 'Second']

    code, log = b.start(order)
    check(code == 0, 'textures: the probe passes', log)
    for pack in ('High', 'Low'):
        check(has(log, f'mods: Outfit: overrides {pack} at 1 files'),
              f'textures: an ordinary mod has the texture before the pack {pack}', log)
    check(has(log, 'mods: High: overrides Low at 2 files'), 'textures: the higher pack has the boots and the heap', log)
    check('.texpack-import-123' not in log, 'textures: an import that was cut short stays out', log)

    code, log = b.start(order, off=['High', 'Outfit'])
    check(code == 0 and has(log, 'mods: Second: overrides Low at 1 files') and has(log, served('Low', added=1, replaced=1, lost=1)),
          'textures: with the owners off the next ones serve', log)

    code, log = b.start(order, off=['High', 'Low'])
    check(code == 0 and has(log, served('Outfit', added=1)), 'textures: without packs the mods still serve', log)
    check('ships a HeapDef' not in log and 'texture files left' not in log,
          'textures: without packs nothing is said about them', log)

    if version == 'v121':   # without its patch the texture loader counts the pool in 32 bits
        b.file('Low', heap, heap_def(506880 + (4 << 20)), 'RomFS')
        code, log = b.start(order, off=['High'], TOTK_POOL64_PATCH='0')
        limits = [f'limited from {4 << 20} to {mib << 10} KiB' for mib in (3072, 3584)]
        check(code == 0 and any(l in log for l in limits), 'textures: a pack cannot ask for more than the loader reaches', log)


# ---- sizes: "RESTBL", u32 version, name length, count by hash, count by name; {crc32, size} in order; {name, size}

class SizeTable:
    HEAD = 22

    def __init__(self, packed):
        self.raw = raw = zstandard.decompress(packed)
        magic, _, name_len, n, named = struct.unpack_from('<6s4I', raw)
        if magic != b'RESTBL':
            raise ValueError('not a resource size table')
        pairs = list(struct.iter_unpack('<II', raw[self.HEAD:self.HEAD + 8 * n]))
        self.sorted = all(a[0] < b[0] for a, b in zip(pairs, pairs[1:]))
        self.sizes = dict(pairs)
        rows = struct.iter_unpack(f'<{name_len}sI', raw[self.HEAD + 8 * n:self.HEAD + 8 * n + named * (name_len + 4)])
        self.named = {name.rstrip(b'\0'): size for name, size in rows}

    def raised(self, more):
        """This table, packed, with the sizes of some hashes raised."""
        raw = bytearray(self.raw)
        for i, h in enumerate(self.sizes):
            if h in more:
                struct.pack_into('<I', raw, self.HEAD + 8 * i + 4, self.sizes[h] + more[h])
        return zstandard.compress(bytes(raw))


def hash_of(path):
    return zlib.crc32(path.removesuffix('.zs').removesuffix('.mc').encode())


def sizes(exe, version, romfs, folder, check):
    table = next(p for p in romfs.files if p.startswith(TABLES) and p.endswith('.rsizetable.zs'))
    game = SizeTable(romfs.read(table))
    actors = [p for p in romfs.files if p.startswith('Pack/Actor/') and p.endswith('.pack.zs') and hash_of(p) in game.sizes]
    grown, listed, foreign, unshipped = actors[:4]
    was = zstandard.get_frame_parameters(romfs.read(grown, 18)).content_size

    b, order = Bench(exe, folder), ['Grow', 'Ships', 'Old']
    b.file('Grow', grown, zstandard.compress(bytes(was + 100000)))
    b.file('Grow', 'Pack/Actor/ModTest_Added.pack.zs', zstandard.compress(bytes(50000)))
    b.file('Ships', table, game.raised({hash_of(listed): 12345}))
    # Made for another game version: only what it says about the files of its own mod counts. The file is smaller than the
    # game's, so nothing but that table raises it.
    b.file('Old', foreign, b'old')
    b.file('Old', TABLES + 'Product.999.Nin_NX_NVN.rsizetable.zs',
           game.raised({hash_of(foreign): 7777, hash_of(unshipped): 5555}))
    code, log = b.start(order)
    check(code == 0, 'sizes: the probe passes', log)
    written = b.profile / 'mods' / table.rsplit('/', 1)[1]
    if not check(written.is_file(), f'sizes: {written.name} is in the profile', log):
        return
    new = SizeTable(written.read_bytes())
    more = lambda path: new.sizes[hash_of(path)] - game.sizes[hash_of(path)]
    check(new.sorted, 'sizes: the entries are in the order of their hashes')
    check(new.named == game.named, 'sizes: the entries by name are the game\'s')
    check(more(grown) >= 100000, f'sizes: a pack grown by 100000 bytes gets {more(grown)} more')
    added = new.sizes.get(hash_of('Pack/Actor/ModTest_Added.pack.zs'), 0)
    check(added >= 50256, f'sizes: an added pack of 50000 bytes gets {added}')
    check(more(listed) == 12345, 'sizes: a mod\'s own table raises an entry')
    check(more(foreign) == 7777, 'sizes: a table of another version raises a file of its mod')
    check(more(unshipped) == 0, 'sizes: and no other file')
    lowered = [h for h, size in game.sizes.items() if new.sizes.get(h, 0) < size]
    check(not lowered, f'sizes: {len(lowered)} entries are below the game\'s')
    kept(b, order, written, grown, check)


def kept(b, order, table, grown, check):
    """The table kept for the next start: each step changes one thing and says what the start must do with it."""
    key, exe = table.with_name(table.name + '.key'), Path(b.exe)
    pack = b.mods / 'Grow' / 'romfs' / grown
    original, stamp = pack.read_bytes(), exe.stat()
    extra = b.mods / 'Extra'
    NO_KEY, CHANGED, NO_TABLE = ('no usable key', 'the mods, the game files or the build changed',
                                 'the kept table is missing or damaged')
    REUSED = 'the mods\' files are the ones of the last start'
    REBUILT = 'RomFS: resource size table: built again: '

    def damage():
        data = bytearray(table.read_bytes())
        data[len(data) // 2] ^= 255
        table.write_bytes(data)

    def exe_time(later):
        os.utime(exe, ns=(stamp.st_atime_ns, stamp.st_mtime_ns + later * 10**9))

    nothing = lambda: None
    swapped = [order[1], order[0], *order[2:]]
    steps = [   # what happens, how, the order from then on, why the table is built again (None: it is reused)
        ('the first start', nothing, order, NO_KEY),
        ('nothing changed', nothing, order, None),
        ('a mod file with other bytes', lambda: pack.write_bytes(original[:-1] + bytes([original[-1] ^ 1])), order, CHANGED),
        ('the same file again', nothing, order, None),
        ('its old bytes', lambda: pack.write_bytes(original), order, CHANGED),
        ('one more mod', lambda: b.file('Extra', 'Pack/Actor/ModTest_Extra.pack.zs', zstandard.compress(bytes(40000))),
         [*order, 'Extra'], CHANGED),
        ('that mod gone', lambda: shutil.rmtree(extra), order, CHANGED),
        ('another order', nothing, swapped, CHANGED),
        ('the old order', nothing, order, CHANGED),
        ('a newer totk.exe', lambda: exe_time(2), order, CHANGED),
        ('the old totk.exe', lambda: exe_time(0), order, CHANGED),
        ('half a key file', lambda: key.write_bytes(key.read_bytes()[:40]), order, NO_KEY),
        ('a key file of noise', lambda: key.write_bytes(os.urandom(80)), order, NO_KEY),
        ('the key written again', nothing, order, None),
        ('a damaged table', damage, order, NO_TABLE),
        ('no table', table.unlink, order, NO_TABLE),
    ]
    first = None
    try:
        for what, change, now, why in steps:
            change()
            code, log = b.start(now, keep='1')
            told = REUSED in log if why is None else REUSED not in log and REBUILT + why in log
            check(code == 0 and told, f'kept: {what}: ' + ('used again' if why is None else f'built again, {why}'), log)
            first = first or table.read_bytes()
            if now == order and pack.read_bytes() == original:
                check(table.read_bytes() == first, f'kept: {what}: the table is the first one')
            check(key.is_file() and key.stat().st_size == 80, f'kept: {what}: the key file is whole')
    finally:
        exe_time(0)

    before = key.read_bytes(), key.stat().st_mtime_ns
    code, log = b.start(order, keep='0')
    check(code == 0 and REUSED not in log and REBUILT not in log, 'kept: restbl_cache = 0 always builds', log)
    check((key.read_bytes(), key.stat().st_mtime_ns) == before, 'kept: restbl_cache = 0 leaves the key file alone')
    code, log = b.start(order, keep=None)
    check(code == 0 and REUSED in log, 'kept: the setting is on by default', log)


def main():
    sys.stdout.reconfigure(errors='replace')
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--exe', type=Path, required=True)
    ap.add_argument('--version', choices=('v121', 'v143'), required=True)
    ap.add_argument('--romfs', type=Path, help='folder with index.json and romfs.bin of that version')
    ap.add_argument('--case', action='append', choices=[c.__name__ for c in CASES], help='run only this case')
    a = ap.parse_args()
    romfs = RomFS(a.romfs or HERE.parent / 'build' / 'extracted' / a.version / 'romfs')
    check = Report()
    for case in CASES:
        if a.case and case.__name__ not in a.case:
            continue
        with tempfile.TemporaryDirectory(prefix='totk-mods-') as folder:
            case(a.exe.resolve(), a.version, romfs, Path(folder), check)
    print(f'mods_romfs_check: {check.passed} passed, {check.failed} failed')
    return 1 if check.failed else 0


CASES = (winners, textures, sizes)

if __name__ == '__main__':
    sys.exit(main())
