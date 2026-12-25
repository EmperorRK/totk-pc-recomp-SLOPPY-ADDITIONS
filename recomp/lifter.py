"""One A64 instruction as C: lift(w, pc).

ROWS follows the encoding tables of the Arm Architecture Reference Manual, with a function per row that writes the
C of its instructions; those of FP and SIMD are in recomp/simd_c.py. The C works on the guest's Cpu (runtime/cpu.h) through
register slots (recomp/ctext.py) and calls that header's helpers for flags, memory and the exclusive monitor. What the tables
do not have raises Unsupported, and recomp/module.py makes a trap of it, so a missing instruction shows when it runs.
"""
import simd_c
from arm64 import Encodings, Unsupported, bitmask_immediate, bits, ones, pc_relative, rotated, sext
from ctext import (condition, extended, general, general_only, number, plain, plus, set_general, set_x_or_sp, w as wreg,
                   w_or_sp, x, x_or_sp)


class Insn:
    """An instruction in C. kind: 'op' (falls through), 'b', 'bcond', 'bl', 'blr', 'br', 'ret' or 'trap'. text: the
    statements of an op or trap, with register slots; code: the same on the Cpu's fields; open_v: with only the V registers
    left open, as recomp/emit.py works on it. target: of a direct branch the address, of a blr or br the C of the register.
    cond: when a bcond is taken, as C."""
    __slots__ = 'kind', 'text', 'target', 'cond', '_open_v'

    def __init__(self, kind, text='', target=None, cond=None):
        self.kind, self.text, self.target, self.cond, self._open_v = kind, text, target, cond, None

    @property
    def open_v(self):
        if self._open_v is None:
            self._open_v = general_only(self.text)
        return self._open_v

    @property
    def code(self):
        return plain(self.text)


def _need(allocated):
    if not allocated:
        raise Unsupported


def _size(w):
    return 64 if w >> 31 else 32


def _fields(w):
    """Rd or Rt, Rn, Rm."""
    return w & 31, w >> 5 & 31, w >> 16 & 31


def _block(*statements):
    return '{ ' + ' '.join(statements) + ' }'


def _set(w, value, sp=False):
    """Writes Rd at the size bit 31 gives."""
    return set_general(w >> 31, w & 31, value, sp)


# ---------------------------------------------------------------- data processing, immediate

def adr(w, pc):
    return set_general(1, w & 31, number(pc_relative(w, pc) & ones(64)))


def add_sub_immediate(w, pc):
    subtract, flags = bits(w, 30, 1), bits(w, 29, 1)
    a = (x_or_sp if w >> 31 else w_or_sp)(bits(w, 5, 5))
    b = number(bits(w, 10, 12) << 12 * bits(w, 22, 1))
    if flags:
        return _set(w, f'{"subs" if subtract else "adds"}{_size(w)}(c, {a}, {b})')
    return _set(w, f'{a} {"-" if subtract else "+"} {b}', sp=True)


def logical_immediate(w, pc):
    size, opc = _size(w), bits(w, 29, 2)
    b = number(bitmask_immediate(bits(w, 22, 1), bits(w, 10, 6), bits(w, 16, 6), size))
    value = f'{general(w >> 31, bits(w, 5, 5))} {"&|^&"[opc]} {b}'
    return _set(w, f'logic{size}(c, {value})') if opc == 3 else _set(w, value, sp=True)


def move_wide(w, pc):
    opc, at = bits(w, 29, 2), 16 * bits(w, 21, 2)
    size, part = _size(w), bits(w, 5, 16) << at
    _need(opc != 1 and at < size)
    if opc == 3:   # MOVK
        return _set(w, f'({x(w & 31)} & {number(ones(64) ^ 0xFFFF << at)}) | {number(part)}')
    return _set(w, number(part if opc else part ^ ones(size)))   # MOVZ, MOVN


