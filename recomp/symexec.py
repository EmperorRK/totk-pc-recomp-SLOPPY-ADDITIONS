"""Symbolic execution of straight ARM64 code: what the general registers and the flags hold after some instructions, as
expressions over what they held before (Arm Architecture Reference Manual, A64). recomp/jumptables.py uses it.

An expression is a tuple (op, args, *params): args are expressions, params plain values. Two equal expressions of one
State stand for equal values. The ops:

  const v                        a number
  reg r                          the register r (32: SP) at the start
  oneof r values                 the same, known to be one of a frozenset of numbers
  any n                          a value nothing is known about; each has its own n
  written a r, written32 a r     the 64 or 32 bits the last run of the instruction at a wrote to register r (given by
                                 recomp/jumptables.py)
  low, zext, sext                32 of 64 bits, and 32 bits extended to 64
  add sub and orr eor bic orn eon size             two operands of size bits
  lsl lsr asr ror size n         a shift by the number n
  field size signed from width at    the bits [from, from + width) of the operand moved to at, zeros below, zeros or
                                 copies of the top bit above
  insert size from width at      the first operand with bits [from, from + width) of the second put at at
  load size signed bits epoch    size bytes from memory, extended; the memory changed between two epochs
  select size cond               the first operand if cond holds for the flags in the third, else the second

The flags are a record of the instruction that set them, in the same form: cmp size (from a subtraction a - b), cmn size
(from an addition), tst size (from a result), ccmp size add cond nzcv (operands, and the flags before if known).

Constants are folded and the ways compilers copy and extend 32-bit values come out the same, so that a checked index and
the one a table is read with compare equal.
"""
from functools import lru_cache

from arm64 import Encodings, Unsupported, bitmask_immediate, bits, ones, pc_relative, sext

ZR, SP = 31, 32   # the two meanings of register number 31 as indexes of State.regs
LOW32 = 0xFFFFFFFF
LEAVES = frozenset(('const', 'reg', 'oneof', 'any', 'written', 'written32'))


# ---------------------------------------------------------------- what the ops compute

ARITH = {'add': lambda a, b, size: a + b & ones(size),
         'sub': lambda a, b, size: a - b & ones(size),
         'and': lambda a, b, size: a & b,
         'orr': lambda a, b, size: a | b,
         'eor': lambda a, b, size: a ^ b,
         'bic': lambda a, b, size: a & ~b,
         'orn': lambda a, b, size: (a | ~b) & ones(size),
         'eon': lambda a, b, size: ~(a ^ b) & ones(size)}
SHIFTS = {'lsl': lambda a, size, n: a << n & ones(size),
          'lsr': lambda a, size, n: a >> n,
          'asr': lambda a, size, n: sext(a, size) >> n & ones(size),
          'ror': lambda a, size, n: (a >> n | a << size - n) & ones(size)}


def _field(a, size, signed, start, width, at):
    v = a >> start & ones(width)
    return (sext(v, width) if signed else v) << at & ones(size)


def _insert(a, b, size, start, width, at):
    return a & ~(ones(width) << at) | (b >> start & ones(width)) << at


# op: the function of the operands' numbers and the params
VALUE = {'const': lambda v: v, 'low': lambda a: a & LOW32, 'zext': lambda a: a, 'sext': lambda a: sext(a, 32) & ones(64),
         'field': _field, 'insert': _insert, **ARITH, **SHIFTS}


# ---------------------------------------------------------------- expressions

def const(v, size=64):
    return ('const', (), v & ones(size))


ZERO = const(0)


def number(e):
    """The number e is, or None."""
    return e[2] if e[0] == 'const' else None


def _make(op, args, *params):
    """The expression, or its number when all operands are numbers."""
    if all(a[0] == 'const' for a in args):
        return const(VALUE[op](*(a[2] for a in args), *params))
    return (op, args, *params)


def low(e):
    if e[0] in ('zext', 'sext'):
        return e[1][0]
    if e[0] == 'oneof' and max(e[3]) <= LOW32:
        return e
    return _make('low', (e,))


def zext(e):
    return e if e[0] == 'oneof' else _make('zext', (e,))


def signext(e):
    return _make('sext', (e,))


def arith(op, size, a, b):
    m = number(b)
    if m == 0 and op in ('add', 'sub', 'orr', 'eor'):
        return a
    if number(a) == 0 and op in ('add', 'orr', 'eor'):
        return b
    if op == 'and' and m is not None and number(a) is None:
        if size == 64 and m <= LOW32:
            return zext(arith('and', 32, low(a), b))
        if m == ones(size):
            return a
    return _make(op, (a, b), size)


