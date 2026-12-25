"""FP, Advanced SIMD, crypto and CRC32 instructions as C (part of recomp/lifter.py).

The tables follow the encoding tables of the Arm Architecture Reference Manual (A64, "Scalar Floating-Point and Advanced
SIMD"): ENCODINGS has the groups, and each group has a table from its opcode fields to what the instruction
computes and the element sizes it exists for. They cover ARMv8.0-A with the crypto and CRC32 extensions, which is what
the Switch's Cortex-A57 has. A word that is not in them, unallocated or from a later version of the architecture, raises
Unsupported.

The C works on the Cpu struct with the macros and inline helpers of runtime/simd.h and runtime/simd_fp.h. Sizes, lanes and
operations are constants in it, so the compiler reduces a helper to the few host instructions of its case.
"""
from collections import namedtuple

from arm64 import Unsupported, bits, ones, sext
from ctext import (condition, extended, general, number, plus, set_general, set_v, set_v_lane, set_x_or_sp, v, v4, v4_out,
                   v_lane, v_out, v_whole, w as wreg, x, x_or_sp)


class Fields:
    """The fields most groups share. d, n, m: registers; q: 128-bit vectors; u; size: the element size as a power of two
    in bytes; double: bit 22, the precision; scalar: the form that works on one element."""
    __slots__ = 'w', 'pc', 'd', 'n', 'm', 'q', 'u', 'size', 'double', 'scalar'

    def __init__(self, w, pc):
        self.w, self.pc = w, pc
        self.d, self.n, self.m = w & 31, w >> 5 & 31, w >> 16 & 31
        self.q, self.u, self.size, self.double = w >> 30 & 1, w >> 29 & 1, w >> 22 & 3, w >> 22 & 1
        self.scalar = bool(w >> 28 & 1)


def _need(condition):
    if not condition:
        raise Unsupported


def _row(table, key):
    """The entry of a table; without one the instruction does not exist."""
    if key not in table:
        raise Unsupported
    return table[key]


# ---------------------------------------------------------------- C text

UNSIGNED = 'vu8', 'vu16', 'vu32', 'vu64'      # vector types by element size
SIGNED = 'vs8', 'vs16', 'vs32', 'vs64'
ELEMENT = 'uint8_t', 'uint16_t', 'uint32_t', 'uint64_t'
SIGNED_ELEMENT = 'int8_t', 'int16_t', 'int32_t'

# What differs between single and double precision: the name in the helpers, the vector types of values and of their bits,
# how to read element 0 as a value and as bits, how to write it, and the sign bit
Precision = namedtuple('Precision', 'name vector bits read read_bits write sign')
PRECISION = (Precision('s', 'vf32', 'vu32', 'VSF32', 'VS32', 'FP_SETS', '0x80000000u'),
             Precision('d', 'vf64', 'vu64', 'VSF64', 'VS64', 'FP_SETD', '0x8000000000000000ull'))


def _vreg(vector, r):
    """Register r as a vector of all its lanes."""
    return f'VREG({vector}, {v(r)})'


def _vreg_q(vector, q, r):
    """The same for FP operands: a 64-bit operation has zeros in the upper half, which raise no exceptions."""
    return _vreg(vector, r) if q else f'VQ({vector}, 0, {v(r)})'


def _write(vector, q, d, value):
    """Vd = value; a 64-bit operation clears the upper half."""
    return f'VW({vector}, {q}, {v_out(d)}, {value});'


def _mask(condition):
    return f'({condition}) ? ~0ull : 0'


def _shuffle(vector, size, a, b, elements, fill=0):
    """A vector of elements of a and b. The instruction counts them through the lanes it uses of a, as many as it makes,
    and then those of b; the C shuffle counts through whole registers. fill: the element for the lanes left over."""
    count, whole = len(elements), 16 >> size
    picked = [e if e < count else e - count + whole for e in elements] + [fill] * (whole - count)
    return f'SHUF({a}, {b}, {", ".join(f"{e}" for e in picked)})'


NONE = -1, 0, 0   # no operand


def _lane_op(op, size, count, d, a, b=NONE, keep=0, index=-1, imm=0):
    """count lanes of the operation op of runtime/simd.h. d, a and b are (register, element size, first lane); keep: the
    other half of Vd stays; index: b is this element for all lanes; imm: a shift."""
    (d, *to), (a, *of_a), (b, *of_b) = d, a, b
    operands = ', '.join(map(str, (v_out(d), *to, keep, v(a), *of_a, v(b) if b >= 0 else b, *of_b, index)))
    return f'sl_gen(c, {op}, {size}, {count}, {operands}, {number(imm)});'


def _count(i, size):
    """The lanes of an instruction with elements of one size."""
    return 1 if i.scalar else 8 << i.q >> size


def _same(i, op, size, b=-1, index=-1, imm=0):
    """_lane_op with elements of one size."""
    return _lane_op(op, size, _count(i, size), (i.d, size, 0), (i.n, size, 0), (b, size, 0), 0, index, imm)


def _longer(i, op, size, b=NONE, index=-1, imm=0):
    """_lane_op from elements of one size to the next, of the half that Q picks."""
    count = 1 if i.scalar else 8 >> size
    half = 0 if i.scalar else i.q * count
    if b != NONE:
        b = b, size, 0 if index >= 0 else half
    return _lane_op(op, size, count, (i.d, size + 1, 0), (i.n, size, half), b, 0, index, imm)


def _narrower(i, op, size, b=NONE, imm=0):
    """_lane_op from elements of the size above to size, into the half that Q picks."""
    count, upper = (1, 0) if i.scalar else (8 >> size, i.q)
    if b != NONE:
        b = b, size + 1, 0
    return _lane_op(op, size, count, (i.d, size, upper * count), (i.n, size + 1, 0), b, upper, -1, imm)


def _lop(name, unsigned=0):
    return f'LOP_{name} | LOP_U' if unsigned else f'LOP_{name}'


def _both(name):
    """The operation for U = 0 and U = 1 of an instruction with a signed and an unsigned form."""
    return _lop(name), _lop(name, 1)


def _two(signed, unsigned):
    return _lop(signed), _lop(unsigned)


# ---------------------------------------------------------------- copies and permutations

def _copy_element(i):
    """imm5: the lowest bit set gives the element size, the bits above it the element."""
    imm5 = i.m
    size = (imm5 & -imm5).bit_length() - 1
    _need(0 <= size <= 3)
    return size, imm5 >> size + 1


def copy(i):
    size, index = _copy_element(i)
    imm4, vector = bits(i.w, 11, 4), UNSIGNED[size]
    if i.u:   # INS (element)
        _need(i.q)
        return set_v_lane(size, i.d, index, v_lane(size, i.n, imm4 >> size))
    if imm4 in (0, 1):   # DUP (element), DUP (general)
        _need(size < 3 or i.q)
        if imm4:
            return _write(vector, i.q, i.d, f'({vector}){{}} + ({ELEMENT[size]}){x(i.n)}')
        a = _vreg(vector, i.n)
        return _write(vector, i.q, i.d, _shuffle(vector, size, a, a, [index] * (16 >> size)))
    if imm4 == 3:   # INS from a general register
        _need(i.q)
        return set_v_lane(size, i.d, index, f'({ELEMENT[size]}){x(i.n)}')
    if imm4 == 5:   # SMOV, to a longer register than the element
        _need(size < 2 + i.q)
        return set_general(i.q, i.d, f'(uint64_t)(int64_t)({SIGNED_ELEMENT[size]}){v_lane(size, i.n, index)}')
    _need(imm4 == 7 and (size == 3) == bool(i.q))   # UMOV
    return set_general(i.q, i.d, v_lane(size, i.n, index))