def bitfield(w, pc):
    """SBFM, BFM and UBFM: the bits immr to imms of Rn down to bit 0, or with imms < immr its bits 0 to imms up to bit
    size - immr. In both cases Rn rotated right by immr has them in place."""
    size, opc, immr, imms = _size(w), bits(w, 29, 2), bits(w, 16, 6), bits(w, 10, 6)
    _need(opc < 3 and bits(w, 22, 1) == w >> 31 and max(immr, imms) < size)
    count, at = (imms - immr + 1, 0) if imms >= immr else (imms + 1, size - immr)
    n = general(w >> 31, bits(w, 5, 5))
    value = f'ROR{size}({n}, {immr})' if immr else n
    field, above = number(ones(count) << at), number(ones(size) ^ ones(at + count))
    if opc == 2:
        return _set(w, f'{value} & {field}')
    if opc == 0:   # SBFM: bit imms of Rn fills what is above the field
        top = f'(uint{size}_t)(-(int{size}_t)(({n} >> {imms}) & 1))'
        return _set(w, f'({top} & {above}) | ({value} & {field})')
    old, moved = general(w >> 31, w & 31), rotated(ones(imms + 1), immr, size)
    inserted = f'(({old} & {number(moved ^ ones(size))}) | ({value} & {number(moved)}))'
    return _set(w, f'({old} & {above}) | ({inserted} & {number(ones(at + count))})')


def extract(w, pc):
    """EXTR: size bits of Rn:Rm from bit imms on."""
    sf, size, low = w >> 31, _size(w), bits(w, 10, 6)
    _need(bits(w, 22, 1) == sf and low < size)
    _, n, m = _fields(w)
    if not low:
        return _set(w, general(sf, m))
    return _set(w, f'({general(sf, m)} >> {low}) | ((uint{size}_t){general(sf, n)} << {size - low})')


# ---------------------------------------------------------------- data processing, register

def _shifted(w):
    """The shifted register operand."""
    sf, size, kind, by = w >> 31, _size(w), bits(w, 22, 2), bits(w, 10, 6)
    _need(by < size)
    m = general(sf, bits(w, 16, 5))
    if kind == 3:
        return f'ROR{size}({m}, {by})'
    if not by:
        return m
    if kind == 2:
        return f'(uint{size}_t)((int{size}_t){m} >> {by})'
    return f'({m} {">>" if kind else "<<"} {by})'


def logical_shifted(w, pc):
    size, opc, b = _size(w), bits(w, 29, 2), _shifted(w)
    if bits(w, 21, 1):   # BIC, ORN, EON, BICS
        b = f'(uint{size}_t)~{b}'
    value = f'{general(w >> 31, bits(w, 5, 5))} {"&|^&"[opc]} {b}'
    return _set(w, f'logic{size}(c, (uint{size}_t)({value}))' if opc == 3 else value)


def _add_sub(w, a, b, sp):
    size, subtract = _size(w), bits(w, 30, 1)
    if bits(w, 29, 1):
        return _set(w, f'{"subs" if subtract else "adds"}{size}(c, {a}, (uint{size}_t)({b}))')
    return _set(w, f'{a} {"-" if subtract else "+"} {b}', sp)


def add_sub_shifted(w, pc):
    _need(bits(w, 22, 2) != 3)
    return _add_sub(w, general(w >> 31, bits(w, 5, 5)), _shifted(w), False)


def add_sub_extended(w, pc):
    _, n, m = _fields(w)
    by = bits(w, 10, 3)
    _need(by <= 4)
    b = extended(m, bits(w, 13, 3), by)
    if w >> 31:
        return _add_sub(w, x_or_sp(n), b, True)
    return _add_sub(w, w_or_sp(n), f'(uint32_t)({b})', True)


def add_sub_carry(w, pc):
    _, n, m = _fields(w)
    helper = f'{"sbc" if bits(w, 30, 1) else "adc"}{"s" if bits(w, 29, 1) else ""}{_size(w)}'
    return _set(w, f'{helper}(c, {general(w >> 31, n)}, {general(w >> 31, m)})')


