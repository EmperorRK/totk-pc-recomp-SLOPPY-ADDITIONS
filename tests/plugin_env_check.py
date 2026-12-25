"""The start of the mods' plugins from outside, without game files: runtime/plugin_env.c, plugin_record.c and
plugin_init.c run the inits of two made up plugins (tests/plugin_env_check.c), which map code a second time, write hooks,
walk the address space and call imports by the numbers of a seed. What they are told, the record of the service run and
what the start decides must be what tests/plugin_env.txt holds, one sum for each case.

python tests/plugin_env_check.py --cc <clang> [--write] [--show <case>] [--old <folder with an older plugin_init.c>
[--random N]] [--mutants]
--write stores the sums: read the difference with --old before a commit. --mutants plants faults the check must see.
"""
import argparse
import difflib
import hashlib
import os
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'runtime'
WANT = ROOT / 'tests' / 'plugin_env.txt'
PARTS = ('plugin_env.c', 'plugin_record.c', 'plugin_init.c')
VERSIONS = (121, 143)
EXE = '.exe' if os.name == 'nt' else ''

SERVICE = ['', 'TOTK_PLUGIN_ONLY=plugin1', 'TOTK_PLUGIN_ONLY=-', 'TOTK_PLUGIN_TICK_OFFSET=0x1234567', 'refuse=33', 'refuse=41',
           'no_init=3', 'gone=4', 'no_rtld_early=1']
PLAY = ['', 'heap_mode=1', 'heap_mode=7', 'skip=1', 'skip=3', 'skip=5', 'wrong=2', 'wrong=4', 'extra=1', 'extra=2', 'sdk=1', 'own=1',
        'refuse=127', 'other_code=1', 'no_init=4', 'gone=3', 'set_off=4', 'set_off=5', 'gone=3 set_off=5', 'TOTK_PLUGIN_TRACE=1',
        'free=1', 'free=1 sdk=1', 'free=1 skip=4 extra=1']

MUTANTS = [
    ('plugin_env.c', 'if (memcmp(written + w, seen + w, 4)) memcpy', 'memcpy'),
    ('plugin_env.c', 'memcpy(seen, written, PLUGIN_PAGE);', ''),
    ('plugin_env.c', 'within(addr, al->dst, al->size) ? al->dst : al->src', 'al->dst'),
    ('plugin_env.c', '|| at.base + at.size - dst < size', ''),
    ('plugin_env.c', '        publish_all(al);\n', ''),
    ('plugin_env.c', 'al->src != src ||', ''),
    ('plugin_env.c', 'al->seen ? al->size : 0', 'al->size'),
    ('plugin_env.c', 'running && m->plugin && m != running ? m->size : 0', '0'),
    ('plugin_env.c', '&& !module_with(a, 1)', ''),
    ('plugin_env.c', 'to = x.base < to ? x.base : to', 'to = x.base'),
    ('plugin_env.c', 'x.base + x.size > from ? x.base + x.size : from', 'x.base + x.size'),
    ('plugin_env.c', 'process != PROCESS_SELF', '0'),
    ('plugin_env.c', '(id >= 12 && id <= 18)', '(id >= 12 && id < 18)'),
    ('plugin_env.c', 'c->x[0] = RES_NOT_IMPLEMENTED;', ''),
    ('plugin_env.c', 'if (!refusal[0]) snprintf(refusal', 'if (0) snprintf(refusal'),
    ('plugin_env.c', 'called_from = outer;', 'called_from = 0;'),
    ('plugin_env.c', 'e->import[i].calls += running != NULL;', 'e->import[i].calls++;'),
    ('plugin_env.c', 'RT_V143 ? line_cleaned : NULL', 'line_cleaned'),
    ('plugin_env.c', '    rt_process_memory = NULL;', ''),
    ('plugin_record.c', 'for (int i = ldr_count(); i-- > 0;) {', 'for (int i = 0; i < ldr_count(); i++) {'),
    ('plugin_record.c', 'if (!ldr_module(i)->plugin) changed_words', 'changed_words'),
    ('plugin_record.c', 'plugin_env_publish(0);', ''),
    ('plugin_record.c', "else if (*p == '\"' || *p == '\\\\') fprintf(f, \"\\\\%c\", *p);", ''),
    ('plugin_record.c', 'module(f, i, !refused);', 'module(f, i, 1);'),
    ('plugin_init.c', 'plugin_env_publish(first);', ''),
    ('plugin_init.c', 'if (code) take_back(m, page, was);', 'if (code) (void)0;'),
    ('plugin_init.c', 'else memcpy(was, now, PLUGIN_PAGE);', ''),
    ('plugin_init.c', '&& !write_tab[k].any && !written[k]', '&& !written[k]'),
    ('plugin_init.c', 'int unused = code && !strcmp(m->name, "sdk");', 'int unused = 0;'),
    ('plugin_init.c', 'if (!why[0] && strcmp(sum', 'if (!why[0] && 0 && strcmp(sum'),
    ('plugin_init.c', 'if (!rt_patch_enabled(plugin_tab[i].set)) continue;', ''),
    ('plugin_init.c', 'for (int i = RT_PLUGIN_COUNT; i-- > 0;)', 'for (int i = 0; i < RT_PLUGIN_COUNT; i++)'),
    ('plugin_init.c', '    if (was > 1) {', '    if (0) {'),
    ('plugin_init.c', 'mem_plugin_writes = on > 0;', 'mem_plugin_writes = 1;'),
    ('plugin_init.c', '__atomic_exchange_n(&entries[i].seen, 1, __ATOMIC_RELAXED)', '0'),
    ('plugin_writes.h', 'w->any || (w->old == old && w->now == now)', 'w->any || w->now == now || 1'),
]


