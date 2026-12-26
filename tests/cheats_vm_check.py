"""Does a data cheat do what its instructions say (runtime/cheat_vm.c), and does tools/cheats.py know the same instructions
and turn the other cheats into the right patches? No game files.

Random cheats are made as trees: a condition holds the instructions inside it, a loop its body. A tree is run here, straight
from what each instruction means, and written down as words, which the real machine runs over the same memory. Memory, the
registers (every cheat ends by storing them), the static registers and the read-only pages opened on the way must agree. The
two share no reading of words, so an instruction measured, skipped or read wrongly shows up.

The memory has four regions, as the game's has. Main lies across the edge of a page and its second page is sealed; the
alias region can only be read. Addresses are aimed at them and at their edges.

Then both readers of words, the machine and tools/cheats.py, get a great many first words, and tools/cheats.py turns a file
of cheats for a made-up game into patch lines.

Usage: cheats_vm_check.py [--cc <clang>] [--cheats N] [--seed S]
"""
import argparse
import contextlib
import copy
import ctypes
import io
import os
import random
import subprocess
import sys
import tempfile
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / folder) for folder in ('tests', 'tools', 'recomp')]
import cheats  # noqa: E402
from diff.common import scratch  # noqa: E402
from made_nso import RET, Made, branch, words  # noqa: E402
from runtime_parts import build  # noqa: E402

U64 = (1 << 64) - 1
MAIN, HEAP, ALIAS, ASLR = range(4)
SIZE = 0x100                # of a region
EDGE = 0x80                 # where main's sealed page begins
WIDTHS = 1, 2, 4, 8

HARNESS = r'''
#include <stdio.h>
#include <stdlib.h>
#include "cheat_vm.c"

enum { PAGE = 0x1000, SIZE = 0x100, EDGE = 0x80 };
static uint8_t space[8 * PAGE] __attribute__((aligned(PAGE)));
static uint8_t start[4][SIZE];
static uint8_t *const region_at[4] = {space + PAGE - EDGE, space + 3 * PAGE, space + 5 * PAGE, space + 7 * PAGE};
static int opened, sealed = 1, wrong;

const RtGuestLayout *mem_layout(void) {
    static RtGuestLayout l;
    l.heap.base = (uintptr_t)region_at[1], l.alias.base = (uintptr_t)region_at[2], l.aslr.base = (uintptr_t)region_at[3];
    return &l;
}
uint32_t mem_query(uint64_t a, RtMemoryInfo *out) {
    memset(out, 0, sizeof *out);
    for (int i = 1; i < 4; i++) {
        uint64_t base = (uintptr_t)region_at[i];
        if (a - base < SIZE) return out->base = base, out->size = SIZE, out->state = 1, out->perm = i == 2 ? 1 : 3, 0u;
    }
    out->base = a, out->size = 1ull << 40;   // nothing is there
    return 0;
}
int plat_mem_state(uint64_t addr, uint64_t limit, uint64_t *end) {
    uint64_t edge = (uintptr_t)space + PAGE;
    *end = addr < edge ? edge : limit;
    return addr >= edge && sealed ? PLAT_PROT_READ : PLAT_PROT_RW;
}
int plat_mem_protect(uint64_t addr, uint64_t n, int prot) {
    if (addr != (uintptr_t)space + PAGE || n != PAGE || (prot == PLAT_PROT_RW) != sealed) wrong = 1;
    if (prot == PLAT_PROT_RW) opened++;
    sealed = prot != PLAT_PROT_RW;
    return 1;
}

static void hex(const void *p, size_t n) {
    for (size_t i = 0; i < n; i++) printf("%02x", ((const uint8_t *)p)[i]);
    putchar(' ');
}

int main(void) {
    static uint32_t w[1 << 16];
    char what;
    unsigned long long buttons;
    int n;
    cheat_vm_main((uintptr_t)region_at[0], SIZE);
    for (int i = 0; i < 4; i++) printf("%llx ", (unsigned long long)(uintptr_t)region_at[i]);
    puts(""), fflush(stdout);
    while (scanf(" %c %llx %d", &what, &buttons, &n) == 3) {
        for (int i = 0; i < n; i++)
            if (scanf("%x", &w[i]) != 1) return 1;
        if (what == 'm') {           // the memory every run begins with, and the static registers that can be loaded
            for (int i = 0; i < n; i++) i < 4 * SIZE ? (void)(start[i / SIZE][i % SIZE] = (uint8_t)w[i])
                                                     : (void)(static_reg[i - 4 * SIZE] = w[i]);
            memset(static_reg + 128, 0, sizeof *static_reg * 128);
        } else if (what == 'l') {    // first words: length and complaint of each
            for (int i = 0; i < n; i++) {
                uint32_t one[4] = {w[i]};
                char why[160] = "";
                int no = cheat_vm_refuses(one, why, sizeof why);
                printf("%d%s%s%s", cheat_vm_length(one, 4), no ? " " : "", why, i < n - 1 ? "|" : "");
            }
            puts("");
        } else {                     // a cheat: the length of each instruction, then what it leaves behind
            opened = wrong = 0;
            for (int i = 0; i < 4; i++) memcpy(region_at[i], start[i], SIZE);
            for (int i = 0, len = 1; i < n && len; i += len) printf("%s%d", i ? "," : "", len = cheat_vm_length(w + i, n - i));
            putchar(' ');
            cheat_vm_run(w, n, buttons);
            printf("%d ", wrong || !sealed ? -1 : opened);
            for (int i = 0; i < 4; i++) hex(region_at[i], SIZE);
            hex(static_reg + 128, sizeof *static_reg * 128);
            puts("");
        }
        fflush(stdout);
    }
    return 0;
}
'''