def conditional_compare(w, pc):
    """CCMN and CCMP, with a register or a number: the flags of the compare if the condition holds, else those given."""
    _, n, m = _fields(w)
    b = number(m) if bits(w, 11, 1) else general(w >> 31, m)
    helper = f'{"subs" if bits(w, 30, 1) else "adds"}{_size(w)}'
    return (f'if ({condition(bits(w, 12, 4))}) (void){helper}(c, {general(w >> 31, n)}, {b}); '
            f'else c->nzcv = {number((w & 15) << 28)};')


def conditional_select(w, pc):
    _, n, m = _fields(w)
    b = general(w >> 31, m)
    otherwise = (b, f'{b} + 1', f'~{b}', f'-{b}')[bits(w, 30, 1) << 1 | bits(w, 10, 1)]   # CSEL, CSINC, CSINV, CSNEG
    return _set(w, f'({condition(bits(w, 12, 4))}) ? {general(w >> 31, n)} : (uint{_size(w)}_t)({otherwise})')


def one_source(w, pc):
    sf, size, opcode = w >> 31, _size(w), bits(w, 10, 6)
    reverse = ('rev32_64', '__builtin_bswap64') if sf else ('__builtin_bswap32', None)   # REV32 and REV, or REV
    helpers = f'rbit{size}', f'rev16_{size}', *reverse, f'clz{size}', f'cls{size}'
    _need(opcode < len(helpers) and helpers[opcode])
    return _set(w, f'{helpers[opcode]}({general(sf, bits(w, 5, 5))})')


def two_sources(w, pc):
    size, opcode = _size(w), bits(w, 10, 6)
    if opcode >> 3 == 0b010:
        return simd_c.crc(w)
    _, n, m = _fields(w)
    a, b = general(w >> 31, n), general(w >> 31, m)
    by = f'{b} & {size - 1}'
    values = {0b000010: f'udiv{size}({a}, {b})', 0b000011: f'sdiv{size}({a}, {b})',
              0b001000: f'{a} << ({by})', 0b001001: f'{a} >> ({by})',             # LSLV, LSRV
              0b001010: f'(uint{size}_t)((int{size}_t){a} >> ({by}))',            # ASRV
              0b001011: f'ROR{size}({a}, {by})'}
    _need(opcode in values)
    return _set(w, values[opcode])


def multiply_add(w, pc):
    """Ra + Rn * Rm or Ra - Rn * Rm, or the upper half of the 128-bit product."""
    sf, opcode, subtract, a = w >> 31, bits(w, 21, 3), bits(w, 15, 1), bits(w, 10, 5)
    _, n, m = _fields(w)
    _need(sf or not opcode)
    if opcode == 0b000:   # MADD, MSUB
        product = f'{general(sf, n)} * {general(sf, m)}'
    elif opcode == 0b001:   # SMADDL, SMSUBL
        product = f'(uint64_t)((int64_t)(int32_t){wreg(n)} * (int64_t)(int32_t){wreg(m)})'
    elif opcode == 0b101:   # UMADDL, UMSUBL
        product = f'(uint64_t){wreg(n)} * (uint64_t){wreg(m)}'
    else:
        _need(opcode in (0b010, 0b110) and not subtract)
        wide = '(unsigned __int128){} * {}' if opcode == 0b110 else '(__int128)(int64_t){} * (__int128)(int64_t){}'
        return _set(w, f'(uint64_t)(({wide.format(x(n), x(m))}) >> 64)')   # UMULH, SMULH
    return _set(w, f'{general(sf, a)} {"-" if subtract else "+"} {product}')


# ---------------------------------------------------------------- branches

def _distance(w, count):
    """The distance of a branch with a count-bit immediate at bit 5."""
    return 4 * sext(bits(w, 5, count), count)


def branch(w, pc):
    return Insn('bl' if w >> 31 else 'b', target=pc + 4 * sext(bits(w, 0, 26), 26) & ones(64))


def branch_condition(w, pc):
    target, cond = pc + _distance(w, 19), w & 15
    return Insn('bcond', target=target, cond=condition(cond)) if cond < 14 else Insn('b', target=target)


