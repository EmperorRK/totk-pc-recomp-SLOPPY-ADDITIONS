"""Find the loops of the game in which one thread waits for another, for the `spin` lines of a patch table.

    python tools/spin_waits.py --exefs build/extracted/v143/exefs --patches recomp/patches-v143.txt
                               [--modules main,subsdk0,sdk]

On the Switch a thread that waits in a loop has a core to itself or gets pushed off it. Here it would sit on one of the
few cores the game has while the thread it waits for may need that very core. The generated code therefore passes
rt_spin_gate (runtime/kern_core.c) each time such a loop starts over, and after a while the gate lets another thread in.

What makes a loop a wait: going round once changes nothing, so the next round does exactly the same, until it reads
something from memory that another thread changed. This script follows every way round a loop, up to WINDOW bytes long,
and keeps track of what each register holds in terms of what it held at the start. A way round is a "pass". A loop is a
wait when its passes read memory and

  - every register that some pass reads before writing it still holds its old value,
  - every counter or lock the pass changed with an exclusive store is back at its old value (a lock taken and released,
    one added and taken off again), and
  - every plain store writes a value that is the same in each pass to an address that is the same in each pass.

Calls, system calls, waits for an event and atomic instructions end a way without a pass. So does a loop inside the
loop that is a wait itself; a way through any other inner loop is no pass either, as that loop does something. An exclusive store is taken to succeed, as one
that fails only tries again. Loops that start over when another thread got in between two reads count as well: they
wait for nobody, but threads that fight over one place also do better taking turns. Places the patch table changes are kept out, as the patched code would be something else.

Needs capstone, so the result is kept in the patch tables, and the installer does not search.
"""
import argparse
import re
import sys
from pathlib import Path

from capstone import CS_ARCH_ARM64, CS_MODE_ARM, Cs
from capstone.arm64 import ARM64_OP_IMM, ARM64_OP_MEM, ARM64_OP_REG

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'recomp'))

import patches  # noqa: E402
from layout import layout  # noqa: E402
from nso import Nso  # noqa: E402

WINDOW = 512          # bytes from a loop's head to its last branch back
MOST_PASSES = 256     # a loop with more ways round is left alone
MOST_STEPS = 4096     # and so is one that takes more instructions to follow
MOST_STORES = 4       # plain stores in one loop

FLAGS = 'nzcv'
COMPARES = {'cmp', 'cmn', 'tst', 'fcmp', 'fcmpe'}
CONDITIONAL_COMPARES = {'ccmp', 'ccmn', 'fccmp', 'fccmpe'}
EXCLUSIVE_LOADS, EXCLUSIVE_STORES = {'ldxr', 'ldaxr'}, {'stxr', 'stlxr'}
PLAIN_STORES = {'str', 'strb', 'strh', 'stur', 'sturb', 'sturh'}
KEEPS_OLD_BITS = {'movk', 'bfi', 'bfxil', 'bfm', 'bfc', 'ins', 'mov.b', 'mov.h', 'mov.s', 'mov.d'}
ATOMIC = re.compile(r'(cas|swp|ld(add|clr|eor|set|[su](max|min)))')
SYSTEM = {'mrs', 'msr', 'sys', 'sysl', 'wfe', 'wfi', 'sev', 'sevl', 'dc', 'ic', 'at', 'tlbi'}


class TooMany(Exception):
    """The loop has more ways round than this script follows."""


class DeadEnd(Exception):
    """This way does not lead round the loop."""


# ---------------------------------------------------------------- branches, read from the instruction words

def signed(word, low, bits):
    value = word >> low & (1 << bits) - 1
    return value - (value >> bits - 1 << bits)


def branch(word):
    """(distance in bytes, whether it may also go on to the next instruction) of a direct branch, else None."""
    if word >> 26 == 0b000101:                              # b
        return signed(word, 0, 26) * 4, False
    if word >> 24 == 0x54 or word >> 25 & 0x3F == 0b011010:   # b.cond, cbz and cbnz
        return signed(word, 5, 19) * 4, True
    if word >> 25 & 0x3F == 0b011011:                       # tbz and tbnz
        return signed(word, 5, 14) * 4, True
    return None