class Failed(Exception):
    pass


def need(true, message):
    if not true:
        raise Failed(message)


# ---------------------------------------------------------------- what instructions mean

class End(Exception):
    """The cheat ends here."""


class State:
    def __init__(self, bases, memory, statics, held):
        self.bases, self.memory = bases, [bytearray(m) for m in memory]
        self.r, self.saved, self.statics, self.held, self.opened = [0] * 16, [0] * 16, statics, held, 0

    def place(self, at, width):
        at &= U64
        for i, base in enumerate(self.bases):
            if base <= at and at + width <= base + SIZE:
                return i, at - base
        return None

    def read(self, at, width):
        if not (found := self.place(at, width)):
            return None
        i, o = found
        return int.from_bytes(self.memory[i][o:o + width], 'little')

    def write(self, at, width, value):
        found = self.place(at, width)
        if not found or found[0] == ALIAS or self.read(at, width) == value % (1 << 8 * width):
            return
        i, o = found
        self.memory[i][o:o + width] = (value % (1 << 8 * width)).to_bytes(width, 'little')
        self.opened += i == MAIN and o + width > EDGE


def compare(a, condition, b):
    return {1: a > b, 2: a >= b, 3: a < b, 4: a <= b, 5: a == b, 6: a != b}.get(condition, False)


def calculate(op, a, b):
    return {0: a + b, 1: a - b, 2: a * b, 3: a << b if b < 64 else 0, 4: a >> b if b < 64 else 0, 5: a & b, 6: a | b, 7: ~a,
            8: a ^ b, 9: a}[op]


class Do:
    """An instruction: its words, and what it does to a State."""

    def __init__(self, first, does, *more):
        self.first, self.does, self.more = first, does, more

    def run(self, s):
        self.does(s)

    def write(self, out):
        out.append((int(self.first, 16) if isinstance(self.first, str) else self.first, *self.more))


class If:
    """end: False for a block that the cheat's end closes."""

    def __init__(self, test, inside, other=None, end=True):
        self.test, self.inside, self.other, self.end = test, inside, other, end

    def run(self, s):
        s.true = False
        self.test.run(s)
        for node in self.inside if s.true else self.other or ():
            node.run(s)

    def write(self, out):
        self.test.write(out)
        for node in self.inside:
            node.write(out)
        if self.other is not None:
            out.append((0x21000000,))
            for node in self.other:
                node.write(out)
        if self.end:
            out.append((0x20000000,))


class Loop:
    def __init__(self, reg, times, body):
        self.reg, self.times, self.body = reg, times, body

    def run(self, s):
        for s.r[self.reg] in range(self.times, 0, -1) if self.times else (0,):
            for node in self.body:
                node.run(s)
        s.r[self.reg] = 0

    def write(self, out):
        out.append((0x30000000 | self.reg << 16, self.times))
        for node in self.body:
            node.write(out)
        out.append((0x31000000 | self.reg << 16,))


# ---------------------------------------------------------------- random cheats

POINTERS, OFFSETS, NUMBERS, LOOPS = range(0, 4), range(4, 8), range(8, 14), (14, 15)   # what registers are used for


REFUSED = 'C4000000', 'FF000000', 'B0000000', 'D0000000', 'C0381100', 'A3000000', 'A8000600', '58002000', 'C0851600'