def compare_branch(w, pc):
    value = plain(general(w >> 31, w & 31))
    return Insn('bcond', target=pc + _distance(w, 19), cond=f'{value} {"!=" if bits(w, 24, 1) else "=="} 0')


def test_branch(w, pc):
    bit = bits(w, 31, 1) << 5 | bits(w, 19, 5)
    return Insn('bcond', target=pc + _distance(w, 14),
                cond=f'(({plain(x(w & 31))} >> {bit}) & 1) {"!=" if bits(w, 24, 1) else "=="} 0')


def branch_register(kind):
    return lambda w, pc: Insn(kind, target=plain(x(bits(w, 5, 5))) if kind != 'ret' else None)


# ---------------------------------------------------------------- system

def supervisor_call(w, pc):
    return f'rt_svc(c, {bits(w, 5, 16)}, {number(pc)});'


def breakpoint_(w, pc):
    return Insn('trap', f'rt_brk(c, {bits(w, 5, 16)}, {number(pc)});')


def hint(w, pc):
    return '/* hint */'


def barrier(w, pc):
    if bits(w, 5, 3) == 2:   # CLREX
        return 'c->excl_addr = ~0ull;'
    return '__atomic_thread_fence(__ATOMIC_SEQ_CST);'


def system_operation(w, pc):
    """SYS, by op1:CRn:CRm:op2. Cache maintenance does nothing in normal execution, but while a plugin's init runs it writes
    back the aliases of MapProcessMemory, so that reads of the code see what was written through them."""
    operation, address = bits(w, 5, 14), x(w & 31)
    if operation == 0x1BA1:   # DC ZVA
        return f'memset((void*)(uintptr_t)({address} & ~63ull), 0, 64);'
    if operation in (0x1BA9, 0x1BD1, 0x1BD9, 0x1BF1):   # IC IVAU, DC CVAC, DC CVAU, DC CIVAC
        return f'rt_cache_sync({address});'
    return '/* cache maintenance */'


# System registers by o0:op1:CRn:CRm:op2: what a read gives, and the C of a write
READS = {0x5E83: 'c->tpidrro',         # TPIDRRO_EL0, the thread local region
         0x5E82: 'c->tpidr',           # TPIDR_EL0
         0x5F00: '19200000ull',        # CNTFRQ_EL0
         0x5F01: 'rt_ticks()',         # CNTPCT_EL0
         0x5F02: 'rt_ticks()',         # CNTVCT_EL0
         0x5A10: 'c->nzcv', 0x5A20: 'c->fpcr', 0x5A21: 'c->fpsr',
         0x5807: '4ull',               # DCZID_EL0: DC ZVA clears 64 bytes
         0x5801: '0x8444c004ull'}      # CTR_EL0: 64-byte cache lines
WRITES = {0x5E82: 'c->tpidr = {v};', 0x5A10: 'c->nzcv = {v} & 0xf0000000ull;',
          0x5A20: f'c->fpcr = {{v}} & 0x7c00000ull; rt_fpcr_sync(c); RT_FPCR_NOTE(c, {x(30)});',
          0x5A21: 'c->fpsr = {v} & 0xf800009full;'}


def read_system_register(w, pc):
    _need(bits(w, 5, 15) in READS)
    return set_general(1, w & 31, READS[bits(w, 5, 15)])


def write_system_register(w, pc):
    _need(bits(w, 5, 15) in WRITES)
    return WRITES[bits(w, 5, 15)].format(v=x(w & 31))


# ---------------------------------------------------------------- loads and stores

def _loaded(address, size, signed):
    """size bytes from address extended to 64 bits."""
    value = f'LD{8 * size}({address})'
    return f'(int64_t)(int{8 * size}_t){value}' if signed else value


def load_literal(w, pc):
    opc, address = w >> 30, number(pc + _distance(w, 19))
    if opc == 3:
        return '/* prfm */'
    return set_general(opc != 0, w & 31, _loaded(address, 8 if opc == 1 else 4, opc == 2))   # LDR W, LDR X, LDRSW