def surely_ends(word):
    """Calls, returns, exceptions and stores of register pairs, which no pass can hold."""
    return (word >> 26 == 0b100101 or word >> 25 == 0b1101011 or word >> 24 == 0xD4
            or word & 0x3A400000 == 0x28000000)


# ---------------------------------------------------------------- what registers hold

class Value:
    """What a register holds when it is no plain number: how it was made and of what. Kinds: 'start' (what a register
    held at the head of the loop), 'loaded' (something from memory, different each time), 'plus' (a value and a number),
    'compared' (the flags after comparing a value with a number); any other kind is an instruction's text, with what it
    worked on."""

    __slots__ = ('kind', 'parts', 'leaves')

    def __init__(self, kind, parts):
        self.kind, self.parts = kind, parts
        # The registers whose first value it is made of, and None if it is made of something from memory.
        self.leaves = (frozenset(parts) if kind == 'start' else frozenset((None,)) if kind == 'loaded'
                       else frozenset().union(*(leaves(part) for part in parts)))


def leaves(value):
    return value.leaves if isinstance(value, Value) else frozenset()


class Values:
    """Makes the values of one loop. The same kind and parts give the same object, so `is` compares whole values."""

    def __init__(self):
        self.made = {}

    def make(self, kind, *parts):
        key = (kind, *parts)
        if key not in self.made:
            self.made[key] = Value(kind, parts)
        return self.made[key]

    def plus(self, value, number):
        if isinstance(value, int):
            return value + number
        if value.kind == 'plus':
            value, number = value.parts[0], value.parts[1] + number
        return self.make('plus', value, number) if number else value


class Way:
    """The state after some steps from the head of the loop."""

    def __init__(self, values):
        self.values = values
        self.registers = {}      # register -> value, for those written
        self.known = {}          # value -> the number it must be, from the branches taken
        self.changes = {}        # address of a counter or lock -> how far it is from its old value
        self.watched = None      # (address, value) of the exclusive load a store may follow
        self.stores = ()         # (instruction, address, value) of the plain stores
        self.read = frozenset()  # registers read before they were written
        self.trail = ()          # (address, state on arrival) of the instructions so far
        self.loads = 0

    def copy(self):
        other = Way.__new__(Way)
        other.__dict__.update(self.__dict__)
        other.registers, other.known, other.changes = dict(self.registers), dict(self.known), dict(self.changes)
        return other

    def value(self, register):
        if register is None:
            return 0
        if register not in self.registers:
            self.read |= {register}
            return self.values.make('start', register)
        return self.number(self.registers[register])

    def number(self, value):
        """The number a value is known to be, or the value."""
        if value in self.known:
            return self.known[value]
        if isinstance(value, Value) and value.kind == 'plus' and value.parts[0] in self.known:
            return self.known[value.parts[0]] + value.parts[1]
        return value

    def now(self, register):
        return self.registers.get(register, self.values.make('start', register))

    def balanced(self):
        """Whether every counter and lock is back at its old value."""
        return all(change == 0 for change in self.changes.values())


# ---------------------------------------------------------------- one instruction

def plain_name(name):
    """One name for all sizes of a register, and None for the zero register."""
    if name in ('wzr', 'xzr'):
        return None
    name = {'fp': 'x29', 'lr': 'x30', 'wsp': 'sp'}.get(name, name)
    size, number = name[0], name[1:]
    if number.isdigit():
        return ('x' if size in 'wx' else 'v') + number
    return name


