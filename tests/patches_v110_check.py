"""The patch table of game 1.1.0 (recomp/patches-v110.txt): every site does what its set promises, and nothing else.

Each patched instruction becomes a small function that recomp/emit.py writes as it does for the game, and runs with its set
on and off from random registers, next to Unicorn on the words of the table (tests/diff/engine.py). With the set on, the
site also has to keep its contract below: these registers and bytes change, to these values, and no others. The patch
page, the guest's frame time object and the buffer the registers point into hold different numbers in every case.

Then runtime/patches.c, frame_rate.c, frame_step.c and cfg.c run together with the table, for each way to set the switches of the frame rate.

With the game's files, the table's original words, the places its comments and docs/patches-v110.md rely on, and the
document's hashes of the code around some sites are compared too.

Usage: patches_v110_check.py [--exefs DIR] [--cases K] [--seed S] [--jobs J] [--cflags=-march=x86-64-v2]
"""
import ctypes
import hashlib
import itertools
import math
import os
import re
import struct
import subprocess
import sys
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent / 'diff'))
from common import ROOT, scratch
from a64 import is_literal, is_memory, registers
from arm64 import Unsupported
import emit
import engine
from engine import BUF, BUF_SIZE, FPCR, NZCV, SP, V, Program, Suite, arguments, compare
from func import Functions
from layout import layout, write as write_layout
from lifter import lift
from made_nso import RET, Made, branch, words
from module import Module
from nso import R_AARCH64_RELATIVE
import patches
from runtime_parts import build
import vlocals

TABLE = ROOT / 'recomp/patches-v110.txt'
MODULES = [('main', 0x7000000000, 0x472D000), ('subsdk0', 0x7004800000, 0x400000), ('sdk', 0x7004C00000, 0x800000)]

# The buffer: numbers, then pointers to them, then time objects as the guest keeps them, then a stack
NUMBERS, POINTERS, TIMES, STACK = BUF, BUF + 0x8000, BUF + 0xA000, BUF + BUF_SIZE - 0x1000
TIME_SIZE, TIME_COUNT = 0x200, 32
STORE, MANAGER, TIME = 0, 0x10, 0x100      # of one time object: [slot] -> store -> manager, [manager + 0xC8] -> time
TIME_SLOT = 0x4630920                      # main's pointer to the store

STEPS = [0, 1e-8, 0.125, 0.25, 0.5 - 2**-25, 0.5, 0.5 + 2**-23, 0.75, 1, 1 + 2**-23, 1.5, 2, 16]   # frame times in 30 Hz frames
SOME = [*STEPS, 1 / 60, 20, 30, 60, 0.9, 16 / 9, 21 / 9, -0.5, -3, 1000]


def f32(value):
    return np.float32(value)


def bits(value):
    """The bits of a float; the CPU makes only one kind of NaN."""
    return 0x7FC00000 if np.isnan(f32(value)) else int(f32(value).view(np.uint32))


class Before:
    """The registers and memory a case starts from."""

    def __init__(self, start, memory, page=None, page_at=None, slot=None):
        """page: the content of the patch page, and page_at its address; slot: the pointer at TIME_SLOT."""
        self.start, self.memory, self.page, self.page_at, self.slot = start, memory, page, page_at, slot
        self.sp = int(start[SP])

    def x(self, n):
        return int(self.start[n])

    def w(self, n):
        return self.x(n) & 0xFFFFFFFF

    def q(self, n):
        return self.start[V][2 * n:2 * n + 2].tobytes()

    def s(self, n):
        return np.frombuffer(self.q(n), '<f4')[0]

    def at(self, address, kind):
        return np.frombuffer(self.memory[address - BUF:address - BUF + 8].tobytes(), kind)[0]

    def number(self, address):
        return self.at(address, '<f4')

    def pointer(self, address):
        return int(self.at(address, '<u8'))

    def paged(self, offset, kind='<f4'):
        return np.frombuffer(self.page, kind, 1, offset)[0]


# ---------------------------------------------------------------- the contracts

class Near(float):
    """A result that may miss the formula by the rounding of its steps."""


