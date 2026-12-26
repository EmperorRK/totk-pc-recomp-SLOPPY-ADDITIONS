"""recomp/gen.py on a small module made here: what a change lifts again, what the C then does, and what happens when files,
the cache or worker processes break. No game files.

STATES has patch tables and options. Each is lifted over the output of its parent, and the parent over it again: that must
lift exactly the chunks named there, leave the other files alone, and end with what a lift into an empty folder gives. So a
part of the input that the key lacks shows as a chunk that is not lifted. Then the C of every state is compiled and run
(skipped without clang), as text that is only the same twice could be wrong twice.

The lifts run in this process, without the workers. Those have a check of their own, with the real program.

Usage: lift_cache_test.py [name of a check]...
"""
import contextlib
import hashlib
import inspect
import io
import json
import os
import re
import shutil
import subprocess
import sys
import time
import traceback
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / folder) for folder in ('tests', 'recomp', 'tools')]
import emit  # noqa: E402
import gen  # noqa: E402
import layout  # noqa: E402
import liftcache  # noqa: E402
import patches  # noqa: E402
import workers  # noqa: E402
from diff.common import compiler, compiler_env, scratch  # noqa: E402
from discover import checked_starts, plt_bindings  # noqa: E402
from made_nso import RET, Made, branch, words  # noqa: E402

BASE = layout.FIRST_BASE


def mov(value):
    return 0x52800008 | value << 5      # mov w8, #value


# ---------------------------------------------------------------- the module: a function for each chunk

TURN, WAIT, CALLEE, CALLER, JUMPER, BACK = 0x8, 0x48, 0x54, 0x5C, 0x68, 0x78
WAITED = 0x50                           # inside wait, behind its loop
RODATA, SLOT, NEXT = 0x1000, 0x2008, 0x123450      # the table; a word of data that holds NEXT, where jumper should go on
NOP = 0xD503201F
OLD = mov(0x100)                        # callee's first word, which the patches change
TEXT = words(
    branch(0, TURN), 0,
    # turn(w0): a switch over three cases, its table in .rodata; w8 = 12, 10, 11, or 13 for any other
    0x7100081F, 0x540001A8,             # cmp w0, #2; b.hi 0x40
    patches.adrp(BASE + 0x10, BASE + RODATA, 9), 0x91000129, 0x3860492A,   # x9 = the table; ldrb w10, [x9, w0, uxtw]
    0x1000006B, 0x8B2A096B, 0xD61F0160,                                    # adr x11, 0x28; add x11, x11, w10, uxtb #2; br x11
    mov(10), RET, mov(11), RET, mov(12), RET, mov(13), RET,
    # wait(x1): until the word there is not 0; w8 = the word
    0xB9400028, 0x34FFFFE8, RET,        # ldr w8, [x1]; cbz w8, wait; ret
    OLD, RET,                           # callee: w8 = 0x100
    branch(CALLER, CALLEE, True), 0x11000508, RET,   # caller: callee + 1
    # jumper: the four words of ZGW's trampoline, x30 = [SLOT]; back: w8 = 0x99
    patches.adrp(BASE + JUMPER, BASE + SLOT, 16), 0x91000000 | (SLOT & 0xFFF) << 10 | 16 << 5 | 16, patches.TRAMP_LDAR,
    branch(JUMPER + 12, BACK),
    mov(0x99), RET)
