"""Whole functions of the game as recomp/emit.py writes them, against Unicorn on the original code.

What single instructions cannot show is tested here: flags and registers kept in locals, loops, jump tables, and that all
registers are in the Cpu when a call is made. The functions come from the ExeFS modules. They have a condition, stay
within themselves, and hold no exceptions, system or atomic instructions; calls and jump tables are welcome. Functions are
put in groups by what they have (a loop, a call, a table, SIMD, a wait, an FCMP in front of a branch) and taken from every group in turn.

A case starts with pointers into the scratch buffer in x0 to x7 and a stack at its end; the buffer is full of pointers into
itself. It does not count when Unicorn leaves the buffer or the function, or needs more than --steps instructions.
No callee runs: on both sides call number n gives the prepared answer number n, new values in every register a callee
may change. The registers at each call are compared, and at the return x0 to x30, SP, v0 to v31 and the buffer. The flags
are not, as a generated function keeps them to itself.

With --patches, the functions get the entry watches and the wait loops' gates of the patch table (recomp/patches.py).

Usage: func.py [--exefs DIR] [--modules main,sdk,subsdk0] [--functions N] [--cases K] [--seed S] [--jobs J]
               [--patches FILE] [--v-locals K] [--v-trust]
"""
import ctypes
import multiprocessing as mp
import re
import sys
from collections import Counter
from pathlib import Path

import numpy as np
import unicorn as uc
from unicorn import arm64_const as A

from common import ROOT, scratch
from discover import discover
import emit
from engine import BUF, BUF_SIZE, FPCR, SP, STATE, V, X, Program, Suite, aligned, arguments, compare, table
import jumptables
from layout import layout
from module import Module
import patches
import vlocals

HOME = 0x7230000000                             # x30 at the start; nothing is there
POINTERS = BUF + 0x4000, BUF + BUF_SIZE - 0x4000
STACK = BUF + BUF_SIZE - 0x800
SIZES = 6, 600                                  # instructions
MOST_CALLS = 200
CALL, SEEN_V, RETURN, RETURN_V = 50, 34, 68, 20  # struct Call and Return of native.c in words, and where v0 is
AFTER = [r for r in range(32) if not 8 <= r < 16]


# ---------------------------------------------------------------- choosing functions

def groups(mod, starts, spins):
    """{what they have: [index of the function]} for the functions that might do."""
    w = mod.words
    first = (starts - mod.lo) // 4
    last = np.append(first[1:], len(w))

    def has(mask):
        count = np.concatenate([[0], np.cumsum(mask, dtype=np.int64)])
        return count[last] > count[first]

    exception = w & 0xFF000000 == 0xD4000000
    system = (w & 0xFFC00000 == 0xD5000000) & (w & 0xFFFFE000 != 0xD5032000)    # but not hints and barriers
    atomic = (w & 0x3F000000 == 0x08000000) | (w & 0x3F200C00 == 0x38200000)
    condition = (w & 0xFE000000 == 0x54000000) | (w & 0x7C000000 == 0x34000000)
    size = last - first
    fit = (size >= SIZES[0]) & (size <= SIZES[1]) & has(condition) & ~has(exception | system | atomic)
    backward = condition & (w >> 23 & 1 == 1) & (w & 0x7E000000 != 0x36000000) | (w & 0xFE000000 == 0x16000000)
    waits = np.isin(np.arange(len(starts)), np.searchsorted(starts, np.array(list(spins), dtype=np.int64), side='right') - 1)
    features = {'wait': waits, 'table': has(w & 0xFFFFFC1F == 0xD61F0000), 'loop': has(backward),
                'call': has((w & 0xFC000000 == 0x94000000) | (w & 0xFFFFFC1F == 0xD63F0000)),
                'simd': has((w & 0x0E000000 == 0x0E000000) | (w & 0x0E000000 == 0x0C000000))}
    compare = w & 0xFF203C00 == 0x1E202000
    features['fcmp'] = has(np.append(compare[:-1] & (w[1:] & 0xFF000010 == 0x54000000), False))
    key = sum(f.astype(int) << i for i, f in enumerate(features.values()))
    return {tuple(name for i, name in enumerate(features) if k >> i & 1): np.flatnonzero(fit & (key == k))
            for k in np.unique(key[fit]).tolist()}


def suitable(mod, entry, end):
    """Whether control stays inside until a `ret`, as far as the code tells."""
    insns = [mod.lift(a) for a in range(entry, end, 4)]
    if insns[-1].kind not in emit.TERMINATORS or all(i.kind != 'ret' for i in insns):
        return False
    for a, ins in zip(range(entry, end, 4), insns):
        if ins.kind in ('b', 'bcond') and not entry <= ins.target < end or ins.kind == 'trap':
            return False
        if ins.kind == 'br' and not jumptables.resolve(mod, a, entry, end) and not jumptables.is_computed(mod, a, entry):
            return False
    return True


