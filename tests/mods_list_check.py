"""The mod list from outside, without game files: runtime/mods.c, mods_exefs.c, mods_merge.c and mods_patches.c read
folders of made up mods (tests/mods_list_check.c), and what they find, store, switch and say must be what
tests/mods_list.txt holds.

python tests/mods_list_check.py --cc <clang> [--write] [--old <folder with an older mods.c> --random N] [--mutants]
--write stores the output as the right one: read the difference before a commit. --old compares N random folders of mods
with an older mods.c, --mutants plants faults that the check must see.
"""
import argparse
import difflib
import hashlib
import os
import random
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'runtime'
WANT = ROOT / 'tests' / 'mods_list.txt'
PARTS = ('mods.c', 'mods_exefs.c', 'mods_merge.c', 'mods_patches.c')
TITLE = '0100F2C0115B6000'
BUILD_ID = 'ab12cd34' * 5 + '0' * 24          # as patch files name it, often without the zeros at the end
NSO = b'NSO0' + bytes(0x3C) + bytes.fromhex(BUILD_ID)
DESCEND = 0x3FD9F805

DEPS = os.environ.get('DEPS', ROOT / 'toolchain' / 'deps-mingw')   # for zstd.h

MUTANTS = [
    ('mods.c', 'list += len + (list[len] == \'|\')', 'list += len + (list[len] == \'|\'), place = 0'),
    ('mods.c', 'mods_find_part(mod, "romfslite", out, cap)', '0'),
    ('mods.c', '|| texpacks_staging(name)) return 1;', ') return 1;'),
    ('mods.c', 'm->code[0] && !(m->without_code && beside_module)', 'm->code[0]'),
    ('mods.c', 'm->unsupported && !(m->without_code && rest)', 'm->unsupported && !m->without_code'),
    ('mods.c', '|| m->nplugins;', ';'),
    ('mods.c', 'm->start_place = INT_MAX', 'm->start_place = -2'),
    ('mods.c', 'if (p->want == p->default_off)', 'if (p->want)'),
    ('mods.c', 'm->start_place != i ||', ''),
    ('mods.c', 'if (cfg_from_env("TOTK_MODS_DISABLED")) return;', ''),
    ('mods.c', 'if (split_export(path))', 'if (0)'),
    ('mods_exefs.c', 'strspn(id + n, "0") == 64 - n', '1'),
    ('mods_exefs.c', '|| line_of(&stale_list, id, &len)', ''),
    ('mods_exefs.c', 'strcmp(replaces, "-") ? replaces : ""', 'replaces'),
    ('mods_exefs.c', 'r->at >= im->code_end', '1'),
    ('mods_exefs.c', 'all_zero(im, im->base + r->at, r->n)', '1'),
    ('mods_exefs.c', 'word += im->base;', ''),
    ('mods_exefs.c', '|| gap_taken(m, r)', ''),
    ('mods_exefs.c', 'total != (long)m->data_bytes', '0'),
    ('mods_exefs.c', 'a->place < b->place ? a : b', 'a->place > b->place ? a : b'),
    ('mods_exefs.c', 'if (a->place == b->place) continue;', ''),
    ('mods_exefs.c', 'for (int place = mod_list.n - 1; place >= 0; place--)', 'for (int place = 0; place < mod_list.n; place++)'),
    ('mods_exefs.c', 'counted = !under || under == top;', 'counted = !under;'),
    ('mods_exefs.c', 'mods_conflicts_forget(MOD_PART_CODE);', ''),
    ('mods_exefs.c', 'if (set >= 0) rt_patch_switch(set, 0);', ''),
    ('image_write.h', 'if (prot == PLAT_PROT_READ && !plat_mem_protect(page, PAGE, PLAT_PROT_READ)) return 0;', ''),
    ('mods_merge.c', 'if (!m->start_enabled || m->problem != MOD_PARTS_LATER) continue;', 'if (m->problem != MOD_PARTS_LATER) continue;'),
]


def fnv(data, h=0x811C9DC5):
    for b in data.encode() if isinstance(data, str) else data:
        h = (h ^ b) * 0x01000193 & 0xFFFFFFFF
    return h




