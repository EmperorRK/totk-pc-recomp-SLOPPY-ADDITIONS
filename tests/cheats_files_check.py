"""The mods' cheat files from outside, without game files: runtime/cheats.c, cheat_vm.c and mods_rebuild.c read a folder of
made up mods (tests/cheats_files_check.c), and what they say, switch, write and start must be what tests/cheats_files.txt
holds.

python tests/cheats_files_check.py --cc <clang> [--write] [--old <folder with another cheats.c> --random N] [--mutants]
--write stores the output as the right one: read the difference before a commit. --old compares N random folders of mods
with an older cheats.c, --mutants plants faults that the check must see.
"""
import argparse
import os
import random
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'runtime'
WANT = ROOT / 'tests' / 'cheats_files.txt'
PARTS = ('cheats.c', 'cheat_vm.c', 'mods_rebuild.c')
BUILD_ID = '0123456789ABCDEF'

MUTANTS = [
    ('cheats.c', '[{', '['),
    ('cheats.c', "c->nth += !strcmp", "c->nth += 0 * !strcmp"),
    ('cheats.c', '(line[8] && !strchr(" \\t", line[8]))', '0'),
    ('cheats.c', '"%s/%s#%d"', '"%s/%s-%d"'),
    ('cheats.c', 'word + !i', 'word + 1'),
    ('cheats.c', 'if (c->set < 0 && c->info.kind != CHEAT_MASTER)', 'if (0)'),
    ('cheats.c', 'strcmp(setting, "0")', '1'),
    ('cheats.c', 'if (always && c->info.kind == CHEAT_DATA)', 'if (0)'),
    ('cheats.c', '(held & c->info.buttons) == c->info.buttons', '(held & c->info.buttons)'),
    ('cheats.c', 'memcpy(sign, "No", 2)', 'memcpy(sign, "Nr", 2)'),
    ('cheats.c', 'FIRST = 60', 'FIRST = 61'),
    ('cheats.c', '!m->enabled ||', ''),
    ('mods_rebuild.c', '!strcmp(cfg_value("TOTK_MODS_REBUILD"), "off")', '0'),
    ('mods_rebuild.c', 'run->seconds ||', ''),
    ('mods_rebuild.c', '!memcmp(tried, key, 8)', '0'),
    ('mods_rebuild.c', 'count > 1 && !plat_path_absolute(args[0])', '0'),
    ('mods_rebuild.c', 'plat_fs_unlink(skip);   // it was not tried', ''),
    ('mods_rebuild.c', 'n += mods_merge_pending(key);', ''),
]


def fnv(data):
    h = 0x811C9DC5
    for b in data.encode():
        h = (h ^ b) * 0x01000193 & 0xFFFFFFFF
    return h


def build(cc, sources, exe):
    subprocess.run([cc, '-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Wno-deprecated-declarations', '-I', str(RUNTIME),
                    str(ROOT / 'tests' / 'cheats_files_check.c'), *map(str, sources), '-o', str(exe)], check=True)


def put(folder, files):
    for name, data in files.items():
        path = folder / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data if isinstance(data, bytes) else data.encode())
    (folder / 'game' / 'build-cache').mkdir(parents=True, exist_ok=True)


def status_line(mod, name, words, kind, buttons=0, note='', stale=False):
    text = ' '.join(f'{w:08X}' for w in words)
    return f'{fnv(f"{mod}/{name}"):08X}\t{fnv(text) ^ stale:08X}\t{kind}\t{buttons:x}\t{note}\n'


NSO = b'NSO0' + bytes(0x3C) + bytes.fromhex(BUILD_ID) + bytes(0x18)
STORE = '04100000 00000{0:03X} {1:08X}'          # a number into the heap
CODE = '04000000 00000100 D503201F'              # an instruction


