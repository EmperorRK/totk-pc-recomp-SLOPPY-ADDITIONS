"""Differential test of recomp/symexec.py and the evaluation in recomp/jumptables.py against Unicorn.

Runs short sequences of random instructions of every kind in symexec.INSTRUCTIONS but branches and system ones, from random
registers, flags and memory. Where the symbolic state gives a register or the flags a value, Unicorn must have the same.
What symexec leaves unknown is counted, not checked. Needs no game files. Usage: symexec.py [--cases K] [--seed S]
"""
import argparse
import random
import sys
from collections import Counter
from pathlib import Path
from types import SimpleNamespace

import capstone
import unicorn as uc
from unicorn import arm64_const as A

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'recomp'))
import jumptables  # noqa: E402
import symexec  # noqa: E402

CODE, BUF, SIZE = 0x7100000000, 0x7200000000, 0x2000
XREGS = [getattr(A, f'UC_ARM64_REG_X{i}') for i in range(31)]
ROWS = [row for row in symexec.INSTRUCTIONS if row[1] >> 26 & 7 != 5]   # no branches and system instructions


class Memory:
    """What jumptables._compiled asks of a module: the memory at the start, as a file without relocations."""

    def __init__(self, data):
        self.data, self.base = data, BUF
        self.nso = SimpleNamespace(text=(0, SIZE), rodata=(0, 0))

    def read(self, a, n, signed=False):
        return int.from_bytes(self.data[a - BUF:a - BUF + n], 'little', signed=signed)


def random_word(rnd, md):
    """A word that is an instruction."""
    while True:
        mask, value, _ = rnd.choice(ROWS)
        w = rnd.getrandbits(32) & ~mask | value
        for at in 0, 5, 16:   # few registers, so that instructions use each other's results
            if not mask >> at & 31 and rnd.random() < 0.8:
                w = w & ~(31 << at) | rnd.choice((0, 1, 2, 3, 31)) << at
        if next(md.disasm(w.to_bytes(4, 'little'), 0), None):
            return w


def random_access(rnd):
    """A load or store of a general register x1 to x4 at x0 + 0 to 15, some with writeback, so that accesses meet."""
    size, opc = rnd.randrange(4), rnd.randrange(4)
    if opc > (3, 3, 2, 1)[size]:
        opc = 1
    return 0x38000000 | size << 30 | opc << 22 | rnd.randrange(16) << 12 | rnd.choice((0, 0, 0, 1, 3)) << 10 \
        | rnd.randrange(1, 5)


def random_reg(rnd):
    kind = rnd.random()
    if kind < 0.6:
        return BUF + SIZE // 2 + 8 * rnd.randrange(-16, 16)
    return rnd.getrandbits(rnd.choice((4, 8, 16, 31, 32, 64))) if kind < 0.95 else (1 << rnd.choice((31, 32, 63, 64))) - 1


def loads_later(e):
    """e has a load from memory that an earlier instruction changed: the memory at the start does not tell its value."""
    return e[0] == 'load' and e[5] > 0 or any(loads_later(a) for a in e[1])


def value(memory, e, slots, regs):
    """(e's value,), or () if it is unknown. A select takes the operand its condition picks."""
    if loads_later(e):
        return ()
    if e[0] in ('zext', 'low') and e[1][0][0] == 'select':
        return tuple(v & symexec.LOW32 for v in value(memory, e[1][0], slots, regs))
    if e[0] == 'select':
        a, b, record = e[1]
        if record[0] == 'any':
            return ()
        flags = jumptables._compiled_flags(memory, record, slots)(regs)
        if flags.bit_count() > 1:
            return ()
        return value(memory, a if flags & jumptables.HOLDING[e[3]] else b, slots, regs)
    try:
        return jumptables._compiled(memory, e, slots)(regs),
    except jumptables._Unknown:
        return ()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--cases', type=int, default=60000)
    ap.add_argument('--seed', type=int, default=1)
    args = ap.parse_args()
    rnd = random.Random(args.seed)
    md = capstone.Cs(capstone.CS_ARCH_ARM64, capstone.CS_MODE_ARM)
    mu = uc.Uc(uc.UC_ARCH_ARM64, uc.UC_MODE_ARM)
    mu.ctl_set_cpu_model(A.UC_CPU_ARM64_A57)
    mu.mem_map(CODE, 0x1000)
    mu.mem_map(BUF, SIZE)
    mu.reg_write(A.UC_ARM64_REG_CPACR_EL1, 3 << 20)
    slots = {('reg', (), r): r for r in range(33)}
    stats, failures, wrong = Counter(), 0, Counter()
    for case in range(args.cases):
        accesses = rnd.random() < 0.3
        words = [random_access(rnd) if accesses else random_word(rnd, md) for _ in range(rnd.randrange(1, 9))]
        regs = [random_reg(rnd) for _ in range(33)]
        regs[31], regs[32] = 0, BUF + SIZE // 2
        if accesses:
            regs[0] = regs[32]
        data = rnd.randbytes(SIZE)
        nzcv = rnd.getrandbits(4)
        code = CODE + 0x200
        mu.mem_write(code, b''.join(w.to_bytes(4, 'little') for w in words))
        mu.mem_write(BUF, data)
        for reg, v in zip(XREGS, regs):
            mu.reg_write(reg, v)
        mu.reg_write(A.UC_ARM64_REG_SP, regs[32])
        mu.reg_write(A.UC_ARM64_REG_NZCV, nzcv << 28)
        mu.ctl_remove_cache(code, code + 4 * len(words))
        try:
            mu.emu_start(code, code + 4 * len(words))
        except uc.UcError:   # an unallocated word or an address outside the buffer: check what ran before it
            words = words[:(mu.reg_read(A.UC_ARM64_REG_PC) - code) // 4]
        if not words:
            stats['cases stopped at once'] += 1
            continue
        stats['cases run'] += 1
        st = symexec.State()
        for i, w in enumerate(words):
            symexec.effect(w)(st, w, code + 4 * i)
        memory, bad = Memory(data), []
        for r in range(33):
            known = () if r == 31 else value(memory, st.regs[r], slots, regs)
            real = mu.reg_read(A.UC_ARM64_REG_SP if r == 32 else XREGS[min(r, 30)])
            stats['registers known' if known else 'registers unknown'] += r != 31
            if known and known[0] != real:
                bad.append(f'x{r}: {known[0]:#x}, Unicorn {real:#x}: {st.regs[r]}')
        if st.flags is not None and not loads_later(st.flags):
            allowed = jumptables._compiled_flags(memory, st.flags, slots)(regs)
            stats['flags known' if allowed.bit_count() == 1 else 'flags unknown'] += 1
            real = mu.reg_read(A.UC_ARM64_REG_NZCV) >> 28
            if not allowed >> real & 1:
                bad.append(f'flags {allowed:016b}, Unicorn {real:04b}: {st.flags}')
        for w in words:
            stats[symexec.effect(w).__name__] += 1
        if bad:
            failures += 1
            wrong.update({symexec.effect(w).__name__ for w in words})
            if failures <= 5:
                print('; '.join(' '.join((i.mnemonic, i.op_str)) for w in words
                                for i in md.disasm(w.to_bytes(4, 'little'), 0)))
                print('  ' + '\n  '.join(bad[:4]))
    print(', '.join(f'{k} {v}' for k, v in sorted(stats.items())))
    if failures:
        print('instructions in failing cases:', wrong.most_common(6))
    print(f'{failures} failures')
    return failures > 0 or not stats['registers known']


if __name__ == '__main__':
    sys.exit(main())