def build(cc, sources, exe, runtime, more=()):
    subprocess.run([cc, '-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Wno-deprecated-declarations', *(f'-I{r}' for r in runtime), *more,
                    '-I', str(ROOT / 'tests'), '-I', str(Path(DEPS) / 'include'), str(ROOT / 'tests' / 'mods_list_check.c'),
                    *map(str, sources), '-o', str(exe)], check=True)


class Folder:
    """A game folder with mods, and the lists the setup would have written for them."""

    def __init__(self):
        self.files = {'exefs/main': NSO}
        self.lists = {k: '' for k in ('exefs.status', 'exefs.data', 'plugins.status', 'plugins.stale')}
        self.settings, self.sets, self.picks, self.menu = {}, ['fps60', 'camera', 'descend'], [], []
        self.stamp = ''

    def put(self, mod, path, data='x'):
        self.files[f'game/mods/{mod}/{path}' if path else f'game/mods/{mod}'] = data

    def patch(self, mod, path, kind='code', replaces='-', note='', data='IPS32', name=None, stale=''):
        """A code file, its line in exefs.status or plugins.status (kind None: none); its set's name."""
        self.put(mod, path, data)
        path = name or f'{mod}/{path}'
        key, content = fnv(path), fnv(data)
        plugin = '/subsdk' in path
        if kind:
            self.lists['plugins.status' if plugin else 'exefs.status'] += f'{key:08X}\t{content:08X}\t{kind}\t{replaces}\t{note}\n'
        if stale:
            self.lists['plugins.stale'] += f'{key:08X}\t{content:08X}\t{stale}\n'
        if kind in ('code', 'plugin'):
            self.sets.append(f'mod_{key:08x}')
        return f'mod_{key:08x}', f'{key:08X}\t{content:08X}'

    def data(self, id, at, data, how=''):
        self.lists['exefs.data'] += f'{id}\t{at:x}\t{data}{how}\n'

    def write(self, root):
        for name, data in self.files.items():
            path = root / name
            if name.endswith('/'):
                path.mkdir(parents=True, exist_ok=True)
                continue
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data if isinstance(data, bytes) else data.encode())
        cache = root / 'game' / 'build-cache'
        cache.mkdir(parents=True, exist_ok=True)
        for name, text in self.lists.items():
            if text:
                (cache / name).write_bytes(text.encode())
        if self.stamp:
            (cache / 'mods-merged').mkdir(parents=True, exist_ok=True)
            (cache / 'mods-merged' / 'merge.stamp').write_bytes(self.stamp.encode())
        for name, text in (('settings.txt', '\n'.join(f'{k} {v}' for k, v in self.settings.items())), ('sets.txt', '\n'.join(self.sets)),
                           ('picks.txt', '\n'.join(self.picks)), ('menu.txt', '\n'.join(self.menu))):
            (root / name).write_bytes((text + '\n').encode() if text else b'')


def ips(n=64):
    return BUILD_ID[:n] + '.ips'


def merge_key(entries, lang='', options=''):
    """installer/merge.py runtime_key"""
    h = fnv(options + '\0', fnv(lang + '\0'))
    for name, size in entries:
        h = fnv(f'{name}\0{size}\0', h)
    return h


def plain():
    f = Folder()
    f.put('Top', 'romfs/a.bin')
    f.put('Atmosphere', f'atmosphere/contents/{TITLE}/romfs/deep/er/b.bin')
    f.put('Contents', f'contents/{TITLE}/romfs/b.bin')
    f.put('Title', f'{TITLE}/romfs/b.bin')
    f.put('HD', 'RomFS/TexToGo/a.txtg')
    f.put('Lite', 'romfslite/a.bin')
    f.put('Empty', 'romfs/folder/')
    f.put('Cheats', 'cheats/0123456789ABCDEF.TXT')
    f.put('No cheats', 'cheats/readme.md')
    f.put('Split', 'RomfsLiteEX/TKMM001/a.bin')
    f.put('Split', 'romfs/old.bin')
    f.put('Joining', 'romfs.joining/a.bin')
    f.put('Metadata', 'exefs/main.npdm')
    f.put('.texpack-import-1', 'romfs/a.bin')
    f.put('packed.ZIP', '')
    f.put('packed.7z', '')
    f.put('readme.txt', '')
    f.put('waits.tkcl', '', 'archive')
    f.settings = {'TOTK_MODS_ORDER': 'Title|gone|Top|packed.ZIP', 'TOTK_MODS_DISABLED': 'Lite|Split|To'}
    f.menu = ['on 0 0 0', 'on 0 1 0', 'move 0 1 0', 'move 0 -1 0', 'move 1 -1 0', 'on 99 1 0', 'on -1 1 0', 'no_code 2 1 0',
              'move 3 2 0', 'move 0 99 0']
    return f