def program(name, emitter, entry, end):
    """The function as a Program, or None if it calls itself. Its callees get names of their own."""
    emitter.refs.clear()
    code = '\n'.join(emitter.versions(entry, end))
    callees = sorted(emitter.refs)
    if entry in callees:
        return None
    names = {emit.fname(a) for a in callees}
    code = re.sub(r'\bf_[0-9a-f]+\b', lambda m: f'stub_{m[0]}' if m[0] in names else m[0], code)
    return Program(f'{name} {emit.fname(entry)} ({(end - entry) // 4} instructions)', entry, end - entry, code, data=callees)


def choose(job):
    """[Program] of one module, and how many have what."""
    name, exefs, base, file, count, seed, table_file, options = job
    mods = layout(exefs)
    patch_table = patches.load(table_file, mods) if table_file else patches.Table()
    mod = Module(name, exefs / name, base)
    file.write_bytes(mod.image)
    starts = np.array(discover(mod)[0], dtype=np.int64)
    spins = patch_table.spins_for(name, base)
    emitter = emit.Emitter(mod, set(starts.tolist()), spins=spins, hooks=patch_table.hooks_for(name, base),
                           hooks_off=patch_table.hooks_off, **options)
    rng = np.random.default_rng([seed, base >> 16 & 0xFFFF])
    waiting = {what: rng.permutation(found).tolist() for what, found in groups(mod, starts, spins).items()}
    out, tally = [], Counter()
    while waiting and len(out) < count:
        for what in list(waiting):
            while waiting[what]:
                i = waiting[what].pop()
                entry, end = int(starts[i]), int(starts[i + 1]) if i + 1 < len(starts) else mod.hi
                made = program(name, emitter, entry, end) if suitable(mod, entry, end) else None
                if made:
                    out.append(made)
                    tally.update(what or ('plain',))
                    break
            else:
                del waiting[what]
    return out[:count], f'{name}: {len(starts)} functions, {len(out[:count])} taken: {dict(tally)}'


# ---------------------------------------------------------------- running them