def fixed():
    """Name -> files of one folder: every kind of cheat, and every way a rebuild starts or does not."""
    code, key = [0x04000000, 0x100, 0xD503201F], [0x80000003, 0x04000000, 0x200, 0xD503201F, 0x20000000]
    words = lambda w: ' '.join(f'{x:08X}' for x in w)   # noqa: E731
    text = '\ufeff[A title]\r\n\r\n[\u2116 1 data]\r\n' + STORE.format(0x10, 5) + '  0410000 comment\r\n' \
        '{Always}\n' + STORE.format(0x20, 6) + '\n[Twice]\n' + STORE.format(0x30, 7) + '\n[ Twice ]\n' \
        + STORE.format(0x34, 8) + f'\n[Code]\n{words(code)}\n[Held]\n{words(key)}\n[Broken]\nF0000000 1\n' \
        '[Short]\n04100000 00000010\n[Lone end]\n20000000\n[Refused by the tool]\n04000000 00000300 00000000\n' \
        '[Constants]\n04000000 00001100 00000009\n[Nine digits]\n04100000 000000400 00000040 00000001\n' \
        f'[Its set is missing]\n{words(code)}\n'
    status = status_line('Mod A', 'Code', code, 'code') + status_line('Mod A', 'Held', key, 'key', 3) \
        + status_line('Mod A', 'Refused by the tool', [0x04000000, 0x300, 0], 'unsupported', 0, 'an odd instruction') \
        + status_line('Mod A', 'Its set is missing', code, 'code')
    sets = ''.join(f'cheat_{fnv("Mod A/" + n):08x}\n' for n in ('Code', 'Held'))
    on = ''.join(f'TOTK_CHEAT_{fnv("Mod A/" + n):08X} {v}\n' for n, v in
                 (('\u2116 1 data', 1), ('Twice#2', 1), ('Code', 1), ('Held', 1), ('Constants', 0), ('Nine digits', 1)))
    main = {'exefs/main': NSO, 'mods.txt': '1 Mod A\n0 Mod B\n1 Mod C\n1 Mod D\n', 'sets.txt': sets,
            f'mods/Mod A/cheats/{BUILD_ID.lower()}.TXT': text, f'mods/Mod B/cheats/{BUILD_ID}.txt': text,
            f'mods/Mod C/cheats/{BUILD_ID}.txt': '[Code]\n04100000 00000040 00000001',
            'mods/Mod D/cheats/FFFFFFFFFFFFFFFF.txt': text, 'game/build-cache/cheats.status': status, 'settings.txt': on}
    late = dict(main, **{f'mods/Mod C/cheats/{BUILD_ID}.txt': f'[New code]\n{CODE}\n'})
    command = {'game/build-cache/rebuild.txt': 'python\\pythonw.exe\r\n\r\n-m\r\nsetup window\r\n'}
    waiting = {'exefs/main': NSO, 'mods.txt': '', **command}
    return {
        'every kind': main,
        'no mods': {'exefs/main': NSO},
        'no main': {'exefs/main': b'NSO1' + NSO[4:], 'mods.txt': '1 Mod A\n'},
        'code waits, no command': late,
        'code waits, the setup starts': dict(late, **command, **{'settings.txt': on + 'spawns 1\n'}),
        'code waits, the setup does not start': dict(late, **command),
        'code waits, tried before': dict(late, **command, **{'game/build-cache/rebuild.skip': '@'}),
        'code waits, something else tried': dict(late, **command, **{'game/build-cache/rebuild.skip': '12345678'}),
        'code waits, switched off': dict(late, **command, **{'settings.txt': on + 'TOTK_MODS_REBUILD off\nspawns 1\n'}),
        'code waits, a scripted run': dict(late, **command, **{'settings.txt': on + 'seconds 5\nspawns 1\n'}),
        'a command, and nothing waits': waiting,
        'a patch file waits': dict(waiting, **{'settings.txt': 'exefs 1\nspawns 1\n'}),
        'a merge waits': dict(waiting, **{'settings.txt': 'merge 2\nspawns 1\n'}),
        'a plugin is gone': dict(waiting, **{'settings.txt': 'gone 1\n'}),
        'an absolute program': dict(waiting, **{'settings.txt': 'gone 1\nspawns 1\n',
                                                'game/build-cache/rebuild.txt': 'C:\\p.exe\nx'}),
        'a command without arguments': dict(waiting, **{'settings.txt': 'gone 1\nspawns 1\n',
                                                        'game/build-cache/rebuild.txt': 'p.exe\n'}),
    }