def code():
    f = Folder()
    f.put('Files', 'romfs/a.bin')
    a, ida = f.patch('Files', f'exefs/{ips()}', 'code', 'camera', 'data 5')
    f.data(ida, 0x1010, '4142430a')
    f.data(ida, 0x3000, 'ff')
    b, idb = f.patch('Short name', f'exefs/{ips(40)}', 'code', '-', 'data 12')
    f.data(idb, 0x1FFC, '0102030405060708')     # over the edge of a page
    f.data(idb, 0x1011, '99aabbcc')             # over two of the bytes above
    c, idc = f.patch('Words', 'exefs/a.pchtxt', 'data', '-', 'data 8', '# hm\n@nsobid-' + BUILD_ID[:40].upper() + '\n')
    f.data(idc, 0x2008, '0800000000000000', '\tbase')
    d, idd = f.patch('Gap', f'atmosphere/exefs_patches/x/{ips()}', 'code', '-', 'data 8')
    f.data(idd, 0x80, 'c0035fd6', '\ttext')
    f.data(idd, 0x90, 'c0035fd6', '\ttext\r')
    e, ide = f.patch('No gap', f'atmosphere/exefs_patches/y/{ips()}', 'code', '-', 'data 4')
    f.data(ide, 0x10, 'c0035fd6', '\ttext')
    g, idg = f.patch('In code', f'exefs/{ips()}', 'data', '-', 'data 1')
    f.data(idg, 0xFFF, '01')
    h, idh = f.patch('Cut off', f'exefs/{ips()}', 'data', '-', 'data 4')
    f.data(idh, 0x3010, '0102')
    i, idi = f.patch('Odd', f'exefs/{ips()}', 'data', '-', 'data 4')
    f.data(idi, 0x3020, '010')
    for n in 'xy':
        _, idk = f.patch('One gap', f'atmosphere/exefs_patches/{n}/{ips()}', 'code', '-', 'data 4')
        f.data(idk, 0x180, 'c0035fd6', '\ttext')
    for n in 'xy':
        _, idk = f.patch('Same byte twice', f'atmosphere/exefs_patches/{n}/{ips()}', 'data', '-', 'data 1')
        f.data(idk, 0x3030, '01')
    f.patch('Short id', f'exefs/{BUILD_ID[:32]}.ips', 'code')
    f.patch('Off', f'exefs/{ips()}', 'code')
    f.patch('Other', f'exefs/{"0" * 40}.ips', 'code')
    f.patch('Other text', 'exefs/a.pchtxt', None, data='no id')
    f.patch('Other line', f'exefs/{ips()}', 'other')
    f.patch('New', f'exefs/{ips()}', None)
    f.patch('New', f'atmosphere/exefs_patches/z/{ips()}', None, data='IPS33')
    f.patch('Bad', f'exefs/{ips()}', 'unsupported', '-', 'it writes outside main')
    f.patch('Bad but', f'exefs/{ips()}', 'unsupported', '-', 'it writes outside main')
    f.put('Bad but', 'romfs/a.bin')
    f.patch('Bad alone', f'exefs/{ips()}', 'unsupported', '-', 'it writes outside main')
    j, _ = f.patch('Two', f'atmosphere/exefs_patches/1/{ips()}')
    k, _ = f.patch('Two', f'atmosphere/exefs_patches/2/{ips()}')
    f.lists['exefs.data'] = '# a comment\n' + f.lists['exefs.data'] + 'DEADBEEF\t00000000\tzz\tzz\n\n'
    f.settings = {'TOTK_MODS_ORDER': 'Short name|Files|Two|Gap', 'TOTK_MODS_DISABLED': 'Off',
                  'TOTK_MODS_NO_CODE': 'Bad but|Bad alone'}
    f.picks = [f'100 {a} {b}', f'200 {j} {k}', f'300 fps60 {a} {j} {k} {b}', f'400 {d} {a}', '500 fps60']
    f.menu = ['no_code 0 1 0', 'move 0 1 0']
    return f


