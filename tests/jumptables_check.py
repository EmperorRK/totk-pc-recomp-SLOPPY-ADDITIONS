"""The jump tables recomp/jumptables.py finds in the game's code, against runs of that code in Unicorn.

Nothing here knows what a compiler's jump table looks like. For each computed `br`, ways through the function are taken:
from its first instruction to the last few blocks before the br, and each combination of those. Unicorn runs the code
of a way with unknown memory and arguments, always turning where the way turns. Then the data flow of that run is followed back
from the br: past numbers, arithmetic and tables in the module to the one value that comes from outside, the index. The
rest of the way is run again for every small number in its place, now with the branches that the index alone decides:
a number that would turn elsewhere does not reach the br on this way. The addresses the br gets are its targets.

    missing   a run reached a target that the resolver does not have: the game would jump where the C has no case
    extra     the resolver has a target that no run reached, though the index has bounds on every way. Not counted if
              the runs without the branches on single values (`cmp w8, #3; b.eq` in front of the table) do reach it
    no table  a run found targets where the resolver proves none. Allowed, the runtime looks the address up then
    unchecked the runs do not show bounds, or more than one value decides

These agree: `same`; `as the last blocks say`, where the ways contradict themselves further in front; and `between the two`,
where a comparison with one value in front of the table (`cmp w8, #2; b.eq`) sends that value elsewhere, so that the
resolver rightly leaves out the target its entry has. tests/jumptables_rules_test.py has the rules no table of the game needs.

Also: PLT stubs are no computed br, and a br with a table is one.
The exit code is 1 if anything is missing or extra, or one of these is broken.

Usage: jumptables_check.py [--exefs DIR] [--modules main,sdk,subsdk0] [--samples N] [--jobs J]
"""
import argparse
import bisect
import ctypes
import multiprocessing as mp
import os
import sys
import time
from collections import Counter, deque
from pathlib import Path

import capstone
import numpy as np
import unicorn as uc
from unicorn import arm64_const as A
from unicorn.unicorn_py3.unicorn import uclib

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'recomp'))
import jumptables
from discover import discover
from layout import layout
from module import Module

BLOCKS_BACK, MOST_WAYS, MOST_STEPS = 4, 24, 600
NOWHERE = -1
OUTSIDE, APART = 0x0F00000000, 0x10000   # what unknown pointers point to: a place of its own for each register, of zeros
PAGE = 0x1000
MOST_INDEX = 0x1000
BESIDE = 3                             # numbers tried beyond each end of a range
EACH, STRIDE = 32, 32                  # numbers of a range that are all tried; behind them one of so many, all if that one gets to the br
GAP = 6                                # instructions run along, as two starts take longer
SINGLE = 'b.eq', 'b.ne', 'cbz', 'cbnz', 'tbz', 'tbnz'
MOVES = 'add', 'sub', 'subs', 'adds'
FAR = [255, 256, 0x7FFF, 0x8000, 0xFFFF, 0x10000, 0x7FFFFFFF, 0x80000000, 0xFFFFFF80, 0xFFFFFFFE, 0xFFFFFFFF, (1 << 64) - 1]
CALL_WRITES = frozenset(range(19)) | {30, 'flags'}
COMPARES = {'cmp', 'cmn', 'tst', 'ccmp', 'ccmn'}
XREG = [*range(A.UC_ARM64_REG_X0, A.UC_ARM64_REG_X0 + 29), A.UC_ARM64_REG_X29, A.UC_ARM64_REG_X30]

_md = capstone.Cs(capstone.CS_ARCH_ARM64, capstone.CS_MODE_ARM)
_md.detail = True