class Instruction:
    """What following a way needs to know of an instruction, taken from capstone once."""

    def __init__(self, ins):
        self.at, self.name = ins.address, ins.mnemonic
        self.operands = list(ins.operands)
        name = lambda number: plain_name(ins.reg_name(number))
        self.registers = [name(o.reg) if o.type == ARM64_OP_REG else None for o in self.operands]
        self.widths = [ins.reg_name(o.reg)[0] if o.type == ARM64_OP_REG else '' for o in self.operands]
        self.text = re.sub(r'\b([wxbhsdqv]\d+|sp|wsp|wzr|xzr|fp|lr)\b', 'r', f'{ins.mnemonic} {ins.op_str}')
        self.memory = next((o.mem for o in self.operands if o.type == ARM64_OP_MEM), None)
        self.base = name(self.memory.base) if self.memory and self.memory.base else None
        self.index = name(self.memory.index) if self.memory and self.memory.index else None
        self.moves_base = bool(ins.writeback)
        self.shifted = any(o.shift.value for o in self.operands)
        reads, writes = ins.regs_access()
        self.reads = {name(r) for r in reads} - {None}
        self.writes = {name(r) for r in writes} - {None}
        self.is_load = self.memory is not None and self.name.startswith(('ld', 'prfm', 'prfum'))
        # Capstone leaves some operands out of what is read or written, so the operands themselves count too.
        used = set(self.registers) - {None}
        first = set(self.registers[:1]) - {None}
        if self.is_load:
            self.writes |= used
        elif self.name in COMPARES | CONDITIONAL_COMPARES:
            self.reads |= used
            self.writes = {FLAGS}
        else:
            self.reads |= used - first
            self.writes |= first
        if self.name in KEEPS_OLD_BITS:
            self.reads |= first
        self.fits = self.can_be_in_a_wait()

    def can_be_in_a_wait(self):
        name = self.name
        if name in SYSTEM or ATOMIC.match(name):
            return False
        if name == 'stlr':
            return self.registers[0] is None                 # only a lock being released
        if name in PLAIN_STORES:
            return not self.moves_base and not self.index and (self.widths[0] == 'w' or self.registers[0] is None)
        return self.is_load or name in EXCLUSIVE_STORES or self.memory is None and not name.startswith('st')

    def immediate(self, i):
        return self.operands[i].imm if 0 <= i < len(self.operands) and self.operands[i].type == ARM64_OP_IMM else None


def address_of(way, ins):
    return way.values.plus(way.value(ins.base), ins.memory.disp)


def condition(way, ins):
    """(whether the branch at ins is taken, or None for either; the value it tests; the number that would make the
    value equal, or None; whether it is taken when they are equal)"""
    name = ins.name
    if name.startswith('b.'):
        flags = way.value(FLAGS)
        if name in ('b.eq', 'b.ne') and isinstance(flags, Value) and flags.kind == 'compared':
            tested, number, if_equal = way.number(flags.parts[0]), flags.parts[1], name == 'b.eq'
        else:
            return None, None, None, True
    elif name in ('cbz', 'cbnz'):
        tested, number, if_equal = way.value(ins.registers[0]), 0, name == 'cbz'
    else:
        tested = way.value(ins.registers[0])
        if not isinstance(tested, int):
            return None, None, None, True
        return bool(tested >> ins.immediate(1) & 1) == (name == 'tbnz'), None, None, True
    if isinstance(tested, int):
        return (tested == number) == if_equal, None, None, True
    return None, tested, number, if_equal


def step(way, ins):
    """Do an instruction that is no branch. Raises DeadEnd at an exclusive store of a kind no wait does."""
    if ins.name == 'clrex':
        way.watched = None
    elif ins.name in EXCLUSIVE_STORES:
        exclusive_store(way, ins)
    elif ins.name == 'stlr':
        address = address_of(way, ins)
        way.changes[address] = release(way.changes.get(address))
    elif ins.name in PLAIN_STORES:
        way.stores += ((ins.at, address_of(way, ins), way.value(ins.registers[0])),)
    elif ins.is_load:
        load(way, ins)
    else:
        compute(way, ins)


def load(way, ins):
    way.loads += 1
    fresh = {r: way.values.make('loaded', way.loads, r) for r in ins.writes}
    if ins.name in EXCLUSIVE_LOADS:
        way.watched = address_of(way, ins), fresh.get(ins.registers[0])
    if ins.moves_base:
        fresh[ins.base] = way.values.make(ins.text, *(way.value(r) for r in (ins.base, ins.index) if r))
    else:
        for r in (ins.base, ins.index):
            way.value(r)   # noted as read
    way.registers.update(fresh)