def modules():
    f = Folder()
    f.put('ZGW', 'romfs/PoseWheel/zgw-pose-wheel.json')
    a, _ = f.patch('ZGW', 'exefs/subsdk2', 'plugin', 'fps60,camera', 'plugin0, 103 hooks')
    b, _ = f.patch('Rival', f'exefs/{ips()}', 'code', 'descend')
    f.patch('Two', 'exefs/subsdk1', 'plugin', '-', 'plugin1, 2 hooks')
    f.patch('Two', 'exefs/subsdk9', 'unsupported', '-', 'the init called svc 0x40')
    f.patch('Two used', 'exefs/subsdk1', 'plugin', '-', 'plugin2, 2 hooks')
    f.patch('Two used', 'exefs/subsdk9', 'unsupported', '-', 'the init called svc 0x40')
    f.patch('New', 'exefs/subsdk3', None)
    f.patch('Stale', 'exefs/subsdk3', 'plugin', '-', 'plugin3, 1 hooks', stale='a word differs')
    f.put('Main', 'exefs/main')
    f.put('Main', 'romfs/a.bin')
    f.put('Main used', 'exefs/main')
    f.put('Main used', 'romfs/a.bin')
    f.put('Only main', 'exefs/main')
    f.lists['exefs.status'] += f'{DESCEND:08X}\t00000012\tcode\t-\tdata 4\n'
    f.data(f'{DESCEND:08X}\t00000012', 0x1800, '01020304')
    f.settings = {'TOTK_MODS_ORDER': 'ZGW', 'TOTK_MODS_NO_CODE': 'Two used|Main used|Only main', 'TOTK_MODS_DISABLED': 'Rival'}
    f.picks = [f'100 {a} {b}', f'200 {b} descend']
    f.menu = ['on 0 0 0', 'on 5 1 0', 'on 0 1 0']
    return f


def descend_replaced():
    f = modules()
    f.settings['TOTK_MODS_DISABLED'] = ''
    return f


def descend_misfit():
    f = modules()
    f.lists['exefs.data'] = f.lists['exefs.data'].replace('01020304', '010203')
    return f


def patches():
    f = Folder()
    f.put('ZGW', 'romfs/x.bin', 'probe')
    f.put('ZGW', 'romfs/TexToGo/a.txtg', b'\0' * 4 + b'6PK0' + b'\0' * 4 + b'\1\0\1' + bytes(0x41) + bytes(4) + b'\4\0\0\0' + bytes(4) + b'\2\0\0\0')
    sha = hashlib.sha256(b'probe').hexdigest()
    source = f'source=x.bin\t5\t{sha}\n'
    for name, text in (('a', 'target=ZGW\nlabel=A\n' + source), ('b', 'target=ZGW\r\ndefault=off\r\norder=-1\r\n' + source),
                       ('c', 'target=ZGW\nwhen=cel_off\n' + source), ('d', 'target=ZGW\nsource=x.bin\t6\t' + sha), ('e', 'target=Gone\n')):
        f.files[f'game/mod-patches/{name}/patch.txt'] = text
        f.files[f'game/mod-patches/{name}/romfs/x.bin'] = name
    f.files['game/mod-patches/a/romfs/TexToGo/a.txtg'] = f.files['game/mods/ZGW/romfs/TexToGo/a.txtg'][:-4] + b'\x99\0\0\0'
    f.settings = {'TOTK_CEL_SHADING': '1', 'TOTK_MOD_PATCHES_ON': 'd'}
    f.menu = ['patch 0 0 1', 'patch 0 1 0', 'patch 0 3 0', 'patch 0 9 0', 'cel 0 0 0', 'patch 0 2 1']
    return f


