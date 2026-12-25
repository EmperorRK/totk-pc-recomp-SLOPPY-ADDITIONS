"""V registers in C locals, for the functions recomp/emit.py emits (gen.py --v-locals K).

In plain C every V register is a field of the Cpu, which the C compiler has to store before each guest store and load
again afterwards (recomp/regs.py has the same reason for X registers). So each function keeps the K registers it names
most in a local array vr. A chunk made this way defines RT_VLOCALS, and then the macros and helpers of runtime/simd.h
take a register from vr if its bit in the function's constant VMASK is set, and from the Cpu if not. They only load and
store whole registers, so clang keeps each one in an XMM register.

The Cpu has to be current wherever other code looks at it. recomp/emit.py marks those places (recomp/ctext.py CALL, EXIT). Before
one, the function stores the locals it writes anywhere; VSYNC_OUT_D leaves out a register that was not written on the way
there, as the bits in vd_ say, which clang mostly knows at compile time. After a call it loads the locals again. A
callee preserves the lower halves of V8-V15 (AAPCS64) and a caller may not count on the upper ones, so with trust
those stay as they are.
"""
from collections import Counter

import ctext

LOCALS = 8   # K by default. There are 16 XMM registers: with all 32 in locals clang moves them to the stack all the time
             # (20 % more instructions), with 6 to 8 a quarter of the traffic with the Cpu goes. On a 7900X, 8 took 4 to
             # 6 % off the guest's time in a town.
CALLEE_SAVED = frozenset(range(8, 16))

# The vector types behind the lane slots, by element size
LANES = 'vu8', 'vu16', 'vu32', 'vu64'
# The slots as the accessors of runtime/simd.h. The marks depend on the function (fill)
FORMS = {
    **ctext.V_FIELDS,
    **{chr(ctext.V_WHOLE + r): f'VGET({r})' for r in range(32)}, **{chr(ctext.V_SET + r): f'VSET({r}, ' for r in range(32)},
    **{chr(first + 32 * size + r): f'{name}({r}, {LANES[size]}, ' for first, name in
       ((ctext.V_LANE, 'VLANE'), (ctext.V_SET_LANE, 'VLSET')) for size in range(4) for r in range(32)},
    ctext.V_LANE_END: ')', ctext.V_LANE_VALUE: ', ', ctext.V_SET_END: ')'}


def _registers():
    """{slot: (the registers it names, whether it writes them)}"""
    slots = {}
    for first, count, writes in ((ctext.V_READ, 1, False), (ctext.V_WRITE, 1, True), (ctext.V_READ_4, 4, False),
                                 (ctext.V_WRITE_4, 4, True), (ctext.V_WHOLE, 1, False), (ctext.V_SET, 1, True),
                                 *((ctext.V_LANE + 32 * size, 1, False) for size in range(4)),
                                 *((ctext.V_SET_LANE + 32 * size, 1, True) for size in range(4))):
        for r in range(32):
            slots[chr(first + r)] = [(r + k) % 32 for k in range(count)], writes
    return slots


REGISTERS = _registers()


def fill(text, count, trust, stats):
    """The C of a function's body with its V slots and marks filled: (the declarations at its top, the body, what
    stores the locals at its end). count: how many registers get a local; trust: a call preserves V8-V15."""
    slots = Counter(ctext.V_SLOT.findall(text))
    uses, written = Counter(), set()
    for slot, n in slots.items():
        if slot in REGISTERS:
            registers, writes = REGISTERS[slot]
            for r in registers:
                uses[r] += n
            if writes:
                written.update(registers)
    if not uses:
        return '', ctext.fill_v(text), ''
    local = sorted(sorted(uses, key=lambda r: (-uses[r], r))[:count])
    store = ''.join(f'VSYNC_OUT_D({r}); ' for r in local if r in written)
    load = ''.join(f'VSYNC_IN({r}); ' for r in local)
    again = ''.join(f'VSYNC_IN({r}); ' for r in local if not (trust and r in CALLEE_SAVED))
    stats['v_local_functions'] += 1
    stats['v_local_registers'] += len(local)
    for name, mark in ('v_exit_syncs', ctext.EXIT), ('v_call_syncs', ctext.CALL):
        if slots[mark]:
            stats[name] += slots[mark]
    # vb_: the Cpu's V registers from the middle, where one byte reaches half of them (runtime/simd.h RT_VBASE)
    declarations = (f'const unsigned VMASK = {sum(1 << r for r in local):#x}u; u128 vr[32]; unsigned vd_ = 0, *const vdp = &vd_; '
                    f'char *const vb_ = RT_VBASE(c); {load.rstrip()}')
    forms = {**FORMS, ctext.CALL: '{ ' + store, ctext.CALLED: f' {again}vd_ = 0; }}', ctext.EXIT: '{ ' + store,
             ctext.EXITED: ' }'}
    return declarations, ctext.fill_v(text, forms), store.rstrip()