def cases(seeds=6):
    out = []
    for v in VERSIONS:
        for i, extra in enumerate(SERVICE):
            out += [(v, 'service', 100 * i + s, extra) for s in range(seeds if not extra else 2)]
        for i, extra in enumerate(PLAY):
            out += [(v, 'play', 100 * i + s, extra) for s in range(seeds if 'free' in extra else 1)]
    return out


def label(case):
    return ' '.join(str(x) for x in case).strip()


def build(cc, folders, sources, out, more=()):
    for v in VERSIONS:
        subprocess.run([cc, '-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Wno-int-to-pointer-cast', *more, f'-DGAME={v}',
                        *(f'-I{f}' for f in (ROOT / 'tests' / 'plugin_env', *folders)),
                        str(ROOT / 'tests' / 'plugin_env_check.c'), *map(str, sources), '-o', f'{out}{v}{EXE}'], check=True)


def run(exe, case):
    v, mode, seed, extra = case
    with tempfile.TemporaryDirectory(prefix='totk-plugin-') as tmp:
        try:
            for _ in range(40):
                r = subprocess.run([f'{exe}{v}{EXE}', mode, str(seed), tmp, *extra.split()], capture_output=True, timeout=60)
                if r.returncode != 77:
                    break
        except subprocess.TimeoutExpired:
            return 'did not end\n'
        text = r.stdout.decode('utf-8', 'replace').replace('\r\n', '\n').replace(tmp, '<folder>') + f'ended with {r.returncode}\n'
        for f in sorted(Path(tmp).iterdir()):
            data = f.read_bytes()
            text += f'-- {f.name}\n' + (data.decode('utf-8', 'replace').replace('\r\n', '\n') if f.suffix == '.json'
                                        else hashlib.sha256(data).hexdigest() + '\n')
        return text


def all_of(exe, which, workers=8):
    with ThreadPoolExecutor(workers) as pool:
        return dict(zip(map(label, which), pool.map(lambda c: run(exe, c), which)))


def sums(texts):
    return ''.join(f'{hashlib.sha256(t.encode()).hexdigest()[:16]}  {name}\n' for name, t in texts.items())


def main():
    sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--cc', default='clang')
    ap.add_argument('--write', action='store_true')
    ap.add_argument('--show')
    ap.add_argument('--old', type=Path)
    ap.add_argument('--random', type=int, default=100)
    ap.add_argument('--mutants', action='store_true')
    args = ap.parse_args()
    failed = 0
    with tempfile.TemporaryDirectory(prefix='totk-plugin-') as tmp:
        tmp = Path(tmp)
        build(args.cc, [RUNTIME], [RUNTIME / p for p in PARTS], tmp / 'new')
        got = all_of(tmp / 'new', cases())
        if args.show:
            print(got[args.show])
        if args.write:
            WANT.write_text(sums(got), encoding='utf-8', newline='\n')
        want = WANT.read_text(encoding='utf-8').splitlines()
        wrong = [line for line in sums(got).splitlines() if line not in want]
        if wrong or len(want) != len(got):
            print(f'{len(wrong)} of {len(got)} cases differ (--show "<case>" prints one):', *wrong[:20], sep='\n  ')
            failed += 1
        if args.old:
            build(args.cc, [args.old], [args.old / 'plugin_init.c'], tmp / 'old', ['-w'])
            more = cases() + [(v, mode, 5000 + s, 'free=1' if mode == 'play' else '') for v in VERSIONS for mode in ('service', 'play')
                              for s in range(args.random // 4)]
            old, new = all_of(tmp / 'old', more), all_of(tmp / 'new', more)
            differ = [k for k in old if old[k] != new[k]]
            print(f'{len(old)} cases, {len(differ)} differ from the old code')
            seen = set()
            for k in differ:
                lines = [d for d in difflib.unified_diff(old[k].splitlines(), new[k].splitlines(), lineterm='', n=0) if d[0] in '+-'][2:]
                kind = tuple(d[:40] for d in lines[:4])
                if kind not in seen and len(seen) < 12:
                    seen.add(kind)
                    print(f'== {k}: {len(lines)} lines', *(d[:230] for d in lines[:12]), sep='\n')
        if args.mutants:
            few = cases(3)

            def seen_fault(k):
                name, a, b = MUTANTS[k]
                folder = tmp / f'm{k}'
                folder.mkdir()
                for p in (*PARTS, 'plugin_env.h', 'plugin_writes.h'):
                    text = (RUNTIME / p).read_text(encoding='utf-8')
                    if p == name:
                        assert a in text, (name, a)
                        text = text.replace(a, b, 1)
                    (folder / p).write_text(text, encoding='utf-8')
                build(args.cc, [folder, RUNTIME], [folder / p for p in PARTS], folder / 'bad', ['-w'])
                return any(run(folder / 'bad', c) != got[label(c)] for c in few)
            with ThreadPoolExecutor(6) as pool:
                found = list(pool.map(seen_fault, range(len(MUTANTS))))
            print(f'{sum(found)} of {len(found)} planted faults seen', [MUTANTS[k][1] for k, s in enumerate(found) if not s])
            failed += not all(found)
    print('plugin_env_check:', 'FAILED' if failed else 'ok')
    return failed > 0


if __name__ == '__main__':
    sys.exit(main())