def archives(broken=''):
    f = Folder()
    f.put('One.tkcl', '', 'archive one')
    f.put('Two.tkcl', '', 'archive two!')
    f.put('Off.tkcl', '', 'off')
    f.put('Loose', 'romfs/a.bin')
    options = 'One.tkcl=' + 'A' * 26
    f.settings = {'TOTK_MODS_OPTIONS': options, 'TOTK_MODS_DISABLED': 'Off.tkcl', 'TOTK_MODS_ORDER': 'Two.tkcl|One.tkcl'}
    key = merge_key([('Two.tkcl', 12), ('One.tkcl', 11)], '', options)
    f.stamp = f'format=3\nruntime_key={key ^ (broken == "key"):08X}\nprepared=One.tkcl\t{"1" * 16}\nprepared=Two.tkcl\t{"2" * 16}\n' \
              f'prepared=Off.tkcl\t{"3" * 16}\n'
    cache = 'game/build-cache/'
    f.files[cache + 'mods-merged/romfs/shared.bin'] = 'x'
    for n in '123':
        if n != broken:
            f.files[cache + f'mods-prepared/{n * 16}/romfs/{n}.bin'] = n
    f.files[cache + f'mods-prepared/{"1" * 16}/options.tsv'] = \
        'G\tg1\tSingleRequired\tColour\n' + ''.join(f'O\tg1\t{c * 26}\t{int(c == "B")}\t{c}\tWhat {c} does\n' for c in 'ABC')
    unpacked = cache + 'mods-merged/extracted/One.tkcl/'
    f.files[unpacked + 'cheats/0.txt'] = 'x'
    path = f'exefs/{ips()}'
    f.files[unpacked + path] = 'IPS32'
    f.patch('One.tkcl', path)                       # its line, from which the file in the mods folder goes
    del f.files[f'game/mods/One.tkcl/{path}']
    f.files[unpacked + 'exefs/subsdk1'] = 'x'
    f.menu = ['option 1 2 0', 'option 1 2 0', 'option 1 -1 0', 'option 0 0 0', 'on 3 1 0']
    return f


def folders_to_merge():
    f = Folder()
    for m in 'ABC':
        f.put(m, 'romfs/RSDB/ActorInfo.Product.121.rstbl.byml.zs')
    f.put('D', 'romfs/Mals/USen.Product.121.sarc.zs')
    f.settings = {'TOTK_LANG': 'es', 'TOTK_MODS_DISABLED': 'B'}
    return f


def fixed():
    safe = plain()
    safe.settings['from_env'] = 'TOTK_MODS_DISABLED'
    every = code()
    every.settings.update({'TOTK_MODS_WITHOUT_CODE': '1', 'sealed_for_good': '1'})
    unknown = code()
    unknown.files['exefs/main'] = b'NSO1'
    nothing = Folder()
    merging = folders_to_merge()
    merging.settings['TOTK_MODS_MERGE'] = 'off'
    return {'plain mods': plain(), 'a safe start': safe, 'code': code(), 'code, without code': every, 'code, main unknown': unknown,
            'modules': modules(), 'Descend replaced': descend_replaced(), 'Descend does not fit': descend_misfit(),
            'patches': patches(), 'archives': archives(), 'archives, other list': archives('key'),
            'archives, one not prepared': archives('2'), 'loose mods to merge': folders_to_merge(), 'no merging': merging,
            'no mods folder': nothing}