class Functions(Suite):
    name = 'func'
    flags = pc = False

    def source(self, programs):
        stubs = sorted({a for p in programs for a in p.data})
        return '\n'.join([
            emit.includes(self.v_locals), 'void test_call(Cpu *c, uint64_t target);',
            *(f'static void RT_LIFTED stub_{emit.fname(a)}(CpuB *cb) {{ test_call(rt_cpu(cb), {a:#x}ull); }}' for a in stubs),
            *(p.body for p in programs), table(emit.fname(p.pc) for p in programs)])

    def buffer(self, rng):
        n = BUF_SIZE // 8
        kinds = [rng.integers(*POINTERS, n, dtype=np.uint64) & np.uint64(~7 & (1 << 64) - 1), rng.integers(0, 256, n, dtype=np.uint64),
                 rng.integers(0, 1 << 64, n, dtype=np.uint64)]
        return np.choose(rng.choice(3, n, p=(0.4, 0.3, 0.3)), kinds).tobytes()

    @staticmethod
    def pointers(rng, registers):
        """Makes most of the registers pointers, and some of the others small numbers."""
        for i in range(len(registers)):
            kind = rng.random()
            if kind < 0.7:
                registers[i] = int(rng.integers(*POINTERS)) & ~15
            elif kind < 0.9:
                registers[i] = int(rng.integers(0, 64))

    def prepare(self, program, state, pool):
        self.pointers(pool.rng, state[:8])
        state[30], state[SP] = HOME, STACK - 16 * int(pool.rng.integers(0, 16))

    # Unicorn stops in front of every call and return and looks at every `br`.

    def begin(self, bench):
        self.seen = [aligned(MOST_CALLS * CALL).reshape(-1, CALL) for _ in 'ab']   # the C's calls and Unicorn's
        self.answers = aligned(MOST_CALLS * RETURN).reshape(-1, RETURN)
        rng, rows = bench.pool.rng, np.empty((MOST_CALLS, STATE), dtype=np.uint64)
        bench.pool.fill(rows, X, SP, 32, FPCR, V)
        for row, answer in zip(rows, self.answers):
            answer[:19], answer[19] = row[:19], row[32]
            self.pointers(rng, answer[:8])
            answer[RETURN_V:] = row[V][:2 * len(AFTER)]
        bench.lib.native_calls(*(ctypes.c_void_p(a.ctypes.data) for a in (self.seen[0], self.answers)), MOST_CALLS)
        self.hooks, self.at = [], None

    def watch(self, bench, program):
        """Hooks for the function. They are in place before Unicorn translates it."""
        mu = bench.mu
        for h in self.hooks:
            mu.hook_del(h)
        self.hooks, self.at = [], program.pc
        self.calls_of, self.returns = {}, {}
        for a, w in zip(range(program.pc, program.pc + program.size, 4), bench.words(program.pc, program.size)):
            n = w >> 5 & 31
            if w >> 26 == 0b100101:
                self.calls_of[a] = a + 4 * ((w & 0x3FFFFFF ^ 0x2000000) - 0x2000000), None
            elif w & 0xFFFFFC1F == 0xD63F0000:
                self.calls_of[a] = None, n
            elif w & 0xFFFFFC1F == 0xD65F0000:
                self.returns[a] = n
            elif w & 0xFFFFFC1F != 0xD61F0000:
                continue
            else:
                self.hooks.append(mu.hook_add(uc.UC_HOOK_CODE, self._jump, (program, bench.xreg(n)), a, a))
                continue
            self.hooks.append(mu.hook_add(uc.UC_HOOK_CODE, self._stop, None, a, a))

    def _stop(self, mu, address, size, user):
        self.stopped = address
        mu.emu_stop()

    def _jump(self, mu, address, size, user):
        program, register = user
        if not 0 <= mu.reg_read(register) - program.pc < program.size:
            self.stopped = None
            mu.emu_stop()

    def reference(self, bench, program):
        if self.at != program.pc:
            self.watch(bench, program)
        state, pc = bench.theirs, program.pc
        self.made = 0
        while True:
            bench.put()
            self.stopped = None
            try:
                bench.mu.emu_start(pc, 0, count=self.steps)
            except uc.UcError:
                return False
            bench.result()
            if self.stopped in self.returns:
                return int(state[self.returns[self.stopped]]) == HOME
            if self.stopped is None or self.made == MOST_CALLS:
                return False
            target, register = self.calls_of[self.stopped]
            call, answer = self.seen[1][self.made], self.answers[self.made]
            self.made += 1
            pc = self.stopped + 4
            call[0] = state[register] if target is None else target
            state[30] = pc
            call[1:33] = state[:32]
            call[SEEN_V:] = state[V][:16]
            state[:19], state[32] = answer[:19], answer[19]
            state[V][:16], state[V][32:] = answer[RETURN_V:RETURN_V + 16], answer[RETURN_V + 16:]

    def explain(self, bench, program):
        if bench.made != self.made:
            return [f'{bench.made} calls, not {self.made}']
        for n in range(self.made):
            ours, theirs = self.seen[0][n], self.seen[1][n]
            if ours.tobytes() != theirs.tobytes():
                names = ['its target', *(f'x{i}' for i in range(31)), 'sp', '', *(f'v{i // 2}' for i in range(16))]
                return [f'at call {n + 1} {names[i]} {int(ours[i]):#x}, not {int(theirs[i]):#x}'
                        for i in np.flatnonzero(ours != theirs)[:4].tolist()]
        return []


def main():
    ap = arguments(__doc__, cases=12)
    ap.add_argument('--exefs', type=Path, default=ROOT / 'build/extracted/v121/exefs')
    ap.add_argument('--modules', default='main,sdk,subsdk0')
    ap.add_argument('--functions', type=int, default=600, help='per module')
    ap.add_argument('--steps', type=int, default=200000, help='instructions between two calls')
    ap.add_argument('--patches', type=Path)
    ap.add_argument('--v-locals', type=int, default=vlocals.LOCALS, metavar='K', help='as of recomp/gen.py')
    ap.add_argument('--v-trust', action='store_true', help='as of recomp/gen.py')
    args = ap.parse_args()
    wanted = args.modules.split(',')
    with scratch('func-images') as folder:
        options = {'v_locals': args.v_locals, 'v_trust': args.v_trust}
        jobs = [(name, args.exefs, base, Path(folder) / f'{name}.img', args.functions, args.seed, args.patches, options)
                for name, base, _ in layout(args.exefs) if name in wanted]
        with mp.Pool(min(len(jobs), args.jobs)) as pool:
            chosen = pool.map(choose, jobs, chunksize=1)
        for _, text in chosen:
            print(text, flush=True)
        suite = Functions([(job[2], job[3]) for job in jobs])
        suite.steps, suite.v_locals = args.steps, args.v_locals
        programs = [p for found, _ in chosen for p in found]
        np.random.default_rng(args.seed).shuffle(programs)
        return compare(suite, programs, args)


if __name__ == '__main__':
    sys.exit(main())