class Maker:
    def __init__(self, rnd, bases):
        self.rnd, self.bases = rnd, bases

    def offset(self):
        rnd = self.rnd
        return rnd.choice((rnd.randrange(SIZE), rnd.randrange(SIZE), rnd.randrange(EDGE - 8, EDGE + 8), rnd.randrange(SIZE - 8, SIZE + 1)))

    def number(self, bits=64):
        rnd = self.rnd
        return rnd.choice((0, 1, rnd.randrange(16), 0x20000000, 0x2100000020000000, U64, rnd.getrandbits(64), rnd.getrandbits(8))) % (1 << bits)

    def value(self, width):
        """(the number, its words); the machine is to ignore the bits above the width."""
        if width == 8:
            v = self.number()
            return v, (v >> 32, v & 0xFFFFFFFF)
        v = self.number(32)
        return v, (v,)

    def set(self, reg, v):
        def does(s):
            s.r[reg] = v & U64
        v &= U64
        return Do(f'400{reg:X}0000', does, v >> 32, v & 0xFFFFFFFF)

    def begin(self):
        rnd = self.rnd
        out = [self.set(r, self.bases[rnd.randrange(4)] + rnd.randrange(SIZE)) for r in POINTERS]
        out += [self.set(r, rnd.randrange(0x40)) for r in OFFSETS] + [self.set(r, self.number()) for r in NUMBERS]
        return out

    def aim(self, bits, base=0):
        """(instruction that sets a register, the register, an address part of that many bits): together with base a place in
        a region."""
        reg, part = self.rnd.choice(NUMBERS), self.rnd.getrandbits(bits)
        return self.set(reg, self.bases[self.rnd.randrange(4)] + self.offset() - base - part), reg, part

    def some(self):
        return self.rnd.randrange(16)

    def simple(self):
        """One or two instructions."""
        rnd = self.rnd
        return rnd.choice((self.store, self.load, self.fill, self.calc7, self.calc9, self.calc9, self.store_register, self.store_register,
                           self.saved, self.saved, self.static, self.loose))()

    def store(self):
        rnd, width, region = self.rnd, self.rnd.choice(WIDTHS), self.rnd.randrange(4)
        v, more = self.value(width)
        before = []
        if rnd.random() < 0.5:
            aimed, reg, part = self.aim(40, self.bases[region])
            before = [aimed]
        else:
            reg, part = rnd.choice(OFFSETS), self.offset()
        return [*before, Do(f'0{width}{region}{reg:X}00{part >> 32:02X}', lambda s: s.write(s.bases[region] + s.r[reg] + part, width, v),
                            part & 0xFFFFFFFF, *more)]

    def load(self):
        rnd, width = self.rnd, self.rnd.choice(WIDTHS)
        before, own, region = [], rnd.random() < 0.6, rnd.randrange(4)
        if own and rnd.random() < 0.6:
            aimed, reg, part = self.aim(40)
            before = [aimed]
        elif own:
            reg, part = rnd.choice(POINTERS), rnd.randrange(8)
        else:
            reg, part = rnd.choice(NUMBERS), rnd.randrange(SIZE - 8)

        def does(s):
            v = s.read((s.r[reg] if own else s.bases[region]) + part, width)
            if v is None:
                raise End
            s.r[reg] = v
        return [*before, Do(f'5{width}{region}{reg:X}{own:d}0{part >> 32:02X}', does, part & 0xFFFFFFFF)]

    def fill(self):
        rnd, width, reg, step, plus, other = self.rnd, self.rnd.choice(WIDTHS), self.rnd.choice(POINTERS), self.rnd.randrange(2), \
            self.rnd.randrange(2), self.rnd.choice(OFFSETS)
        v = self.number()

        def does(s):
            s.write(s.r[reg] + (s.r[other] if plus else 0), width, v)
            s.r[reg] = s.r[reg] + step * width & U64
        return [Do(f'6{width}0{reg:X}{step}{plus}{other:X}0', does, v >> 32, v & 0xFFFFFFFF)]

    def calc7(self):
        width, reg, op, v = self.rnd.choice(WIDTHS), self.rnd.choice(NUMBERS), self.rnd.randrange(10), self.number(32)

        def does(s):
            s.r[reg] = calculate(op, s.r[reg], v) % (1 << 8 * width)
        return [Do(f'7{width}0{reg:X}{op}000', does, v)]

    def calc9(self):
        width, reg, op, a, b = self.rnd.choice(WIDTHS), self.rnd.choice(NUMBERS), self.rnd.randrange(10), self.some(), self.some()
        fixed = self.rnd.random() < 0.5
        v, more = self.value(width)

        def does(s):
            s.r[reg] = calculate(op, s.r[a], v if fixed else s.r[b]) % (1 << 8 * width)
        return [Do(f'9{width}{op}{reg:X}{a:X}{fixed:d}{0 if fixed else b:X}0', does, *(more if fixed else ()))]

    def store_register(self):
        rnd, width, what, how, step = self.rnd, self.rnd.choice(WIDTHS), self.some(), self.rnd.randrange(6), self.rnd.randrange(2)
        before, part, x, region = [], 0, 0, rnd.randrange(4)
        if how in (0, 1):
            reg, x = rnd.choice(POINTERS), rnd.choice(OFFSETS)
        elif how == 2:
            aimed, reg, part = self.aim(36)
            before = [aimed]
        elif how == 3:
            reg = rnd.choice(OFFSETS)
        elif how == 4:
            reg, part = rnd.choice(OFFSETS), self.offset()
        else:
            aimed, reg, part = self.aim(36, self.bases[region])
            before = [aimed]

        def does(s):
            s.write({0: s.r[reg], 1: s.r[reg] + s.r[x], 2: s.r[reg] + part, 3: s.bases[region] + s.r[reg], 4: s.bases[region] + part,
                     5: s.bases[region] + s.r[reg] + part}[how], width, s.r[what])
            s.r[reg] = s.r[reg] + step * width & U64
        last = x if how < 3 else region
        return [*before, Do(f'A{width}{what:X}{reg:X}{step}{how}{last:X}{part >> 32:X}', does, *((part & 0xFFFFFFFF,) if how in (2, 4, 5) else ()))]

    def saved(self):
        """Registers put away and taken back, one at a time or many."""
        rnd, what = self.rnd, self.rnd.randrange(4)
        if rnd.random() < 0.6:
            to, source = rnd.choice(NUMBERS), rnd.choice(NUMBERS)
            pairs, first = [(to, source)], f'C10{to:X}0{source:X}{what}0'
        else:
            chosen = rnd.sample(NUMBERS, rnd.randrange(1, 6))
            pairs, first = [(k, k) for k in chosen], f'C2{what}0{sum(1 << k for k in chosen):04X}'

        def does(s):
            for to, source in pairs:
                if what == 0:
                    s.r[to] = s.saved[source]
                elif what == 1:
                    s.saved[to] = s.r[source]
                elif what == 2:
                    s.saved[to] = 0
                else:
                    s.r[to] = 0
        return [Do(first, does)]

    def static(self):
        which, reg = self.rnd.choice((self.rnd.randrange(256), 0x7F, 0x80)), self.rnd.choice(NUMBERS)

        def does(s):
            if which < 0x80:
                s.r[reg] = s.statics[which]
            else:
                s.statics[which] = s.r[reg]
        return [Do(f'C3000{which:02X}{reg:X}', does)]

    def loose(self):
        """A store that nearly always misses, with any register."""
        a, b = self.some(), self.some()
        return [Do(f'A8{a:X}{b:X}0000', lambda s: s.write(s.r[b], 8, s.r[a]))]

    def test(self):
        """([before], a condition)"""
        rnd = self.rnd
        width, condition = rnd.choice(WIDTHS), rnd.choice((*range(1, 7), rnd.choice((0, 7))))
        kind = rnd.randrange(8)
        cut = 1 << 8 * width
        if kind == 0:
            mask = rnd.getrandbits(24) & rnd.getrandbits(24) & rnd.getrandbits(24) & rnd.getrandbits(24) | (1 << 27) * rnd.randrange(2)

            def does(s):
                s.true = s.held & mask == mask
            return [], Do(f'8{mask:07X}', does)
        if kind == 1:
            region, part = rnd.randrange(4), self.offset()
            v, more = self.value(width)

            def does(s):
                there = s.read(s.bases[region] + part, width)
                s.true = there is not None and compare(there, condition, v)
            return [], Do(f'1{width}{region}{condition}00{part >> 32:02X}', does, part & 0xFFFFFFFF, *more)
        a, what, before, part, more = self.some(), kind - 2, [], 0, ()
        x, y = rnd.randrange(4), 0
        if what == 0:
            part = self.offset()
            more = (part,)
        elif what == 1:
            y = rnd.choice(OFFSETS)
        elif what == 2:
            aimed, x, part = self.aim(36)
            before, y, more = [aimed], part >> 32, (part & 0xFFFFFFFF,)
        elif what == 3:
            x, y = rnd.choice(POINTERS), rnd.choice(OFFSETS)
        elif what == 4:
            v, more = self.value(width)
            x = 0
        else:
            x = self.some()
        if rnd.random() < 0.3 and what < 4:        # make them equal, else that is rare
            before = [*before, *self.same(a, what, x, y, part, width)]

        def does(s):
            if what == 4:
                b = v
            elif what == 5:
                b = s.r[x]
            else:
                b = s.read((s.r[x] if what > 1 else s.bases[x]) + (s.r[y] if what in (1, 3) else part), width) or 0
            s.true = compare(s.r[a] % cut, condition, b % cut)
        return before, Do(f'C0{width}{condition}{a:X}{what}{x:X}{y:X}', does, *more)

    def same(self, a, what, x, y, part, width):
        """Stores register a where the condition will look."""
        if what == 1:
            return []
        how, first, last = {0: (4, 0, x), 2: (2, x, 0), 3: (1, x, y)}[what]

        def does(s):
            s.write((s.r[x] if what else s.bases[x]) + (s.r[y] if what == 3 else part), width, s.r[a])
        return [Do(f'A{width}{a:X}{first:X}0{how}{last:X}{part >> 32:X}', does, *(() if what == 3 else (part & 0xFFFFFFFF,)))]

    def body(self, depth, loops=LOOPS):
        rnd, out = self.rnd, []
        for _ in range(rnd.randrange(1, 6)):
            kind = rnd.random()
            if kind < 0.3 and depth:
                before, test = self.test()
                other = self.body(depth - 1, loops) if rnd.random() < 0.5 else [] if rnd.random() < 0.2 else None
                out += [*before, If(test, self.body(depth - 1, loops), other)]
            elif kind < 0.4 and depth and loops:
                out.append(Loop(loops[0], rnd.randrange(5), self.body(depth - 1, loops[1:])))
            elif kind < 0.42 and depth < 3:
                out.append(self.refused())
            else:
                out += self.simple()
        return out

    def refused(self):
        """An instruction the machine does not have ends a cheat; one that does not run is passed over."""
        def does(s):
            raise End
        first = self.rnd.choice(REFUSED)
        node = Do(first, does, *((0x20000000,) if first == '58002000' else ()))
        # a condition opens its block all the same, which is passed over as a whole
        return If(node, self.simple(), self.simple() if self.rnd.random() < 0.5 else None) if first.startswith('C0') else node

    def dump(self):
        return [Do(f'A8{r:X}00430', lambda s, r=r: s.write(s.bases[ASLR] + 8 * r, 8, s.r[r]), 8 * r) for r in range(16)]

    def cheat(self):
        """(tree, words that are a last instruction cut short)"""
        rnd = self.rnd
        tree, rest = self.begin() + self.body(3), self.dump()
        if rnd.random() < 0.15:
            before, test = self.test()
            rest = [*before, If(test, rest, end=False)]
        cut = rnd.choice(((0x04100000,), (0x08100000, 0, 1), (0x400B0000, 1), (0x58000000,), (0xC0851400, 1), (0x99000100,))) if rnd.random() < 0.1 else ()
        return tree + rest, cut