def climb_factors(b):
    """docs/patches-v110.md, "climb": h(r, u) with r from s9 and u the longer of it and the measured step on the page."""
    r, u = float(b.s(9)), max(float(b.paged(0)), float(b.s(9)))
    beyond_60 = math.inf if u == 0 else 0.66265 / u + 0.4982 + 0.0848 * u - 16 * max(u - 0.5, 0)
    return max(min(1.272 + 1.189 * (1 - u), 2), min(beyond_60, 8)), r, u


def shipping_factor(r):
    """The game's own climb factor in its order of roundings."""
    half = (f32(r) - f32(1)) * f32(-0.181)
    return half + half + f32(1.272)


def climb(b):
    h, r, u = climb_factors(b)
    before = float(b.s(0))
    saved = {b.sp - 96: struct.pack('<Q', b.x(8)), **{b.sp - 80 + 16 * i: b.q(r) for i, r in enumerate((5, 6, 7, 16, 17))}}
    # At 30 fps and slower the game's own factor has to stay to the bit.
    slow = r >= 1 and u == r
    return {'s0': b.s(0) if slow else Near(max(before, h)), 's1': f32(1.5) if slow else Near(max(1.5, h)), **saved}


def lightning(chance, offset):
    def contract(b):
        time = b.pointer(b.pointer(b.slot) + 0xC8)
        ratio = b.number(time + 0x38)
        clamped = f32(1) if np.isnan(ratio) or ratio > 1 else ratio
        return {'x10': time, 's3': clamped, 's4': f32(1), f's{chance}': b.number(b.x(8) + offset) * clamped}
    return contract


def map_pan(b):
    return {'x9': b.pointer(b.x(23)), 's16': b.number(b.pointer(b.x(23)) + 8),
            's0': b.s(0) * b.number(b.pointer(b.x(23)) + 8), 's1': b.number(b.x(27))}


def aim_step(target, value):
    return lambda b: {'s16': b.number(b.x(20) + 8), f's{target}': value(b) * b.number(b.x(20) + 8)}


def grass_distance(base, before=0, after=0):
    def contract(b):
        loaded = b.number(b.x(base) + before + after)
        return {f'x{base}': b.x(base) + before, 's0': loaded * b.paged(148), b.sp - 32: b.q(16), b.sp - 16: struct.pack('<2Q', b.x(10), 0)}
    return contract


def saved_x10(values):
    """These sites keep x10 below the stack pointer while they use it."""
    return lambda b: {**values(b), b.sp - 16: struct.pack('<Q', b.x(10))}


def cascade_store(address, source):
    def contract(b):
        scale = b.paged(64) / f32(20)
        scaled = b.s(source) * scale
        return {'x3': b.page_at, 's16': scaled, 's17': f32(20), address(b): struct.pack('<f', scaled)}
    return contract


def paged_word(register, offset):
    return lambda b: {f'x{register}': int(b.paged(offset, '<u4'))}


def gears(angle_compared):
    """The two sites, and the comparison behind them: a callee in between may change the upper half of v12."""
    def contract(b):
        x1, delta = b.pointer(b.x(0) + 0x40), b.number(b.x(1) + 8)
        limit = b.s(0) / b.s(4) * delta
        return {'x1': x1, 's12': limit, b.sp - 16: b.q(4), 'x24': int(not b.s(8) > limit), 'nzcv': None}
    return contract


def sign_extended(w):
    return (w & 0x7FFFFFFF) - (w & 0x80000000)


aspect = saved_x10(lambda b: {'s0': b.paged(56)})
fov = saved_x10(lambda b: {'s0': b.number(b.x(19) + 0x13C) * b.paged(60), 's8': b.paged(60)})