def shift(op, size, a, n):
    n %= size
    return _make(op, (a,), size, n) if n else a


def bitfield(size, signed, immr, imms, a):
    """UBFM and SBFM."""
    start, width, at = (immr, imms - immr + 1, 0) if imms >= immr else (0, imms + 1, size - immr)
    if start + width == size:
        return shift('asr' if signed else 'lsr', size, a, start)
    if signed:
        if (size, width, at, start) == (64, 32, 0, 0):
            return signext(low(a))
    elif at + width == size:
        return shift('lsl', size, a, at)
    elif not at and not start:
        return arith('and', size, a, const(ones(width)))
    elif size == 64 and not at and start + width <= 32:
        return zext(bitfield(32, False, immr, imms, low(a)))
    return _make('field', (a,), size, signed, start, width, at)


def insert(size, immr, imms, a, b):
    """BFM: BFXIL takes bits [immr, imms] of b, BFI the low ones to a place further up."""
    start, width, at = (immr, imms - immr + 1, 0) if imms >= immr else (0, imms + 1, size - immr)
    return _make('insert', (a, b), size, start, width, at)


def extended(size, option, e):
    """The 64-bit register value e as an extended register operand of size bits."""
    if option & 3 == 3:
        return e if size == 64 else low(e)
    if option & 3 == 2:
        return low(e) if size == 32 else signext(low(e)) if option & 4 else zext(low(e))
    return bitfield(size, bool(option & 4), 0, (8 << (option & 3)) - 1, e if size == 64 else low(e))


# ---------------------------------------------------------------- state

class State:
    """regs: the 32 general registers, ZR and SP; flags: the record of the last instruction that set them, or None;
    epoch: how often memory changed; stores: what was stored since memory last changed in an unknown way, as (base,
    offset, bytes, value) that do not overlap."""

    __slots__ = ('regs', 'flags', 'epoch', 'stores', 'fresh')

    def __init__(self, known=()):
        """known: {register: expression} to start with."""
        self.regs = [('reg', (), r) for r in range(33)]
        self.regs[ZR] = ZERO
        for r, e in dict(known).items():
            self.regs[r] = e
        self.flags = None
        self.epoch = self.fresh = 0
        self.stores = []

    def any(self):
        self.fresh += 1
        return ('any', (), self.fresh)

    def get(self, r, size=64):
        return self.regs[r] if size == 64 else low(self.regs[r])

    def set(self, r, e, size=64):
        if r != ZR:
            self.regs[r] = e if size == 64 else zext(e)

    def forget(self, r, size=64):
        """r gets an unknown value; writing a W register clears the upper half."""
        self.set(r, self.any(), size)

    def memory_changed(self):
        self.epoch += 1
        self.stores = []

    def forget_all(self, registers=range(33)):
        for r in registers:
            self.forget(r)
        self.flags = None
        self.memory_changed()

    def store(self, addr, size, e):
        """Stores e (64 bits for 8 bytes, else 32). An earlier store stays known only if it is apart from this one: at
        the same base, and not over the same bytes."""
        base, off = _base_offset(addr)
        self.epoch += 1
        self.stores = [s for s in self.stores if s[0] == base and (s[1] + s[2] <= off or off + size <= s[1])]
        self.stores.append((base, off, size, e))

    def load(self, addr, size, signed, width):
        """The size bytes at addr extended to width bits."""
        place = (*_base_offset(addr), size)
        for *at, e in self.stores:
            if (*at,) == place:
                if size == 8:
                    return e
                if size == 4:
                    return signext(e) if signed and width == 64 else e
                return bitfield(width, signed, 0, 8 * size - 1, e)
        return ('load', (addr,), size, signed, width, self.epoch)


def _base_offset(addr):
    """addr as a base and a constant offset from it."""
    if addr[0] == 'const':
        return ZERO, addr[2]
    if addr[0] == 'add' and addr[1][1][0] == 'const':
        return addr[1][0], sext(addr[1][1][2], 64)
    return addr, 0


# ---------------------------------------------------------------- instructions

def _size(w):
    return 64 if w >> 31 else 32


def _sp(r):
    """Register number r where 31 is SP."""
    return SP if r == 31 else r


def _unknown(st, w, pc):
    st.forget_all()


def _nothing(st, w, pc):
    pass