def compute(way, ins):
    name, registers, values = ins.name, ins.registers, way.values
    number = ins.immediate(len(ins.operands) - 1)
    if name == 'mov' and len(registers) == 2 and ins.widths[0] in 'wx' and ins.widths[1] in ('', 'w', 'x'):
        result = {registers[0]: way.value(registers[1]) if number is None else number}
    elif name in ('add', 'sub') and number is not None and not ins.shifted:
        result = {registers[0]: values.plus(way.value(registers[1]), number if name == 'add' else -number)}
    elif name == 'cmp' and number is not None and not ins.shifted:
        result = {FLAGS: values.make('compared', way.value(registers[0]), number)}
    else:
        inputs = [way.value(r) for r in registers if r and r in ins.reads]
        inputs += [way.value(r) for r in sorted(ins.reads - set(registers))]
        result = {r: values.make(ins.text, r, *inputs) for r in ins.writes}
    result.pop(None, None)
    way.registers.update(result)


def release(change):
    """A lock's change once it is set to zero: none if the pass took it from zero, else unknown."""
    return 0 if change == 'taken' else 'unknown'


def exclusive_store(way, ins):
    """Store to a counter or lock that was read before. Only three uses are understood: adding a number, taking a lock
    that was found zero, and setting it back to zero."""
    status, stored = ins.registers[0], way.value(ins.registers[1])
    address = address_of(way, ins)
    if not way.watched or way.watched[0] != address:
        raise DeadEnd
    found, way.watched = way.watched[1], None
    change = way.changes.get(address, 0)
    if isinstance(stored, Value) and stored.kind == 'plus' and stored.parts[0] is found and isinstance(change, int):
        change += stored.parts[1]
    elif stored == 0:
        change = release(change)
    elif way.number(found) == 0 and change == 0 and leaves(stored) - {None} and ins.registers[1]:
        change = 'taken'
    else:
        raise DeadEnd
    way.changes[address] = change
    if status:
        way.registers[status] = 0


# ---------------------------------------------------------------- one loop