CONTRACTS = {
    ('realtime', 0xA20518): lambda b: {'s1': f32(0)},
    ('cursor', 0xF31E80): map_pan,
    ('cursor', 0x1D55F24): aim_step(12, lambda b: b.s(12) / b.s(10)),
    ('cursor', 0x1D556A4): aim_step(3, lambda b: b.s(9) * b.s(0)),
    **{('aspect', a): aspect for a in (0xCDBF30, 0x1261A64, 0x19C2260, 0x1ED8FA4)},
    **{('fov', a): fov for a in (0xCDBEF8, 0x1261A2C)},
    # A pool may be larger than 2 GiB: the offset in w25 counts as unsigned.
    ('pooloff', 0x9B93A8): lambda b: {'x2': b.w(25)},
    ('pooloff', 0x9B93C4): lambda b: {'x1': b.x(8) + b.w(25)},
    ('shadow', 0xD0760C): lambda b: {'x11': int(b.paged(92, '<u4')) + 7},
    **{('cascade', a): paged_word(8, 64 + 4 * i) for i, a in enumerate((0x1157FB8, 0x1158040, 0x11580C8, 0x115814C))},
    ('cascade', 0xD076F4): cascade_store(lambda b: b.x(2) + 4, 6),
    ('cascade', 0xD0774C): cascade_store(lambda b: b.x(10) + 4 * sign_extended(b.w(9)), 5),
    ('fixres', 0xCE9280): lambda b: {'x9': 0x3F800000},
    ('grass', 0x100E890): paged_word(8, 128),
    ('grass', 0x100E89C): paged_word(8, 132),
    ('grass', 0x100E8C8): paged_word(2, 136),
    ('grass', 0x100E92C): paged_word(2, 140),
    ('grass', 0x1A3F41C): paged_word(8, 128),
    ('grass', 0x1A3F428): paged_word(8, 144),
    ('grass', 0x18D8848): grass_distance(21, before=8),
    ('grass', 0x18D8C28): grass_distance(21),
    ('grass', 0x128E26C): grass_distance(12, after=8),
    ('climb', 0x19279F0): climb,
    ('gears', 0x213EEE4): lambda b: {'x1': b.pointer(b.x(0) + 0x40), 's12': b.number(b.x(1) + 8)},
    ('gears', 0x213F0D4): lambda b: {'s12': b.s(0) / b.s(4) * b.s(12), b.sp - 16: b.q(4)},
    ('gears', None): gears(8),
    ('lightning', 0xBDDB30): lightning(1, 0xC5C),
    ('lightning', 0xBDDD70): lightning(1, 0xF50),
    ('lightning', 0xBDDDF4): lightning(9, 0xF50),
}
COMPLETE = 'cursor', 'aspect', 'fov', 'pooloff', 'shadow', 'cascade', 'fixres', 'grass', 'climb', 'gears', 'lightning'
GEAR_SITES = 0x213EEE4, 0x213F0D4
CALLEE, COMPARE, OUTCOME = 0x4E181D0C, 0x1E2C2100, 0x1A9FC7F8     # mov v12.d[1], x8; fcmp s8, s12; cset x24, le


def broken(contract, before, after):
    """What the state after a site has against its contract."""
    want = contract(before)
    out, memory = [], before.memory.copy()
    for address, value in want.items():
        if isinstance(address, int):
            memory[address - BUF:address - BUF + len(value)] = np.frombuffer(value, np.uint8)
    if after.memory.tobytes() != memory.tobytes():
        out.append(f'contract: wrong memory at buffer + {int(np.flatnonzero(after.memory != memory)[0]):#x}')
    for r in range(31):
        wanted = want.get(f'x{r}', before.x(r)) & 0xFFFFFFFFFFFFFFFF
        if after.x(r) != wanted:
            out.append(f'contract: x{r} {after.x(r):#x}, should be {wanted:#x}')
    for r in range(32):
        value, have = want.get(f's{r}'), after.q(r)
        if isinstance(value, Near):
            same = have[4:] == bytes(12) and math.isclose(after.s(r), value, rel_tol=2e-6, abs_tol=2e-7)
        else:
            same = have == (before.q(r) if value is None else bits(value).to_bytes(16, 'little'))
        if not same:
            out.append(f'contract: v{r} {have[::-1].hex()}, should be {"unchanged" if value is None else value}')
    if after.sp != before.sp:
        out.append('contract: sp changed')
    if 'nzcv' not in want and after.start[NZCV] != before.start[NZCV]:
        out.append('contract: the flags changed')
    return out


# ---------------------------------------------------------------- the sites as programs

