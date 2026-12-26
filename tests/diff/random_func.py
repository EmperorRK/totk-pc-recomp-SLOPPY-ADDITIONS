"""Made-up functions against Unicorn: what tests/diff/func.py does, without game files and with code no compiler writes.

Each function is a random flow of blocks. A block works on a few registers, so that the locals of recomp/regs.py and
recomp/vlocals.py have to be right, and many of its instructions set or read flags, of different kinds on different ways to
the same reader (recomp/flags.py). Blocks end in every kind of conditional branch, some call another function, and some
repeat a few times. The functions stand in a module of their own, and the translator finds and writes them as usual.

Usage: random_func.py [--functions N] [--cases K] [--seed S] [--jobs J] [--v-locals K] [--v-trust]
"""
import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from common import scratch
from a64 import dis
from arm64 import Unsupported
from discover import discover
import emit
from engine import BUF_MIDDLE, SP, arguments, compare
from func import HOME, STACK, Functions, program
from lifter import lift
from made_nso import RET, Made, branch, words
from module import Module
import vlocals

BASE = 0x7000000000
FREE = [0, 1, 2, 3, 4, 20, 21, 22]         # what random instructions work on; 31 is added as a source
POINTER, COUNTER, LINK = 24, 25, 26        # a pointer into the buffer, the passes of a loop, and x30
# (weight, fixed bits, free bits besides the registers, has a destination). Of what a compiler uses most:
KINDS = (
    (3, 0x31000000, 0xC0003C00, 1),        # ADDS, SUBS with a number
    (3, 0x2B000000, 0xC0001C00, 1),        # ADDS, SUBS
    (2, 0x6A000000, 0x80001C00, 1),        # ANDS
    (1, 0x3A000000, 0xC0000000, 1),        # ADCS, SBCS
    (3, 0x3A400000, 0xC000F80F, 0),        # CCMN, CCMP
    (3, 0x1E202000, 0x00400018, 0),        # FCMP, FCMPE
    (1, 0x1E200400, 0x0040F00F, 0),        # FCCMP
    (3, 0x1A800000, 0xC000F400, 1),        # CSEL and its kind
    (1, 0x1A000000, 0xC0000000, 1),        # ADC, SBC
    (2, 0x0A000000, 0xE0201C00, 1),        # AND, ORR, EOR and so on
    (2, 0x0B000000, 0xC0001C00, 1),        # ADD, SUB
    (1, 0x1B000000, 0x80008000, 1),        # MADD, MSUB (Ra: x0)
    (1, 0xD3400000, 0x0000FC00, 1),        # UBFM
    (2, 0x1E202800, 0x00401000, 1),        # FADD, FSUB, on V registers
    (1, 0x1E200C00, 0x0040F000, 1),        # FCSEL
    (1, 0x1E260000, 0x00010000, 1),        # FMOV between W and S
    (1, 0x4EA08400, 0x00000000, 1),        # ADD of four lanes
    (1, 0x0E003C00, 0x40000000, 1),        # UMOV
)
WEIGHTS = np.array([k[0] for k in KINDS]) / sum(k[0] for k in KINDS)


def instruction(rng):
    """A random word that both the disassembler and the translator know."""
    while True:
        _, fixed, free, writes = KINDS[rng.choice(len(KINDS), p=WEIGHTS)]
        w = fixed | int(rng.integers(0, 1 << 32)) & free
        d, n, m = (int(rng.choice(FREE)) for _ in 'dnm')
        if writes:
            w |= d
        w |= n << 5
        if fixed == 0x0E003C00:
            w |= 1 << 18 | int(rng.integers(0, 2)) << 19       # a lane of 32 bits
        elif fixed == 0x1E260000:
            pass
        elif fixed != 0x31000000:
            w |= (31 if rng.random() < 0.1 and fixed >> 24 != 0x1E and fixed != 0x4EA08400 else m) << 16
        try:
            if dis(w) != '(unknown)' and lift(w, BASE).kind == 'op':
                return w
        except Unsupported:
            pass


def access(rng):
    """A load or store of a word or doubleword at the pointer."""
    size, offset = int(rng.integers(2, 4)), int(rng.integers(0, 8))
    return size << 30 | 0x39000000 | int(rng.integers(0, 2)) << 22 | offset << 10 | POINTER << 5 | int(rng.choice(FREE))