def random_folder(rng):
    """One folder with random mods, cheats, status and settings."""
    files, mods, status, on, sets = {'exefs/main': NSO}, [], [], [], []
    names = ['Max hearts', '\u2116 1', 'a b', 'x', ' x ', '\u00e9t\u00e9 \u2116\u2116', '#2', 'x#2', '']
    pieces = ['04100000 00000{0:03X} {1:08X}', '08100000 00000{0:03X} {1:08X} 00000001', '04000000 00001{0:03X} {1:08X}',
              '80000003', '20000000', '21000000', '04000000 00000{0:03X} {1:08X}', 'F{1:07X}', '400A0000 00000000 {1:08X}',
              '580F0000 00000{0:03X}', '780F0000 {1:08X}', '640F0000 00000000 {1:08X}', 'zz', '0410000', '041000001', '// text',
              'FF000000', 'C045A400 {1:08X}', '{1:08x}']
    for m in range(rng.randint(0, 4)):
        mod = rng.choice(['Mod', 'Another mod', '\u00e4']) + str(m)
        mods.append(f'{int(rng.random() < .85)} {mod}\n')
        used = set()   # two cheats of one full name share a line of the status; the older code took the first
        lines, seen = [rng.choice(['', '\ufeff', '04100000 00000010 1'])], {}
        for _ in range(rng.randint(0, 7)):
            name, words = rng.choice(names), []
            brackets = rng.choice(['[%s]', '[%s]', '{%s}', ' [%s]\t', '[%s}'])
            body = [rng.choice(pieces).format(rng.randrange(0, 0x1000, 4), rng.getrandbits(28)) for _ in range(rng.randint(0, 5))]
            lines += [brackets % name] + body
            for w in ' '.join(body).split():
                if len(w) == 8 and all(c in '0123456789abcdefABCDEF' for c in w):
                    words.append(int(w, 16))
            name = name.strip()
            seen[name] = seen.get(name, 0) + 1
            full = name if seen[name] == 1 else f'{name}#{seen[name]}'
            known = full not in used
            used.add(full)
            if known and rng.random() < .6:
                kind = rng.choice(['code', 'key', 'master', 'restore', 'heading', 'data', 'unsupported', 'odd'])
                status.append(status_line(mod, full, words, kind, rng.choice([1, 3, 0x300, 0xFFFFFF, 0]),
                                          rng.choice(['', 'a note', 'a\ttab']), rng.random() < .15))
                if rng.random() < .8:
                    sets.append(f'cheat_{fnv(f"{mod}/{full}"):08x}\n')
            if rng.random() < .7:
                on.append(f'TOTK_CHEAT_{fnv(f"{mod}/{full}"):08X} {rng.choice(["1", "0", "1", "yes"])}\n')
        if rng.random() < .9:
            files[f'mods/{mod}/cheats/{rng.choice([BUILD_ID, BUILD_ID.lower()])}.txt'] = \
                ''.join(line + rng.choice(['\n', '\r\n', '\r', '\n\n']) for line in lines)
    on.append(f'spawns {rng.randint(0, 1)}\n')
    if rng.random() < .3:
        on.append(rng.choice(['exefs 2\n', 'merge 1\n', 'gone 1\n', 'seconds 3\n', 'TOTK_MODS_REBUILD off\n']))
    if rng.random() < .8:
        files['game/build-cache/rebuild.txt'] = rng.choice(['p\\q.exe\r\n-m\r\nx y\r\n', '/p/q\nx', 'one\n', ''])
    if rng.random() < .9:
        files['game/build-cache/cheats.status'] = ''.join(status)
    files.update({'mods.txt': ''.join(mods), 'settings.txt': ''.join(on), 'sets.txt': ''.join(sets)})
    return files