def copy_scalar(i):
    size, index = _copy_element(i)
    _need(not i.u and not bits(i.w, 11, 4))   # DUP
    return set_v(i.d, v_lane(size, i.n, index))


def permute(i):
    count, half = 8 << i.q >> i.size, bits(i.w, 14, 1)
    _need(i.size < 3 or i.q)
    pick = _row({1: lambda e: 2 * e + half,                                  # UZP1, UZP2
                 2: lambda e: (e & ~1) + half + (e & 1) * count,             # TRN1, TRN2
                 3: lambda e: (e + half * count) // 2 + (e & 1) * count},    # ZIP1, ZIP2
                bits(i.w, 12, 2))
    vector = UNSIGNED[i.size]
    return _write(vector, i.q, i.d, _shuffle(vector, i.size, _vreg(vector, i.n), _vreg(vector, i.m),
                                             [pick(e) for e in range(count)]))


def extract(i):
    first, count = bits(i.w, 11, 4), 8 << i.q
    _need(first < count)
    return _write('vu8', i.q, i.d, _shuffle('vu8', 0, _vreg('vu8', i.n), _vreg('vu8', i.m),
                                            [first + e for e in range(count)]))


def table(i):
    return f'sv_tbl(c, {i.q}, {bits(i.w, 13, 2)}, {bits(i.w, 12, 1)}, {v_out(i.d)}, {v4(i.n)}, {v(i.m)});'


# ---------------------------------------------------------------- integer vectors

# In the expressions below: a, b and o are the operands and the old Vd as vectors of unsigned elements of type T, sa and
# sb the operands as signed ones, x and y as signed or unsigned ones by U.

ANY, UP_TO_4, WORDS = (0, 1, 2, 3), (0, 1, 2), (1, 2)   # element sizes

# opcode: (element sizes, C for U = 0, C for U = 1): an operation of runtime/simd.h if it begins with LOP, else an
# expression
THREE_SAME = {
    0b00000: (UP_TO_4, *_both('HADD')),
    0b00001: (ANY, *['({T})__builtin_elementwise_add_sat({x}, {y})'] * 2),              # SQADD, UQADD
    0b00010: (UP_TO_4, *_both('RHADD')),
    0b00100: (UP_TO_4, *_both('HSUB')),
    0b00101: (ANY, *['({T})__builtin_elementwise_sub_sat({x}, {y})'] * 2),              # SQSUB, UQSUB
    0b00110: (ANY, *['({T})({x} > {y})'] * 2),                                          # CMGT, CMHI
    0b00111: (ANY, *['({T})({x} >= {y})'] * 2),                                         # CMGE, CMHS
    0b01000: (ANY, *_both('SHL')),
    0b01001: (ANY, *_both('QSHL')),
    0b01010: (ANY, *_both('RSHL')),
    0b01011: (ANY, *_both('QRSHL')),
    0b01100: (UP_TO_4, *['({T})__builtin_elementwise_max({x}, {y})'] * 2),
    0b01101: (UP_TO_4, *['({T})__builtin_elementwise_min({x}, {y})'] * 2),
    0b01110: (UP_TO_4, *['({T})__builtin_elementwise_max({x}, {y}) - ({T})__builtin_elementwise_min({x}, {y})'] * 2),
    0b01111: (UP_TO_4, *['{o} + (({T})__builtin_elementwise_max({x}, {y}) - ({T})__builtin_elementwise_min({x}, {y}))']
              * 2),                                                                     # SABA, UABA
    0b10000: (ANY, '{a} + {b}', '{a} - {b}'),
    0b10001: (ANY, '({T})(({a} & {b}) != 0)', '({T})({a} == {b})'),                     # CMTST, CMEQ
    0b10010: (UP_TO_4, '{o} + {a} * {b}', '{o} - {a} * {b}'),                           # MLA, MLS
    0b10011: (UP_TO_4, '{a} * {b}', _lop('PMUL')),
    0b10110: (WORDS, *_two('SQDMULH', 'SQRDMULH')),
}
# (U, size), all on the whole register
LOGIC = {(0, 0): '{a} & {b}', (0, 1): '{a} & ~{b}', (0, 2): '{a} | {b}', (0, 3): '{a} | ~{b}', (1, 0): '{a} ^ {b}',
         (1, 1): '({o} & {a}) | (~{o} & {b})',    # BSL
         (1, 2): '({o} & ~{b}) | ({a} & {b})',    # BIT
         (1, 3): '({o} & {b}) | ({a} & ~{b})'}    # BIF
PAIRWISE = {0b10100: (UP_TO_4, '({T})__builtin_elementwise_max({x}, {y})'),
            0b10101: (UP_TO_4, '({T})__builtin_elementwise_min({x}, {y})'),
            0b10111: (ANY, '({T})({a} + {b})')}
# The same for one element, where a, b, x and y are 64-bit integers
THREE_SAME_SCALAR = {
    0b00001: (ANY, *_two('SQADD', 'UQADD')),
    0b00101: (ANY, *_two('SQSUB', 'UQSUB')),
    0b00110: ((3,), *[_mask('{x} > {y}')] * 2),
    0b00111: ((3,), *[_mask('{x} >= {y}')] * 2),
    0b01000: ((3,), *_both('SHL')),
    0b01001: (ANY, *_both('QSHL')),
    0b01010: ((3,), *_both('RSHL')),
    0b01011: (ANY, *_both('QRSHL')),
    0b10000: ((3,), '(uint64_t)({a} + {b})', '(uint64_t)({a} - {b})'),
    0b10001: ((3,), _mask('{a} & {b}'), _mask('{a} == {b}')),
    0b10110: (WORDS, *_two('SQDMULH', 'SQRDMULH')),
}


def _operands(i, size):
    """The operands for the expressions of the tables."""
    if i.scalar:
        a, b = f'VS64({v(i.n)})', f'VS64({v(i.m)})'
        x = {'a': a, 'b': b, 'sa': f'(int64_t){a}', 'sb': f'(int64_t){b}'}
    else:
        x = {'T': UNSIGNED[size], 'S': SIGNED[size], 'o': _vreg(UNSIGNED[size], i.d),
             'a': _vreg(UNSIGNED[size], i.n), 'b': _vreg(UNSIGNED[size], i.m),
             'sa': _vreg(SIGNED[size], i.n), 'sb': _vreg(SIGNED[size], i.m)}
    x['x'], x['y'] = (x['a'], x['b']) if i.u else (x['sa'], x['sb'])
    return x


def _compute(i, code, size, b=-1):
    """The C of a table entry: an operation or an expression."""
    if code.startswith('LOP_'):
        return _same(i, code, size, b)
    value = code.format(**_operands(i, size))
    return set_v(i.d, value) if i.scalar else _write(UNSIGNED[size], i.q, i.d, value)


def _pairs(i, vector, size, a, b):
    """The even and the odd elements of two vectors in a row: the operands of a pairwise operation."""
    whole, count = 16 >> size, 8 << i.q >> size
    return [_shuffle(vector, size, a, b, range(first, 2 * count, 2), count % whole) for first in (0, 1)]


def three_same(i):
    opcode = bits(i.w, 11, 5)
    if opcode >= 0b11000:
        return fp_three_same(i, opcode)
    if i.scalar:
        sizes, *code = _row(THREE_SAME_SCALAR, opcode)
        _need(i.size in sizes)
        return _compute(i, code[i.u], i.size, i.m)
    if opcode == 0b00011:
        return _compute(i, LOGIC[i.u, i.size], 3)
    _need(i.size < 3 or i.q)
    if opcode in PAIRWISE:
        sizes, code = PAIRWISE[opcode]
        _need(i.size in sizes and not (i.u and opcode == 0b10111))
        x = _operands(i, i.size)
        vector = UNSIGNED[i.size]
        of = ('x', 'y') if '{x}' in code else ('a', 'b')
        pairs = _pairs(i, vector, i.size, *(x[k] for k in of))
        return _write(vector, i.q, i.d, code.format(T=vector, **dict(zip(of, pairs))))
    sizes, *code = _row(THREE_SAME, opcode)
    _need(i.size in sizes and (i.size == 0 or code[i.u] != 'LOP_PMUL'))
    return _compute(i, code[i.u], i.size, i.m)


# opcode: (form, operations for U = 0 and 1)
THREE_DIFFERENT = {
    0b0000: (_longer, *_both('ADDL')),
    0b0010: (_longer, *_both('SUBL')),
    0b0101: (_longer, *_both('ABAL')),
    0b0111: (_longer, *_both('ABDL')),
    0b1000: (_longer, *_both('MLAL')),
    0b1010: (_longer, *_both('MLSL')),
    0b1100: (_longer, *_both('MULL')),
    0b0100: (_narrower, *_two('ADDHN', 'RADDHN')),
    0b0110: (_narrower, *_two('SUBHN', 'RSUBHN')),
}
DOUBLING = {0b1001: _lop('SQDMLAL'), 0b1011: _lop('SQDMLSL'), 0b1101: _lop('SQDMULL')}   # U = 0, also for one element
WIDE = {0b0001: _both('ADDW'), 0b0011: _both('SUBW')}   # the first operand has the longer elements


def three_different(i):
    opcode, size = bits(i.w, 12, 4), i.size
    if opcode in DOUBLING:
        _need(not i.u and size in WORDS)
        return _longer(i, DOUBLING[opcode], size, i.m)
    _need(not i.scalar)
    if opcode == 0b1110:   # PMULL
        _need(not i.u and size in (0, 3))
        return _longer(i, _lop('PMULL'), 0, i.m) if not size else f'sl_pmull64(c, {i.q}, {v_out(i.d)}, {v(i.n)}, {v(i.m)});'
    _need(size < 3)
    if opcode in WIDE:
        count = 8 >> size
        return _lane_op(WIDE[opcode][i.u], size, count, (i.d, size + 1, 0), (i.n, size + 1, 0),
                        (i.m, size, i.q * count))
    form, *ops = _row(THREE_DIFFERENT, opcode)
    return form(i, ops[i.u], size, i.m)


ABSOLUTE = '(({T}){sa} ^ ({T})({sa} >> {top})) - ({T})({sa} >> {top})'
# (U, opcode): (element sizes, C); top is the number of the sign bit
TWO_REGISTERS = {
    (0, 0b00011): (ANY, _lop('SUQADD')), (1, 0b00011): (ANY, _lop('USQADD')),
    (0, 0b00100): (UP_TO_4, _lop('CLS')), (1, 0b00100): (UP_TO_4, _lop('CLZ')),
    (0, 0b00101): ((0,), _lop('CNT')),
    (0, 0b00111): (ANY, _lop('SQABS')), (1, 0b00111): (ANY, _lop('SQNEG')),
    (0, 0b01000): (ANY, '({T})({sa} > 0)'), (1, 0b01000): (ANY, '({T})({sa} >= 0)'),
    (0, 0b01001): (ANY, '({T})({sa} == 0)'), (1, 0b01001): (ANY, '({T})({sa} <= 0)'),
    (0, 0b01010): (ANY, '({T})({sa} < 0)'),
    (0, 0b01011): (ANY, ABSOLUTE), (1, 0b01011): (ANY, '-{a}'),
}
TWO_REGISTERS_SCALAR = {
    (0, 0b00011): (ANY, _lop('SUQADD')), (1, 0b00011): (ANY, _lop('USQADD')),
    (0, 0b00111): (ANY, _lop('SQABS')), (1, 0b00111): (ANY, _lop('SQNEG')),
    (0, 0b01000): ((3,), _mask('{sa} > 0')), (1, 0b01000): ((3,), _mask('{sa} >= 0')),
    (0, 0b01001): ((3,), _mask('{sa} == 0')), (1, 0b01001): ((3,), _mask('{sa} <= 0')),
    (0, 0b01010): ((3,), _mask('{sa} < 0')),
    (0, 0b01011): ((3,), '({sa} < 0) ? (uint64_t)-{a} : {a}'), (1, 0b01011): ((3,), '(uint64_t)-{a}'),
}
EXTRACT_NARROW = {(0, 0b10010): 'XTN', (1, 0b10010): 'SQXTUN', (0, 0b10100): 'SQXTN', (1, 0b10100): 'UQXTN'}
REVERSED = {(0, 0b00000): 3, (1, 0b00000): 2, (0, 0b00001): 1}   # REV64, REV32, REV16: the size of the group turned round


def two_registers(i):
    opcode, size = bits(i.w, 12, 5), i.size
    key = i.u, opcode
    if opcode >= 0b10110 or 0b01100 <= opcode <= 0b01111:
        return fp_two_registers(i, opcode)
    if key in EXTRACT_NARROW:
        _need(size < 3 and not (i.scalar and key == (0, 0b10010)))
        return _narrower(i, _lop(EXTRACT_NARROW[key]), size)
    if i.scalar:
        sizes, code = _row(TWO_REGISTERS_SCALAR, key)
        _need(size in sizes)
        return _compute(i, code, size)
    if key in REVERSED:
        _need(size < REVERSED[key])
        turn, a = (1 << REVERSED[key]) - (1 << size), _vreg('vu8', i.n)   # byte e comes from the element across
        return _write('vu8', i.q, i.d, _shuffle('vu8', 0, a, a, [e ^ turn for e in range(16)]))
    if key == (1, 0b10011):   # SHLL
        _need(size < 3)
        return _longer(i, _lop('SHLL'), size)
    _need(size < 3 or i.q)
    if opcode in (0b00010, 0b00110):   # ADDLP, ADALP
        _need(size < 3)
        return f'sl_addlp(c, {i.u}, {opcode >> 2}, {i.q}, {size}, {v_out(i.d)}, {v(i.n)});'
    if key == (1, 0b00101):   # NOT, RBIT
        _need(size < 2)
        return _same(i, _lop('RBIT'), 0) if size else _write('vu64', i.q, i.d, f'~{_vreg("vu64", i.n)}')
    sizes, code = _row(TWO_REGISTERS, key)
    _need(size in sizes)
    return _compute(i, code.replace('{top}', str((8 << size) - 1)), size)


ACROSS = {(0, 0b00011): 1, (1, 0b00011): 1,    # SADDLV, UADDLV
          (0, 0b01010): 2, (1, 0b01010): 2,    # SMAXV, UMAXV
          (0, 0b11010): 3, (1, 0b11010): 3,    # SMINV, UMINV
          (0, 0b11011): 0}                     # ADDV
# (opcode, bit 23), with U set: the operation of FMAXNMV and the like, and of the pairwise scalar instructions
FP_REDUCE = {(opcode, minimum): f'FOP_{"MIN" if minimum else "MAX"}{number_wins}'
             for opcode, number_wins in ((0b01100, 'NM'), (0b01111, '')) for minimum in (0, 1)}


def across_lanes(i):
    opcode = bits(i.w, 12, 5)
    if opcode in (0b01100, 0b01111):
        _need(i.u and i.q and not i.double)
        return f'sv_fred_s(c, {FP_REDUCE[opcode, i.size >> 1]}, {v_out(i.d)}, {v(i.n)});'
    op = _row(ACROSS, (i.u, opcode))
    _need(i.size < 2 or i.size == 2 and i.q)
    return f'sl_across(c, {op}, {i.u}, {i.q}, {i.size}, {v_out(i.d)}, {v(i.n)});'


def pairwise_scalar(i):
    opcode = bits(i.w, 12, 5)
    if not i.u:   # ADDP
        _need(opcode == 0b11011 and i.size == 3)
        return set_v(i.d, f'(uint64_t)(VS64({v(i.n)}) + VHI64({v(i.n)}))')
    op = _row({**FP_REDUCE, (0b01101, 0): 'FOP_ADD'}, (opcode, i.size >> 1))
    p = PRECISION[i.double]
    a = _vreg(p.vector, i.n)
    return f'{p.write}({v_out(i.d)}, pair_{p.name}(c, {op}, {a}[0], {a}[1]));'


# (U, opcode): (operation, whether it also works on one element), shifts right that narrow
SHIFT_NARROW = {(0, 0b10000): (_lop('SHRN'), False), (0, 0b10001): (_lop('RSHRN'), False),
                (1, 0b10000): (_lop('QSHRUN'), True), (1, 0b10001): (_lop('QRSHRUN'), True),
                (0, 0b10010): (_lop('QSHRN'), True), (1, 0b10010): (_lop('QSHRN', 1), True),
                (0, 0b10011): (_lop('QRSHRN'), True), (1, 0b10011): (_lop('QRSHRN', 1), True)}
# (U, opcode): (operation, whether it shifts left)
SHIFT = {(0, 0b00100): (_lop('RSHRI'), False), (1, 0b00100): (_lop('RSHRI', 1), False),
         (0, 0b00110): (_lop('RSRAI'), False), (1, 0b00110): (_lop('RSRAI', 1), False),
         (1, 0b01000): (_lop('SRI'), False), (1, 0b01010): (_lop('SLI'), True),
         (1, 0b01100): (_lop('QSHLUI'), True),
         (0, 0b01110): (_lop('QSHLI'), True), (1, 0b01110): (_lop('QSHLI', 1), True)}


def shift_immediate(i):
    """immh:immb holds the element size, as its highest bit, and below it the shift: left as it is, right as what it lacks
    to the next power of two."""
    immediate, opcode = bits(i.w, 16, 7), bits(i.w, 11, 5)
    _need(immediate >= 8)
    size = immediate.bit_length() - 4
    width = 8 << size
    left, right = immediate - width, 2 * width - immediate
    key = i.u, opcode
    if key in SHIFT_NARROW:
        op, for_one = SHIFT_NARROW[key]
        _need(size < 3 and (for_one or not i.scalar))
        return _narrower(i, op, size, imm=right)
    if opcode == 0b10100:   # SSHLL, USHLL
        _need(size < 3 and not i.scalar)
        return _longer(i, _lop('SHLLI', i.u), size, imm=left)
    _need(size < 3 or i.q or i.scalar)
    if opcode in (0b11100, 0b11111):   # fixed point, with as many fraction bits as a shift right has
        _need(size >= 2)
        return _from_integer(i, size - 2, right) if opcode == 0b11100 else _to_integer(i, size - 2, 3, right)
    _need(not i.scalar or size == 3 or opcode in (0b01100, 0b01110))
    if key in SHIFT:
        op, to_left = SHIFT[key]
        return _same(i, op, size, imm=left if to_left else right)
    vector, signed = UNSIGNED[size], SIGNED[size]
    if key == (0, 0b01010):   # SHL
        value = f'{_vreg(vector, i.n)} << {left}'
    else:   # SSHR, USHR, SSRA, USRA; C cannot shift by the whole width
        _need(opcode in (0b00000, 0b00010))
        if not i.u:
            value = f'({vector})({_vreg(signed, i.n)} >> {min(right, width - 1)})'
        elif right < width:
            value = f'({_vreg(vector, i.n)} >> {right})'
        else:
            value = f'({vector}){{}}'
        if opcode:
            value = f'{_vreg(vector, i.d)} + {value}'
    return set_v(i.d, f'(uint64_t)(({value})[0])') if i.scalar else _write(vector, i.q, i.d, value)


# (U, opcode) of the integer instructions with an element as second operand
BY_ELEMENT = {(0, 0b1000): '{a} * {b}', (1, 0b0000): '{o} + {a} * {b}', (1, 0b0100): '{o} - {a} * {b}'}
BY_ELEMENT_LONG = {0b0010: _both('MLAL'), 0b0110: _both('MLSL'), 0b1010: _both('MULL')}
BY_ELEMENT_DOUBLING = {0b0011: _lop('SQDMLAL'), 0b0111: _lop('SQDMLSL'), 0b1011: _lop('SQDMULL')}
BY_ELEMENT_HIGH = {0b1100: _lop('SQDMULH'), 0b1101: _lop('SQRDMULH')}
BY_ELEMENT_FP = {(0, 0b0001), (0, 0b0101), (0, 0b1001), (1, 0b1001)}   # FMLA, FMLS, FMUL, FMULX


def by_element(i):
    """The element number is H:L:M for 16-bit elements, with a register below 16, H:L for 32 bits and H for 64."""
    opcode, size = bits(i.w, 12, 4), i.size
    high, low, lowest = bits(i.w, 11, 1), bits(i.w, 21, 1), bits(i.w, 20, 1)
    key = i.u, opcode
    if key in BY_ELEMENT_FP:
        _need(size == 2 or size == 3 and not low and (i.q or i.scalar))
        return _fp_by_element(i, opcode, high if size == 3 else 2 * high + low)
    _need(size in WORDS)
    index, m = (4 * high + 2 * low + lowest, i.m & 15) if size == 1 else (2 * high + low, i.m)
    if not i.u and opcode in BY_ELEMENT_HIGH:
        return _same(i, BY_ELEMENT_HIGH[opcode], size, m, index)
    if not i.u and opcode in BY_ELEMENT_DOUBLING:
        return _longer(i, BY_ELEMENT_DOUBLING[opcode], size, m, index)
    _need(not i.scalar)
    if opcode in BY_ELEMENT_LONG:
        return _longer(i, BY_ELEMENT_LONG[opcode][i.u], size, m, index)
    vector = UNSIGNED[size]
    b = _vreg(vector, m)
    b = _shuffle(vector, size, b, b, [index] * (16 >> size))
    return _write(vector, i.q, i.d, _row(BY_ELEMENT, key).format(o=_vreg(vector, i.d), a=_vreg(vector, i.n), b=b))


# ---------------------------------------------------------------- FP vectors, and FP on one element of a vector

# The three-same instructions by opcode: what each combination of U and bit 23 computes, in the order 00, 01, 10, 11. A name
# is an operation (FOP_*) of runtime/simd_fp.h, with P. in front one on pairs. A number is a comparison of runtime/simd.h:
# 0 equal, 1 greater or equal, 2 greater, and 3 and 4 those two for absolute values. '-': FMLA, FMLS or unallocated.
FP_OPCODES = {
    0b11000: 'MAXNM  MINNM   P.MAXNM  P.MINNM',
    0b11010: 'ADD    SUB     P.ADD    ABD',
    0b11011: 'MULX   -       MUL      -',
    0b11100: '0      -       1        2',
    0b11101: '-      -       3        4',
    0b11110: 'MAX    MIN     P.MAX    P.MIN',
    0b11111: 'RECPS  RSQRTS  DIV      -',
}
FP_COMPARE, FP_THREE_SAME, FP_PAIRWISE = {}, {}, {}   # each by (U, bit 23, opcode)
for _opcode, _row_text in FP_OPCODES.items():
    for _column, _what in enumerate(_row_text.split()):
        _key = _column >> 1, _column & 1, _opcode
        if _what.isdigit():
            FP_COMPARE[_key] = int(_what)
        elif _what.startswith('P.'):
            FP_PAIRWISE[_key] = 'FOP_' + _what[2:]
        elif _what != '-':
            FP_THREE_SAME[_key] = 'FOP_' + _what
STEPS = 'FOP_RECPS', 'FOP_RSQRTS'   # these negate the first operand: 2 - a * b, (3 - a * b) / 2
FP_SCALAR = {'FOP_MULX', 'FOP_ABD', *STEPS}


def _fp_vector(i, p, op, a, b, c=None):
    return f'SV_FOP_{p.name.upper()}({op}, {i.q}, {v_out(i.d)}, {a}, {b}, {c or f"({p.vector}){{}}"});'


def _fp_scalar(i, p, op, a, b, c='0'):
    return f'{p.write}({v_out(i.d)}, op_{p.name}(c, {op}, {a}, {b}, {c}));'


def _fp_compare(i, p, op, a, b):
    """All bits of an element set where the comparison holds. For one element the operands are vectors of only that."""
    if i.scalar:
        return set_v(i.d, f'({ELEMENT[2 + i.double]})vcmp_{p.name}(c, {op}, {a}, {b})[0]')
    return _write(p.bits, i.q, i.d, f'vcmp_{p.name}(c, {op}, {a}, {b})')


def _fp_compare_operand(i, p, r):
    return f'({p.vector}){{{p.read}({v(r)})}}' if i.scalar else _vreg_q(p.vector, i.q, r)


def fp_three_same(i, opcode):
    p, high = PRECISION[i.double], i.size >> 1
    _need(i.scalar or i.q or not i.double)
    key = i.u, high, opcode
    if key in FP_COMPARE:
        return _fp_compare(i, p, FP_COMPARE[key], _fp_compare_operand(i, p, i.n), _fp_compare_operand(i, p, i.m))
    op = FP_THREE_SAME.get(key)
    if i.scalar:
        _need(op in FP_SCALAR)
        a = f'{p.read}({v(i.n)})'
        return _fp_scalar(i, p, op, f'neg_{p.name}({a})' if op in STEPS else a, f'{p.read}({v(i.m)})')
    a, b = _vreg_q(p.vector, i.q, i.n), _vreg_q(p.vector, i.q, i.m)
    if key in FP_PAIRWISE:
        return _fp_vector(i, p, FP_PAIRWISE[key], *_pairs(i, p.vector, 2 + i.double, a, b))
    negated = f'vneg_{p.name}({a})'
    if (i.u, opcode) == (0, 0b11001):   # FMLA, FMLS
        return _fp_vector(i, p, 'FOP_MADD', _vreg_q(p.vector, i.q, i.d), negated if high else a, b)
    _need(op)
    return _fp_vector(i, p, op, negated if op in STEPS else a, b)


def _fp_by_element(i, opcode, index):
    p = PRECISION[i.double]
    multiply = 'FOP_MULX' if i.u else 'FOP_MUL'
    if i.scalar:
        a, b = f'{p.read}({v(i.n)})', f'{_vreg(p.vector, i.m)}[{index}]'
        if opcode == 0b1001:
            return _fp_scalar(i, p, multiply, a, b)
        return _fp_scalar(i, p, 'FOP_MADD', f'{p.read}({v(i.d)})', a if opcode == 0b0001 else f'neg_{p.name}({a})', b)
    a, b = _vreg_q(p.vector, i.q, i.n), f'vsplat_{p.name}({_vreg(p.vector, i.m)}, {index}, {i.q})'
    if opcode == 0b1001:
        return _fp_vector(i, p, multiply, a, b)
    return _fp_vector(i, p, 'FOP_MADD', _vreg_q(p.vector, i.q, i.d), a if opcode == 0b0001 else f'vneg_{p.name}({a})', b)


def _to_integer(i, double, rounding, fraction=0):
    """FP to integer or fixed point. Rounding modes as in runtime/simd_fp.h: 0 to nearest, 1 up, 2 down, 3 to zero, 4 to
    nearest with ties away from zero, 5 and 6 as FPCR says (FRINTX, FRINTI)."""
    p = PRECISION[double]
    if i.scalar:
        return set_v(i.d, f'({ELEMENT[2 + double]})toint_{p.name}(c, {p.read}({v(i.n)}), {rounding}, {fraction}, '
                                  f'{32 << double}, {i.u})')
    return _write(p.bits, i.q, i.d, f'vtoint_{p.name}(c, {_vreg_q(p.vector, i.q, i.n)}, {rounding}, {fraction}, {i.u})')


def _from_integer(i, double, fraction=0):
    p = PRECISION[double]
    if i.scalar:
        return f'{p.write}({v_out(i.d)}, fromint_{p.name}(c, {p.read_bits}({v(i.n)}), {32 << double}, {i.u}, {fraction}));'
    return _write(p.vector, i.q, i.d, f'vfromint_{p.name}(c, {_vreg(p.bits, i.n)}, {fraction}, {i.u})')


FP_COMPARE_ZERO = {(0, 0b01100): (2, False), (1, 0b01100): (1, False), (0, 0b01101): (0, False),   # FCMGT, FCMGE, FCMEQ
                   (1, 0b01101): (1, True), (0, 0b01110): (2, True)}      # FCMLE, FCMLT: zero first, as GE and GT
# (U, bit 23, opcode): rounding mode of FRINT*, and by (bit 23, opcode) of FCVT*
FP_ROUND = {(0, 0, 0b11000): 0, (0, 0, 0b11001): 2, (0, 1, 0b11000): 1, (0, 1, 0b11001): 3, (1, 0, 0b11000): 4,
            (1, 0, 0b11001): 5, (1, 1, 0b11001): 6}
FP_TO_INTEGER = {(0, 0b11010): 0, (1, 0b11010): 1, (0, 0b11011): 2, (1, 0b11011): 3, (0, 0b11100): 4}


def fp_two_registers(i, opcode):
    p, high, double = PRECISION[i.double], i.size >> 1, i.double
    if opcode in (0b10110, 0b10111):
        return _fp_resize(i, opcode)
    _need(i.scalar or i.q or not double)
    a = _vreg_q(p.vector, i.q, i.n)
    if (high, opcode) in FP_TO_INTEGER:
        return _to_integer(i, double, FP_TO_INTEGER[high, opcode])
    if (high, opcode) == (0, 0b11101):   # SCVTF, UCVTF
        return _from_integer(i, double)
    if opcode in (0b11000, 0b11001):   # FRINT*
        _need(not i.scalar)
        return _write(p.vector, i.q, i.d, f'vfrint_{p.name}(c, {a}, {_row(FP_ROUND, (i.u, high, opcode))})')
    _need(high)
    if opcode == 0b01111:   # FABS, FNEG
        _need(not i.scalar)
        value = _vreg(p.bits, i.n)
        return _write(p.bits, i.q, i.d, f'{value} ^ {p.sign}' if i.u else f'{value} & ~{p.sign}')
    if opcode < 0b01111:
        op, swapped = _row(FP_COMPARE_ZERO, (i.u, opcode))
        operands = _fp_compare_operand(i, p, i.n), f'({p.vector}){{}}'
        return _fp_compare(i, p, op, *(operands[::-1] if swapped else operands))
    if opcode == 0b11100:   # URECPE, URSQRTE
        _need(not i.scalar and not double)
        return _same(i, _lop('URSQRTE' if i.u else 'URECPE'), 2)
    if opcode == 0b11101:   # FRECPE, FRSQRTE
        helper = f'{"rsqrte" if i.u else "recpe"}_{p.name}'
        if i.scalar:
            return f'{p.write}({v_out(i.d)}, {helper}(c, {p.read}({v(i.n)})));'
        return _write(p.vector, i.q, i.d, f'v{helper}(c, {a})')
    _need(opcode == 0b11111 and i.scalar != bool(i.u))
    if i.scalar:   # FRECPX
        return f'{p.write}({v_out(i.d)}, recpx_{p.name}(c, {p.read}({v(i.n)})));'
    return _fp_vector(i, p, 'FOP_SQRT', a, a)


def _fp_resize(i, opcode):
    """FCVTN, FCVTXN and FCVTL, between single and double or half and single precision."""
    _need(i.size < 2)
    if opcode == 0b10111:
        _need(not i.u and not i.scalar)
        return f'sv_fcvtl(c, {i.double}, {i.q}, {v_out(i.d)}, {v(i.n)});'
    _need(i.double if i.u else not i.scalar)
    if i.scalar:
        return f'FP_SETS({v_out(i.d)}, simd_d2s_odd(c, VSF64({v(i.n)})));'
    return f'sv_fcvtn(c, {i.double}, {i.q}, {i.u}, {v_out(i.d)}, {v(i.n)});'


# ---------------------------------------------------------------- immediates

def _fp_immediate(imm8, width):
    """The 8-bit FP immediate abcdefgh: sign a, exponent NOT(b) bbb... cd, fraction efgh."""
    exponent, fraction = (8, 23) if width == 32 else (11, 52)
    repeated = (1 << exponent - 3) - 1 if imm8 >> 6 & 1 else 1 << exponent - 3
    return (imm8 >> 7) << width - 1 | (repeated << 2 | imm8 >> 4 & 3) << fraction | (imm8 & 15) << fraction - 4


def _repeated(value, width):
    return sum(value << at for at in range(0, 64, width))


def _immediate(op, cmode, imm8):
    """The 64-bit immediate of MOVI, MVNI, ORR, BIC and FMOV, before MVNI and BIC invert it."""
    if cmode < 8:
        return _repeated(imm8 << 8 * (cmode >> 1), 32)
    if cmode < 12:
        return _repeated(imm8 << 8 * (cmode >> 1 & 1), 16)
    if cmode < 14:   # ones shifted in
        return _repeated((imm8 + 1 << 8 * (cmode - 11)) - 1, 32)
    if cmode == 14:
        return sum(255 << 8 * n for n in range(8) if imm8 >> n & 1) if op else _repeated(imm8, 8)
    return _fp_immediate(imm8, 64) if op else _repeated(_fp_immediate(imm8, 32), 32)


def modified_immediate(i):
    cmode, imm8 = bits(i.w, 12, 4), bits(i.w, 16, 3) << 5 | i.n
    _need(not bits(i.w, 11, 1) and not (cmode == 15 and i.u and not i.q))
    value = _immediate(i.u, cmode, imm8)
    if i.u and cmode < 14:
        value ^= ones(64)
    if cmode < 12 and cmode & 1:   # ORR, BIC
        return _write('vu64', i.q, i.d, f'{_vreg("vu64", i.d)} {"&" if i.u else "|"} {number(value)}')
    upper = i.q and value
    return set_v(i.d, f'((u128){number(value)} << 64 | {number(value)})' if upper else number(value))


# ---------------------------------------------------------------- crypto and CRC32

def aes(i):
    opcode = bits(i.w, 12, 5)
    _need(4 <= opcode <= 7)   # AESE, AESD, AESMC, AESIMC
    return f'sv_aes(c, {opcode - 4}, {v_out(i.d)}, {v(i.n)});'


def sha_three_registers(i):
    opcode = bits(i.w, 12, 3)
    operands = f'{v_out(i.d)}, {v(i.n)}, {v(i.m)}'
    if opcode < 3:   # SHA1C, SHA1P, SHA1M
        return f'sv_sha1hash(c, {opcode}, {operands});'
    if opcode in (4, 5):   # SHA256H, SHA256H2
        return f'sv_sha256hash(c, {5 - opcode}, {operands});'
    return f'sv_sha_misc(c, {_row({3: 0, 6: 3}, opcode)}, {operands});'   # SHA1SU0, SHA256SU1


def sha_two_registers(i):
    return f'sv_sha_misc(c, {_row({0: 4, 1: 1, 2: 2}, bits(i.w, 12, 5))}, {v_out(i.d)}, {v(i.n)}, {v(0)});'   # SHA1H, SHA1SU1, SHA256SU0


# ---------------------------------------------------------------- scalar FP

def _precision(i):
    _need(i.size < 2)   # not half precision
    return PRECISION[i.size]


def fp_multiply_add(i):
    """FMADD, FMSUB, FNMADD, FNMSUB: a + n * m with a (o1) and the product (o0) negated."""
    p, o1, o0 = _precision(i), bits(i.w, 21, 1), bits(i.w, 15, 1)
    return f'fp_fma_{p.name}(c, {o1}, {o1 ^ o0}, {v_out(i.d)}, {v(i.n)}, {v(i.m)}, {v(bits(i.w, 10, 5))});'


FP_TWO_SOURCES = 'MUL', 'DIV', 'ADD', 'SUB', 'MAX', 'MIN', 'MAXNM', 'MINNM', 'NMUL'


def fp_two_sources(i):
    p, opcode = _precision(i), bits(i.w, 12, 4)
    _need(opcode < len(FP_TWO_SOURCES))
    return f'fp_op_{p.name}(c, FOP_{FP_TWO_SOURCES[opcode]}, {v_out(i.d)}, {v(i.n)}, {v(i.m)});'


# (from, to) as the type fields say: 0 single, 1 double, 3 half precision
FP_CONVERT = {(0, 1): 'FP_SETD({d}, simd_s2d(c, VSF32({n})));', (0, 3): 'simd_s2h(c, VSF32({n}))',
              (1, 0): 'FP_SETS({d}, simd_d2s(c, VSF64({n})));', (1, 3): 'simd_dd2h(c, VSF64({n}))',
              (3, 0): 'FP_SETS({d}, simd_h2s(c, VS16({n})));', (3, 1): 'FP_SETD({d}, simd_h2d(c, VS16({n})));'}
FP_ROUND_SCALAR = {0b001000: 0, 0b001001: 1, 0b001010: 2, 0b001011: 3, 0b001100: 4, 0b001110: 5, 0b001111: 6}


def fp_one_source(i):
    opcode = bits(i.w, 15, 6)
    if opcode >> 2 == 1:   # FCVT
        code = _row(FP_CONVERT, (i.size, opcode & 3)).format(d=v_out(i.d), n=v(i.n))
        return code if code[-1] == ';' else set_v(i.d, code)   # the half precision ones are values
    p = _precision(i)
    if opcode < 3:   # FMOV, FABS, FNEG
        return set_v(i.d, f'{p.read_bits}({v(i.n)})' + ('', f' & ~{p.sign}', f' ^ {p.sign}')[opcode])
    if opcode == 3:
        return f'fp_op_{p.name}(c, FOP_SQRT, {v_out(i.d)}, {v(i.n)}, {v(i.n)});'
    return f'{p.write}({v_out(i.d)}, frint_{p.name}(c, {p.read}({v(i.n)}), {_row(FP_ROUND_SCALAR, opcode)}));'


def fp_compare(i):
    p = _precision(i)
    _need(not bits(i.w, 14, 2) and not i.d & 7)
    return f'c->nzcv = cmp_{p.name}(c, {p.read}({v(i.n)}), {0 if i.d & 8 else f"{p.read}({v(i.m)})"});'


def fp_conditional_compare(i):
    p = _precision(i)
    return (f'c->nzcv = {condition(bits(i.w, 12, 4))} ? cmp_{p.name}(c, {p.read}({v(i.n)}), {p.read}({v(i.m)})) : '
            f'{number((i.w & 15) << 28)};')


def fp_conditional_select(i):
    p = _precision(i)
    return set_v(i.d, f'{condition(bits(i.w, 12, 4))} ? {p.read_bits}({v(i.n)}) : {p.read_bits}({v(i.m)})')


def fp_move_immediate(i):
    _precision(i)
    _need(not i.n)
    return set_v(i.d, number(_fp_immediate(bits(i.w, 13, 8), 32 << i.size)))


def fp_fixed_point(i):
    """Between FP and fixed point in a general register, with 64 - scale fraction bits."""
    p, sf, opcode, fraction = _precision(i), i.w >> 31, bits(i.w, 16, 5), 64 - bits(i.w, 10, 6)
    width = 64 if sf else 32
    _need(fraction <= width)
    if opcode in (0b00010, 0b00011):   # SCVTF, UCVTF
        return f'{p.write}({v_out(i.d)}, fromint_{p.name}(c, {general(sf, i.n)}, {width}, {opcode & 1}, {fraction}));'
    _need(opcode in (0b11000, 0b11001))   # FCVTZS, FCVTZU
    return set_general(sf, i.d, f'toint_{p.name}(c, {p.read}({v(i.n)}), 3, {fraction}, {width}, {opcode & 1})')


def fp_general(i):
    """Between FP and integers in a general register, and FMOV."""
    sf, rounding, opcode = i.w >> 31, bits(i.w, 19, 2), bits(i.w, 16, 3)
    if opcode >= 6:   # FMOV
        if (sf, i.size, rounding) == (1, 2, 1):
            # The upper half of a vector; VHI64 cannot be assigned under RT_VLOCALS
            return set_general(1, i.d, f'VHI64({v(i.n)})') if opcode == 6 else set_v_lane(3, i.d, 1, x(i.n))
        _need(not rounding and i.size == sf)
        return (set_general(sf, i.d, f'{PRECISION[sf].read_bits}({v(i.n)})') if opcode == 6
                else set_v(i.d, general(sf, i.n)))
    p, width = _precision(i), 64 if sf else 32
    if opcode in (2, 3):   # SCVTF, UCVTF
        _need(not rounding)
        return f'{p.write}({v_out(i.d)}, fromint_{p.name}(c, {general(sf, i.n)}, {width}, {opcode & 1}, 0));'
    if opcode >= 4:   # FCVTAS, FCVTAU
        _need(not rounding)
        rounding = 4
    return set_general(sf, i.d, f'toint_{p.name}(c, {p.read}({v(i.n)}), {rounding}, 0, {width}, {opcode & 1})')


# ---------------------------------------------------------------- loads and stores

def _access(address, body, i=None, new_base=None):
    """A block with the address in ea; new_base: what the base register becomes after it."""
    lines = [f'uint64_t ea = {address};', *body]
    if new_base is not None:
        lines.append(set_x_or_sp(i.n, new_base))
    return '{ ' + ' '.join(lines) + ' }'


def _loaded(scale):
    return f'LD{8 << scale}'


def _stored(scale, address, r):
    """The store of the low 1 << scale bytes of register r."""
    return f'ST{8 << scale}({address}, {f"VS{8 << scale}({v(r)})" if scale < 4 else v_whole(r)});'


def load_literal(i):
    scale = 2 + (i.w >> 30)
    _need(scale < 5)
    return set_v(i.d, f'{_loaded(scale)}({number(i.pc + 4 * sext(bits(i.w, 5, 19), 19) & ones(64))})')


def load_store_pair(i):
    scale, mode, second = 2 + (i.w >> 30), bits(i.w, 23, 2), bits(i.w, 10, 5)
    _need(scale < 5)
    size, base = 1 << scale, x_or_sp(i.n)
    offset = sext(bits(i.w, 15, 7), 7) * size
    if bits(i.w, 22, 1):
        load = _loaded(scale)   # both before the first write, as the base may not change in between
        body = [f'u128 a = {load}(ea), b = {load}(ea + {size});', f'{set_v(i.d, "a")} {set_v(second, "b")}']
    else:
        body = [_stored(scale, 'ea', i.d), _stored(scale, f'ea + {size}', second)]
    if mode == 1:   # post-index
        return _access(base, body, i, plus('ea', offset))
    return _access(plus(base, offset), body, i, 'ea' if mode == 3 else None)   # 3: pre-index


def load_store(i):
    """One register, all addressing modes. opc<1> with size 0 is the 128-bit form."""
    opc, size, base = bits(i.w, 22, 2), i.w >> 30, x_or_sp(i.n)
    _need(opc < 2 or not size)
    scale = 4 if opc & 2 else size
    body = [set_v(i.d, f'{_loaded(scale)}(ea)') if opc & 1 else _stored(scale, 'ea', i.d)]
    if bits(i.w, 24, 1):   # unsigned offset
        return _access(f'{base} + {number(bits(i.w, 10, 12) << scale)}', body)
    if bits(i.w, 21, 1):   # register offset
        option = bits(i.w, 13, 3)
        _need(option & 2)
        return _access(f'{base} + {extended(i.m, option, scale if bits(i.w, 12, 1) else 0)}', body)
    moved, mode = plus(base, sext(bits(i.w, 12, 9), 9)), bits(i.w, 10, 2)
    if mode == 1:   # post-index
        return _access(base, body, i, moved)
    return _access(moved, body, i, 'ea' if mode == 3 else None)   # 3: pre-index


STRUCTURES = {0b0000: (4, 1), 0b0010: (1, 4), 0b0100: (3, 1), 0b0110: (1, 3), 0b0111: (1, 1), 0b1000: (2, 1),
              0b1010: (1, 2)}   # opcode: (registers of a structure, how many such groups)


def _after_structures(i, size):
    """The base register after the access with writeback: Rm 31 stands for its size."""
    if not bits(i.w, 23, 1):
        return None
    return f'ea + {size}' if i.m == 31 else f'ea + {x(i.m)}'


def load_store_structures(i):
    load, size = bits(i.w, 22, 1), bits(i.w, 10, 2)
    registers, groups = _row(STRUCTURES, bits(i.w, 12, 4))
    width = 8 << i.q
    if registers == 1:   # LD1, ST1: whole registers, whatever the element size
        scale = 3 + i.q
        body = []
        for k in range(groups):
            r, address = (i.d + k) % 32, f'ea + {k * width}'
            body.append(set_v(r, f'{_loaded(scale)}({address})') if load else _stored(scale, address, r))
    else:
        _need(size < 3 or i.q)
        body = [f'sl_{"ldm" if load else "stm"}(c, {i.q}, {size}, {registers}, {groups}, {(v4_out if load else v4)(i.d)}, ea);']
    return _access(x_or_sp(i.n), body, i, _after_structures(i, width * registers * groups))


def load_store_element(i):
    """One structure: into or from one lane, or (opcode 11x) loaded into all lanes. The bits below the lane number that the
    element size leaves over in Q:S:size have to be zero."""
    load, opcode, size = bits(i.w, 22, 1), bits(i.w, 13, 3), bits(i.w, 10, 2)
    registers = 1 + 2 * (opcode & 1) + bits(i.w, 21, 1)
    scale, lane = opcode >> 1, i.q << 3 | bits(i.w, 12, 1) << 2 | size
    if scale == 3:
        _need(load and not lane & 4)
        scale = size
        body = f'sl_ldr(c, {i.q}, {size}, {registers}, {v4_out(i.d)}, ea);'
    else:
        if scale == 2 and size == 1:   # 64-bit elements
            scale, lane = 3, lane ^ 1
        _need(not lane & (1 << scale) - 1)
        body = f'sl_{"lds" if load else "sts"}(c, {scale}, {registers}, {lane >> scale}, {(v4_out if load else v4)(i.d)}, ea);'
    return _access(x_or_sp(i.n), [body], i, _after_structures(i, registers << scale))


# ---------------------------------------------------------------- groups

GROUPS = (   # (mask, value, name, function)
    (0x7F20FC00, 0x1E200000, 'FP and general register', fp_general),
    (0xFF200C00, 0x1E200800, 'FP two sources', fp_two_sources),
    (0xFF000000, 0x1F000000, 'FP multiply-add', fp_multiply_add),
    (0xFF207C00, 0x1E204000, 'FP one source', fp_one_source),
    (0xFF203C00, 0x1E202000, 'FP compare', fp_compare),
    (0xFF201C00, 0x1E201000, 'FP immediate', fp_move_immediate),
    (0xFF200C00, 0x1E200400, 'FP conditional compare', fp_conditional_compare),
    (0xFF200C00, 0x1E200C00, 'FP conditional select', fp_conditional_select),
    (0x7F200000, 0x1E000000, 'FP and fixed point', fp_fixed_point),
    (0x9F200400, 0x0E200400, 'three registers', three_same),
    (0x9F200C00, 0x0E200000, 'three registers of different lengths', three_different),
    (0xFFFE0C00, 0x4E280800, 'AES', aes),
    (0x9F3E0C00, 0x0E200800, 'two registers', two_registers),
    (0x9F3E0C00, 0x0E300800, 'across lanes', across_lanes),
    (0x9FE08400, 0x0E000400, 'copy', copy),
    (0xBFE08C00, 0x0E000000, 'table lookup', table),
    (0xBF208C00, 0x0E000800, 'permute', permute),
    (0xBFE08400, 0x2E000000, 'extract', extract),
    (0x9FF80400, 0x0F000400, 'modified immediate', modified_immediate),
    (0x9F800400, 0x0F000400, 'shift by immediate', shift_immediate),
    (0x9F000400, 0x0F000000, 'by element', by_element),
    (0xDF200400, 0x5E200400, 'scalar three registers', three_same),
    (0xDF200C00, 0x5E200000, 'scalar three registers of different lengths', three_different),
    (0xDF3E0C00, 0x5E300800, 'scalar pairwise', pairwise_scalar),
    (0xFFFE0C00, 0x5E280800, 'SHA two registers', sha_two_registers),
    (0xDF3E0C00, 0x5E200800, 'scalar two registers', two_registers),
    (0xDFE08400, 0x5E000400, 'scalar copy', copy_scalar),
    (0xFFE08C00, 0x5E000000, 'SHA three registers', sha_three_registers),
    (0xDF800400, 0x5F000400, 'scalar shift by immediate', shift_immediate),
    (0xDF000400, 0x5F000000, 'scalar by element', by_element),
    # loads and stores
    (0x3F000000, 0x3D000000, 'FP/SIMD load or store', load_store),
    (0x3E000000, 0x2C000000, 'FP/SIMD load or store pair', load_store_pair),
    (0x3F200C00, 0x3C200800, 'FP/SIMD load or store', load_store),   # register offset
    (0x3F200C00, 0x3C000000, 'FP/SIMD load or store', load_store),   # unscaled
    (0x3F200400, 0x3C000400, 'FP/SIMD load or store', load_store),   # with writeback
    (0x3F000000, 0x1C000000, 'FP/SIMD load literal', load_literal),
    (0xBFBF0000, 0x0C000000, 'load or store of structures', load_store_structures),
    (0xBFA00000, 0x0C800000, 'load or store of structures', load_store_structures),
    (0xBF9F0000, 0x0D000000, 'load or store of one structure', load_store_element),
    (0xBF800000, 0x0D800000, 'load or store of one structure', load_store_element),
)


def _translation(function):
    return lambda w, pc: function(Fields(w, pc))


# The rows for the table of recomp/lifter.py; a modified immediate also matches the row of the shifts
ENCODINGS = [(mask, value, name, _translation(function)) for mask, value, name, function in GROUPS]


def crc(w):
    """The C of CRC32* or CRC32C* (data processing with two sources, opcode 010xxx)."""
    sf, size, n, m = w >> 31, bits(w, 10, 2), bits(w, 5, 5), bits(w, 16, 5)
    _need((size == 3) == bool(sf))
    return set_general(0, w & 31, f'CRC32{"C" if w >> 12 & 1 else ""}({wreg(n)}, {general(sf, m)}, {1 << size})')