def _access(w, pc, address, new_base=None):
    """The load or store of one register at address. The base register gets its new value first, so that a load into the
    same register wins."""
    size, opc, t = 1 << (w >> 30), bits(w, 22, 2), w & 31
    if size == 8 and opc >= 2:
        return '/* prfm */'
    _need(size < 4 or opc < 3)
    after = [set_x_or_sp(bits(w, 5, 5), new_base)] if new_base else []
    if not opc:
        return _block(f'uint64_t ea = {address};', f'ST{8 * size}(ea, {general(size == 8, t)});', *after)
    value = _loaded('ea', size, opc >= 2)
    if opc >= 2:
        value = '(uint64_t)' + value
    return _block(f'uint64_t ea = {address};', f'uint64_t v = {value};', *after, set_general(opc != 3, t, 'v'))


def access_scaled(w, pc):
    return _access(w, pc, f'{x_or_sp(bits(w, 5, 5))} + {number(bits(w, 10, 12) << (w >> 30))}')


def access_unscaled(w, pc):
    """With an offset of 9 bits: bits 10 and 11 are 0 (LDUR and the like), 1 post-index, 2 LDTR and the like, 3 pre-index."""
    base, mode = x_or_sp(bits(w, 5, 5)), bits(w, 10, 2)
    moved = plus(base, sext(bits(w, 12, 9), 9))
    if mode == 1:
        return _access(w, pc, base, moved)
    return _access(w, pc, moved, 'ea' if mode == 3 else None)


def access_register(w, pc):
    _, n, m = _fields(w)
    option = bits(w, 13, 3)
    _need(option & 2)
    return _access(w, pc, f'{x_or_sp(n)} + {extended(m, option, (w >> 30) * bits(w, 12, 1))}')


def access_pair(w, pc):
    opc, mode, t2 = w >> 30, bits(w, 23, 2), bits(w, 10, 5)
    t, n, _ = _fields(w)
    load, size = bits(w, 22, 1), 8 if opc == 2 else 4
    _need(opc != 3 and (load or opc != 1))
    base, offset = x_or_sp(n), size * sext(bits(w, 15, 7), 7)
    after = {1: [set_x_or_sp(n, plus('ea', offset))], 3: [set_x_or_sp(n, 'ea')]}.get(mode, [])   # post-, pre-index
    address = f'uint64_t ea = {base if mode == 1 else plus(base, offset)};'
    if load:   # both before the first write, as one of them may be the base
        a, b = (_loaded(at, size, opc == 1) for at in ('ea', f'ea + {size}'))
        return _block(address, f'uint64_t a = {a}, b = {b};', *after, set_general(1, t, 'a'), set_general(1, t2, 'b'))
    stores = (f'ST{8 * size}({at}, {general(size == 8, r)});' for at, r in (('ea', t), (f'ea + {size}', t2)))
    return _block(address, *stores, *after)


def store_tag(w, pc):
    """STG, post-index, with an offset or pre-index. Horizon runs without memory tagging, so only the new base remains."""
    base, mode = bits(w, 5, 5), bits(w, 10, 2)
    if mode == 2:
        return '/* stg */'
    offset = 16 * sext(bits(w, 12, 9), 9)
    return f'{set_x_or_sp(base, f"{x_or_sp(base)} + {number(offset & ones(64))}")} /* stg */'


# ---------------------------------------------------------------- atomic accesses

def _status(s, store):
    """The store of an exclusive pair or register, with its result in Ws."""
    return _block(f'uint32_t st = {store};', set_general(0, s, 'st'))


def exclusive(w, pc):
    """LDXR, LDAXR, STXR, STLXR. The helpers always order as the acquire and release forms do."""
    t, n, s = _fields(w)
    size, address = 8 << (w >> 30), x_or_sp(n)
    if bits(w, 22, 1):
        return set_general(1, t, f'ldx{size}(c, {address})')
    return _status(s, f'stx{size}(c, {address}, {x(t)})')