def run(exe, files):
    """What the harness prints; a skip file "@" gets the key of a first run."""
    with tempfile.TemporaryDirectory(prefix='totk-cheats-') as tmp:
        folder = Path(tmp)
        put(folder, files)
        skip = folder / 'game' / 'build-cache' / 'rebuild.skip'
        again = files.get('game/build-cache/rebuild.skip') == '@'
        for turn in range(2 if again else 1):
            r = subprocess.run([str(exe), str(folder)], capture_output=True, timeout=60)
            if again and not turn:
                key = r.stdout.decode().split('rebuild.skip: ')[1][:8]
                skip.write_text(key)
        return r.stdout.decode('utf-8', 'replace').replace('\r\n', '\n') + f'ended with {r.returncode}\n'


def all_fixed(exe):
    scenes = fixed()
    with ThreadPoolExecutor(6) as pool:
        return ''.join(f'==== {name}\n{out}' for name, out in zip(scenes, pool.map(lambda f: run(exe, f), scenes.values())))


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--cc', default='clang')
    ap.add_argument('--write', action='store_true')
    ap.add_argument('--old', type=Path)
    ap.add_argument('--random', type=int, default=300)
    ap.add_argument('--mutants', action='store_true')
    args = ap.parse_args()
    ext = '.exe' if os.name == 'nt' else ''
    failed = 0
    with tempfile.TemporaryDirectory(prefix='totk-cheats-') as tmp:
        tmp = Path(tmp)
        exe = tmp / f'new{ext}'
        build(args.cc, [RUNTIME / p for p in PARTS], exe)
        got = all_fixed(exe)
        if args.write:
            WANT.write_text(got, encoding='utf-8', newline='\n')
        want = WANT.read_text(encoding='utf-8')
        if got != want:
            import difflib
            print('\n'.join(list(difflib.unified_diff(want.splitlines(), got.splitlines(), 'want', 'got', lineterm=''))[:60]))
            failed += 1
        if args.old:
            old = tmp / f'old{ext}'
            build(args.cc, [args.old / 'cheats.c'], old)
            differ = 0

            def compare(seed):
                files = random_folder(random.Random(seed))
                a, b = run(old, files), run(exe, files)
                return None if a == b else (seed, a, b)
            with ThreadPoolExecutor(8) as pool:
                for r in pool.map(compare, range(args.random)):
                    if r:
                        differ += 1
                        if differ <= 3:
                            pairs = [(x, y) for x, y in zip(r[1].splitlines(), r[2].splitlines()) if x != y][:4]
                            print(f'random folder {r[0]}:', *[f'  old {x}\n  new {y}' for x, y in pairs], sep='\n')
            was = all_fixed(old)
            print(f'{args.random} random folders, {differ} differ from the old code; fixed ones',
                  'the same' if was == want else 'differ')
            if was != want:
                import difflib
                print('\n'.join(list(difflib.unified_diff(was.splitlines(), want.splitlines(), 'old', 'new', lineterm=''))[:40]))
            failed += differ > 0
        if args.mutants:
            def seen(k):
                name, a, b = MUTANTS[k]
                folder = tmp / f'm{k}'
                folder.mkdir()
                text = (RUNTIME / name).read_text(encoding='utf-8')
                assert text.count(a) >= 1, (name, a)
                (folder / name).write_text(text.replace(a, b, 1), encoding='utf-8')
                bad = folder / f'bad{ext}'
                build(args.cc, [folder / p if p == name else RUNTIME / p for p in PARTS], bad)
                return all_fixed(bad) != want
            with ThreadPoolExecutor(4) as pool:
                found = list(pool.map(seen, range(len(MUTANTS))))
            print(f'{sum(found)} of {len(found)} planted faults seen', [MUTANTS[k][1] for k, f in enumerate(found) if not f])
            failed += not all(found)
    print('cheats_files_check:', 'FAILED' if failed else 'ok')
    return failed > 0


if __name__ == '__main__':
    sys.exit(main())
