"""What the differential tests know of A64 encodings by themselves, so that a mistake of recomp/ cannot hide here."""
import struct

import capstone

from arm64 import Unsupported
from engine import BUF_MIDDLE, SP, V, Program

_md = capstone.Cs(capstone.CS_ARCH_ARM64, capstone.CS_MODE_ARM)
NOTHING = 31                      # register number of SP or the zero register
SIGNATURE = 0xFFE0FC00            # everything but Rd, Rn and Rm


def dis(w, pc=0):
    ins = next(_md.disasm(struct.pack('<I', w), pc), None)
    return f'{ins.mnemonic} {ins.op_str}'.strip() if ins else '(unknown)'


def label(w, pc=0):
    return f'{w:08x} {dis(w, pc)}'


def registers(w):
    """The fields Rd, Rn, Ra and Rm."""
    return w & 31, w >> 5 & 31, w >> 10 & 31, w >> 16 & 31


def is_memory(w):
    return w & 0x0A000000 == 0x08000000


def is_literal(w):
    return w & 0x3B000000 == 0x18000000


def is_atomic(w):
    """Exclusive, ordered and LSE accesses: atomic.py has these."""
    return w & 0x3F000000 == 0x08000000 or w & 0x3F200C00 == 0x38200000


def is_system(w):
    return w & 0xFFC00000 == 0xD5000000


def is_exception(w):
    """SVC, HVC, SMC, BRK, HLT, and UDF."""
    return w & 0xFF000000 == 0xD4000000 or w >> 16 == 0


def has_index(w):
    """A load or store of one register with a register offset."""
    return w & 0x3B200C00 == 0x38200800


def aim(w, state, rng):
    """Points the base register of a load or store into the scratch buffer, and makes an index small. The bits an index
    does not use (UXTW, SXTW) and all other registers stay random."""
    if not is_memory(w) or is_literal(w):
        return
    _, n, _, m = registers(w)
    if has_index(w) and m != NOTHING and m != n:
        extend = w >> 13 & 7
        near = int(rng.integers(-64 if extend != 2 else 0, 256))
        if extend in (2, 6):      # only the low half counts
            near = near & 0xFFFFFFFF | int(rng.integers(0, 1 << 32)) << 32
        state[m] = near & 0xFFFFFFFFFFFFFFFF
    at = BUF_MIDDLE + int(rng.integers(0, 0x100))
    if is_atomic(w):
        at &= ~15
    if n == NOTHING:
        state[SP] = at & ~15
    else:
        state[n] = at


def prepare_one(w, state, pool):
    """The registers for a single instruction: an address where it needs one, sometimes vectors that belong together."""
    aim(w, state, pool.rng)
    if w >> 25 & 7 == 7 and pool.rng.random() < 0.4:
        pool.relate(state[V], *registers(w))


def branch_body(ins, pc):
    """What the C of a control transfer has to do to the Cpu when it stands alone."""
    after = f'{pc + 4:#x}ull'
    goto = {'b': f'c->pc = {ins.target:#x}ull;' if isinstance(ins.target, int) else '',
            'ret': 'c->pc = c->x[30];', 'br': f'c->pc = {ins.target};'}
    if ins.kind in goto:
        return goto[ins.kind]
    if ins.kind == 'bcond':
        return f'c->pc = ({ins.cond}) ? {ins.target:#x}ull : {after};'
    if ins.kind == 'bl':
        return f'c->x[30] = {after}; c->pc = {ins.target:#x}ull;'
    if ins.kind == 'blr':
        return f'uint64_t to = {ins.target}; c->x[30] = {after}; c->pc = to;'
    raise Unsupported(ins.kind)


def single(w, pc, ins):
    """The program of one lifted instruction."""
    branch = ins.kind != 'op'
    return Program(label(w, pc), pc, 4, branch_body(ins, pc) if branch else ins.code, (w,), branch)