class Step:
    """An instruction as the data flow needs it: which general registers and flags it reads and writes."""
    __slots__ = 'at', 'name', 'reads', 'writes', 'base', 'loads', 'numbers', 'size', 'target', 'kind'

    def __init__(self, mod, at):
        ins = next(_md.disasm(mod.image[at - mod.base:at - mod.base + 4], at), None)
        self.at, self.name = at, ins.mnemonic if ins else '?'
        self.reads, self.writes, self.base, self.loads, self.numbers, self.target = set(), set(), set(), False, [], None
        self.size, self.kind = 64, 'plain'
        if ins is None:
            self.kind = 'end'
            return
        name = self.name
        try:
            reads, writes = ins.regs_access()
        except capstone.CsError:
            reads, writes = (), ()
        self.reads = {n for n in map(self.register, map(ins.reg_name, reads)) if n is not None}
        self.writes = {n for n in map(self.register, map(ins.reg_name, writes)) if n is not None}
        operands = ins.operands
        for op in operands:
            if op.type == capstone.arm64.ARM64_OP_MEM:
                for r in (op.mem.base, op.mem.index):
                    n = self.register(ins.reg_name(r)) if r else None
                    if n is not None:
                        self.base.add(n)
            elif op.type == capstone.arm64.ARM64_OP_IMM:
                self.numbers.append(op.imm << (op.shift.value if op.shift.type else 0))
        if name in COMPARES:       # capstone calls their first operand written
            self.reads |= {n for op in operands if op.type == capstone.arm64.ARM64_OP_REG
                           for n in [self.register(ins.reg_name(op.reg))] if n is not None}
            self.writes = {'flags'}
        if name in ('ccmp', 'ccmn', 'csel', 'csinc', 'csinv', 'csneg', 'cset', 'csetm', 'cinc', 'cinv', 'cneg'):
            self.reads.add('flags')
        self.loads = name.startswith('ld') and bool(self.base)
        self.size = {'ldrb': 8, 'ldurb': 8, 'ldrh': 16, 'ldurh': 16}.get(name, 32 if operands and ins.reg_name(operands[0].reg or 0) and ins.reg_name(operands[0].reg)[0] == 'w' else 64)
        if name in ('bl', 'blr'):
            self.kind, self.writes = 'call', set(CALL_WRITES)
        elif name in ('svc', 'brk', 'hlt', 'udf'):
            self.kind = 'end' if name != 'svc' else 'call'
        elif name in ('ret', 'br') or name.startswith(('ret', 'bra')):
            self.kind = 'end'
        elif name == 'b':
            self.kind, self.target = 'jump', operands[-1].imm
        elif name.startswith('b.') or name in ('cbz', 'cbnz', 'tbz', 'tbnz'):
            self.kind, self.target = 'turn', operands[-1].imm
            self.writes = set()
            if name.startswith('b.'):
                self.reads = {'flags'}

    @staticmethod
    def register(name):
        """0 to 30 for a general register, 31 for SP, 'flags', or None."""
        if not name or name in ('xzr', 'wzr'):
            return None
        if name in ('fp', 'lr', 'sp', 'wsp', 'nzcv'):
            return {'fp': 29, 'lr': 30, 'sp': 31, 'wsp': 31, 'nzcv': 'flags'}[name]
        return int(name[1:]) if name[0] in 'xw' and name[1:].isdigit() else None


class Function:
    """The blocks of one function and the ways through them. tables: the resolver's, for the ways that pass another br."""

    def __init__(self, mod, entry, end, tables):
        self.mod, self.entry, self.end = mod, entry, end
        self.steps = {a: Step(mod, a) for a in range(entry, end, 4)}
        starts = {entry}
        for a, s in self.steps.items():
            if s.kind in ('turn', 'jump'):
                starts.add(s.target)
            if s.kind in ('turn', 'jump', 'end'):
                starts.add(a + 4)
        self.tables = {br: [t for t in targets if entry <= t < end] for br, targets in tables.items() if targets}
        starts.update(t for targets in self.tables.values() for t in targets)
        self.starts = sorted(a for a in starts if entry <= a < end)
        self.last = {a: b - 4 for a, b in zip(self.starts, [*self.starts[1:], end])}
        self.after = {a: self._after(a) for a in self.starts}
        self.before = {a: [] for a in self.starts}
        for a in self.starts:
            for b in self.after[a]:
                self.before[b].append(a)
        # the nearest way from the entry
        self.parent, queue = {entry: None}, deque([entry])
        while queue:
            a = queue.popleft()
            for b in self.after[a]:
                if b not in self.parent:
                    self.parent[b] = a
                    queue.append(b)

    def _after(self, a):
        s, out = self.steps[self.last[a]], []
        if s.kind in ('turn', 'jump'):
            out.append(s.target)
        if s.kind in ('plain', 'call', 'turn'):
            out.append(s.at + 4)
        out += self.tables.get(s.at, [])
        return list(dict.fromkeys(b for b in out if self.entry <= b < self.end))

    def block(self, a):
        return self.starts[bisect.bisect_right(self.starts, a) - 1]

    def ways(self, br):
        """([(the blocks of a way, how many of them are its last ones)], whether these are all combinations of last blocks). A
        way begins at the function's first block, unless nothing leads from there."""
        ends, queue, complete = [], deque([[self.block(br)]]), True
        while queue:
            way = queue.popleft()
            earlier = [b for b in self.before[way[0]] if b not in way]
            if len(way) > BLOCKS_BACK or not earlier or way[0] == self.entry:
                ends.append(way)
            else:
                queue.extend([b, *way] for b in earlier)
            if len(ends) + len(queue) > 4 * MOST_WAYS:
                complete = False
                break
        out = []
        for way in ends[:MOST_WAYS]:
            a = self.parent.get(way[0])
            front = []
            while a is not None:
                front.append(a)
                a = self.parent[a]
            out.append((front[::-1] + way, len(way)))
        return out, complete and len(ends) <= MOST_WAYS


