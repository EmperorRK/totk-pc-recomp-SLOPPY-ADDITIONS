"""C text of one instruction, with the registers left open.

The lifter does not write `c->x[3]` into its C but a slot: a character of a private-use area that stands for the register and
says whether the C reads or writes it. So a pass sees the registers of an instruction without parsing C, and can put a local
variable in their place, while the code that writes C stays plain f-strings. plain() fills the slots with the fields of the
Cpu (runtime/cpu.h), general_only() just those of X registers and SP.

A V register has more kinds of slot, as the C reaches it in more ways: by its number, as an argument of the macros and
helpers of runtime/simd.h, as a whole, and one lane of it. recomp/vlocals.py fills them.

Expressions are of type uint64_t, or uint32_t for a W register, unless they say otherwise.
"""
import re

SP = 31                          # its number among the slots; ZR has none, it is the constant 0
READ, WRITE = 0xE000, 0xE020     # the first slot of each kind
FIELDS = [f'c->x[{r}]' for r in range(31)] + ['c->sp']
SLOT = re.compile('[\ue000-\ue03f]')
_FILL = {chr(first + r): field for first in (READ, WRITE) for r, field in enumerate(FIELDS)}

# V registers: the first slot of each kind. By number: read, written (some helpers read it too), and the first of four
# registers in a row, which a helper may read or write
V_READ, V_WRITE, V_READ_4, V_WRITE_4 = 0xE040, 0xE060, 0xE080, 0xE0A0
V_WHOLE, V_SET = 0xE0C0, 0xE0E0          # the whole register: its value; the start of a statement that writes it
V_LANE, V_SET_LANE = 0xE100, 0xE180      # one lane, by element size and register: its value; the start of a write
V_LANE_END, V_LANE_VALUE, V_SET_END = '\ue200\ue201\ue202'   # behind the lane number, there in a write, behind the value written
# Marks of recomp/emit.py around a call and around a return or tail call, where the Cpu has to be current
CALL, CALLED, EXIT, EXITED = '\ue203\ue204\ue205\ue206'
V_SLOT = re.compile('[\ue040-\ue206]')

LANES = 'uint8_t', 'sa16', 'sa32', 'sa64'   # element types that may alias a register (runtime/simd.h)

# The V slots on the Cpu's fields
V_FIELDS = {
    **{chr(first + r): str(r) for first in (V_READ, V_WRITE, V_READ_4, V_WRITE_4) for r in range(32)},
    **{chr(V_WHOLE + r): f'c->v[{r}]' for r in range(32)}, **{chr(V_SET + r): f'c->v[{r}] = ' for r in range(32)},
    **{chr(first + 32 * size + r): f'(({LANES[size]} *)&c->v[{r}])[' for first in (V_LANE, V_SET_LANE)
       for size in range(4) for r in range(32)},
    V_LANE_END: ']', V_LANE_VALUE: '] = ', V_SET_END: '', CALL: '', CALLED: '', EXIT: '', EXITED: ''}

CONDITIONS = 'EQ', 'NE', 'CS', 'CC', 'MI', 'PL', 'VS', 'VC', 'HI', 'LS', 'GE', 'LT', 'GT', 'LE'


def general_only(text):
    """text with the Cpu's fields in the slots of X registers and SP."""
    return SLOT.sub(lambda slot: _FILL[slot[0]], text)


def fill_v(text, forms=V_FIELDS):
    """text with forms, {slot: C}, in the slots of V registers and the marks."""
    return V_SLOT.sub(lambda slot: forms[slot[0]], text)


def plain(text):
    """text with the Cpu's fields in all slots."""
    return fill_v(general_only(text))


def number(v):
    return f'0x{v:x}ull'


def x_or_sp(r):
    """The value of a 64-bit register where number 31 is SP."""
    return chr(READ + r)


def x(r):
    """The value of a 64-bit register where number 31 is ZR."""
    return chr(READ + r) if r != 31 else '0ull'


def w(r):
    return '(uint32_t)' + chr(READ + r) if r != 31 else '0u'


def w_or_sp(r):
    return '(uint32_t)' + chr(READ + r)


def general(sf, r):
    """A register operand of 64 bits, or 32 without sf."""
    return x(r) if sf else w(r)


def set_x_or_sp(r, value):
    """The statement that writes a 64-bit register where number 31 is SP."""
    return f'{chr(WRITE + r)} = {value};'


def set_general(sf, r, value, sp=False):
    """The statement that writes a register; a 32-bit write clears the upper half. sp: number 31 is SP, not ZR."""
    if r == 31 and not sp:
        return f'(void)({value});'
    return set_x_or_sp(r, f'({"uint64_t" if sf else "uint32_t"})({value})')


def plus(base, offset):
    """base plus a number that may be negative."""
    return f'{base} + {offset}' if offset >= 0 else f'{base} - {-offset}'


EXTEND = '(uint64_t)(uint8_t)', '(uint64_t)(uint16_t)', '(uint64_t)(uint32_t)', '', \
         '(uint64_t)(int64_t)(int8_t)', '(uint64_t)(int64_t)(int16_t)', '(uint64_t)(int64_t)(int32_t)', ''


def extended(r, option, shift):
    """The extended register operand: UXTB, UXTH, UXTW, UXTX, SXTB, SXTH, SXTW or SXTX of r, shifted left."""
    value = EXTEND[option] + x(r)
    return f'({value} << {shift})' if shift else value


def condition(cond):
    """The condition of a B.cond, CSEL or the like on the flags; AL and NV always hold."""
    return f'COND_{CONDITIONS[cond]}(c)' if cond < 14 else '1'


def v(r):
    """The number of a V register the C reads."""
    return chr(V_READ + r)


def v_out(r):
    """The number of one it writes."""
    return chr(V_WRITE + r)


def v4(r):
    """The number of the first of up to four registers in a row the C reads; 0 follows 31."""
    return chr(V_READ_4 + r)


def v4_out(r):
    """The same for registers it writes."""
    return chr(V_WRITE_4 + r)


def v_whole(r):
    """The value of a V register, a u128."""
    return chr(V_WHOLE + r)


def set_v(r, value):
    """The statement that writes a V register."""
    return f'{chr(V_SET + r)}{value}{V_SET_END};'


def v_lane(size, r, index):
    """The value of one lane; size: of its elements, as a power of two in bytes."""
    return f'{chr(V_LANE + 32 * size + r)}{index}{V_LANE_END}'


def set_v_lane(size, r, index, value):
    """The statement that writes one lane; the others keep their values."""
    return f'{chr(V_SET_LANE + 32 * size + r)}{index}{V_LANE_VALUE}{value}{V_SET_END};'
