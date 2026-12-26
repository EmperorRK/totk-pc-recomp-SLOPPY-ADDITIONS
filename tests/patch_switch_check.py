"""runtime/patches.c, the switches of the code patch sets, against a model of its rules.

Usage: patch_switch_check.py [--cc CLANG] [--source FILE] [--no-faults]
Compiles the file with a small table of sets and sites, sends it random commands and compares every byte the generated code
would read. Versions with a planted fault each have to fail.
"""
import argparse
import os
import random
import re
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
# Two long names bring the list in the log above one line. name, setting, default, what the settings table says (None: not in it), the environment
SETS = [('fps', 'S0', 1, None, None), ('grass' + '_long' * 100, 'S1', 0, None, '1'), ('off_by_env', 'S2', 1, None, '0'), ('empty', 'S3', 0, None, ''),
        ('table_on' + '_long' * 80, 'S4', 0, 1, '0'), ('table_off', 'S5', 1, 0, '1'), ('cheat_ab', 'S6', 1, 1, '1'), ('mod_a', 'S7', 0, None, 'yes')]
SITES = [(0x10, [0, 1]), (0x20, [2, 7, 4]), (0x30, [1, 3, 7, 0]), (0x44, [6])]

HARNESS = r'''
#include "host.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
extern uint8_t rt_patch_on[], rt_patch_pick[];
static int updates;
void rt_replace_update(void) { updates++; }
void rt_fatal(const char *f, ...) { printf("fatal\n"); exit(3); }
void rt_log(const char *f, ...) { va_list a; va_start(a, f); printf("log "); vprintf(f, a); printf("\n"); va_end(a); }
int plat_mem_commit(uint64_t a, size_t n) { return a == 0x7004000000 && n == 0x1000; }
SETTINGS
static void state(void) {
    int n = 0;
    while (rt_patch_name(n)) n++;
    for (int i = 0; i < n; i++) printf("%d", rt_patch_enabled(i));
    printf(" ");
    for (int i = 0; i < rt_patch_pick_count(); i++) printf("%d,", rt_patch_pick_winner(i));
    printf(" ");
    for (int i = 0; i < 8; i++) printf("%d", rt_patch_on[i]);
    printf(" ");
    for (int i = 0; i < 4; i++) printf("%d,", rt_patch_pick[i]);
    printf(" %d%d%d%d\n", rt_patch_enabled(-1), rt_patch_enabled(n), !rt_patch_pick_at(-1) && !rt_patch_pick_at(rt_patch_pick_count()), rt_patch_pick_winner(99));
}
int main(void) {
    char c, name[1000];
    int a, b;
    static const int16_t s0[] = {2, 0}, s1[] = {1, 2};
    static const RtPatchPick sites[] = {{"main", 1, s0, 2}, {"main", 2, s1, 2}};
    static const char *const names[] = {"x", "y", "z"};
    state();
    while (scanf(" %c", &c) == 1) {
        if (c == 'i') rt_patches_init(), printf("page %d\n", rt_patch_page() == (void *)0x7004000000);
        if (c == 's' && scanf("%d %d", &a, &b) == 2) rt_patch_switch(a, b);
        if (c == 'd' && scanf("%d", &a) == 1) rt_patch_disable(a);
        if (c == 'r' && scanf("%d %d", &a, &b) == 2) rt_patch_rank(a, b);
        if (c == 'p') rt_patch_picks();
        if (c == 'n' && scanf("%999s", name) == 1) printf("set %d\n", rt_patch_set(name));
        if (c == 't' && scanf("%d", &a) == 1) rt_patch_probe_table(a ? names : 0, 3, sites, 2);
        state();
    }
    return 0;
}
'''

FAULTS = {
    'the first of equal ranks wins': ('< highest) continue', '<= highest && best) continue'),
    'sets that are off can win': ('!rt_patch_enabled(set) || ', ''),
    'a set without a rank comes first': ('BEFORE_ALL = 0x10000', 'BEFORE_ALL = -0x10000'),
    'sites not redone after a switch': ('__ATOMIC_RELAXED);\n    rt_patch_picks();', '__ATOMIC_RELAXED);'),
    'cheat sets follow their setting': ('if (!strncmp(set->name, "cheat_", 6)) return 0;', ''),
    'an empty setting counts as on': ('value && *value ?', 'value ?'),
    'the settings table is not asked': ('if (cfg_meta(set->setting)) return cfg_bool(set->setting);', ''),
    'the probe table stays': ('    in_use = generated;\n', ''),
    'the start of the list is lost': ('rt_log("patches: %s", line)', '(void)0'),
}


class Model:
    def __init__(self):
        self.lines, self.on, self.rank = [], [0] * 8, [None] * 8
        self.probe = None
        self.pick = [0] * 4
        self.show()

    def table(self):
        return self.probe or (self.on, self.rank, [s for _, s in SITES], self.pick)

    def picks(self):
        on, rank, sites, pick = self.table()
        for i, sets in enumerate(sites):
            running = [(rank[s] if rank[s] is not None else 1 << 30, -place) for place, s in enumerate(sets) if on[s]]
            pick[i] = 1 - min(running)[1] if running else 0

    def show(self):
        on, _, _, pick = self.table()
        text = ''.join(map(str, on)), ''.join(f'{p - 1},' for p in pick), ''.join(map(str, self.on)), ''.join(f'{p},' for p in self.pick)
        self.lines.append(' '.join(text) + ' 001-1')

    def do(self, c, *a):
        on, rank, _, _ = self.table()
        if c == 'i':
            for i, (name, _, default, table, env) in enumerate(SETS):
                self.on[i] = 0 if name.startswith('cheat_') else table if table is not None else int(env != '0') if env else default
            self.lines.append(('log', ', '.join(f'{s[0]} {"on" if o else "off"}' for s, o in zip(SETS, self.on))))
            self.picks()
            self.lines.append('page 1')
        elif c in 'sd' and 0 <= a[0] < len(on):
            on[a[0]] = int(c == 's' and a[1] != 0)
            self.picks()
        elif c == 'r' and 0 <= a[0] < len(on):
            rank[a[0]] = min(max(a[1], 0), 0xffff)
        elif c == 'p':
            self.picks()
        elif c == 'n':
            names = ['x', 'y', 'z'] if self.probe else [s[0] for s in SETS]
            self.lines.append(f'set {names.index(a[0]) if a[0] in names else -1}')
        elif c == 't':
            self.probe = ([0] * 3, [None] * 3, [[2, 0], [1, 2]], [0, 0]) if a[0] else None
        self.show()