class Runner:
    """Unicorn with the module, and unknown memory everywhere else."""

    def __init__(self, mod, memory):
        """memory: the module's image, in whole pages."""
        self.mod = mod
        self.mu = mu = uc.Uc(uc.UC_ARCH_ARM64, uc.UC_MODE_ARM)
        mu.mem_map_ptr(mod.base, len(memory), uc.UC_PROT_READ | uc.UC_PROT_EXEC, memory.ctypes.data)
        mu.reg_write(A.UC_ARM64_REG_CPACR_EL1, 3 << 20)
        mu.mem_map(OUTSIDE - APART, 34 * APART)
        mu.mem_map(0, APART)                # and what the zeros point to
        self.end = None
        self.value, self.all = ctypes.c_uint64(), (ctypes.c_uint64 * 32)()
        at = ctypes.addressof(self.all)
        self.batch = (mu._uch, (ctypes.c_int * 32)(*XREG, A.UC_ARM64_REG_SP), (ctypes.c_void_p * 32)(*range(at, at + 256, 8)), 32)

    def is_address(self, value):
        return 0 <= value - self.mod.base < len(self.mod.image)

    def is_constant(self, address):
        """It is in .text or .rodata."""
        return 0 <= address - self.mod.base < self.mod.nso.data[0]

    def get(self, n):
        uclib.uc_reg_read(self.mu._uch, XREG[n], ctypes.byref(self.value))
        return self.value.value

    def set(self, n, value):
        self.value.value = value
        uclib.uc_reg_write(self.mu._uch, XREG[n], ctypes.byref(self.value))

    def unknown(self, registers):
        for n in registers:
            if n != 'flags':
                self.set(n, OUTSIDE + APART * n)

    def one(self, step):
        """Runs an instruction. If it cannot run, what it would have loaded stays unknown."""
        self.start(step.at, step.at + 4)
        if self.error:
            self.unknown(step.writes)

    def start(self, at, to):
        if to != self.end:            # Unicorn looks at the end when it translates, so what it has translated for another one would run on
            self.mu.ctl_flush_tb()
            self.end = to
        self.error = uclib.uc_emu_start(self.mu._uch, ctypes.c_uint64(at), ctypes.c_uint64(to), ctypes.c_uint64(0), ctypes.c_size_t(0))

    def turns(self, step):
        """Whether a conditional branch is taken."""
        name, w = step.name, self.mod.word(step.at)
        if name.startswith('b.'):
            uclib.uc_reg_read(self.mu._uch, A.UC_ARM64_REG_NZCV, ctypes.byref(self.value))
            flags = self.value.value >> 28
            n, z, c, v = (flags >> k & 1 for k in (3, 2, 1, 0))
            holds = (z, c, n, v, c and not z, n == v, n == v and not z, True)[w >> 1 & 7]
            return bool(holds) != bool(w & 1 and w & 15 != 15)
        value = self.get(w & 31) if w & 31 != 31 else 0
        if name in ('tbz', 'tbnz'):
            return value >> (w >> 31 << 5 | w >> 19 & 31) & 1 == (name == 'tbnz')
        return (value & (0xFFFFFFFFFFFFFFFF if w >> 31 else 0xFFFFFFFF) == 0) == (name == 'cbz')

    def pc(self):
        uclib.uc_reg_read(self.mu._uch, A.UC_ARM64_REG_PC, ctypes.byref(self.value))
        return self.value.value