def _flags_unknown(st, w, pc):
    st.flags = None


def _memory_changed(st, w, pc):
    st.memory_changed()


def _result_unknown(st, w, pc):
    st.forget(w & 31, _size(w))


def _call(st, w, pc):
    st.forget_all([*range(19), 30])   # AAPCS64: x19 to x29 and SP are the caller's again after it


def _system_register(st, w, pc):
    st.forget(w & 31)


def _adr(st, w, pc):
    st.set(w & 31, const(pc_relative(w, pc)))


def _add_sub(st, w, a, b, rd):
    """Common end of ADD, SUB, ADDS and SUBS: bit 30 subtracts, bit 29 sets the flags."""
    size = _size(w)
    if w >> 29 & 1:
        st.flags = ('cmp' if w >> 30 & 1 else 'cmn', (a, b), size)
    st.set(rd, arith('sub' if w >> 30 & 1 else 'add', size, a, b), size)


def _add_sub_imm(st, w, pc):
    size, rd = _size(w), w & 31
    imm = bits(w, 10, 12) << (12 if w >> 22 & 1 else 0)
    _add_sub(st, w, st.get(_sp(bits(w, 5, 5)), size), const(imm), rd if w >> 29 & 1 else _sp(rd))


def _add_sub_shifted(st, w, pc):
    size, kind = _size(w), bits(w, 22, 2)
    if kind == 3:
        return _unknown(st, w, pc)
    b = shift(('lsl', 'lsr', 'asr')[kind], size, st.get(bits(w, 16, 5), size), bits(w, 10, 6))
    _add_sub(st, w, st.get(bits(w, 5, 5), size), b, w & 31)


def _add_sub_extended(st, w, pc):
    size, rd = _size(w), w & 31
    b = shift('lsl', size, extended(size, bits(w, 13, 3), st.get(bits(w, 16, 5))), bits(w, 10, 3))
    _add_sub(st, w, st.get(_sp(bits(w, 5, 5)), size), b, rd if w >> 29 & 1 else _sp(rd))


def _logical(st, w, op, b, rd):
    """Common end of the logical instructions: opc 3 is the AND that sets the flags."""
    size = _size(w)
    e = arith(op, size, st.get(bits(w, 5, 5), size), b)
    if bits(w, 29, 2) == 3:
        st.flags = ('tst', (e,), size)
    st.set(rd, e, size)


def _logical_imm(st, w, pc):
    size, opc = _size(w), bits(w, 29, 2)
    try:
        imm = bitmask_immediate(w >> 22 & 1, bits(w, 10, 6), bits(w, 16, 6), size)
    except Unsupported:
        return _unknown(st, w, pc)
    _logical(st, w, ('and', 'orr', 'eor', 'and')[opc], const(imm), w & 31 if opc == 3 else _sp(w & 31))


def _logical_shifted(st, w, pc):
    size, opc = _size(w), bits(w, 29, 2)
    b = shift(('lsl', 'lsr', 'asr', 'ror')[bits(w, 22, 2)], size, st.get(bits(w, 16, 5), size), bits(w, 10, 6))
    names = ('bic', 'orn', 'eon', 'bic') if w >> 21 & 1 else ('and', 'orr', 'eor', 'and')
    _logical(st, w, names[opc], b, w & 31)


def _move_wide(st, w, pc):
    size, rd, opc, at = _size(w), w & 31, bits(w, 29, 2), 16 * bits(w, 21, 2)
    imm = bits(w, 5, 16) << at
    if opc == 0:     # MOVN
        e = const(~imm, size)
    elif opc == 2:   # MOVZ
        e = const(imm, size)
    elif opc == 3 and (old := number(st.get(rd, size))) is not None:   # MOVK
        e = const(old & ~(0xFFFF << at) | imm, size)
    elif opc == 3:
        e = st.any()
    else:
        return _unknown(st, w, pc)
    st.set(rd, e, size)


def _bitfield(st, w, pc):
    size, rd, opc, immr, imms = _size(w), w & 31, bits(w, 29, 2), bits(w, 16, 6), bits(w, 10, 6)
    if opc == 3 or max(immr, imms) >= size:
        return _unknown(st, w, pc)
    a = st.get(bits(w, 5, 5), size)
    e = insert(size, immr, imms, st.get(rd, size), a) if opc == 1 else bitfield(size, opc == 0, immr, imms, a)
    st.set(rd, e, size)


