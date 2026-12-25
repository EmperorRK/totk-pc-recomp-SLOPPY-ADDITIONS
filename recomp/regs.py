"""X registers and SP in C locals, for the functions recomp/emit.py emits.

In the lifter's C every general register is a field of the Cpu (c->x[n], c->sp). The C compiler has to store such a field
before each guest store and load it again afterwards, because a guest store goes through a pointer that may point at the
Cpu. A local variable whose address nobody takes has no such trouble and lives in a host register. So each function keeps
the registers it names most in locals: x<n>, and sp_ for SP. The others stay in the Cpu.

The Cpu must be current wherever other code looks at it. Before a call, an SVC, a trap, a return and a tail call, the
function stores the locals it has changed since it last did so (a spill). After an SVC it loads every local again. After
a call it loads only the registers a callee may change: AAPCS64 makes it preserve X19-X29 and SP. TotK keeps that rule:
main and subsdk0 import neither longjmp nor the C++ unwinder, nothing calls sdk's longjmp, __cxa_throw and _Unwind_*
directly, and the runtime changes no register above X3 of a running thread except X30, which rt_call puts back
(runtime/hostfn.c). A guest fiber runs on a host fiber with a Cpu of its own (runtime/kernel.c), and ExitThread leaves
through longjmp and does not come back. gen.py --no-callee-saved-trust loads those registers too.

plan() finds what each spill has to store: a register is dirty at an instruction when some path from the function's entry
or from the last sync writes it. Storing a clean register costs time and changes nothing (it equals the Cpu), so
whatever the plan cannot tell counts as dirty.

The plan works on sets of registers. Only named(), written() and Plan.resolve() read C text, which is safe because the
lifter writes a register by plain assignment alone and never takes the address of one.
"""
import re
from collections import Counter

from flow import forward, members

SP = 31   # SP's number in the register sets, its place behind X0-X30 in the Cpu
LOCALS = 6   # locals per function by default: with more, clang moves them to the stack and the spills remain (measured
             # on 300 hot functions of TotK: 4 to 6 give the fewest instructions and memory operands)
CALLEE_SAVED = frozenset([*range(19, 30), SP])

# Placeholders recomp/emit.py writes into an instruction's C, which Plan.resolve() turns into statements: store the dirty
# locals; load all locals; load those a call may have changed.
SPILL, RELOAD, RELOAD_CALL = '\0S', '\0R', '\0C'
SYNC = re.compile('\0[SRC]')
# The helpers of the runtime that an 'op' or trap of the lifter calls with the Cpu
ESCAPE = re.compile(r'\brt_(?:svc|brk|udf)\(c\b')

FIELD = [f'c->x[{r}]' for r in range(31)] + ['c->sp']
LOCAL = [f'x{r}' for r in range(31)] + ['sp_']
NUMBER = {field: r for r, field in enumerate(FIELD)}
REGISTER = re.compile(r'c->(?:x\[\d+\]|sp\b)')
ASSIGNED = re.compile(r'(c->(?:x\[\d+\]|sp))\s*=(?!=)')

LOAD = [f' {local} = {field};' for local, field in zip(LOCAL, FIELD)]
STORE = [f'{field} = {local}; ' for local, field in zip(LOCAL, FIELD)]


def named(text):
    """The registers in text, one entry per mention."""
    return [NUMBER[field] for field in REGISTER.findall(text)]


def written(text):
    """The set of registers text assigns to."""
    return {NUMBER[field] for field in ASSIGNED.findall(text)}


class Plan:
    """The registers a function keeps in locals and what each of its instructions stores at a sync."""

    def __init__(self, regs, spill, kept):
        self.regs = regs     # in ascending order
        self.spill = spill   # per instruction, the registers a SPILL in it stores, in ascending order
        self.kept = kept     # the registers a call preserves
        self._names = {FIELD[r]: LOCAL[r] for r in regs}
        self._loads = {RELOAD: ''.join(LOAD[r] for r in regs),
                       RELOAD_CALL: ''.join(LOAD[r] for r in regs if r not in kept)}

    def decl(self):
        """The declaration at the top of the function, which loads the locals; '' without any."""
        return f'uint64_t {", ".join(f"{LOCAL[r]} = {FIELD[r]}" for r in self.regs)};' if self.regs else ''

    def resolve(self, i, text):
        """The C text of instruction i on the locals, its placeholders replaced."""
        names = self._names
        text = REGISTER.sub(lambda m: names.get(m[0], m[0]), text)
        if '\0' not in text:
            return text
        stores = ''.join([STORE[r] for r in self.spill[i]])
        return SYNC.sub(lambda m: stores if m[0] == SPILL else self._loads[m[0]], text)


def choose(uses, count):
    """The count registers with the most mentions in uses, a Counter; the lower number wins a tie."""
    return set(sorted(uses, key=lambda r: (-uses[r], r))[:count])


def plan(texts, succ, clean, n_locals=LOCALS, kept=CALLEE_SAVED):
    """The Plan of a function. texts[i]: the C of instruction i with its placeholders; succ[i]: the instructions that may
    follow it; clean: the instructions after which every local equals the Cpu (they spill and load on every path through
    them); n_locals: how many registers get a local; kept: the registers a call preserves."""
    uses = Counter()
    for text in texts:
        uses.update(named(text))
    regs = choose(uses, n_locals)
    writes = [sum(1 << r for r in written(text) & regs) for text in texts]
    dirty = forward(succ, [i not in clean for i in range(len(texts))],
                    [0 if i in clean else w for i, w in enumerate(writes)])
    everything = 0
    for w in writes:
        everything |= w
    spill = []
    for text, before, own in zip(texts, dirty, writes):
        if SPILL not in text:
            spill.append(())
        elif before is None:   # the flow does not show how control gets here
            spill.append(members(everything))
        else:   # what the instruction itself writes may come before its spill, as x30 does in a call
            spill.append(members(before | own))
    return Plan(sorted(regs), spill, kept)