class Way:
    """One way to a br: the instructions in order, run once."""

    def __init__(self, function, blocks, br, runner, known):
        self.r, self.known = runner, known      # known: {what takes part: enumerate()} of the br's other ways
        self.goes_to, = function.steps[br].reads
        self.starts = []            # where each block begins in
        self.trace = []             # [(Step, where the way goes next, or None behind the br)]
        for a, b in zip(blocks, [*blocks[1:], None]):
            last = function.last[a]
            self.starts.append(len(self.trace))
            for at in range(a, (br if b is None else last) + 4, 4):
                self.trace.append((function.steps[at], b if at == last else at + 4))
        self.trace[-1] = self.trace[-1][0], None

    def solve(self, near, only_near=False):
        """(targets, targets if the last blocks alone counted, whether the index has bounds). near: how many blocks of the
        way are its last ones; only_near: from the last comparison, if that is enough."""
        trace, r, end = self.trace, self.r, len(self.trace) - 1
        if len(trace) > MOST_STEPS:
            return set(), set(), False
        # Where the runs may begin: in front of each of the last blocks, and at the last comparison
        cuts = self.starts[-near:]
        cuts += [i for i in range(cuts[-1] - 1, cuts[0], -1) if 'flags' in trace[i][0].writes and trace[i][0].kind == 'plain'][:1]
        constant = dict.fromkeys(cuts, ())
        self.fresh()
        against = []               # branches that would turn elsewhere, with unknown values or without
        self.table_reads, self.moves = set(), {}           # moves: {step: numbers it adds}
        for i, (step, onward) in enumerate(trace[:-1]):
            if i in constant:
                constant[i] = {n for n in range(31) if r.is_constant(r.get(n))}
            if step.kind == 'turn' and r.turns(step) != (onward == step.target):
                against.append(i)
            if step.kind == 'call':
                r.unknown(step.writes)
            elif step.kind == 'plain':
                held = [r.get(n) for n in (step.base if step.loads else step.reads if step.name in MOVES else ()) if n != 31]
                # Whatever the index is, a table read has a base in the constant part of the module.
                if step.loads and any(map(r.is_constant, held)):
                    self.table_reads.add(i)
                elif step.name in MOVES and not any(map(r.is_address, held)):
                    self.moves[i] = [n & 0xFFFFFFFF for n in held if len(held) == 2] + [n for n in step.numbers if abs(n) < 1 << 32]
                r.one(step)
        self.table_at = {trace[i][0].at for i in self.table_reads}
        target = r.get(self.goes_to)
        impossible = any(not self.sources(i, trace[i][0].reads)[0] for i in against)
        origins, used = self.sources(end, trace[end][0].reads)
        if len(origins) == 1 and used & self.table_reads and not only_near and not impossible:
            strict, loose, bounded = self.over_index(origins, used)
            if bounded and strict:
                return strict, loose, True
        # The value comes from several places, or the way contradicts itself (the nearest one may pass another switch on the same
        # value), or it is a number, as a loop's counter at its start. Then what the last blocks say has to do.
        strict = {target} if not origins and used & self.table_reads and not impossible else set()
        for cut in cuts[::-1] if only_near else cuts:
            origins, used = self.sources(end, trace[end][0].reads, cut, constant[cut])
            if len(origins) == 1 and used & self.table_reads:
                _, loose, bounded = self.over_index(origins, used, cut, constant[cut])
                if bounded and loose:
                    return strict, loose | strict, True
        return strict, strict, False

    def fresh(self):
        self.r.unknown(range(31))
        self.r.mu.reg_write(A.UC_ARM64_REG_SP, OUTSIDE + 32 * APART)

    def over_index(self, origins, used, cut=0, constant=()):
        """solve() for the index that origins, a set of one, names."""
        trace, r, end = self.trace, self.r, len(self.trace) - 1
        (first, register), = origins
        # the branches behind the index that nothing else decides
        deciding, self.on_the_way = {}, set()
        for i in range(first + 1, end):
            step = trace[i][0]
            if step.kind == 'turn':
                also, by = self.sources(i, step.reads, cut, constant)
                if also == origins:
                    deciding[i] = {n for k in by for n in trace[k][0].numbers} | set(step.numbers[:-1])
                    self.on_the_way |= by
        # Around zero and every constant the index is moved by, up to the largest one it is compared with
        compared = {n for ns in deciding.values() for n in ns if 0 <= n <= MOST_INDEX}
        moved = {0}
        moved |= {n for i in used | self.on_the_way for n in self.moves.get(i, ())}
        size = trace[first][0].size if first >= 0 and first >= cut else 64
        mask = (1 << size) - 1
        starts, top = {n for c in moved for n in (c, -c)}, max(compared, default=0) + BESIDE
        tries = {n + k for n in starts for k in range(-BESIDE, min(top, EACH))}
        # Where the numbers that get to the br begin and end, a comparison decides, so none is missed between two of these.
        tries |= {n + c + k for n in starts for c in compared for k in range(-BESIDE, BESIDE + 1)}
        if size == 8:
            tries.update(range(256))
        fit = mask if size < 32 else 0xFFFFFFFF
        tries = sorted({n & fit for n in tries} | {n & mask for n in FAR})
        groups = [[n + k & fit for k in range(first_of, min(first_of + STRIDE, top))] for n in starts for first_of in range(EACH, top, STRIDE)]
        # Only what takes part is run, and ways that share it are run once.
        part = sorted(used | self.on_the_way | deciding.keys() | {end})
        part = [i for i in part if i > first]
        key = first >= 0 and trace[first][0].at, register, cut > 0, tuple((trace[i][0].at, i in deciding and trace[i][1]) for i in part)
        if key not in self.known:
            self.snapshot(first, register)
            self.plan = self.pieces(part, deciding)
            self.known[key] = self.enumerate(tries, groups, register, {i for i in deciding if trace[i][0].name in SINGLE})
        strict, loose, reached, tried = self.known[key]
        bounded = bool(reached) and len(reached) < tried and (size < 32 or not reached & {n & mask for n in FAR[2:]})
        return strict, loose, bounded or not reached and bool(loose)

    def enumerate(self, tries, groups, register, single):
        """What the br gets for the numbers tried: with all branches, and without those in single; the numbers it gets there
        with, and how many were tried. groups: more numbers, those of a group only if its first one gets there."""
        strict, loose, reached, tried = set(), set(), set(), set()

        def attempt(n):
            tried.add(n)
            target = self.replay(register, n)
            if target is not None:
                strict.add(target)
                reached.add(n)
            elif single:
                target = self.replay(register, n, single)
            if target is not None:
                loose.add(target)
            return target is not None

        for n in tries:
            attempt(n)
        for group in groups:
            if group[0] in reached or group[0] not in tried and attempt(group[0]):
                for n in group[1:]:
                    if n not in tried:
                        attempt(n)
        return strict - {NOWHERE}, loose - {NOWHERE}, reached, len(tried)

    def pieces(self, part, deciding):
        """[(from, to, None)] to run in a row, and [(address, whether the way takes the branch, its step)] in between."""
        out, end = [], len(self.trace) - 1
        for i in part[:-1]:
            step = self.trace[i][0]
            if i in deciding:
                out.append((step.at, self.trace[i][1] == step.target, i))
            elif out and out[-1][2] is None and 0 < step.at - out[-1][1] <= 4 * GAP and all(
                    self.trace[i - k][0].kind == 'plain' and self.trace[i - k][0].at == step.at - 4 * k
                    for k in range(1, (step.at - out[-1][1]) // 4 + 1)):
                out[-1] = out[-1][0], step.at + 4, None
            elif out and out[-1][2] is None and step.at == out[-1][1]:
                out[-1] = out[-1][0], step.at + 4, None
            else:
                out.append((step.at, step.at + 4, None))
        return out

    def sources(self, i, wanted, cut=0, constant=()):
        """Follows the registers wanted in front of step i back to step cut, where those in constant hold constants. Gives {(step, register) that brings a value from outside} and
        the steps that take part."""
        wanted, origins, used = set(wanted) - {31}, set(), set()
        for k in range(i - 1, cut - 1, -1):
            step = self.trace[k][0]
            hit = wanted & step.writes
            if not hit:
                continue
            wanted -= hit
            if step.kind == 'call' or step.loads and k not in self.table_reads and hit - step.base:
                origins.update((k, n) for n in hit)
            elif step.loads and k in self.table_reads:
                used.add(k)
                wanted |= step.base - {31}
            else:
                used.add(k)
                wanted |= step.reads - {31}
        origins.update((cut - 1, n) for n in wanted.difference(constant))
        return origins, used

    def snapshot(self, first, register):
        """Runs the way up to the index and keeps the registers."""
        r = self.r
        self.fresh()
        for step, _ in self.trace[:first + 1]:
            if step.kind == 'call':
                r.unknown(step.writes)
            elif step.kind == 'plain':
                r.one(step)
        uclib.uc_reg_read_batch(*r.batch)

    def replay(self, register, value, ignored=()):
        """Where the br goes with this index, NOWHERE if it reads far behind the table, or None if one of the
        branches turns elsewhere."""
        r = self.r
        uclib.uc_reg_write_batch(*r.batch)
        r.set(register, value)
        for at, to, branch in self.plan:
            if branch is None:
                while at < to:
                    r.start(at, to)
                    if not r.error:
                        break
                    if r.pc() in self.table_at:
                        return NOWHERE
                    at = r.pc() + 4         # it cannot run: over it
            elif branch not in ignored and r.turns(self.trace[branch][0]) != to:
                return None
        return r.get(self.goes_to)


def plt_stubs(mod):
    """`adrp x16; ldr x17, [x16, #o]; add x16, x16, #o; br x17`: the addresses of the br."""
    w, shapes = mod.words, ((0x9F00001F, 0x90000010), (0xFFC003FF, 0xF9400211), (0xFFC003FF, 0x91000210), (0xFFFFFFFF, 0xD61F0220))
    found = np.logical_and.reduce([w[k:len(w) - 3 + k] & mask == value for k, (mask, value) in enumerate(shapes)])
    return (mod.lo + 4 * (np.flatnonzero(found) + 3)).tolist()


def judge(function, br, ours, runner):
    """(verdict, what the runs reached, what they reached without the branches on single values)"""
    ways, complete = function.ways(br)
    strict, loose, open_way, known = set(), set(), not complete, {}
    for blocks, near in ways:
        some, more, bounded = Way(function, blocks, br, runner, known).solve(near)
        strict |= some
        loose |= more
        open_way |= not bounded
    strict = {t for t in strict if function.entry <= t < function.end and t % 4 == 0} if ours is None else strict
    if ours is None:
        return 'no table' if strict and not open_way else 'none', strict, loose
    if strict - set(ours):
        return 'missing', strict, loose
    if set(ours) - loose:
        # The numbers tried may miss some that a rotation or a mask leads into the table. The last comparison has them all.
        for blocks, near in ways:
            loose |= Way(function, blocks, br, runner, known).solve(near, only_near=True)[1]
    if open_way:
        return 'unchecked', strict, loose
    if set(ours) - loose:
        return 'extra', strict, loose
    return ('same' if set(ours) == strict else 'as the last blocks say' if set(ours) == loose else 'between the two'), strict, loose


_mod = _memory = None


def _open(name, path, base):
    global _mod, _memory
    _mod = Module(name, path, base)
    size = -(-len(_mod.image) // PAGE) * PAGE
    raw = np.zeros(size + PAGE, dtype=np.uint8)
    _memory = raw[-raw.ctypes.data % PAGE:][:size]
    _memory[:len(_mod.image)] = np.frombuffer(_mod.image, np.uint8)


def _functions(job):
    """[(verdict, br, the function, ours, strict)] for each [(entry, end, [br])] of the job."""
    out, runner = [], Runner(_mod, _memory)
    for entry, end, brs in job:
        tables = jumptables.tables(_mod, entry, end)
        function = None
        for br in brs:
            raw = jumptables.table_targets(_mod, br, entry, end)
            ours, computed = jumptables.resolve(_mod, br, entry, end), jumptables.is_computed(_mod, br, entry)
            notes = ['leaves the function'] if raw is not None and ours is None else []
            if ours is not None and not computed:
                notes.append('not computed')
            strict = set()
            if computed or raw is not None:
                function = function or Function(_mod, entry, end, tables)
                verdict, strict, _ = judge(function, br, raw, runner)
                notes.append(verdict if verdict != 'none' else 'computed, no table')
            out.append((notes, br, entry, end, raw, sorted(strict)))
    return out


def show(mod, note, br, entry, end, ours, strict):
    def text(targets):
        return 'none' if targets is None else f'{len(targets)}: ' + ' '.join(f'{t - mod.base:x}' for t in targets[:16])

    print(f'-- {note}: br {mod.name}+{br - mod.base:#x} in [{entry - mod.base:#x}, {end - mod.base:#x})')
    print(f'   resolver {text(ours)}\n   runs     {text(strict)}')
    first = max(entry, br - 40)
    for ins in _md.disasm(mod.image[first - mod.base:br + 4 - mod.base], first):
        print(f'     {ins.address - mod.base:8x}  {ins.mnemonic} {ins.op_str}')


BAD = 'missing', 'extra', 'not computed', 'computed PLT stubs'


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--exefs', type=Path, default=ROOT / 'build/extracted/v121/exefs')
    ap.add_argument('--modules', default='main,sdk,subsdk0')
    ap.add_argument('--samples', type=int, default=3, help='shown of each kind')
    ap.add_argument('--jobs', type=int, default=min(8, os.cpu_count() or 4))
    args = ap.parse_args()
    failed = False
    for name, base, _ in layout(args.exefs):
        if name not in args.modules.split(','):
            continue
        began = time.time()
        mod = Module(name, args.exefs / name, base)
        starts = discover(mod)[0].tolist()
        stubs = plt_stubs(mod)
        brs = (mod.lo + 4 * np.flatnonzero(mod.words & 0xFFFFFC1F == 0xD61F0000)).tolist()
        stats, samples, work = Counter(), {}, {}
        for br in sorted(set(brs) - set(stubs)):
            i = bisect.bisect_right(starts, br) - 1
            work.setdefault((starts[i], starts[i + 1] if i + 1 < len(starts) else mod.hi), []).append(br)
        jobs = [(entry, end, found) for (entry, end), found in work.items()]
        jobs.sort(key=lambda job: len(job[2]) * (job[1] - job[0]), reverse=True)     # the slow ones first
        size = 8
        with mp.Pool(args.jobs, _open, (name, args.exefs / name, base)) as pool:
            for found in pool.imap_unordered(_functions, [jobs[i:i + size] for i in range(0, len(jobs), size)]):
                for notes, *row in found:
                    stats['br'] += 1
                    for note in notes:
                        stats[note] += 1
                        samples.setdefault(note, []).append(row)
        stats['computed PLT stubs'] = sum(jumptables.is_computed(mod, a, a - 12) or jumptables.table_targets(mod, a, a - 12, a + 4) is not None
                                          for a in stubs)
        print(f'{name}: {stats.pop("br")} br in {len(starts)} functions and {len(stubs)} PLT stubs ({time.time() - began:.0f} s)', flush=True)
        for note, n in sorted(stats.items(), key=lambda x: (x[0] not in BAD, x[0])):
            if n:
                print(f'  {n:6} {note}{"   <-- wrong" if note in BAD else ""}')
        failed |= any(stats[n] for n in BAD)
        for note, rows in sorted(samples.items()):
            if note != 'same':
                for row in sorted(rows)[:args.samples if note in BAD else min(args.samples, 1)]:
                    show(mod, note, *row)
    return int(failed)


if __name__ == '__main__':
    sys.exit(main())