FUNCTIONS = [TURN, WAIT, CALLEE, CALLER, JUMPER, BACK]
MODULE = Made(TEXT, rodata=bytes([4, 0, 2]), data=words(0, 0, NEXT, 0), functions=FUNCTIONS)
CHUNK = {entry: n for n, entry in enumerate(FUNCTIONS)}
ALL = set(CHUNK.values())
CODE, REST = MODULE.file[0x100:0x100 + len(TEXT)], MODULE.file[0x100 + len(TEXT):]
IMAGE = CODE.ljust(MODULE.ro, b'\0') + REST        # in memory
PAGE = -(-len(IMAGE) // 0x1000) * 0x1000 + 0x1000   # the patch page: behind .bss, a page
HOST = PAGE + 0xB50                     # the host function of the runtime that the test has there


def site(*new, name='a', kind='', on=0):
    """A set that puts the words new in place of callee's first."""
    return f'set {name} T_{name.upper()} {on}{kind}\nsite {name} main {CALLEE:x} {OLD:08x} ' + \
        ' '.join(w if isinstance(w, str) else f'{w:08x}' for w in new) + '\n'


PLAIN = site(mov(0x200))
SPIN = f'spin main {WAIT:x} {WAIT + 4:x}\n'
PLUGIN = (f'set p T_P 0\nplugin p main {hashlib.sha256(CODE).hexdigest()} "code.bin"\nseed main {JUMPER:x} {BACK:x}\n')
TRAMPOLINE = f'trampoline main {JUMPER:x} {SLOT:x} {BACK:x}\n'


def ordered(*values):
    return ''.join(site(mov(v), name=f'o{n}', kind=' ordered') for n, v in enumerate(values))


class State:
    """parent: the state it is lifted over; lifts: the functions whose chunks that takes; callee: {the bytes of rt_patch_on,
    '/' and those of rt_patch_pick: what callee gives}; entered: the functions that report their entry, all by default;
    gates: calls of rt_spin_gate; goes_on: where jumper goes on with rt_dispatch; more: {function: w8} that differ."""

    def __init__(self, parent, lifts, table, callee, options=(), entered=None, gates=0, goes_on=0, host=0, functions=FUNCTIONS):
        self.parent, self.table, self.callee, self.options = parent, table, callee, list(options)
        self.lifts = ALL if lifts is all else {CHUNK[f] for f in lifts}
        self.entered = functions if entered is None else entered
        self.gates, self.goes_on, self.host, self.functions = gates, goes_on, host, functions


STATES = {
    'plain': State(None, all, PLAIN, {'0': 0x100, '1': 0x200}),
    'nothing': State('plain', [CALLEE], '', {'': 0x100}),
    'other word': State('plain', [CALLEE], site(mov(0x300)), {'0': 0x100, '1': 0x300}),
    'two words': State('plain', [CALLEE], site(mov(0x300), 0x11000508), {'0': 0x100, '1': 0x301}),
    'default on': State('plain', [], site(mov(0x200), on=1), {'0': 0x100, '1': 0x200}),
    'set in front': State('plain', [CALLEE], 'set z T_Z 0\n' + PLAIN, {'00': 0x100, '10': 0x100, '01': 0x200}),
    'two sets': State('plain', [CALLEE], PLAIN + site(mov(0x300), name='b'), {'00': 0x100, '10': 0x200, '01': 0x300, '11': 0x200}),
    # Sets the player orders. One alone is as any other; two need a byte that picks one, and a cheat in front of them wins
    'one ordered': State('plain', [], site(mov(0x200), kind=' ordered'), {'0': 0x100, '1': 0x200}),
    'ordered': State('two sets', [CALLEE], ordered(0x200, 0x300), {'11/0': 0x100, '00/1': 0x200, '00/2': 0x300}),
    'ordered the other way': State('ordered', [CALLEE], ordered(0x300, 0x200), {'11/0': 0x100, '00/1': 0x300, '00/2': 0x200}),
    'cheat over ordered': State('ordered', [CALLEE], site(mov(0x400)) + ordered(0x200, 0x300),
                                {'000/0': 0x100, '000/2': 0x300, '100/2': 0x400}),
    # What else a table has
    'spin wait': State('plain', [WAIT], PLAIN + SPIN, {'1': 0x200}, gates=1),
    'new code': State('plain', [CALLEE], PLAIN + f'set p T_P 0\ncode p main {CALLEE:x} {OLD:08x} {mov(0x300):08x}\n',
                      {'00': 0x100, '10': 0x200, '01': 0x300}),
    'other new code': State('new code', [CALLEE], PLAIN + f'set p T_P 0\ncode p main {CALLEE:x} {OLD:08x} {mov(0x400):08x}\n',
                            {'00': 0x100, '10': 0x200, '01': 0x400}),
    'call of a function': State('plain', [CALLEE], site(f'@call:main+{TURN:x}', NOP), {'0': 0x100, '1': 12}),
    'call of the runtime': State('call of a function', [CALLEE], site(f'@call:main+{HOST:x}', NOP), {'0': 0x100, '1': 0x77}, host=1),
    'call and the old word': State('call of the runtime', [CALLEE], site(f'@call:main+{HOST:x}', OLD), {'0': 0x100, '1': 0x100}, host=1),
    'plugin': State('plain', all, PLAIN + PLUGIN, {'00': 0x100, '10': 0x200}),
    'trampoline': State('plugin', [JUMPER], PLAIN + PLUGIN + TRAMPOLINE, {'00': 0x100}, goes_on=NEXT),
    'entry': State('plain', all, PLAIN + f'entry main {WAITED:x}\n', {'1': 0x200},
                   functions=[TURN, WAIT, WAITED, *FUNCTIONS[2:]]),
    # Which functions report their entry. The first line about it changes every function, a further one only its own
    'one hook': State('plain', all, PLAIN + f'hook main {CALLER:x}\n', {'1': 0x200}, entered=[CALLER]),
    'two hooks': State('one hook', [CALLEE], PLAIN + f'hook main {CALLER:x} {CALLEE:x}\n', {'1': 0x200}, entered=[CALLER, CALLEE]),
    'no hook': State('one hook', all, PLAIN + 'hook none\n', {'1': 0x200}, entered=[]),
    'all hooks': State('one hook', all, PLAIN + f'hook main {CALLER:x}\n', {'1': 0x200}, ['--fn-enter-all']),
    # Options
    'no locals': State('plain', all, PLAIN, {'1': 0x200}, ['--reg-locals', '0']),
    'no V locals': State('plain', all, PLAIN, {'1': 0x200}, ['--v-locals', '0']),
    'V trust': State('plain', all, PLAIN, {'1': 0x200}, ['--v-trust']),
    'no trust': State('plain', all, PLAIN, {'1': 0x200}, ['--no-callee-saved-trust']),
    'stubs by the slot': State('plain', all, PLAIN, {'1': 0x200}, ['--no-plt-direct']),
}

HARNESS = r'''
#include "cpu.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif
extern const uint64_t main_fn_addrs[], main_fn_count;
extern const LiftedFn main_fn_ptrs[];
uint8_t rt_patch_on[8], rt_patch_pick[8];
volatile int g_fnprof = 1;
static Cpu cpu;
static uint32_t word;
static int entered[0x1000], gates, hosts;
static uint64_t next;

void fnprof_hit(uint64_t a, uint64_t lr, uint64_t x0) { (void)lr; (void)x0; entered[a - BASE] = 1; }
void rt_spin_gate(Cpu *c, uint64_t head) { if (c != &cpu || head != BASE + WAIT) exit(3); gates++; word = 7; }
void RT_LIFTED rt_dispatch(CpuB *cb) { next = rt_cpu(cb)->pc; }
/* the function of the runtime on the patch page: it gets the Cpu itself, in the calling convention of C */
void HOST_NAME(Cpu *c) { if (c != &cpu || c->x[19] != 41) exit(4); c->x[8] = 0x77; hosts++; }

static uint32_t call(uint32_t function, uint64_t x0) {
    cpu.x[0] = x0; cpu.x[1] = (uint64_t)(uintptr_t)&word; cpu.x[19] = 41; cpu.x[8] = 0xdead;
    for (uint64_t i = 0; i < main_fn_count; i++)
        if (main_fn_addrs[i] == BASE + function) { main_fn_ptrs[i](CPUB(&cpu)); return (uint32_t)cpu.x[8]; }
    exit(5);
}

int main(int argc, char **argv) {
    static uint8_t bytes[0x10000];
    FILE *f = fopen(argv[1], "rb");
    size_t n = fread(bytes, 1, sizeof bytes, f);
#ifdef _WIN32
    void *at = VirtualAlloc((void *)BASE, sizeof bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#else
    void *at = mmap((void *)BASE, sizeof bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
#endif
    if (at != (void *)BASE) return 2;
    memcpy(at, bytes, n);
    word = argv[2][0] == '1' ? 0 : 7;      /* without a gate nothing would end the wait */
    printf("turn");
    for (int i = 0; i < 4; i++) printf(" %u", call(TURN, i));
    printf("\nwait %u %d\n", call(WAIT, 0), gates);
    for (int i = 3; i < argc; i++) {
        const char *pick = strchr(argv[i], '/');
        memset(rt_patch_on, 0, 8); memset(rt_patch_pick, 0, 8);
        for (const char *p = argv[i]; *p && p != pick; p++) rt_patch_on[p - argv[i]] = *p - '0';
        if (pick) rt_patch_pick[0] = pick[1] - '0';
        unsigned callee = call(CALLEE, 0);
        printf("callee %s %u %u\n", argv[i], callee, call(CALLER, 0) - callee);
    }
    next = 0;
    printf("jumper %u", call(JUMPER, 0));
    printf(" %llx\nhost %d\nentered", (unsigned long long)next, hosts > 0);
    for (int i = 0; i < 0x1000; i++) if (entered[i]) printf(" %x", i);
    printf("\n");
    return 0;
}
'''


# ---------------------------------------------------------------- lifting

class Failed(Exception):
    pass


def need(true, message):
    if not true:
        raise Failed(message)


class Lifts:
    """gen.py in this process. Each lift() gives the numbers of the chunks it wrote anew and keeps what it said."""

    def __init__(self, folder):
        self.folder = folder
        (folder / 'exefs').mkdir(parents=True)
        (folder / 'exefs/main').write_bytes(MODULE.file)
        (folder / 'code.bin').write_bytes(CODE)
        self.said, self.fresh = '', {}

    def lift(self, state, out='out', *more, table=None, **environment):
        table = (STATES[state].table if table is None else table).replace('"code.bin"', json.dumps((self.folder / 'code.bin').as_posix()))
        path, lifted, said = self.folder / 'table.txt', [], io.StringIO()
        path.write_text(table)
        argv = ['gen.py', '--exefs', self.folder / 'exefs', '--out', self.folder / out, '--modules', 'main', '--jobs', '1',
                '--chunk-fns', '1', '--patches', path, *STATES[state].options, *more]

        def emit_here(pending, jobs, lift):
            lifted.extend(task.number for task in pending)
            chunks = workers._Chunks(lift, jobs)
            return [chunks.write(task) for task in pending]

        with mock.patch.object(sys, 'argv', [str(a) for a in argv]), mock.patch.object(gen, 'emit_chunks', emit_here), \
                mock.patch.dict(os.environ, {'TOTK_LIFT_CACHE': '', **environment}), contextlib.redirect_stderr(said):
            code = gen.main()
        self.said = said.getvalue()
        need(code == 0, f'gen.py gives {code}: {self.said}')
        need(len(lifted) == len(set(lifted)), 'a chunk was lifted twice')
        return set(lifted)

    def files(self, out='out'):
        """{name: content} of what the build uses, with the statistics of the manifest that do not tell how it was made."""
        root = self.folder / out
        found = {p.relative_to(root).as_posix(): p.read_bytes() for p in root.rglob('*') if p.is_file() and p.name != liftcache.FILE}
        manifest = json.loads(found.pop('main/manifest.json'))
        found['statistics'] = {k: v for k, v in manifest['stats'].items() if not k.startswith('chunks_') and k != 'stale_chunks_removed'}
        return found

    def expected(self, state):
        """The files of the state from a lift that knows nothing of another."""
        if state not in self.fresh:
            shutil.rmtree(self.folder / 'fresh', ignore_errors=True)
            chunks = {n for n, _ in enumerate(STATES[state].functions)}
            need(self.lift(state, 'fresh', '--no-cache') == chunks, f'{state}: a lift into an empty folder leaves chunks out')
            self.fresh[state] = self.files('fresh')
        return self.fresh[state]

    def is_right(self, state, after):
        got, want = self.files(), self.expected(state)
        wrong = [name for name in sorted({*got, *want}) if got.get(name) != want.get(name)]
        need(not wrong, f'{after}: {", ".join(wrong)} differ from a lift into an empty folder')

    def times(self):
        return {p.name: p.stat().st_mtime_ns for p in (self.folder / 'out/main').glob('*.c')}


def check_states(folder):
    """What each state lifts, and that all files are right, on the way there and back."""
    lifts, problems = Lifts(folder), []
    for name, state in STATES.items():
        try:
            if state.parent is None:
                need(lifts.lift(name) == ALL, f'{name}: not all chunks lifted')
                need(lifts.lift(name) == set(), f'{name}: lifted again without a change')
                lifts.is_right(name, name)
                need(f'\n{RODATA:x} {RODATA + 3:x}\n' in lifts.files()['main/folded.txt'].decode(), 'the jump table is not in folded.txt')
                continue
            parent = STATES[state.parent]
            lifts.lift(state.parent)
            for here, functions in (name, state.functions), (state.parent, parent.functions):
                want = set(range(len(functions))) if state.lifts == ALL else state.lifts
                before = lifts.times()
                lifted = lifts.lift(here)
                way = f'{state.parent} -> {name}' if here == name else f'{name} -> {state.parent}'
                need(lifted == want, f'{way}: lifted the chunks {sorted(lifted)}, not {sorted(want)}')
                lifts.is_right(here, way)
                touched = {n for n, t in lifts.times().items() if before.get(n, t) != t}
                need(touched <= {f'main_{n:04d}.c' for n in want} | {'main_table.c'}, f'{way}: wrote {sorted(touched)}')
                need(lifts.lift(here) == set(), f'{way}: and again without a change')
        except Failed as e:
            problems.append(str(e))
    need(not problems, '\n'.join(problems))


def check_behaviour(folder):
    """The C of all states, compiled and run, that with a call of the runtime in each form of RT_LIFTED_ABI."""
    cc = compiler()
    if not shutil.which(cc):
        return 'no clang'
    lifts = Lifts(folder)
    names = {'BASE': f'{BASE:#x}ull', 'HOST_NAME': f'f_{BASE + HOST:x}', 'TURN': TURN, 'WAIT': WAIT, 'CALLEE': CALLEE, 'CALLER': CALLER,
             'JUMPER': JUMPER}
    (folder / 'harness.c').write_text(''.join(f'#define {k} {v}\n' for k, v in names.items()) + HARNESS)
    (folder / 'image.bin').write_bytes(IMAGE)
    flags = ['-O1', '-Wno-everything', '-march=x86-64-v3', '-mno-red-zone', '-I', ROOT / 'runtime']
    env = {**compiler_env(), 'TMP': str(folder), 'TEMP': str(folder)}

    def clang(*args):
        done = subprocess.run([cc, *map(str, args)], capture_output=True, text=True, errors='replace', env=env)
        need(not done.returncode, done.stderr[:3000])

    programs, objects = [], {}
    for name, state in STATES.items():
        texts = [text.decode() for file, text in lifts.expected(name).items() if file.endswith('.c')]
        for form in (0, 1, 2) if state.host else (2,):
            parts = [(hashlib.sha256(text.encode()).hexdigest()[:16] + f'-{form}', text, form) for text in texts]
            objects.update((part[0], part) for part in parts)
            programs.append((name, form, [part[0] for part in parts] + [f'harness-{form}']))

    def compile(part):
        key, text, form = part
        source = folder / f'{key}.c' if text else folder / 'harness.c'
        if text:
            source.write_text(text)
        clang('-c', source, '-o', folder / f'{key}.o', f'-DRT_LIFTED_ABI={form}', *flags)

    def run(program):
        name, form, parts = program
        state, exe = STATES[name], folder / f'{name}-{form}.exe'.replace(' ', '_')
        clang(*(folder / f'{part}.o' for part in parts), '-fuse-ld=lld', '-o', exe)
        done = subprocess.run([str(exe), str(folder / 'image.bin'), str(state.gates), *state.callee], capture_output=True, text=True, timeout=60)
        want = ['turn 12 10 11 13', f'wait 7 {state.gates}', *(f'callee {on} {value} 1' for on, value in state.callee.items()),
                f'jumper {0x99} {state.goes_on:x}', f'host {state.host}', ' '.join(['entered', *(f'{f:x}' for f in sorted(state.entered))])]
        got = done.stdout.splitlines()
        if got != want or done.returncode:
            return f'{name}, RT_LIFTED_ABI={form}: exit {done.returncode}, ' + '; '.join(
                f'{a!r} and not {b!r}' for a, b in zip(got + ['nothing'] * len(want), want) if a != b)

    with ThreadPoolExecutor(min(8, os.cpu_count() or 4)) as pool:
        list(pool.map(compile, [*objects.values(), *((f'harness-{form}', None, form) for form in (0, 1, 2))]))
        problems = [p for p in pool.map(run, programs) if p]
    need(not problems, '\n'.join(problems))


# ---------------------------------------------------------------- damage

def check_damage(folder):
    """An output folder or a cache that something else changed: what is damaged is lifted again, and nothing else."""
    lifts = Lifts(folder)
    main = folder / 'out/main'
    cache = main / liftcache.FILE

    def chunk(n):
        return main / f'main_{n:04d}.c'

    def flip():
        """A bit, with the size and the time as before."""
        was, data = chunk(0).stat(), bytearray(chunk(0).read_bytes())
        data[-3] ^= 1
        chunk(0).write_bytes(data)
        os.utime(chunk(0), ns=(was.st_atime_ns, was.st_mtime_ns))

    def entries(change):
        def edit():
            content = json.loads(cache.read_text())
            change(content, content['chunks'])
            cache.write_text(json.dumps(content))
        return edit

    def folder_for_cache():
        cache.unlink()
        cache.mkdir()
        (cache / 'file').write_text('')

    def older_cache():
        """The cache of a lift before the last one, as after a run that could not write it."""
        old = cache.read_bytes()
        lifts.lift('other word')
        cache.write_bytes(old)

    cases = {     # name: (what to do, the chunks to lift, more arguments, environment)
        'a changed bit': (flip, {0}, [], {}),
        'another time': (lambda: os.utime(chunk(1), ns=(1, 1)), {1}, [], {}),
        'a longer file': (lambda: chunk(3).write_bytes(chunk(3).read_bytes() + b' '), {3}, [], {}),
        'a missing file': (lambda: chunk(2).unlink(), {2}, [], {}),
        'no cache': (cache.unlink, ALL, [], {}),
        'no JSON': (lambda: cache.write_text('{not json'), ALL, [], {}),
        'other JSON': (lambda: cache.write_text('[1, 2]'), ALL, [], {}),
        'another version': (entries(lambda c, _: c.update(version=c['version'] + 1)), ALL, [], {}),
        'other folded bytes': (entries(lambda _, e: e['main_0000.c'].update(folded=[[RODATA + 0x60, RODATA + 0x64]])), {0}, [], {}),
        'another count': (entries(lambda _, e: e['main_0001.c'].update(functions=9)), {1}, [], {}),
        'a missing part': (entries(lambda _, e: e['main_0004.c'].pop('stats')), {4}, [], {}),
        'the entry of another chunk': (entries(lambda _, e: e.update({'main_0003.c': e['main_0002.c']})), {3}, [], {}),
        'an older cache': (older_cache, {CHUNK[CALLEE]}, [], {}),
        'a cache that cannot be written': (folder_for_cache, ALL, [], {}),
        'files of a longer run': (lambda: [chunk(n).write_text('old') for n in (6, 7)] + [(main / '.main_0000.c.1.tmp').write_text('')], set(), [], {}),
        '--no-cache': (lambda: None, ALL, ['--no-cache'], {}),
        'TOTK_LIFT_CACHE=0': (lambda: None, ALL, [], {'TOTK_LIFT_CACHE': '0'}),
    }
    for name, (damage, want, more, environment) in cases.items():
        shutil.rmtree(folder / 'out', ignore_errors=True)
        lifts.lift('plain')
        damage()
        lifted = lifts.lift('plain', 'out', *more, **environment)
        need(lifted == want, f'{name}: lifted {sorted(lifted)}, not {sorted(want)}')
        if cache.is_dir():
            need(f'{liftcache.FILE} not written' in lifts.said, f'{name}: no word about it')
            shutil.rmtree(cache)
            need(lifts.lift('plain') == ALL, f'{name}: something reused without a cache')
        lifts.is_right('plain', name)
        need(lifts.lift('plain') == set(), f'{name}: the next lift does not reuse all')
    lifts.lift('plain', 'out', TOTK_LIFT_CACHE='0')
    need('(TOTK_LIFT_CACHE=0)' in lifts.said, 'the variable that turns the cache off is not named')


# ---------------------------------------------------------------- the key

# For each input of an Emitter that has addresses: a value inside the chunk [0x1000, 0x1010), and another there
AT = {'patched': ([(0, [1])], [(0, [2])]), 'picks': ((0, {1: 1}), (0, {1: 2})), 'codes': ([(0, 1)], [(0, 2)]), 'spins': (0x1000, 0x1004),
      'tramps': ((1, 2), (1, 3)), 'replaced': (0, 1), 'plt': (0x5000, 0x6000)}
SETS = 'hooks', 'origs'


def check_every_input_is_in_the_key(folder):
    """A change of any input of an Emitter for this chunk changes its key, and one beyond its ends does not. A new input fails here until it has
    a place in AT or SETS."""
    args = SimpleNamespace(reg_locals=1, no_callee_saved_trust=0, v_locals=1, v_trust=0, fn_enter_all=0, plt_direct=1)
    inputs = {**patches.Table().inputs_for('m', 0x1000), 'plt': {}}
    takes = set(inspect.signature(emit.Emitter.__init__).parameters) - {'self', 'mod', 'starts'}
    need(takes == {*inputs, *gen.emitter_options(args)}, f'an Emitter takes {sorted(takes)}')
    need(set(inputs) == {*AT, *SETS, 'hooks_off'}, f'inputs without a check: {sorted(set(inputs) - {*AT, *SETS, "hooks_off"})}')

    def key(**changed):
        return liftcache.ChunkKeys('m', {**inputs, **changed}).key(0, [(0x1000, 0x1008), (0x1008, 0x1010)])

    seen = {'nothing': key(), 'hooks_off': key(hooks_off=True), 'hooks, none here': key(hooks=set())}
    for name, values in AT.items():
        for i, value in enumerate(values):
            for at in 0x1000, 0x100C:
                seen[f'{name} {i} at {at:#x}'] = key(**{name: {at: value}})
        for at in 0xFFC, 0x1010:
            need(key(**{name: {at: values[0]}}) == key(**{name: {}}), f'{name} at {at:#x} counts for the chunk beside it')
    for name in SETS:
        for at in 0x1000, 0x100C:
            seen[f'{name} at {at:#x}'] = key(**{name: {at}})
        need(key(**{name: {0xFFC, 0x1010}}) == key(**{name: set()}), f'{name} beside the chunk counts')
    chunks = liftcache.ChunkKeys('m', inputs)
    seen |= {'other functions': chunks.key(0, [(0x1000, 0x1010)]), 'other number': chunks.key(1, [(0x1000, 0x1008), (0x1008, 0x1010)]),
             'other module': liftcache.ChunkKeys('n', inputs).key(0, [(0x1000, 0x1008), (0x1008, 0x1010)])}
    same = [name for name, k in seen.items() if list(seen.values()).count(k) > 1]
    need(not same, f'one key for {same}')

    options = {'a': 1, 'b': 0}
    keys = [liftcache.generator_key(options), liftcache.generator_key({**options, 'b': 1})]
    copy = folder / 'recomp'
    shutil.copytree(ROOT / 'recomp', copy, ignore=shutil.ignore_patterns('__pycache__'))
    with mock.patch.object(liftcache, 'HERE', copy):
        need(liftcache.generator_key(options) == keys[0], 'the key depends on where the generator is')
        (copy / 'patches-v121.txt').write_text('# another table\n')
        need(liftcache.generator_key(options) == keys[0], 'a patch table beside the generator counts')
        for file in 'lifter.py', 'emit.py', 'jumptables.py':
            (copy / file).write_text((copy / file).read_text(encoding='utf-8') + '# a comment\n', encoding='utf-8')
            keys.append(liftcache.generator_key(options))
    need(len(set(keys)) == len(keys), 'a change of the generator or its options does not count')
    file, image, other = folder / 'module', folder / 'image', folder / 'image2'
    file.write_bytes(b'1'), image.write_bytes(b'2'), other.write_bytes(b'3')

    def module(name='m', base=0, starts=(0, 4), plugin=None):
        return liftcache.module_key('g', name, file, base, np.array(starts), plugin)
    keys = [module(), module('n'), module(base=4), module(starts=(0, 8)), module(plugin=[str(image), 1]), module(plugin=[str(image), 2]),
            module(plugin=[str(other), 1])]
    image.write_bytes(b'4')
    keys.append(module(plugin=[str(image), 1]))
    file.write_bytes(b'5')
    keys.append(module())
    need(len(set(keys)) == len(keys), 'a change of a module does not count')


# ---------------------------------------------------------------- what stops a lift, and small parts

def check_wrong_tables(folder):
    """A table that does not fit the module ends the lift with a word about it, and lifts nothing."""
    lifts = Lifts(folder)
    for table, said in {
            PLAIN.replace(f'{OLD:08x}', f'{OLD + 32:08x}'): 'module has',
            f'hook main {CALLEE + 4:x}\n': 'is no function start',
            f'hook none\nhook main {CALLEE:x}\n': 'hook none',
            f'spin main {WAIT:x} {WAIT:x}\n': 'not a direct branch',
            f'spin main {WAIT + 8:x} {WAIT + 4:x}\n': 'not a direct branch',
            PLUGIN + f'trampoline main {CALLER:x} {SLOT:x} {BACK:x}\n': 'no trampoline',
            PLUGIN + f'trampoline main {JUMPER:x} {SLOT + 8:x} {BACK:x}\n': 'no trampoline',
            'set a T_A 0 sorted\n': 'table.txt',
            site(mov(1), name='a').split('\n', 1)[1]: 'table.txt'}.items():
        try:
            lifts.lift('plain', table=table)
        except (SystemExit, patches.PatchError) as e:
            need(said in str(e), f'{table!r} ends with {e}')
        else:
            raise Failed(f'{table!r} is lifted')
        need(not list((folder / 'out').rglob('main_*.c')), f'{table!r}: chunks written')


def check_parts(folder):
    """checked_starts, plt_bindings and the numbers of contested sites, which the module above has too little for."""
    table = patches.Table(plugins={'p': {'seeds': {12, 4}}}, entries={'p': {0, 8, 12}})
    try:
        checked_starts('p', 0x1000, np.array([0x1000]), {}, table)
        raise Failed('seeds and entries that are no starts are taken')
    except SystemExit as e:
        need(re.findall('0x[0-9a-f]+', str(e)) == ['0x1004', '0x1008', '0x100c'], f'{e}')
    need(checked_starts('p', 0x1000, np.array([0x1000, 0x1004, 0x1008]), {0x100C: 0}, table) == {0x1000, 0x1004, 0x1008},
         'the place of a copy is no missing start')

    slots = {0x900: ('own', 0x1100), 0x908: ('both', None), 0x910: ('nowhere', None), 0x918: ('data', None)}
    defs = {'main': {'both': 0x7000, 'own': 0x7000}, 'sdk': {'both': 0x8000, 'data': 0x8800}}
    stubs = [(0x10, 0x900), (0x20, 0x908), (0x30, 0x910), (0x40, 0x918), (0x50, 0x920)]
    starts = {0x1100, 0x7000, 0x8000}
    need(plt_bindings(stubs, slots, defs, ['main', 'sdk'], starts) == {0x10: 0x1100, 0x20: 0x7000}, 'plt_bindings')
    need(plt_bindings(stubs, slots, defs, ['sdk', 'main'], starts)[0x20] == 0x8000, 'plt_bindings ignores the load order')

    nop = 'd503201f d503201f'
    text = 'set b B 1\n' + ''.join(f'set m{n} M{n} 0 ordered\n' for n in (1, 2, 3)) + ''.join(
        f'site {s} {place} {nop}\n' for s, place in (('b', 'main 20'), ('m2', 'main 20'), ('m1', 'main 20'), ('m3', 'main 10'),
                                                     ('m3', 'sdk 30'), ('m1', 'sdk 30')))
    (folder / 't.txt').write_text(text)
    table = patches.load(folder / 't.txt', [('main', 0x8000000, 0x100000), ('sdk', 0x9000000, 0x100000)])
    need(table.picks() == [('main', 0x20, [2, 1]), ('sdk', 0x30, [3, 1])], f'contested sites: {table.picks()}')
    need(table.picks_for('sdk', 0x9000000) == {0x9000030: (1, {3: 1, 1: 2})}, 'picks_for')
    need('X(0, "main", 0x20, 2, 1) X(1, "sdk", 0x30, 3, 1)' in patches.header_text(table, 'm'), 'patches.h does not list them')


# ---------------------------------------------------------------- worker processes

def check_workers(folder):
    """The program with its worker processes, some of which fail (workers.py TOTK_LIFT_TEST_*). A lift that waits for a dead
    worker ends the check."""
    lifts = Lifts(folder)
    (folder / 'table.txt').write_text(PLAIN)
    crash = '0xC0000005' if os.name == 'nt' else '139'
    cases = {   # name: (workers, environment, what is said, what is not said, whether the lift ends well)
        'undisturbed': (2, {}, [], ['emit: '], True),
        'a worker dies': (2, {'CRASH': '1:die:1'}, [f'exit code {crash} while it wrote main_0001.c', 'emit: retrying with 1',
                                                   'emit: recovered from 1 failure that'], [], True),
        'the only worker dies': (1, {'CRASH': '0:die:3'}, ['emit: recovered from 3 failures that'], [], True),
        'workers keep dying': (2, {'CRASH': '1:die:99'}, ['emit: gave up: worker processes keep crashing', 'main_0001.c'], [], False),
        'an error once': (2, {'CRASH': '2:raise:1'}, ['emit: main_0002.c failed; trying it again', 'emit: recovered from 1 failure that'], [], True),
        'an error': (2, {'CRASH': '2:raise:99'}, ['main_0002.c: failed twice: TypeError: test error'], ['emit: recovered'], False),
        # Memory that runs out is no sign of a faulty PC, so nothing is said about failures
        'no memory for two': (2, {'OOM_ABOVE': '1'}, ['emit: out of memory with 2 workers, retrying with 1'], ['emit: recovered'], True)}

    def run(item):
        n, (name, (jobs, environment, said, unsaid, good)) = item
        out = folder / f'workers{n}'
        try:
            done = subprocess.run([sys.executable, str(ROOT / 'recomp/gen.py'), '--exefs', str(folder / 'exefs'), '--out', str(out),
                                   '--modules', 'main', '--jobs', str(jobs), '--chunk-fns', '1', '--patches', str(folder / 'table.txt')],
                                  capture_output=True, text=True, timeout=120,
                                  env={**os.environ, 'TOTK_LIFT_CACHE': '', **{f'TOTK_LIFT_TEST_{k}': v for k, v in environment.items()}})
        except subprocess.TimeoutExpired:
            return f'{name}: the lift hangs'
        wrong = [f'does not say {s!r}' for s in said if s not in done.stderr] + [f'says {s!r}' for s in unsaid if s in done.stderr]
        if (done.returncode == 0) != good:
            wrong.append(f'exit code {done.returncode}')
        elif good and lifts.files(out.name) != want:
            wrong.append('its files differ from those of a lift in one process')
        return wrong and f'{name}: {"; ".join(wrong)}\n{done.stderr[-1500:]}'

    want = lifts.expected('plain')
    with ThreadPoolExecutor(4) as pool:
        problems = [p for p in pool.map(run, enumerate(cases.items())) if p]
    need(not problems, '\n'.join(problems))


CHECKS = {name.removeprefix('check_'): f for name, f in list(globals().items()) if name.startswith('check_')}


def main():
    failed = 0
    wanted = sys.argv[1:] or list(CHECKS)
    with scratch('lift-cache') as d:
        for name in wanted:
            began, note = time.perf_counter(), None
            try:
                folder = Path(d) / name
                folder.mkdir()
                note = CHECKS[name](folder)
                word = f'skipped: {note}' if note else 'ok'
            except Failed as e:
                failed, word = failed + 1, f'FAILED\n  {e}'
            except (Exception, SystemExit):
                failed, word = failed + 1, f'FAILED\n{traceback.format_exc()}'
            print(f'{name}: {word} ({time.perf_counter() - began:.1f} s)', flush=True)
    return int(failed > 0)


if __name__ == '__main__':
    sys.exit(main())