def conditional(rng, distance):
    """B.cond, CBZ, CBNZ, TBZ or TBNZ over distance bytes."""
    kind, reg, far = rng.random(), int(rng.choice(FREE)), distance // 4 & 0x7FFFF
    if kind < 0.7:
        return 0x54000000 | far << 5 | int(rng.integers(0, 14))
    if kind < 0.85:
        return 0x34000000 | int(rng.integers(0, 2)) << 31 | int(rng.integers(0, 2)) << 24 | far << 5 | reg
    bit = int(rng.integers(0, 64))
    return 0x36000000 | bit >> 5 << 31 | int(rng.integers(0, 2)) << 24 | (bit & 31) << 19 | (far & 0x3FFF) << 5 | reg


def function(rng, at, callees):
    """The words of a function at the offset at. callees: offsets of functions it may call."""
    count = int(rng.integers(3, 9))
    blocks, repeats = [], []
    for b in range(count):
        body, calls = [], []
        if callees and rng.random() < 0.25:
            calls.append(len(body))
            body += [None, 0x6B00003F | int(rng.choice(FREE)) << 16]    # the callee leaves no flags anyone may use
        for _ in range(int(rng.integers(1, 6))):
            body.append(access(rng) if rng.random() < 0.15 else instruction(rng))
        repeat = rng.random() < 0.2
        repeats.append(repeat)
        if repeat:
            body.insert(0, 0x52800000 | int(rng.integers(1, 5)) << 5 | COUNTER)       # MOV: the number of passes
            calls = [c + 1 for c in calls]
        blocks.append((body, calls))
    out = [0xAA1E03E0 | LINK]                                                          # MOV x26, x30
    starts, where = [], 1
    for (body, _), repeat in zip(blocks, repeats):
        starts.append(where)
        where += len(body) + (2 if repeat else 0) + 1
    starts.append(where)
    for b, ((body, calls), repeat) in enumerate(zip(blocks, repeats)):
        for i, w in enumerate(body):
            here = at + 4 * len(out)
            out.append(branch(here, int(rng.choice(callees)), link=True) if w is None else w)
        if repeat:                                                                     # SUB, CBNZ back behind the MOV
            out.append(0x51000400 | COUNTER << 5 | COUNTER)
            back = starts[b] + 1 - len(out)
            out.append(0x35000000 | (back & 0x7FFFF) << 5 | COUNTER)
        to = starts[int(rng.integers(b + 1, count + 1))]
        out.append(conditional(rng, 4 * (to - len(out))))
    return out + [0xAA0003E0 | LINK << 16 | 30, RET]                                   # MOV x30, x26


def module(rng, count):
    """(the module, the offsets of its functions). The first function is only called."""
    text, starts = [0, 0], []
    for _ in range(count + 1):
        starts.append(4 * len(text))
        text += function(rng, starts[-1], starts[:-1]) if starts[:-1] else [RET]
    text[0] = branch(0, starts[0])
    return Made(words(*text), functions=starts), starts[1:]


class RandomFunctions(Functions):
    name = 'random_func'

    def prepare(self, program, state, pool):
        self.pointers(pool.rng, state[20:23])
        state[POINTER] = BUF_MIDDLE + 8 * int(pool.rng.integers(0, 256))
        state[30], state[SP] = HOME, STACK


def main():
    ap = arguments(__doc__, cases=20)
    ap.add_argument('--functions', type=int, default=3000)
    ap.add_argument('--v-locals', type=int, default=vlocals.LOCALS, metavar='K')
    ap.add_argument('--v-trust', action='store_true')
    args = ap.parse_args()
    made, offsets = module(np.random.default_rng(args.seed), args.functions)
    with scratch('random-func') as folder:
        file, image = Path(folder) / 'main', Path(folder) / 'main.img'
        file.write_bytes(made.file)
        mod = Module('main', file, BASE)
        image.write_bytes(mod.image)
        starts = discover(mod)[0].tolist()
        lost = {BASE + o for o in offsets} - set(starts)
        emitter = emit.Emitter(mod, set(starts), v_locals=args.v_locals, v_trust=args.v_trust)
        ends = [*starts[1:], mod.hi]
        programs = [program('main', emitter, a, b) for a, b in zip(starts, ends) if a - BASE in set(offsets)]
        print(f'{len(programs)} functions, {(mod.hi - starts[0]) // 4} instructions; '
              f'{dict(sorted(emitter.stats.items()))}')
        if lost:
            print(f'{len(lost)} functions were not found')
            return 1
        suite = RandomFunctions([(BASE, image)])
        suite.steps, suite.v_locals = 100000, args.v_locals
        return compare(suite, programs, args)


if __name__ == '__main__':
    sys.exit(main())