class Search:
    """The waits in one module. image: its bytes as loaded; end: where its code ends; patched: offsets the patch table
    changes."""

    def __init__(self, image, end, patched=()):
        self.words = memoryview(image)[:end & ~3].cast('I')
        self.image, self.patched = image, set(patched)
        self.decoder = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
        self.decoder.detail = True
        self.decoded = {}

    def instruction(self, at):
        if at not in self.decoded:
            found = next(self.decoder.disasm(bytes(self.image[at:at + 4]), at), None)
            self.decoded[at] = Instruction(found) if found else None
        return self.decoded[at]

    def loops(self):
        """{head: the branches back to it}"""
        found = {}
        for i, word in enumerate(self.words):
            if word >> 24 & 0x7C in (0x14, 0x34) or word >> 24 == 0x54:   # any direct branch
                there = branch(word)
                if there and -WINDOW <= there[0] <= 0 and i * 4 + there[0] >= 0:
                    found.setdefault(i * 4 + there[0], []).append(i * 4)
        return found

    def after(self, at, decode):
        """Where an instruction can go on to. Without decode by its word alone, which is quick and rules out less."""
        if at in self.patched:
            return ()
        word = self.words[at >> 2]
        there = branch(word)
        if there:
            return (at + there[0], at + 4) if there[1] else (at + there[0],)
        if surely_ends(word):
            return ()
        ins = self.instruction(at) if decode else None
        return (at + 4,) if not decode or ins and ins.fits else ()

    def on_the_way(self, head, last, decode):
        """The instructions between head and last that lie on some way from head round to head."""
        towards, todo = {}, [head]
        seen = {head}
        while todo:
            at = todo.pop()
            for to in self.after(at, decode):
                if head <= to <= last:
                    towards.setdefault(to, []).append(at)
                    if to not in seen:
                        seen.add(to)
                        todo.append(to)
        useful, todo = set(), [head]
        while todo:
            for at in towards.get(todo.pop(), ()):
                if at not in useful:
                    useful.add(at)
                    todo.append(at)
        return useful

    def inner_wait(self, before, way, body):
        """Whether the loop inside the loop that led from the state before back to the same place is a wait itself."""
        if way.changes != before.changes or way.stores != before.stores:
            return False
        read, written = set(), set()
        for at in body:
            ins = self.instruction(at)
            read |= ins.reads - written
            written |= ins.writes
        return all(way.now(r) == before.now(r) for r in read)

    def passes(self, head, useful):
        """Every way round the loop, as (address of the branch back, its state at the end)."""
        found, steps, todo = [], 0, [(head, Way(Values()))]
        busy = set()   # the instructions of inner loops that do something
        while todo:
            at, way = todo.pop()
            earlier = next((i for i, (place, _) in enumerate(way.trail) if place == at), None)
            if earlier is not None:
                body = [place for place, _ in way.trail[earlier:]]
                if not self.inner_wait(way.trail[earlier][1], way, body):
                    busy.update(body)
                continue
            steps += 1
            if steps > MOST_STEPS:
                raise TooMany
            ins = self.instruction(at)
            arrival = way.copy()
            arrival.trail = ()
            way.trail += ((at, arrival),)
            for to, state in self.onward(at, ins, way):
                if to == head:
                    found.append((at, state))
                    if len(found) > MOST_PASSES:
                        raise TooMany
                elif to in useful:
                    todo.append((to, state))
        return [(at, way) for at, way in found if busy.isdisjoint(place for place, _ in way.trail)]

    def onward(self, at, ins, way):
        there = branch(self.words[at >> 2])
        if not there:
            try:
                step(way, ins)
            except DeadEnd:
                return
            yield at + 4, way
        elif not there[1]:
            yield at + there[0], way
        else:
            taken, tested, number, if_equal = condition(way, ins)
            for choice, to in ((True, at + there[0]), (False, at + 4)):
                if taken in (None, choice):
                    state = way.copy()
                    if tested is not None and choice == if_equal:
                        state.known[tested] = number
                    yield to, state

    def wait(self, head, branches):
        """The wait that starts at head -> {'head', 'back': the branches a pass takes back, 'code': its instructions,
        'does': what it does beside reading}, or None."""
        for decode in (False, True):
            useful = self.on_the_way(head, max(branches), decode)
            if head not in useful:
                return None
        try:
            passes = self.passes(head, useful)
        except TooMany:
            return None
        # A branch back that some pass takes with a counter or lock changed starts a round that differs.
        uneven = {at for at, way in passes if not way.balanced()}
        passes = [(at, way) for at, way in passes if at not in uneven]
        while passes:
            read = frozenset().union(*(way.read for _, way in passes))
            changed = {r for _, way in passes for r in way.registers if way.now(r) is not way.values.make('start', r)}
            # A pass whose stores differ from round to round makes progress. Without it the others may still be waits.
            steady = [(at, way) for at, way in passes
                      if not any(leaf is None or leaf in changed for _, address, value in way.stores
                                 for leaf in leaves(address) | leaves(value))]
            if len(steady) < len(passes):
                passes = steady
                continue
            stores = {at for _, way in passes for at, _, _ in way.stores}
            if not any(way.loads for _, way in passes):
                return None
            if len(stores) > MOST_STORES:
                quiet = [(at, way) for at, way in passes if not way.stores]
                passes = quiet
                continue
            if read & changed:
                return None
            does = [word for word, true in (('takes a lock or counter', any(way.changes for _, way in passes)),
                                            ('stores', stores)) if true]
            return {'head': head, 'back': sorted({at for at, _ in passes}), 'does': does,
                    'code': sorted({place for _, way in passes for place, _ in way.trail})}
        return None

    def all(self):
        found = (self.wait(head, branches) for head, branches in sorted(self.loops().items()))
        return [each for each in found if each]


def main():
    ap = argparse.ArgumentParser(description='Find the loops in which the game waits for another thread.')
    ap.add_argument('--exefs', type=Path, required=True, help="the folder with the game's modules")
    ap.add_argument('--patches', type=Path, help='the patch table of this version, whose places are kept out')
    ap.add_argument('--modules', default='main,subsdk0,sdk')
    args = ap.parse_args()
    bases = layout(args.exefs)
    table = patches.load(args.patches, bases) if args.patches else patches.Table()
    for name in args.modules.split(','):
        module = Nso(str(args.exefs / name))
        waits = Search(bytes(module.image), sum(module.text[:2]), table.sites.get(name, {})).all()
        print(f'# {name}: {len(waits)} spin waits')
        for wait in waits:
            back = ' '.join(f'{at:x}' for at in wait['back'])
            print(f'spin {name} {wait["head"]:x} {back}   # {len(wait["code"])} instructions; '
                  f'{", ".join(wait["does"]) or "only reads"}')
        print(f'{name}: {len(waits)} spin waits', file=sys.stderr)
    return 0


if __name__ == '__main__':
    sys.exit(main())