def random_folder(rng):
    f = Folder()
    names = [rng.choice(['Mod', 'a', 'ZGW', 'Zh', 'HD ']) + str(i) for i in range(rng.randint(0, 7))]
    codes, on = [], []
    for name in names:
        for _ in range(rng.randint(1, 5)):
            what = rng.randrange(12)
            if what < 3:
                f.put(name, rng.choice(['romfs', 'RomFS', 'romfslite', f'{TITLE}/romfs', f'atmosphere/contents/{TITLE}/romfs']) + '/'
                      + rng.choice(['a.bin', 'b/', 'Pack/x.pack.zs', 'PoseWheel/zgw-pose-wheel.json', 'Mals/EUde.Product.121.sarc.zs']))
            elif what < 4:
                f.put(name, rng.choice(['cheats/0.txt', 'cheats/x', f'contents/{TITLE}/cheats/a.TXT']))
            elif what < 9:
                place = rng.choice(['exefs', 'exefs', f'atmosphere/exefs_patches/{rng.choice("xyz")}', f'{TITLE}/exefs'])
                text = rng.random() < .3
                leaf = rng.choice(['a.pchtxt', 'b.PCHTXT']) if text else rng.choice([ips(), ips(40), ips(41), ips(39), '1234.ips', BUILD_ID.upper() + '.IPS'])
                data = rng.choice(['@nsobid-', 'x\n@nsobid-', 'x@nsobid-', '@nsobid']) + rng.choice([BUILD_ID, BUILD_ID[:40], '1234', '']) + \
                    rng.choice([' x', '\n', '']) if text else rng.choice(['IPS32', 'PATCH'])
                kind = rng.choice(['code', 'code', 'data', 'data', 'unsupported', 'other', 'odd', None])
                size, runs = 0, []
                for _ in range(rng.randint(0, 4)):
                    how = rng.choice(['', '', '', '', '', '\ttext', '\tbase', '\tnew'] if rng.random() < .3 else [''])
                    at = rng.choice([0x1000, 0x1800, 0x2FF0, 0x3000, 0x3FF0]) + rng.randrange(0, 24) if how != '\ttext' else rng.choice([0x80, 0x180, 0x70])
                    n = 8 if how == '\tbase' and rng.random() < .8 else rng.randint(1, 20)
                    runs.append((at, rng.randbytes(n).hex(), how))
                    size += n
                note = rng.choice(['', 'data ' + str(size if rng.random() < .9 else size + 1)]) if not size else 'data ' + str(size)
                set_, id_ = f.patch(name, f'{place}/{leaf}', kind, rng.choice(['-', '-', 'fps60', 'camera,descend', 'gone']), note, data)
                codes.append(set_)
                for run in runs:
                    f.data(id_, *run)
            elif what < 11:
                kind = rng.choice(['plugin', 'plugin', 'unsupported', None])
                set_, _ = f.patch(name, f'exefs/{rng.choice(["subsdk1", "subsdk2", "SubSdk9", "subsdk3"])}', kind, rng.choice(['-', 'fps60']),
                                  rng.choice(['plugin0, 7 hooks', 'x']), rng.choice(['a', 'b']), stale=rng.choice(['', '', 'why']))
                codes.append(set_)
            else:
                f.put(name, rng.choice(['exefs/main', 'exefs/main.npdm', 'RomfsLiteEX/TKMM001/a.bin', 'exefs/']))
    if rng.random() < .5:
        f.put('x.' + rng.choice(['zip', 'RAR', 'tkcl', 'txt']), '')
    if rng.random() < .5:
        f.lists['exefs.status'] += f'{DESCEND:08X}\t00000012\tcode\t-\tdata 4\n'
        f.data(f'{DESCEND:08X}\t00000012', rng.choice([0x1800, 0x80, 0x10]), '01020304', rng.choice(['', '\ttext']))
    some = lambda p: '|'.join(rng.sample(names, len(names))[:rng.randint(0, len(names))]) if rng.random() < p else ''   # noqa: E731
    f.settings = {'TOTK_MODS_ORDER': some(.8), 'TOTK_MODS_DISABLED': some(.3), 'TOTK_MODS_NO_CODE': some(.4),
                  'TOTK_MODS_WITHOUT_CODE': rng.choice(['', '0', '1']), 'TOTK_LANG': rng.choice(['', 'de', 'fr']),
                  'sealed_for_good': rng.choice(['0', '0', '0', '1'])}
    codes = sorted(set(c for c in codes if c in f.sets)) + ['fps60', 'descend']
    f.sets = list(dict.fromkeys(f.sets))
    if rng.random() < .1 and len(f.sets) > 3:
        f.sets.pop()
        codes = [c for c in codes if c in f.sets]
    f.picks = [f'{16 * i:x} ' + ' '.join(rng.sample(codes, min(len(codes), rng.randint(1, 5)))) for i in range(rng.randint(0, 6))]
    f.menu = [f'{rng.choice(["on", "no_code", "move", "patch"])} {rng.randint(-1, 7)} {rng.randint(-1, 1)} {rng.randint(0, 1)}'
              for _ in range(rng.randint(0, 6))]
    return f


def run(exe, folder):
    with tempfile.TemporaryDirectory(prefix='totk-mods-') as tmp:
        folder.write(Path(tmp))
        try:
            r = subprocess.run([str(exe), tmp], capture_output=True, timeout=20)
        except subprocess.TimeoutExpired:
            return 'did not end\n'
        text = '\n'.join(line.rstrip() for line in r.stdout.decode('utf-8', 'replace').split('\n'))
        return text + f'ended with {r.returncode}\n'


def all_fixed(exe):
    scenes = fixed()
    with ThreadPoolExecutor(6) as pool:
        return ''.join(f'==== {name}\n{out}' for name, out in zip(scenes, pool.map(lambda f: run(exe, f), scenes.values())))