def ordered(w, pc):
    """LDAR, STLR and the LORegion forms."""
    t, n, _ = _fields(w)
    size = 8 << (w >> 30)
    if bits(w, 22, 1):
        return set_general(1, t, f'lda{size}({x_or_sp(n)})')
    return f'stl{size}({x_or_sp(n)}, {x(t)});'


def _pair_value(wide, low, high):
    """Two registers as one number."""
    if wide:
        return f'((__uint128_t){x(high)} << 64) | {x(low)}'
    return f'(uint64_t){wreg(low)} | ((uint64_t){wreg(high)} << 32)'


def _set_pair(wide, low, high, value):
    if wide:
        return set_general(1, low, f'(uint64_t){value}'), set_general(1, high, f'(uint64_t)({value} >> 64)')
    return set_general(0, low, value), set_general(0, high, f'{value} >> 32')


def exclusive_pair(w, pc):
    """LDXP, LDAXP, STXP, STLXP: two W registers are one 64-bit access, two X registers one of 128 bits."""
    t, n, s = _fields(w)
    t2, wide, address = bits(w, 10, 5), bits(w, 30, 1), x_or_sp(n)
    if bits(w, 22, 1):
        load = f'__uint128_t p = ldxp128(c, {address});' if wide else f'uint64_t p = ldx64(c, {address});'
        return _block(load, *_set_pair(wide, t, t2, 'p'))
    if wide:
        return _status(s, f'stxp128(c, {address}, {x(t)}, {x(t2)})')
    return _status(s, f'stx64(c, {address}, {_pair_value(0, t, t2)})')


def _compare_exchange(kind, address, expected, new, *after):
    """expected gets the old value of the memory."""
    return _block(f'{kind} e = {expected};',
                  f'__atomic_compare_exchange_n(({kind} *)(uintptr_t)({address}), &e, {new}, 0, __ATOMIC_SEQ_CST, '
                  '__ATOMIC_SEQ_CST);', *after)


def compare_and_swap(w, pc):
    t, n, s = _fields(w)
    size = 8 << (w >> 30)
    kind = f'uint{size}_t'
    return _compare_exchange(kind, x_or_sp(n), f'({kind}){x(s)}', f'({kind}){x(t)}', set_general(size == 64, s, 'e'))


def compare_and_swap_pair(w, pc):
    t, n, s = _fields(w)
    wide = bits(w, 30, 1)
    _need(not (t | s) & 1)
    return _compare_exchange('__uint128_t' if wide else 'uint64_t', x_or_sp(n), _pair_value(wide, s, s + 1),
                             _pair_value(wide, t, t + 1), *_set_pair(wide, s, s + 1, 'e'))


ORDER = '__ATOMIC_RELAXED', '__ATOMIC_RELEASE', '__ATOMIC_ACQUIRE', '__ATOMIC_ACQ_REL'   # by the bits A and R


def atomic(w, pc):
    """LDADD, LDCLR, LDEOR, LDSET, LDSMAX, LDSMIN, LDUMAX, LDUMIN and SWP: Rt gets the old value of the memory."""
    t, n, s = _fields(w)
    size, opcode, order = 8 << (w >> 30), bits(w, 12, 4), ORDER[bits(w, 22, 2)]
    kind = f'uint{size}_t'
    operand = f'({kind}){"~" if opcode == 1 else ""}{x(s)}'   # LDCLR clears the bits set in Rs
    if 4 <= opcode < 8:
        value = f'atomic_{("smax", "smin", "umax", "umin")[opcode - 4]}{size}({x_or_sp(n)}, {operand})'
    else:
        _need(opcode <= 8)
        name = 'exchange_n' if opcode == 8 else f'fetch_{("add", "and", "xor", "or")[opcode]}'
        value = f'__atomic_{name}(({kind} *)(uintptr_t)({x_or_sp(n)}), {operand}, {order})'
    return set_general(size == 64, t, value)


# ---------------------------------------------------------------- encodings

def _reserved(w, pc):
    """Padding, a compiler's trap words, or data in .text: a trap if it is ever run."""
    return Insn('trap', f'rt_udf(c, {number(pc)});')