def function(place, instructions, address):
    """The C of a function of these instructions and a RET. instructions: [(original, alternatives)]"""
    place.write_bytes(Made(words(branch(0, 8), 0, *(original for original, _ in instructions), RET), functions=[8]).file)
    mod = Module('main', place, address - 8)
    patched = {address + 4 * i: choices for i, (_, choices) in enumerate(instructions) if choices}
    return '\n'.join(emit.Emitter(mod, {address}, patched=patched, hooks=set()).versions(address, mod.hi))


def simple(word, address):
    try:
        return not isinstance(word, tuple) and lift(word, address).kind == 'op'
    except Unsupported:
        return False


def programs_of(table, base, folder):
    """The programs, and how many sites of a set are left out because they call or branch."""
    resolved, out, left = table.for_module('main', base), [], Counter()

    def add(name, offset, address, instructions):
        code, contract = function(folder / 'site', instructions, address), (name, offset) if (name, offset) in CONTRACTS else None
        where = f'{name} main+{offset:#x}' if offset else f'{name} with the comparison'
        index = next(choices[0][0] for _, choices in instructions if choices)
        off = [original for original, _ in instructions]
        on = [w for original, choices in instructions for w in (choices[0][1] if choices else [original])]
        out.extend([Program(f'{where} off', address, 4 * len(off), code, off, data=Site(name)),
                    Program(f'{where} on', address, 4 * len(on), code, on, data=Site(name, index, contract))])

    for offset, choices in sorted(table.sites['main'].items()):
        address, original, (_, now) = base + offset, choices[0][2], resolved[base + offset][0]
        if len(choices) != 1:
            raise SystemExit(f'main+{offset:#x} has several sets, which this test does not expect')
        name = table.sets[choices[0][0]][0]
        if all(simple(w, address) for w in (original, *now)):
            add(name, offset, address, [(original, resolved[address])])
        else:
            left[name] += 1
    first, second = ((table.sites['main'][o][0][2], resolved[base + o]) for o in GEAR_SITES)
    add('gears', None, base + GEAR_SITES[0], [first, (CALLEE, ()), second, (COMPARE, ()), (OUTCOME, ())])
    return out, left


@dataclass
class Site:
    name: str                    # of its set
    on: int = None               # the number of the set, when it is on
    contract: tuple = None       # its key in CONTRACTS


