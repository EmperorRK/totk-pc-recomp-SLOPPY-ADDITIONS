"""The FP and SIMD part of the translator (recomp/simd_c.py, runtime/simd*.h) against Unicorn.

First every bit pattern of the opcode fields: the 2^19 of FP and SIMD data processing, the 2^19 of FP and SIMD loads and
stores, and CRC32. recomp/lifter.py has to accept exactly the encodings that Unicorn's Cortex-A57 runs. Then one
encoding of each kind, with different registers and once more with its result in one of its sources, and random others up
to --encodings, are compiled and compared on random operands under every kind of FPCR (tests/diff/engine.py). FPSR is
not compared, as the translator does not keep its exception and saturation bits.

Needs no game files. --v-locals K compiles as gen.py --v-locals K does, with V registers in local variables.

Usage: simd.py [--encodings N] [--cases K] [--seed S] [--jobs J] [--filter VALUE/MASK] [--no-validity] [--v-locals K]
"""
import multiprocessing as mp
import sys
import time
from collections import Counter

import numpy as np
import unicorn as uc
from unicorn import arm64_const as A

from common import scratch
from a64 import SIGNATURE, dis, is_literal, is_memory, label, prepare_one, registers, single
from arm64 import Unsupported
from engine import BUF, BUF_MIDDLE, BUF_SIZE, Suite, arguments, compare
from lifter import lift
import vlocals

CODE = 0x7210000000
CRC32 = 0x1AC04000


def candidates(rng):
    """All opcode patterns, each with random registers. Bits 25 to 27 name the group."""
    opcode = np.arange(1 << 19, dtype=np.uint32)
    patterns = (opcode >> 15) << 28 | (opcode & 0x7FFF) << 10
    crc = np.array([CRC32 | wide << 31 | kind << 10 for wide in (0, 1) for kind in range(8)], dtype=np.uint32).repeat(4)
    words = np.concatenate([patterns | 0b111 << 25, patterns | 0b110 << 25])
    out = np.concatenate([words | rng.integers(0, 1 << 10, len(words), dtype=np.uint32),
                          crc | rng.integers(0, 32, len(crc), dtype=np.uint32) << 16
                          | rng.integers(0, 1 << 10, len(crc), dtype=np.uint32)])
    return out[rng.permutation(len(out))]    # so that each worker gets a bit of everything


def lifts(w, pc=CODE):
    try:
        return lift(w, pc)
    except Unsupported:
        return None


def accepted(words):
    """For each word, whether the lifter and whether Unicorn takes it."""
    mu = uc.Uc(uc.UC_ARCH_ARM64, uc.UC_MODE_ARM)
    mu.ctl_set_cpu_model(A.UC_CPU_ARM64_A57)
    mu.reg_write(A.UC_ARM64_REG_CPACR_EL1, 3 << 20)
    mu.mem_map(BUF, BUF_SIZE)
    mu.mem_map(CODE, (4 * len(words) + 0xFFFF) & ~0xFFFF)
    mu.mem_write(CODE, words.astype('<u4').tobytes())
    bases = [*range(A.UC_ARM64_REG_X0, A.UC_ARM64_REG_X0 + 29), A.UC_ARM64_REG_X29, A.UC_ARM64_REG_X30, A.UC_ARM64_REG_SP]
    bases = [(r, BUF_MIDDLE) for r in bases]
    out = np.zeros((len(words), 2), dtype=bool)
    for i, w in enumerate(words.tolist()):
        out[i, 0] = lifts(w, CODE + 4 * i) is not None
        if i % 64 == 0:                 # accesses move the base registers
            mu.reg_write_batch(bases)
        try:
            mu.emu_start(CODE + 4 * i, CODE + 4 * i + 4)
            out[i, 1] = True
        except uc.UcError as e:         # a bad address still means that the encoding exists
            out[i, 1] = e.errno not in (uc.UC_ERR_INSN_INVALID, uc.UC_ERR_EXCEPTION)
    return out


def with_overlap(w, rng):
    """w with its destination register among its sources."""
    _, n, _, m = registers(w)
    return w & ~31 | (n if rng.random() < 0.5 else m)


def choose(words, count, rng):
    """One word per signature, the same with an overlap, then others."""
    _, first = np.unique(words & np.uint32(SIGNATURE), return_index=True)
    picks = dict.fromkeys(words[first].tolist())
    for w in list(picks):
        if not is_memory(w) and lifts(twin := with_overlap(w, rng)):
            picks[twin] = None
    kinds = len(first)
    for w in words.tolist():
        if len(picks) >= count:
            break
        picks[w] = None
    if len(picks) > count:              # a small run: any of them
        picks = [list(picks)[i] for i in rng.permutation(len(picks))[:count]]
    return list(picks), kinds


class Simd(Suite):
    name = 'simd'

    def prepare(self, program, state, pool):
        prepare_one(program.words[0], state, pool)


def main():
    ap = arguments(__doc__, cases=20)
    ap.add_argument('--encodings', type=int, default=20000)
    ap.add_argument('--no-validity', action='store_true', help='test a sample without going through all encodings')
    ap.add_argument('--filter', metavar='VALUE/MASK', help='only words with these bits, in hex')
    ap.add_argument('--v-locals', type=int, default=0, metavar='K')
    args = ap.parse_args()
    rng, began = np.random.default_rng(args.seed), time.time()
    words = candidates(rng)
    if args.filter:
        value, mask = (np.uint32(int(t, 16)) for t in args.filter.split('/'))
        words = words[words & mask == value]
    if args.no_validity:
        words = words[:8 * args.encodings]
    parts = np.array_split(words, max(1, min(args.jobs, len(words) // 1000)))
    with mp.Pool(len(parts)) as pool:
        taken = np.concatenate(pool.map(accepted, parts))
    ours, theirs = taken.T
    print(f'encodings: {len(words)}, valid {np.count_nonzero(ours & theirs)}, only for the lifter '
          f'{np.count_nonzero(ours & ~theirs)}, only for Unicorn {np.count_nonzero(theirs & ~ours)} ({time.time() - began:.0f} s)')
    wrong = words[ours != theirs].tolist()
    if wrong:
        print('  by instruction:', dict(Counter(dis(w).split()[0] for w in wrong).most_common(30)))
        for w in wrong[:args.show]:
            print(f'  {label(w)}: {"the lifter takes it, Unicorn does not" if lifts(w) else "the lifter does not know it"}')

    picks, kinds = choose(words[ours & theirs], args.encodings, rng)
    print(f'{kinds} kinds of instructions')
    for i, w in enumerate(picks):       # literals are read from the code itself
        if is_literal(w):
            picks[i] = w & ~(0x7FFFF << 5) | (int(rng.integers(0, len(picks))) - i & 0x7FFFF) << 5
    programs, stats = [], Counter()
    for i, w in enumerate(picks):
        ins = lift(w, CODE + 4 * i)
        programs.append(single(w, CODE + 4 * i, ins))
        if args.v_locals:
            programs[-1].body = ' '.join(vlocals.fill(ins.open_v, args.v_locals, False, stats))
    with scratch('simd-code') as folder:
        code = f'{folder}/code.bin'
        np.array(picks + [0] * 64, dtype='<u4').tofile(code)
        suite = Simd([(CODE, code)])
        if args.v_locals:
            suite.prelude = '#define RT_VLOCALS 1\n'
        failed = compare(suite, programs, args)
    return 1 if failed or wrong else 0


if __name__ == '__main__':
    sys.exit(main())