# ---------------------------------------------------------------- the machine

class Machine:
    def __init__(self, folder):
        exe = build(folder, 'cheat', [], HARNESS)
        if os.name == 'nt':
            ctypes.windll.kernel32.SetErrorMode(3)      # a crash ends the program at once, without a report of Windows
        self.program = subprocess.Popen([str(exe)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        self.bases = [int(b, 16) for b in self.program.stdout.readline().split()]

    def ask(self, what, numbers, held=0, answer=True):
        print(what, f'{held:x}', len(numbers), ' '.join(f'{n:x}' for n in numbers), file=self.program.stdin, flush=True)
        if answer:
            line = self.program.stdout.readline()
            need(line, f'the machine ended with exit code {self.program.poll()} at {" ".join(f"{n:08X}" for n in numbers[:300])}')
            return line.rstrip('\n')


def play(machine, memory, statics, held, tree, cut=()):
    """Runs a cheat both ways: (what is wrong, "" for nothing, and the State)."""
    s, out = State(machine.bases, memory, list(statics), held), []
    s.early = False
    try:
        for node in tree:
            node.run(s)
    except End:
        s.early = True
    for node in tree:
        node.write(out)
    flat = [w for ins in out for w in ins] + list(cut)
    machine.ask('m', [*(b for m in memory for b in m), *statics[:128]], answer=False)
    lengths, opens, *got = machine.ask('r', flat, held).split()
    if lengths != ','.join(str(len(ins)) for ins in out) + (',0' if cut else ''):
        return f'lengths {lengths}', s
    for name, mine, its in zip(('main', 'the heap', 'the alias region', 'the registers', 'the static registers'),
                               [*s.memory, b''.join(v.to_bytes(8, 'little') for v in s.statics[128:])], got, strict=True):
        its = bytes.fromhex(its)
        if mine != its:
            return f'{name} differs at {[hex(i) for i in range(len(mine)) if mine[i] != its[i]][:9]}', s
    if int(opens) != s.opened:
        return f'the sealed page is opened {opens} times, not {s.opened}', s
    # the tool measures them alike, and finds them to be of data, if it can run each of them
    c = cheats.Cheat('c', False, 1)
    c.words = flat
    cheats.classify(NoCode, c)
    if c.kind != ('unsupported' if cut or any(f'{ins[0]:08X}' in REFUSED for ins in out) else 'data'):
        return f'tools/cheats.py finds it {c.kind}, {c.note}', s
    if not cut and [tuple(w) for _, w in cheats.ops(flat)] != out:
        return 'tools/cheats.py cuts it differently', s
    return '', s


def smaller(tree):
    """Trees with a part less."""
    for i, node in enumerate(tree):
        yield tree[:i] + tree[i + 1:]
        for name in ('inside', 'other', 'body'):
            if part := getattr(node, name, None):
                for less in smaller(part):
                    new = copy.copy(node)
                    setattr(new, name, less)
                    yield [*tree[:i], new, *tree[i + 1:]]


def check_cheats(machine, n, seed):
    """Random cheats leave the same behind as the meaning of their instructions."""
    rnd = random.Random(seed)
    memory = [rnd.randbytes(SIZE) for _ in range(4)]
    statics = [rnd.getrandbits(32) for _ in range(128)] + [0] * 128
    early = opened = 0
    for case in range(n):
        rnd = random.Random(f'{seed} {case}')
        tree, cut = Maker(rnd, machine.bases).cheat()
        held = rnd.getrandbits(28) | rnd.getrandbits(28)
        wrong, s = play(machine, memory, statics, held, tree, cut)
        if wrong:
            try:            # say it with as few instructions as show it
                while shorter := next((t for t in smaller(tree) if play(machine, memory, statics, held, t)[0]), None):
                    tree = shorter
                wrong = play(machine, memory, statics, held, tree)[0] or wrong
            except (End, Failed):
                pass
            out = []
            for node in tree:
                node.write(out)
            raise Failed(f'cheat {case} of seed {seed}: {wrong}:\n' + '\n'.join(' '.join(f'{w:08X}' for w in ins) for ins in out))
        early += s.early
        opened += s.opened
    need(n / 20 < early < n * 0.6 and opened > n / 10, f'too one-sided: {early} end early, {opened} pages opened')
    # one that never comes to its end is stopped, and only then
    for times, done in (1 << 18, True), (1 << 20, False):
        at = SIZE - 8
        flat = [0x300E0000, times, 0x78080000, 1, 0x310E0000, 0x04100000, at, 0x55AA55AA]
        heap = bytes.fromhex(machine.ask('r', flat).split()[3])
        need((heap[at:at + 4] == b'\xaa\x55\xaa\x55') == done, f'a loop of {times} rounds {"does not end" if done else "is not stopped"}')
    return f'{n} cheats, {early} of them ended early, {opened} pages opened'


class NoCode:
    """A game without instructions, so that no store changes one."""
    @staticmethod
    def in_code(_):
        return False


def check_words(machine, n):
    """Both know the same instructions."""
    rnd = random.Random(3)
    firsts = [rnd.getrandbits(32) for _ in range(n)] + [int(f'C0{rnd.getrandbits(24):06X}', 16) for _ in range(n // 2)] + \
        [int(f'{rnd.choice("5679A")}{rnd.choice("1248")}{rnd.getrandbits(24):06X}', 16) for _ in range(n // 2)]
    answers = machine.ask('l', firsts[:1 << 16]).split('|')
    taken = 0
    for w, answer in zip(firsts[:1 << 16], answers, strict=True):
        length, _, why = answer.partition(' ')
        (kind, ins), *_ = cheats.ops([w, *[0x20000000] * 3])      # what follows: ends of blocks
        tool = cheats.vm_ok((kind, ins))
        need(bool(why) == bool(tool) and ('width' in why) == ('width' in (tool or '')), f'{w:08X}: the machine says {why!r}, tools/cheats.py {tool!r}')
        need(why or int(length) == len(ins), f'{w:08X} has {length} words in the machine, {len(ins)} in tools/cheats.py')
        taken += not why
    need(len(answers) / 5 < taken < len(answers) * 0.9, f'too one-sided: {taken} of {len(answers)} are taken')
    return f'{len(answers)} first words, {taken} of them known'


# ---------------------------------------------------------------- cheats that change instructions

def fnv(text):
    h = 0x811C9DC5
    for b in text.encode():
        h = (h ^ b) * 0x01000193 % (1 << 32)
    return f'{h:08X}'


def check_patches():
    """A file of cheats for a made-up game: what kind each is, and the patch lines."""
    NOP, MOV, MUL, SUBS, STR, STRW = 0xD503201F, 0x52800020, 0x1B017C00, 0x71000400, 0xB9000022, 0xB9000820
    code = [branch(0, 8), 0, MOV, MUL, SUBS, STR, 0x34000040, MOV | 5, 0xD63F0000, RET]      # cbz w0, +8 at 18; blr x0 at 20
    size, cave = 4 * len(code), 4 * len(code) + 8
    made = Made(words(*code, *[0] * 40), rodata=b'rodata')

    def w4(at, value):
        return f'04000000 {at:08X} {value:08X}'

    def patched(at, *new):
        return [(at, code[at // 4], *new)]
    file = [  # name, words, kind, what the note says or the buttons, sites
        ('One word', w4(0xC, NOP), 'code', '', patched(0xC, NOP)),
        ('Two words', f'08000000 00000008 {NOP:08X} {MOV | 1:08X}', 'code', '', patched(8, MOV | 1) + patched(0xC, NOP)),
        ('One word', w4(0xC, MOV), 'code', '', patched(0xC, MOV)),                       # a second one of the name
        ('One is as it was', f'{w4(8, MOV)} {w4(0xC, NOP)}', 'code', '', patched(0xC, NOP)),
        ('{Always}', w4(0xC, NOP), 'master', '', patched(0xC, NOP)),
        ('Back', f'{w4(8, MOV)} {w4(0xC, MUL)}', 'restore', '', []),
        ('Title', '', 'heading', '', []), ('Title with an end', '20000000', 'heading', '', []),
        ('Number', '04100000 00000010 00000001', 'data', '', []), ('Behind the code', w4(made.data, 1), 'data', '', []),
        ('Code and a number', f'{w4(0xC, NOP)} 04100000 00000010 00000001', 'unsupported', 'mixes', []),
        ('Unknown', '04100000 00000010 00000001 C4000000', 'unsupported', 'C4000000', []), ('Cut short', '04000000 00000008', 'unsupported', 'cut short', []),
        ('Half a word', '02000000 00000008 00001234', 'unsupported', '2-byte write', []), ('Skewed', w4(0xA, NOP), 'unsupported', '4-byte write', []),
        ('While held', f'80000300 {w4(0xC, NOP)} 21000000 {w4(0xC, MUL)} 20000000', 'key', 0x300, patched(0xC, NOP)),
        ('While held, other words', f'80000300 {w4(0xC, NOP)} 21000000 {w4(0xC, MOV)} 20000000', 'unsupported', 'mixes', []),
        ('While held, another place', f'80000300 {w4(0xC, NOP)} 21000000 {w4(8, MOV)} 20000000', 'unsupported', 'mixes', []),
        ('While held, no end', f'80000300 {w4(0xC, NOP)} 21000000 {w4(0xC, MUL)}', 'unsupported', 'mixes', []),
        ('Jump to new code', f'{w4(0xC, branch(0xC, cave))} {w4(cave, MUL)} {w4(cave + 4, MOV)} {w4(cave + 8, branch(cave + 8, 0x10))}', 'code', '',
         patched(0xC, MUL, MOV)),
        ('Call of new code', f'{w4(0xC, branch(0xC, cave, True))} {w4(cave, MUL)} {w4(cave + 4, RET)}', 'code', '', patched(0xC, MUL)),
        ('Call of nothing', f'{w4(0xC, branch(0xC, cave, True))} {w4(cave, RET)}', 'code', '', patched(0xC, NOP)),
        ('Store unless 0', f'{w4(0xC, branch(0xC, cave, True))} {w4(cave, 0x34000042)} {w4(cave + 4, STR)} {w4(cave + 8, RET)}', 'code', '', patched(0xC, STR)),
        ('Store of another', f'{w4(0xC, branch(0xC, cave, True))} {w4(cave, 0x34000042)} {w4(cave + 4, STRW)} {w4(cave + 8, RET)}', 'unsupported', 'pc-relative', []),
        ('New code without its end', f'{w4(0xC, branch(0xC, cave))} {w4(cave, MUL)}', 'unsupported', 'does not write', []),
        ('New code with an address', f'{w4(0xC, branch(0xC, cave, True))} {w4(cave, 0x10000000)} {w4(cave + 4, RET)}', 'unsupported', 'pc-relative', []),
        ('Too much new code', w4(0xC, branch(0xC, cave)) + ''.join(f' {w4(cave + 4 * i, MUL)}' for i in range(30)), 'unsupported', 'does not write', []),
        ('A count left out', w4(0x10, NOP), 'code', '', patched(0x10, 0x71000000)),
        ('Other flags', w4(0xC, SUBS), 'unsupported', 'flags', []), ('No flags', w4(0x10, MOV), 'unsupported', 'flags', []),
        ('A register call', w4(0x20, NOP), 'unsupported', 'cannot replace', []), ('Into a register', w4(0xC, 0xD61F0000), 'unsupported', 'gets a', []),
        ('Early return', w4(8, RET), 'code', '', patched(8, RET)),
        ('New code that returns', f'{w4(8, branch(8, cave))} {w4(cave, RET)} {w4(cave + 4, branch(cave + 4, 0xC))}', 'unsupported', 'pc-relative', [])]
    with tempfile.TemporaryDirectory() as d:
        d = Path(d)
        (d / 'exefs').mkdir()
        (d / 'exefs/main').write_bytes(made.file)
        for mod, rows in (('A mod', file), ('Another', file[:1])):
            (d / 'mods' / mod / 'cheats').mkdir(parents=True)
            text = '﻿a line before the first\r\n' + '\r\n'.join(
                f'{name if name[0] == "{" else f"[{name}]"}\r\n  {content.lower()} // why' for name, content, *_ in rows)
            (d / 'mods' / mod / 'cheats/0123456789abcdef.txt').write_text(text, encoding='utf-8', newline='')
        (d / 'mods/Another/cheats/FEDCBA9876543210.txt').write_text('[Other game]\n' + w4(8, NOP))
        (d / 'table').write_text('set own T 0\n')
        said = io.StringIO()
        said.reconfigure = lambda **_: None
        with contextlib.redirect_stdout(said), mock.patch.object(sys, 'argv', ['x', '--exefs', str(d / 'exefs'), '--mods', str(d / 'mods'), '--patches', str(d / 'table'),
                                                                               '--out', str(d / 'out'), '--status', str(d / 'new/status')]):
            cheats.main()
        status = [line.split('\t') for line in (d / 'new/status').read_text(encoding='utf-8').splitlines()]
        table = (d / 'out').read_text(encoding='utf-8')
    rows, seen = [('A mod', *row) for row in file] + [('Another', *file[0])], {}
    need(len(status) == len(rows), f'{len(status)} cheats, not {len(rows)}')
    sites = 0
    for (mod, name, content, kind, extra, lines), got in zip(rows, status):
        bare = name.strip('{}')
        seen[mod, bare] = times = seen.get((mod, bare), 0) + 1
        key = fnv(f'{mod}/{bare}' + (f'#{times}' if times > 1 else ''))
        need(got[:3] == [key, fnv(content), kind], f'{name}: {got}, not {key} {fnv(content)} {kind}')
        need(got[3] == (f'{extra:X}' if kind == 'key' else '0') and (kind == 'key' or extra in got[4]) and (kind == 'unsupported') == bool(got[4]),
             f'{name}: buttons and note {got[3:]}, not {extra}')
        need((f'\nset cheat_{key.lower()} TOTK_CHEAT_{key} {int(kind == "master")} ' in table) == bool(lines), f'{name}: its set')
        for at, *ws in lines:
            line = f'\nsite cheat_{key.lower()} main {at:x} ' + ' '.join(f'{w:08x}' for w in ws) + '\n'
            need(line in table, f'{name}: the table has no {line.strip()}')
        sites += len(lines)
    need(table.startswith('set own T 0\n') and table.count('\nsite ') == sites, 'lines too many, or the table so far is lost')
    return f'{len(rows)} cheats, {sites} sites'


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--cc')
    ap.add_argument('--cheats', type=int, default=4000)
    ap.add_argument('--seed', type=int, default=1)
    args = ap.parse_args()
    if args.cc:
        os.environ['CC'] = args.cc
    failed = 0
    with scratch('cheats') as folder:
        machine = Machine(folder)
        try:
            for name, check in (('random cheats', lambda: check_cheats(machine, args.cheats, args.seed)),
                                ('first words', lambda: check_words(machine, 20000)), ('patches', check_patches)):
                try:
                    print(f'{name}: ok, {check()}', flush=True)
                except Failed as e:
                    failed += 1
                    print(f'{name}: FAILED: {str(e)[:3000]}', flush=True)
        finally:
            machine.program.kill()
            machine.program.wait()
    return int(failed > 0)


if __name__ == '__main__':
    sys.exit(main())