def commands(seed):
    r = random.Random(seed)
    out = [('p',), ('i',)]
    for _ in range(3000):
        c = r.choice('sssssdrrrpnnt')
        out.append({'s': ('s', r.randrange(-2, 10), r.choice((0, 1, 1, 2))), 'd': ('d', r.randrange(-2, 10)), 'p': ('p',),
                    'r': ('r', r.randrange(-1, 9), r.choice((0, 1, 2, 3, -4, 0xfffd, 0xffff, 0x12345))),
                    'n': ('n', r.choice([s[0] for s in SETS] + ['x', 'z', 'none'])), 't': ('t', int(r.random() < 0.5))}[c])
        if c == 't' and r.random() < 0.7:
            out.append(('t', 0))
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--cc', default=os.environ.get('CC', 'clang'))
    ap.add_argument('--source', type=Path, default=ROOT / 'runtime' / 'patches.c')
    ap.add_argument('--no-faults', action='store_true')
    a = ap.parse_args()
    text = a.source.read_text('utf-8')
    settings = 'const char *cfg_get(const char *n) {\n' + ''.join(
        f'    if (!strcmp(n, "{s[1]}")) return {"0" if s[4] is None else chr(34) + s[4] + chr(34)};\n' for s in SETS) + '    return 0;\n}\n'
    settings += 'int cfg_bool(const char *n) { return !strcmp(n, "S4") || !strcmp(n, "S6"); }\n'
    settings += 'const CfgMeta *cfg_meta(const char *n) { return strchr("456", n[1]) ? (const void *)n : 0; }\n'
    parent = Path(tempfile.gettempdir()) / 'totk-tests'   # as in platform_test.py
    parent.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=parent, ignore_cleanup_errors=True) as work:
        work = Path(work)
        (work / 'patches.h').write_text(
            '#define RT_PATCH_COUNT 8\n#define RT_PATCH_PAGE 0x7004000000ull\n#define RT_PATCH_SETS(X) ' +
            ' '.join(f'X({i}, {s[0]}, "{s[1]}", {s[2]})' for i, s in enumerate(SETS)) + '\n#define RT_PATCH_PICK_COUNT 4\n#define RT_PATCH_PICKS(X) ' +
            ' '.join(f'X({i}, "main", {o}, {", ".join(map(str, sets))})' for i, (o, sets) in enumerate(SITES)) + '\n')
        (work / 'harness.c').write_text(HARNESS.replace('SETTINGS', '#include "cfg.h"\n' + settings))

        def failure(name, source, seeds):
            c, exe = work / f'{name}.c', work / f'{name}.exe'
            c.write_text(source, 'utf-8')
            p = subprocess.run([a.cc, '-O1', '-march=x86-64-v2', '-Wno-everything', '-I', str(work), '-I', str(ROOT / 'runtime'), str(c),
                                str(work / 'harness.c'), '-o', str(exe)], capture_output=True, text=True)
            if p.returncode:
                sys.exit(p.stderr)
            for seed in seeds:
                model, todo = Model(), commands(seed)
                for command in todo:
                    model.do(*command)
                p = subprocess.run([str(exe)], input='\n'.join(' '.join(map(str, c)) for c in todo), capture_output=True, text=True)
                got = p.stdout.splitlines()
                # The list of sets may take several lines, the last of which names the page
                logs = [re.sub(r' \(page 0x7004000000\)$', '', g[len('log patches: '):]) for g in got if g.startswith('log ')]
                got = [g for g in got if not g.startswith('log ')]
                want = [w for w in model.lines if not isinstance(w, tuple)]
                if [', '.join(logs)] != [w[1] for w in model.lines if isinstance(w, tuple)]:
                    return f'seed {seed}: the log says {logs}'
                if got != want:
                    i = next((i for i, (g, w) in enumerate(zip(got, want)) if g != w), min(len(got), len(want)))
                    return f'seed {seed}: line {i} is {got[i:i + 1]}, not {want[i:i + 1]}'
            return ''

        def fault(item):
            n, (name, (old, new)) = item
            if text.count(old) != 1:
                return f'{name}: its line is not in the file once'
            return '' if failure(f'fault{n}', text.replace(old, new), range(3)) else f'{name}: not noticed'

        wrong = failure('patches', text, range(20))
        print(wrong or '20 runs of 3,000 commands as in the model')
        missed = []
        if not a.no_faults:
            with ThreadPoolExecutor(4) as pool:
                missed = [m for m in pool.map(fault, enumerate(FAULTS.items())) if m]
            print(f'{len(FAULTS) - len(missed)} of {len(FAULTS)} planted faults noticed')
            print(*missed, sep='\n')
        return int(bool(wrong or missed))


if __name__ == '__main__':
    sys.exit(main())