def _extract(st, w, pc):
    size, rn = _size(w), bits(w, 5, 5)
    if bits(w, 16, 5) == rn:   # ROR
        st.set(w & 31, shift('ror', size, st.get(rn, size), bits(w, 10, 6)), size)
    else:
        st.forget(w & 31, size)


def _cond_compare(st, w, pc):
    size, rm = _size(w), bits(w, 16, 5)
    b = const(rm) if w >> 11 & 1 else st.get(rm, size)
    before = () if st.flags is None else (st.flags,)
    st.flags = ('ccmp', (st.get(bits(w, 5, 5), size), b, *before), size, not w >> 30 & 1, bits(w, 12, 4), w & 15)


def _cond_select(st, w, pc):
    size = _size(w)
    a, b = st.get(bits(w, 5, 5), size), st.get(bits(w, 16, 5), size)
    kind = w >> 29 & 2 | w >> 10 & 1
    if kind == 1:     # CSINC
        b = arith('add', size, b, const(1))
    elif kind == 2:   # CSINV
        b = arith('eor', size, b, const(ones(size)))
    elif kind == 3:   # CSNEG
        b = arith('sub', size, const(0), b)
    # What picks the operand is part of the value: two selects on different compares differ
    flags = st.any() if st.flags is None else st.flags
    st.set(w & 31, a if a == b else ('select', (a, b, flags), size, bits(w, 12, 4)), size)


def _result_and_flags_unknown(st, w, pc):
    st.forget(w & 31, _size(w))
    st.flags = None


def _load_literal(st, w, pc):
    addr, opc = const(pc + 4 * sext(bits(w, 5, 19), 19)), w >> 30
    if opc < 3 and not w >> 26 & 1:   # not PRFM or an FP/SIMD register
        st.set(w & 31, st.load(addr, 8 if opc == 1 else 4, opc == 2, 32 if opc == 0 else 64), 32 if opc == 0 else 64)


def _writeback(st, w, addr):
    st.set(_sp(bits(w, 5, 5)), addr)


def _pair(st, w, pc):
    mode, load, vector, opc = bits(w, 23, 2), w >> 22 & 1, w >> 26 & 1, w >> 30
    base = st.get(_sp(bits(w, 5, 5)))
    size = 4 << (opc if vector else opc >> 1)
    moved = arith('add', 64, base, const(sext(bits(w, 15, 7), 7) * size))
    addr = base if mode == 1 else moved
    rt, rt2 = w & 31, bits(w, 10, 5)
    if load and not vector:
        for r in rt, rt2:
            st.forget(r, 64 if opc else 32)
    elif not load and (vector or opc == 1):
        st.memory_changed()
    elif not load:
        values = st.get(rt, 8 * size), st.get(rt2, 8 * size)
        st.store(addr, size, values[0])
        st.store(arith('add', 64, addr, const(size)), size, values[1])
    if mode & 1:   # 1: post-index, 3: pre-index
        _writeback(st, w, moved)


def _single(st, w, addr):
    """The load or store of one register at addr."""
    rt, opc, size = w & 31, bits(w, 22, 2), 1 << (w >> 30)
    if w >> 26 & 1:   # FP/SIMD register
        if not opc & 1:
            st.memory_changed()
    elif opc == 0:
        st.store(addr, size, st.get(rt, 64 if size == 8 else 32))
    elif opc == 1:
        width = 64 if size == 8 else 32
        st.set(rt, st.load(addr, size, False, width), width)
    elif size < 8:    # sign-extended to 64 or 32 bits; with size 8 it is PRFM
        width = 64 if opc == 2 else 32
        st.set(rt, st.load(addr, size, True, width), width)


def _single_scaled(st, w, pc):
    scale = w >> 30 | (w >> 26 & 1 and w >> 21 & 4)
    _single(st, w, arith('add', 64, st.get(_sp(bits(w, 5, 5))), const(bits(w, 10, 12) << scale)))


def _single_unscaled(st, w, pc):
    base, mode = st.get(_sp(bits(w, 5, 5))), bits(w, 10, 2)
    moved = arith('add', 64, base, const(sext(bits(w, 12, 9), 9)))
    _single(st, w, base if mode == 1 else moved)
    if mode:   # 1: post-index, 3: pre-index
        _writeback(st, w, moved)


def _single_register(st, w, pc):
    scale = w >> 30 | (w >> 26 & 1 and w >> 21 & 4)
    index = shift('lsl', 64, extended(64, bits(w, 13, 3), st.get(bits(w, 16, 5))), scale if w >> 12 & 1 else 0)
    _single(st, w, arith('add', 64, st.get(_sp(bits(w, 5, 5))), index))