class Sites(Functions):
    name = 'patches_v110'
    v_locals = vlocals.LOCALS
    every = True

    def __init__(self, table, base):
        super().__init__()
        self.page, self.slot, self.count = table.page, base + TIME_SLOT, len(table.sets)

    def source(self, programs):
        # Each function is there once per program, as a name of its own; its switches are set in front of it.
        out = [emit.includes(self.v_locals), f'uint8_t rt_patch_on[{self.count}];']
        for k, p in enumerate(programs):
            on = '' if p.data.on is None else f'rt_patch_on[{p.data.on}] = 1;'
            name = emit.fname(p.pc)
            out += [re.sub(rf'\b{name}\b', f'{name}_{k}', p.body),
                    f'static void RT_LIFTED p{k}(CpuB *cb) {{ memset(rt_patch_on, 0, sizeof rt_patch_on); {on} {name}_{k}(cb); }}']
        return '\n'.join(out) + '\n' + engine.table(f'p{k}' for k in range(len(programs)))

    def buffer(self, rng):
        content = np.zeros(BUF_SIZE // 8, dtype=np.uint64)
        content[:] = rng.integers(0, 1 << 64, len(content), dtype=np.uint64)
        floats = content.view('<f4')
        many = (POINTERS - BUF) // 4
        floats[:many] = np.where(rng.random(many) < 0.7, rng.choice(SOME, many), rng.normal(0, 10, many))
        content[(POINTERS - BUF) // 8:(TIMES - BUF) // 8] = NUMBERS + 4 * rng.integers(0, 0x1000, (TIMES - POINTERS) // 8)
        ratios = [*STEPS, 30, math.inf, math.nan]
        for i in range(TIME_COUNT):
            at = TIMES + TIME_SIZE * i
            content[(at - BUF + STORE) // 8] = at + MANAGER
            content[(at - BUF + MANAGER + 0xC8) // 8] = at + TIME
            floats[(at - BUF + TIME + 0x38) // 4] = ratios[i % len(ratios)]
        return content.tobytes()

    def begin(self, bench):
        self.bench, self.current = bench, None
        def shared(address):
            at = bench.map(address & -0x10000, 0x10000)
            bench.mu.mem_map_ptr(address & -0x10000, 0x10000, 1, at)      # the guest may only read
            return np.ctypeslib.as_array(ctypes.cast(at + (address & 0xFFFF), ctypes.POINTER(ctypes.c_uint8)), (0x1000 if address == self.page else 8,))
        self.page_bytes, self.slot_bytes = shared(self.page), shared(self.slot)
        self.after, self.first = (np.ctypeslib.as_array(ctypes.cast(b.value, ctypes.POINTER(ctypes.c_uint8)), (BUF_SIZE,)) for b in bench.buffers[1:])
        self.code = set()

    def prepare(self, program, state, pool):
        rng, v = pool.rng, state[V].view('<f4')
        state[FPCR], state[SP] = 0, STACK - 16 * int(rng.integers(0, 16))
        v[::4] = rng.choice(SOME, 32)
        page = rng.choice(SOME, 0x400).astype('<f4')
        page[0] = rng.choice(STEPS)
        self.page_bytes[:] = np.frombuffer(page.tobytes(), np.uint8)
        time = TIMES + TIME_SIZE * int(rng.integers(0, TIME_COUNT))
        self.slot_bytes[:] = np.frombuffer(struct.pack('<Q', time), np.uint8)
        written = set()
        for w in program.words:
            d, n, _, m = registers(w)
            if w >> 24 & 0x9F == 0x90:       # ADRP
                written.add(d)
            elif is_memory(w) and not is_literal(w):
                if n != 31 and n not in written:
                    # map_pan's x23 holds the address of a pointer, everything else those of numbers
                    pointer = program.data.name == 'cursor' and n == 23 or program.data.name == 'gears' and n == 0
                    state[n] = int(rng.integers(0, 0x100)) * 8 + (POINTERS if pointer else NUMBERS + 0x1000)
                if w & 0x3B200C00 == 0x38200800:
                    state[m] = int(state[m]) & 0xFFFFFFFF00000000 | int(rng.integers(-0x100, 0x100)) & 0xFFFFFFFF
                if w >> 26 & 1 == 0 and w >> 22 & 3:
                    written.add(d)
        if program.data.name == 'pooloff' and rng.random() < 0.7:
            state[25] = int(state[25]) & 0xFFFFFFFF00000000 | int(rng.choice([0, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF]))
        if program.data.name == 'climb':
            v[4 * 9] = rng.choice(STEPS)
            v[4 * 8], v[0] = 0.5, shipping_factor(v[4 * 9])
        if COMPARE in program.words and rng.random() < 0.7:
            # Angles at the limit and next to it. The limit with the set off is s0 / s4.
            v[0], v[4 * 4] = shipping_factor(rng.choice(STEPS)), 30
            limit = v[0] / v[4 * 4]
            if program.data.on is not None:
                limit = limit * Before(state, self.first).number(int(state[1]) + 8)
            v[4 * 8] = [limit, np.nextafter(limit, f32(math.inf)), np.nextafter(limit, f32(-math.inf))][int(rng.integers(0, 3))]

    def reference(self, bench, program):
        if self.current is not program:
            page = program.pc & -0x1000
            for at in (page, page + 0x1000):
                if at not in self.code:
                    bench.mu.mem_map(at, 0x1000, 5)
                    self.code.add(at)
            bench.mu.mem_write(program.pc, words(*program.words))
            bench.mu.ctl_remove_cache(program.pc, program.pc + program.size)
            self.current = program
        if not bench.emulate(program):
            return False
        self.found = []
        if program.data.contract:
            before = Before(bench.start, self.first, self.page_bytes, self.page, int(self.slot_bytes.view('<u8')[0]))
            with np.errstate(all='ignore'):
                self.found = broken(CONTRACTS[program.data.contract], before, Before(bench.theirs, self.after))
        return True

    def explain(self, bench, program):
        return self.found


# ---------------------------------------------------------------- the switches

SWITCHES = r'''
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "host.h"
#include "patches.h"
unsigned char test_page[4096];
const int rt_game_version = 110;
int plat_mem_commit(uint64_t address, size_t size) { return address == (uintptr_t)test_page && size == sizeof test_page; }
void plat_mutex_lock(void *m) { (void)m; }
void plat_mutex_unlock(void *m) { (void)m; }
void rt_log(const char *format, ...) { (void)format; }
void rt_replace_update(void) {}
void garment_init(const void *step) { (void)step; }
void garment_loose_set(void) {}
void inv_cam_live(void) {}
void cloth_fixed_init(void) {}
double gfx_window_refresh_hz(void) { return 60; }
int main(void) {
    memset(test_page, 0x5a, sizeof test_page);
    rt_patches_init();
    frame_step_init();
    for (int i = 0; i < RT_PATCH_COUNT; i++) printf("%s=%d ", rt_patch_name(i), rt_patch_enabled(i));
    putchar('\n');
    for (size_t i = 0; i < sizeof test_page; i++) printf("%02x", test_page[i]);
    return 0;
}
'''
SETTINGS = 'TOTK_REALTIME', 'TOTK_CLIMB_FIX', 'TOTK_HIGHFPS_FIX'
WAYS = [{}, {'TOTK_FPS_LIMIT': '30'}, *(dict(zip(SETTINGS, values)) for values in itertools.product('01', repeat=3))]


def switches(table, folder):
    """The runtime's own files with this table: which sets are on, and what the page holds at the start."""
    header = re.sub(r'(#define RT_PATCH_PAGE).*', r'extern unsigned char test_page[];\n\1 ((unsigned long long)(uintptr_t)test_page)',
                    patches.header_text(table, 'made by a test'))
    header = header.replace('#pragma once', '#pragma once\n#include <stdint.h>')
    write_layout(MODULES, folder)
    exe = build(folder, 'switches', ['patches.c', 'frame_rate.c', 'frame_step.c', 'cfg.c', 'cfg_ini.c', 'cfg_device.c', 'cfg_table.c'], SWITCHES,
                {'patches.h': header, 'layout.h': (folder / 'layout.h').read_text(encoding='utf-8')})
    clean = {k: v for k, v in os.environ.items() if not k.startswith('TOTK_')}
    bad = []
    for given in WAYS:
        done = subprocess.run([str(exe)], env={**clean, **given}, cwd=folder, capture_output=True, text=True)
        what = ' '.join(f'{k}={v}' for k, v in given.items()) or 'the defaults'
        if done.returncode:
            bad.append(f'{what}: exit {done.returncode} {done.stderr.strip()}')
            continue
        states, page = done.stdout.split('\n')
        states = dict(s.split('=') for s in states.split())
        realtime, climb_fix, high_fps = (given.get(k, '1') for k in SETTINGS)
        want = {'realtime': realtime, 'climb': str(int(climb_fix == realtime == '1')), 'lightning': '1',
                'fps60': str(int('TOTK_FPS_LIMIT' not in given)),
                **dict.fromkeys(('gears', 'cursor', 'bounce'), high_fps)}
        if not given:         # the settings and the table have to name the same defaults
            want = {name: str(default) for name, _, default in table.sets}
        bad += [f'{what}: {k} is {states[k]}, should be {v}' for k, v in want.items() if states[k] != v]
        # The cloth reads the page too, so it always holds a step: the shipping 1/30 s without the real-time one.
        step = f32(1 / 60) if realtime == '1' else f32(1 / 30)
        first = struct.pack('<3f', step * f32(30), step, step * f32(60))
        if bytes.fromhex(page) != first + b'\x5a' * (len(page) // 2 - len(first)):
            bad.append(f'{what}: the page starts with {page[:32]}')
    print(f'{len(WAYS)} ways to set the switches, {len(bad)} wrong', *bad, sep='\n  ')
    return bool(bad)


# ---------------------------------------------------------------- against the game's files

def anchors(main):
    """[(what, whether it is there)] of the places the table's comments name."""
    base, word = main.base, lambda offset: main.word(main.base + offset)

    def number(offset):
        return struct.unpack('<f', main.read(base + offset, 4))[0]

    def load(rt, rn, offset):
        return 0xF9400000 | offset // 8 << 10 | rn << 5 | rt

    out = [('the climb factor -0.181', number(0x3816770) == f32(-0.181)), ('the climb factor 1.272', number(0x3816774) == f32(1.272)),
           ('the doubling in front of the climb site', word(0x19279E8) == 0x1E202800),
           ('the gears prologue saves d12', word(0x213EEC8) == 0xFD002BEC),
           ('the gears function in its vtable', main.read(base + 0x347E9F8, 8) == 0x213EEC4),
           ('the chance 0.013333', main.read(base + 0x3816C5C, 4) == 0x3C5A72A8), ('the chance 0.01', main.read(base + 0x3816F50, 4) == 0x3C23D70A),
           ('the way to the time object', [word(o) for o in (0xBEE70C, 0xBEE714, 0xBEE718, 0xBEE7DC, 0xBEE7E0)] == [
               patches.adrp(base + 0xBEE70C, base + (TIME_SLOT & -0x1000), 26), load(26, 26, TIME_SLOT & 0xFFF), load(8, 26, 0),
               load(8, 8, 0xC8), 0xBD402900]),
           ('the pointer to the time object', [t for o, t, *_ in main.nso.relocs if o == TIME_SLOT] == [R_AARCH64_RELATIVE])]
    for offset, target in (0x213F10C, 0x213F148), (0x213F174, 0x213F13C), (0x213F1B0, 0x213F13C):
        after = word(offset + 4)
        out.append((f'the comparison main+{offset:#x}', word(offset) == COMPARE and after & 0xFF00001F == 0x5400000D
                    and patches.branch_target(after, base + offset + 4) == base + target))
    text = (ROOT / 'docs/patches-v110.md').read_text(encoding='utf-8')
    windows = re.findall(r'^\| \+0x([0-9a-f]+) \| (\d+) bytes \| ([0-9a-f]{64}) \|$', text, re.M)
    out += [(f'the {size} bytes at main+0x{offset} of docs/patches-v110.md',
             hashlib.sha256(main.image[int(offset, 16):int(offset, 16) + int(size)]).hexdigest() == digest) for offset, size, digest in windows]
    return out


def against_game(table, mods, exefs):
    for name, base, _ in mods:
        mod = Module(name, exefs / name, base)
        patches.check(table, mod, name)
        if name == 'main':
            found = anchors(mod)
    missing = [what for what, there in found if not there]
    print(f'{sum(map(len, table.sites.values()))} original words and {sum(map(len, table.spins.values()))} wait loops are as the '
          f'table says, and {len(found) - len(missing)} of {len(found)} other places', *missing, sep='\n  not there: ')
    return bool(missing)


def main():
    ap = arguments(__doc__, cases=300)
    ap.add_argument('--exefs', type=Path, help='the extracted ExeFS of 1.1.0')
    args = ap.parse_args()
    mods = layout(args.exefs) if args.exefs else MODULES
    table = patches.load(TABLE, mods)
    failed = against_game(table, mods, args.exefs) if args.exefs else False
    with scratch('patches-v110') as folder:
        folder = Path(folder)
        programs, left = programs_of(table, mods[0][1], folder)
        tested = {(p.data.name, p.pc - mods[0][1]) for p in programs}
        missing = [f'{name} main+{o:#x}' for (name, o) in CONTRACTS if o and (name, o) not in tested]
        missing += [f'{name} main+{o:#x} has no contract' for name, o in sorted(tested) if name in COMPLETE and (name, o) not in CONTRACTS]
        if missing:
            print('the contracts and the table differ:', *missing, sep='\n  ')
        print(f'{len(programs) // 2} sites with {len(CONTRACTS)} contracts; not here, as they call or branch: {dict(left)}')
        with ThreadPoolExecutor(1) as pool:
            also = pool.submit(switches, table, folder)
            failed |= bool(compare(Sites(table, mods[0][1]), programs, args)) | bool(missing)
            failed |= also.result()
    return int(failed)


if __name__ == '__main__':
    sys.exit(main())