REWORDED = [   # the older code's words for the same thing
    ('has a code module (subsdk or main), not supported; the whole mod stays off (its switch "use without its code" uses the rest of it)',
     'has a code module (subsdk or main) that the port cannot run; the whole mod stays off (switched to "use without its code", the rest of it is used)'),
    ('ExeFS patches wait for a rebuild of the game code; the whole mod stays off',
     'its ExeFS patches have to be built into the game first; the whole mod stays off until then'),
    ('an ExeFS patch file cannot be applied; the whole mod stays off (its switch "use without its code" uses the rest of it)',
     'has an ExeFS patch file that the port cannot apply; the whole mod stays off (switched to "use without its code", the rest of it is used)'),
    ('its ExeFS patches are for another game version', 'its ExeFS patches belong to another version of the game'),
]


def in_new_words(text):
    for was, now in REWORDED:
        text = text.replace(was, now)
    return text


def difference(a, b, names, most):
    lines = list(difflib.unified_diff(a.splitlines(), b.splitlines(), *names, lineterm='', n=0))
    print('\n'.join(line[:260] for line in lines[:most]))


def main():
    global DEPS
    sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--cc', default='clang')
    ap.add_argument('--deps', default=DEPS, help='the folder with include/zstd.h')
    ap.add_argument('--write', action='store_true')
    ap.add_argument('--old', type=Path)
    ap.add_argument('--random', type=int, default=300)
    ap.add_argument('--mutants', action='store_true')
    args = ap.parse_args()
    DEPS = args.deps
    ext = '.exe' if os.name == 'nt' else ''
    failed = 0
    with tempfile.TemporaryDirectory(prefix='totk-mods-') as tmp:
        tmp = Path(tmp)
        exe, sha = tmp / f'new{ext}', RUNTIME / 'sha256.c'
        build(args.cc, [*(RUNTIME / p for p in PARTS), sha], exe, [RUNTIME])
        got = all_fixed(exe)
        if args.write:
            WANT.write_text(got, encoding='utf-8', newline='\n')
        want = WANT.read_text(encoding='utf-8')
        if got != want:
            difference(want, got, ('want', 'got'), 60)
            failed += 1
        if args.old:
            old = tmp / f'old{ext}'
            build(args.cc, [args.old / 'mods.c', args.old / 'sha256.c'], old, [args.old])

            def compare(seed):
                a, b = (in_new_words(run(e, random_folder(random.Random(seed)))) for e in (old, exe))
                return None if a == b else (seed, a, b)
            with ThreadPoolExecutor(8) as pool:
                differ = [r for r in pool.map(compare, range(args.random)) if r]
            for seed, a, b in differ[:4]:
                print(f'-- random folder {seed}')
                difference(a, b, ('old', 'new'), 14)
            was = in_new_words(all_fixed(old))
            print(f'{args.random} random folders, {len(differ)} differ from the old code; fixed ones', 'the same' if was == got else 'differ')
            difference(was, got, ('old', 'new'), 60)
            failed += bool(differ)
        if args.mutants:
            def seen(k):
                name, a, b = MUTANTS[k]
                folder = tmp / f'm{k}'
                folder.mkdir()
                for p in (*PARTS, 'image_write.h', 'mods_list.h'):
                    text = (RUNTIME / p).read_text(encoding='utf-8')
                    if p == name:
                        assert a in text, (name, a)
                        text = text.replace(a, b, 1)
                    (folder / p).write_text(text, encoding='utf-8')
                (folder / 'mod_options.inc').write_bytes((RUNTIME / 'mod_options.inc').read_bytes())
                bad = folder / f'bad{ext}'
                build(args.cc, [*(folder / p for p in PARTS), sha], bad, [folder, RUNTIME], ['-w'])
                return all_fixed(bad) != want
            with ThreadPoolExecutor(4) as pool:
                found = list(pool.map(seen, range(len(MUTANTS))))
            print(f'{sum(found)} of {len(found)} planted faults seen', [MUTANTS[k][1] for k, s in enumerate(found) if not s])
            failed += not all(found)
    print('mods_list_check:', 'FAILED' if failed else 'ok')
    return failed > 0


if __name__ == '__main__':
    sys.exit(main())