# (mask, value, name, function). A function gives an Insn, or the C of an op.
ROWS = (
    # data processing, immediate
    (0x1F000000, 0x10000000, 'PC-relative address', adr),
    (0x1F800000, 0x11000000, 'add or subtract immediate', add_sub_immediate),
    (0x1F800000, 0x12000000, 'logical immediate', logical_immediate),
    (0x1F800000, 0x12800000, 'move wide', move_wide),
    (0x1F800000, 0x13000000, 'bitfield', bitfield),
    (0x7FA00000, 0x13800000, 'extract', extract),
    # data processing, register
    (0x1F000000, 0x0A000000, 'logical shifted register', logical_shifted),
    (0x1F200000, 0x0B000000, 'add or subtract shifted register', add_sub_shifted),
    (0x1FE00000, 0x0B200000, 'add or subtract extended register', add_sub_extended),
    (0x1FE0FC00, 0x1A000000, 'add or subtract with carry', add_sub_carry),
    (0x3FE00410, 0x3A400000, 'conditional compare', conditional_compare),
    (0x3FE00800, 0x1A800000, 'conditional select', conditional_select),
    (0x7FFF0000, 0x5AC00000, 'one source', one_source),
    (0x7FE00000, 0x1AC00000, 'two sources', two_sources),
    (0x7F000000, 0x1B000000, 'three sources', multiply_add),
    # branches and system
    (0x7C000000, 0x14000000, 'branch', branch),
    (0xFF000010, 0x54000000, 'conditional branch', branch_condition),
    (0x7E000000, 0x34000000, 'compare and branch', compare_branch),
    (0x7E000000, 0x36000000, 'test and branch', test_branch),
    (0xFFFFFC1F, 0xD61F0000, 'branch to register', branch_register('br')),
    (0xFFFFFC1F, 0xD63F0000, 'call to register', branch_register('blr')),
    (0xFFFFFC1F, 0xD65F0000, 'return', branch_register('ret')),
    (0xFFE0001F, 0xD4000001, 'supervisor call', supervisor_call),
    (0xFFE0001F, 0xD4200000, 'breakpoint', breakpoint_),
    (0xFFFFF01F, 0xD503201F, 'hint', hint),
    (0xFFFFF01F, 0xD503301F, 'barrier', barrier),
    (0xFFF80000, 0xD5080000, 'system operation', system_operation),
    (0xFFF00000, 0xD5300000, 'read of a system register', read_system_register),
    (0xFFF00000, 0xD5100000, 'write of a system register', write_system_register),
    # loads and stores
    (0x3F000000, 0x39000000, 'load or store', access_scaled),
    (0x3F200000, 0x38000000, 'load or store', access_unscaled),
    (0x3F200C00, 0x38200800, 'load or store', access_register),
    (0x3E000000, 0x28000000, 'load or store pair', access_pair),
    (0x3F000000, 0x18000000, 'load literal', load_literal),
    (0x3FA00000, 0x08000000, 'exclusive load or store', exclusive),
    (0x3FA00000, 0x08800000, 'ordered load or store', ordered),
    (0xBFA00000, 0x88200000, 'exclusive load or store pair', exclusive_pair),
    (0x3FA00000, 0x08A00000, 'compare and swap', compare_and_swap),
    (0xBFA00000, 0x08200000, 'compare and swap pair', compare_and_swap_pair),
    (0x3F200C00, 0x38200000, 'atomic access', atomic),
    (0xFFE00400, 0xD9200400, 'store tag', store_tag),
    (0xFFE00C00, 0xD9200800, 'store tag', store_tag),
    # FP and SIMD
    *simd_c.ENCODINGS,
    # nothing yet, and SVE
    (0x18000000, 0x00000000, 'reserved', _reserved),
)
ENCODINGS = Encodings(ROWS)


def lift(w, pc):
    """The instruction word w at pc as an Insn."""
    out = ENCODINGS.translate(w, pc)
    return Insn('op', out) if isinstance(out, str) else out
