"""Exclusive, ordered and atomic accesses against Unicorn: every operation in every size and ordering.

An exclusive store depends on the load before it, so these run as short sequences, all behind a CLREX:
- a load and a store of the same address, which has to work, and after that a second store, which has to fail;
- a load, CLREX and a store; a load and a store of the next address; a store alone. These have to fail;
- the same with pairs; the LSE operations, CAS and CASP; LDAR and STLR.
Compares get the value that is in memory in half of the cases. Unicorn runs as the model `max`, as the A57 has no LSE.

Needs no game files. Usage: atomic.py [--cases K] [--seed S] [--jobs J]
"""
import itertools
import sys

import numpy as np
from unicorn import arm64_const as A

from common import scratch
from a64 import NOTHING, dis
from engine import BUF, BUF_MIDDLE, PC, SP, Program, Suite, arguments, compare
from lifter import lift

CODE, SLOT = 0x7220000000, 0x20
CLREX = 0xD5033F5F
OPERATIONS = 'ldadd', 'ldclr', 'ldeor', 'ldset', 'ldsmax', 'ldsmin', 'ldumax', 'ldumin', 'swp'
SMAX, SMIN = OPERATIONS.index('ldsmax'), OPERATIONS.index('ldsmin')


def exclusive(size, load, ordered, n, t, s=NOTHING):
    return size << 30 | 0x08000000 | load << 22 | s << 16 | ordered << 15 | 31 << 10 | n << 5 | t


def exclusive_pair(wide, load, ordered, n, t, t2, s=NOTHING):
    return 0x88200000 | wide << 30 | load << 22 | s << 16 | ordered << 15 | t2 << 10 | n << 5 | t


def ordered_access(size, load, n, t):
    return size << 30 | 0x0880FC00 | load << 22 | 31 << 16 | n << 5 | t


def lse(size, order, operation, n, s, t):
    """order: the bits A and R."""
    return size << 30 | 0x38200000 | order << 22 | s << 16 | operation << 12 | n << 5 | t


def cas(size, order, n, s, t):
    return size << 30 | 0x08A07C00 | (order >> 1) << 22 | s << 16 | (order & 1) << 15 | n << 5 | t


def casp(wide, order, n, s, t):
    return wide << 30 | 0x08207C00 | (order >> 1) << 22 | s << 16 | (order & 1) << 15 | n << 5 | t


def sequences(rng):
    """(what it is, its words, the bytes of a compare value or 0), twice with different registers."""
    for _ in range(2):
        def take(count, of=30):
            """The base, sometimes SP, and count other registers."""
            base, *rest = rng.permutation(of).tolist()
            return [base if rng.random() < 0.8 else NOTHING, *rest[:count]]

        for size, order in itertools.product(range(4), range(4)):
            for operation in range(len(OPERATIONS)):
                n, s, t = take(2)
                yield 'lse', [lse(size, order, operation, n, s, t)], 0
                yield 'lse', [lse(size, order, operation, n, s, NOTHING)], 0
                yield 'lse', [lse(size, order, operation, n, s, s)], 0
            n, s, t = take(2)
            yield 'cas', [cas(size, order, n, s, t)], 1 << size
            yield 'cas', [cas(size, order, n, NOTHING, t)], 0
        for wide, order in itertools.product((0, 1), range(4)):
            n, s, t = (2 * r for r in rng.permutation(15)[:3].tolist())
            yield 'casp', [casp(wide, order, n if rng.random() < 0.8 else NOTHING, s, t)], 8 << wide
        for size, acquire, release in itertools.product(range(4), (0, 1), (0, 1)):
            n, t, s, u, s2 = take(4)
            load, store = exclusive(size, 1, acquire, n, t), exclusive(size, 0, release, n, u, s)
            yield 'alone', [store], 0
            yield 'taken', [load, store, exclusive(size, 0, release, n, u, s2)], 0
            yield 'cleared', [load, CLREX, store], 0
            if n != NOTHING:
                yield 'elsewhere', [load, step(n), store], 0
        for size, load in itertools.product(range(4), (0, 1)):
            n, t = take(1)
            yield 'ordered', [ordered_access(size, load, n, t)], 0
        for wide, acquire, release in itertools.product((0, 1), (0, 1), (0, 1)):
            n, t, t2, s, u, u2, s2 = take(6)
            load = exclusive_pair(wide, 1, acquire, n, t, t2)
            store = exclusive_pair(wide, 0, release, n, u, u2, s)
            yield 'pair alone', [store], 0
            yield 'pair taken', [load, store, exclusive_pair(wide, 0, release, n, u, u2, s2)], 0
            yield 'pair cleared', [load, CLREX, store], 0
            if n != NOTHING:
                yield 'pair elsewhere', [load, step(n), store], 0


def step(n):
    return 0x91004000 | n << 5 | n     # add xn, xn, #16


class Atomic(Suite):
    name = 'atomic'
    model = A.UC_CPU_ARM64_MAX

    def buffer(self, rng):
        self.first = super().buffer(rng)
        return self.first

    def prepare(self, program, state, pool):
        w, compared = program.words[1], program.data
        n, s = w >> 5 & 31, w >> 16 & 31
        at = BUF_MIDDLE + 16 * int(pool.rng.integers(0, 16))
        state[SP if n == NOTHING else n] = at
        if compared and pool.rng.random() < 0.5:
            value = int.from_bytes(self.first[at - BUF:at - BUF + compared], 'little')
            if program.label.startswith('casp'):
                half = 4 * compared
                state[s], state[s + 1] = value & (1 << half) - 1, value >> half
            else:
                state[s] = value

    def reference(self, bench, program):
        """Unicorn 2.1 compares the bytes, halfwords and words of LDSMAX and LDSMIN as if they had no sign, so these are
        worked out here from the description in the Architecture Reference Manual."""
        w = program.words[1]
        size, operation = 1 << (w >> 30), w >> 12 & 15
        if program.label.split(':')[0] != 'lse' or size == 8 or operation not in (SMAX, SMIN):
            return bench.emulate(program)
        s, n, t = w >> 16 & 31, w >> 5 & 31, w & 31
        state, ones = bench.theirs, (1 << 8 * size) - 1
        at = int(state[SP if n == NOTHING else n]) - BUF
        old = int.from_bytes(self.first[at:at + size], 'little')
        signed = [v - (ones + 1 if v > ones >> 1 else 0) for v in (old, int(state[s]) & ones)]
        new = (max if operation == SMAX else min)(signed) & ones
        bench.mu.mem_write(BUF + at, new.to_bytes(size, 'little'))
        if t != NOTHING:
            state[t] = old
        state[PC] = program.pc + program.size
        return True


def main():
    args = arguments(__doc__, cases=64).parse_args()
    rng = np.random.default_rng(args.seed)
    programs, code = [], []
    for i, (kind, words, compared) in enumerate(sequences(rng)):
        words, pc = [CLREX, *words], CODE + SLOT * i
        body = ' '.join(lift(w, pc + 4 * k).code for k, w in enumerate(words))
        programs.append(Program(f'{kind}: {"; ".join(dis(w) for w in words[1:])}', pc, 4 * len(words), body, tuple(words), data=compared))
        code += words + [0] * (SLOT // 4 - len(words))
    with scratch('atomic-code') as folder:
        file = f'{folder}/code.bin'
        np.array(code, dtype='<u4').tofile(file)
        return compare(Atomic([(CODE, file)]), programs, args)


if __name__ == '__main__':
    sys.exit(main())