def _vector_structure(st, w, pc):
    if not w >> 22 & 1:
        st.memory_changed()
    if w >> 23 & 1:
        st.forget(_sp(bits(w, 5, 5)))


def _exclusive(st, w, pc):
    """Exclusives, acquire and release, compare and swap: Rt, Rt2 and the status Rs may be written."""
    for r in w & 31, bits(w, 16, 5), bits(w, 10, 5):
        st.forget(r, 64 if w >> 30 == 3 else 32)
    st.memory_changed()


def _atomic(st, w, pc):
    st.forget(w & 31, 64 if w >> 30 == 3 else 32)
    st.memory_changed()


def _convert(st, w, pc):
    """FP conversions and moves with a general register: these opcodes write one."""
    if bits(w, 16, 3) in (0, 1, 4, 5, 6):
        st.forget(w & 31, _size(w))


def _move_element(st, w, pc):
    if bits(w, 11, 4) in (5, 7):   # SMOV, UMOV
        st.forget(w & 31, 64 if w >> 30 & 1 else 32)


# (mask, value, effect). FP and SIMD instructions without a row leave the general
# registers, the flags and memory alone; about any other word without one nothing is known.
INSTRUCTIONS = (
    # data processing, immediate
    (0x1F000000, 0x10000000, _adr),
    (0x1F800000, 0x11000000, _add_sub_imm),
    (0x1F800000, 0x12000000, _logical_imm),
    (0x1F800000, 0x12800000, _move_wide),
    (0x1F800000, 0x13000000, _bitfield),
    (0x1F800000, 0x13800000, _extract),
    # data processing, register
    (0x1F000000, 0x0A000000, _logical_shifted),
    (0x1F200000, 0x0B000000, _add_sub_shifted),
    (0x1F200000, 0x0B200000, _add_sub_extended),
    (0x3FE00000, 0x3A400000, _cond_compare),
    (0x3FE00800, 0x1A800000, _cond_select),
    (0x3FE0FC00, 0x1A000000, _result_unknown),             # ADC, SBC
    (0x3FE0FC00, 0x3A000000, _result_and_flags_unknown),   # ADCS, SBCS
    (0x1FE00000, 0x1A000000, _flags_unknown),              # RMIF, SETF8, SETF16
    (0x3FE00000, 0x1AC00000, _result_unknown),             # one and two sources
    (0x1F000000, 0x1B000000, _result_unknown),             # three sources
    # branches and system
    (0xFC000000, 0x94000000, _call),                       # BL
    (0xFFFFFC1F, 0xD63F0000, _call),                       # BLR
    (0xFFFFF01F, 0xD503201F, _nothing),                    # hints
    (0xFFFFF01F, 0xD503301F, _nothing),                    # barriers
    (0xFFF00000, 0xD5300000, _system_register),            # MRS
    (0xFFF00000, 0xD5100000, _flags_unknown),              # MSR, also of NZCV
    (0xFFF80000, 0xD5080000, _memory_changed),             # SYS: cache and TLB maintenance
    # loads and stores
    (0x3B000000, 0x18000000, _load_literal),
    (0x3A000000, 0x28000000, _pair),
    (0x3B000000, 0x39000000, _single_scaled),
    (0x3B200C00, 0x38000000, _single_unscaled),
    (0x3B200400, 0x38000400, _single_unscaled),            # with writeback
    (0x3B200C00, 0x38200800, _single_register),
    (0x3B200C00, 0x38200000, _atomic),
    (0x3F000000, 0x08000000, _exclusive),
    (0xBE000000, 0x0C000000, _vector_structure),
    # FP and SIMD
    (0x5F203C00, 0x1E202000, _flags_unknown),              # FCMP
    (0x5F200C00, 0x1E200400, _flags_unknown),              # FCCMP
    (0x5F200000, 0x1E000000, _convert),                    # to and from fixed point
    (0x5F20FC00, 0x1E200000, _convert),
    (0x9FE08400, 0x0E000400, _move_element),
    (0x0E000000, 0x0E000000, _nothing),
)
_TABLE = Encodings(INSTRUCTIONS)


@lru_cache(1 << 16)
def effect(w):
    """The function (state, w, address) that does what the instruction word w does. Not for a branch other than a
    call."""
    row = _TABLE.find(w)
    return row[2] if row else _unknown
