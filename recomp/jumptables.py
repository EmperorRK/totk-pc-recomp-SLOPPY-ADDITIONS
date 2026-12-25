"""The targets of computed `br` instructions: jump tables a compiler made from a switch.

Such a br has three parts: a check that sends an index out of range elsewhere (`cmp w8, #9; b.hi default`), a load from
a table in .rodata or .text, and arithmetic that turns the entry into an address (`adr x9, L; add x9, x9, w8, sxtb #2`).
Compilers spread them over blocks, move the table's address out of loops, copy the index before the check, or bound it
by a mask or a select instead of a check.

Three steps find the targets of a br:
- Paths: the blocks that lead to it are run symbolically (recomp/symexec.py), first its own block, then with up to
  MAX_DEPTH blocks before it. That gives the br's value as an expression and the conditions the branches on the way prove.
- Facts: what the registers hold where a path begins, from an analysis over the whole function (Blocks.facts).
- Solving: the path conditions, or the way a value is made, leave a few numbers for some subexpressions. When one to three
  of those fix the br's value, all their combinations that the conditions allow give the targets, with the table entries
  read from the file.
A br without a proof has no targets here. The tables of one function depend on each other, as targets are blocks and the
ways into them count for the facts and the paths, so all are found together (_Function).

What is assumed: control enters a function at its start, at the targets of direct branches from anywhere in the module,
at landing pads of its calls (recomp/ehframe.py) and through its own tables, and an unresolved table does not jump between
the check and the br of another one.
"""
import bisect
import itertools
import weakref
from operator import is_not

import numpy as np

import ehframe
from arm64 import B, B_COND, CBZ, TBZ, bits, branch_target, ones
from symexec import LEAVES, VALUE, State, effect, number

MAX_BLOCK = 64         # instructions before a br that is_computed looks at
MAX_DEPTH = 4          # blocks a path has before the one with the br
MAX_PATHS = 32         # paths tried for one br
MAX_COUNT = 4096       # combinations of numbers tried at once, and so the entries of a table
MAX_CANDIDATES = 8     # candidates tried in pairs and threes
MAX_SET = 8            # numbers a register may be one of
MAX_TERM = 8           # nesting of an expression that is kept as a fact
MAX_WORK = 1 << 19     # instructions run, blocks looked at and combinations tried for one function
MAX_ROUNDS = 8         # rounds until the tables of a function settle
MAX_FACT_ROUNDS = 64   # the same for its facts


# ---------------------------------------------------------------- branches

B_ALWAYS = (0xFF00001E, 0x5400000E)   # B.AL, B.NV
BR = (0xFFFFFC1F, 0xD61F0000)
CALLS = (0xFC000000, 0x94000000), (0xFFFFFC1F, 0xD63F0000)   # BL, BLR
CONDITIONAL = B_COND, CBZ, TBZ
LEAVING = (B, B_ALWAYS,   # what the next instruction does not follow
           (0xFFE00000, 0xD6000000), (0xFFC00000, 0xD6400000), (0xFF800000, 0xD6800000),   # BR, RET, ERET, DRPS
           (0xFF000000, 0xD7000000),                                                       # BRAA and the like
           (0xFFFF0000, 0x00000000), (0xFFE0001F, 0xD4200000), (0xFFE0001F, 0xD4400000))   # UDF, BRK, HLT


def _is(w, *patterns):
    """The word w matches one of the patterns; for an array of words, an array."""
    found = False
    for mask, value in patterns:
        found = found | (w & mask == value)
    return found


def _index_branches(mod):
    """(targets, sources) of the direct branches in .text, sorted by target."""
    sources, targets = mod.direct_branches()
    order = np.lexsort((sources, targets))
    return targets[order], sources[order]


class _PerModule:
    """What is computed once for a module. It must not refer to the module: it lives as long as that."""

    def __init__(self, mod):
        self.branches = _index_branches(mod)
        pads = ehframe.landing_pads(mod.image, mod.nso.eh_start, mod.nso.eh_end)
        self.pads = sorted((mod.base + pad, [(mod.base + start, mod.base + end) for start, end in calls])
                           for pad, calls in pads.items())
        self.last = None   # ((entry, end), tables) of the function asked for last


_MODULES = weakref.WeakKeyDictionary()


def _per_module(mod):
    known = _MODULES.get(mod)
    if known is None:
        known = _MODULES[mod] = _PerModule(mod)
    return known


def branch_sources(mod, entry, end):
    """{target: [the direct branches to it from anywhere in .text]} for the targets in [entry, end)."""
    targets, sources = _per_module(mod).branches
    i, j = np.searchsorted(targets, (entry, end))
    out = {}
    for target, source in zip(targets[i:j].tolist(), sources[i:j].tolist()):
        out.setdefault(target, []).append(source)
    return out


# ---------------------------------------------------------------- work limit

class _TooMuch(Exception):
    """The function needs more than MAX_WORK."""


class _Work:
    def __init__(self):
        self.left = MAX_WORK

    def spend(self, n):
        self.left -= n
        if self.left < 0:
            raise _TooMuch


# ---------------------------------------------------------------- facts

# What is known about a register where a block begins is an expression made only of numbers and `written` values, or
ZERO_EXTENDED = ('zero-extended',)   # the upper half is zero
# or ('one of', numbers), a frozenset.


def _is_term(e, depth=MAX_TERM):
    """e is made only of numbers and `written` values, and not too deep to be worth keeping."""
    if e[0] in ('const', 'written', 'written32'):
        return True
    if not depth or e[0] in LEAVES or e[0] == 'load':
        return False
    return all(_is_term(a, depth - 1) for a in e[1])


def _mentions(e, pc):
    """A value written by the instruction at pc is part of e."""
    if e[0] in LEAVES:
        return e[0] in ('written', 'written32') and e[2] == pc
    return any(_mentions(a, pc) for a in e[1])


def _facts_in(st):
    """{register: fact} for a state."""
    out = {}
    for r, e in enumerate(st.regs[:31]):
        if _is_term(e):
            out[r] = e
        elif e[0] == 'oneof':
            out[r] = 'one of', e[3]
        elif e[0] == 'zext':
            out[r] = ZERO_EXTENDED
    return out


def _state_from(facts):
    """The state where a path begins."""
    known = {}
    for r, fact in facts.items():
        if fact == ZERO_EXTENDED:
            known[r] = 'zext', (('low', (('reg', (), r),)),)
        elif fact[0] == 'one of':
            known[r] = 'oneof', (), r, fact[1]
        else:
            known[r] = fact
    return State(known)


def _numbers(fact):
    """The numbers a fact allows, or None for no limit."""
    return frozenset((fact[2],)) if fact[0] == 'const' else fact[1] if fact[0] == 'one of' else None


def _is_zero_extended(fact):
    allowed = _numbers(fact)
    return fact[0] in ('zext', 'zero-extended') if allowed is None else max(allowed) <= ones(32)


def _join(ways):
    """The facts that hold on every one of the ways into a block; None if there is none so far. A way that is None has
    not been seen yet and does not count."""
    joined = None
    for facts in ways:
        if facts is None:
            continue
        if joined is None:
            joined = facts
            continue
        both = {}
        for r in joined.keys() & facts.keys():
            a, b = joined[r], facts[r]
            allowed = None if None in (_numbers(a), _numbers(b)) else _numbers(a) | _numbers(b)
            if a == b:
                both[r] = a
            elif allowed is not None and len(allowed) <= MAX_SET:
                both[r] = 'one of', allowed
            elif _is_zero_extended(a) and _is_zero_extended(b):
                both[r] = ZERO_EXTENDED
        joined = both
    return joined


# ---------------------------------------------------------------- blocks

class Blocks:
    """The basic blocks of [entry, end) and the ways between them.

    tables: {br: its targets so far, or None for a table that is not resolved and may go to any block}. pads: {landing
    pad: [(start, end) of the calls that unwind to it]}. starts, ends: the blocks in ascending order. into: {block: [(last
    instruction of a block before it, taken)]}; taken says which way a conditional branch goes for this, None for any other
    instruction. outside: the blocks that something other than this function may enter."""

    def __init__(self, mod, entry, end, tables, pads=None):
        self.mod, self.pads = mod, pads or {}
        branches = branch_sources(mod, entry, end)
        words = mod.words[(entry - mod.lo) // 4:(end - mod.lo) // 4].astype(np.int64)
        behind = entry + 4 + 4 * np.nonzero(_is(words, *LEAVING, *CONDITIONAL))[0]
        edges = [(br, target) for br, targets in tables.items() for target in targets or () if entry <= target < end]
        starts = {entry, *branches, *self.pads, *behind.tolist(), *(target for _, target in edges)} - {end}
        self.starts = sorted(starts)
        self.ends = [*self.starts[1:], end]
        self.outside = {entry, *(target for target, sources in branches.items()
                                 if sources[0] < entry or sources[-1] >= end)}
        self.unresolved = [br for br, targets in tables.items() if targets is None]
        self.into = {start: [] for start in self.starts}
        for stop in self.ends:
            last = stop - 4
            w = mod.word(last)
            target = branch_target(w, last)
            choice = target != stop and _is(w, *CONDITIONAL) and not _is(w, B_ALWAYS)
            if target in self.into:
                self.into[target].append((last, True if choice else None))
            if stop in self.into and target != stop and not _is(w, *LEAVING):
                self.into[stop].append((last, False if choice else None))
        for br, target in edges:
            self.into[target].append((br, None))

    def block(self, a):
        """Where the block with the instruction a begins."""
        return self.starts[bisect.bisect_right(self.starts, a) - 1]

    def before(self, start):
        """[(block, its last instruction, taken)] for the blocks that lead to the one at start, or None if it can be
        entered in another way too. Unresolved tables are not counted, see the assumptions above."""
        if start in self.outside or start in self.pads:
            return None
        return [(self.block(last), last, taken) for last, taken in self.into[start]] or None

    def facts(self, work):
        """{block: {register: fact}}, what holds each time the block begins; {} if that does not settle.

        A value that no term describes is named by the instruction that wrote it: written(a, r) is what the last run of
        the instruction at a put into r. So a copy made before a loop still equals the register it came from inside it.
        When a runs again, the name stands for the new value, and registers with the old one lose their fact.

        The blocks are gone over until nothing changes, starting from the assumption that no block is reached. A landing
        pad is entered from the calls that can unwind to it, with the registers a callee saves."""
        mod = self.mod
        begin, finish = {}, {}   # facts where a block begins, and after its last instruction
        calls, named = {}, set()   # facts at each call; instructions whose results have a name
        for _ in range(MAX_FACT_ROUNDS):
            work.spend(len(self.starts))
            settled = True
            anywhere = _join(finish.get(br) for br in self.unresolved)
            for start, stop in zip(self.starts, self.ends):
                last = stop - 4
                if start in self.outside:
                    facts = {}
                else:
                    unwinding = [calls[a] for lo, hi in self.pads.get(start, ())
                                 for a in range(lo, min(hi, self.ends[-1]), 4) if a in calls]
                    facts = _join([*(finish.get(source) for source, _ in self.into[start]), *unwinding, anywhere])
                if facts is None or last in finish and begin.get(start) == facts:
                    continue
                begin[start] = facts
                work.spend((stop - start) // 4)
                st = _state_from(facts)
                for a in range(start, stop, 4):
                    w = mod.word(a)
                    if _is(w, *CALLS):
                        saved = {r: fact for r, fact in _facts_in(st).items() if 19 <= r <= 29}
                        settled &= calls.get(a) == saved
                        calls[a] = saved
                    if a < last or not _is(w, BR, B, *CONDITIONAL):
                        self._run_named(st, w, a, named)
                facts = _facts_in(st)
                settled &= finish.get(last) == facts
                finish[last] = facts
            if settled:
                return begin
        return {}

    @staticmethod
    def _run_named(st, w, a, named):
        """Runs the instruction w at a and gives what it writes a name if no term describes it."""
        regs = st.regs
        before = regs[:31]
        effect(w)(st, w, a)
        for r in itertools.compress(range(31), map(is_not, regs, before)):
            e = regs[r]
            if e[0] != 'oneof' and not _is_term(e):
                regs[r] = ('zext', (('written32', (), a, r),)) if e[0] == 'zext' else ('written', (), a, r)
                named.add(a)
        if a in named:
            for r, e in enumerate(before):
                if regs[r] is e and _mentions(e, a):
                    regs[r] = st.any()


# ---------------------------------------------------------------- evaluation

class _Unknown(Exception):
    """A value depends on something that has no number."""


def _unknown(numbers):
    raise _Unknown


def _in_file(mod, a, n):
    """The n bytes at a are in .text or .rodata: no relocation changes them and the game does not write there."""
    return any(start <= a - mod.base <= start + size - n for start, size in (mod.nso.text, mod.nso.rodata))


def _compiled(mod, e, slots):
    """e as a function of a sequence of numbers: the subexpression x has the number at slots[x]. The function raises
    _Unknown if they do not fix e."""
    slot = slots.get(e)
    if slot is not None:
        return lambda numbers: numbers[slot]
    op, args, *params = e
    if op == 'const':
        return lambda numbers: params[0]
    parts = [_compiled(mod, a, slots) for a in args]
    if op == 'load':
        size, signed, width, _ = params

        def load(numbers):
            a = parts[0](numbers)
            if not _in_file(mod, a, size):
                raise _Unknown
            return mod.read(a, size, signed=signed) & ones(width)
        return load
    value = VALUE.get(op)
    if value is None:
        return _unknown
    if len(parts) == 1:
        part, = parts
        return lambda numbers: value(part(numbers), *params)
    first, second = parts
    return lambda numbers: value(first(numbers), second(numbers), *params)


# The flags N, Z, C, V as the number 8N + 4Z + 2C + V, and a set of such numbers as the bits of another: the flags a
# condition holds for, and those an instruction may have left.
ALL_FLAGS = ones(16)


def _holding(cond):
    if cond >= 14:
        return ALL_FLAGS
    out = 0
    for flags in range(16):
        n, z, c, v = flags >> 3 & 1, flags >> 2 & 1, flags >> 1 & 1, flags & 1
        true = (z, c, n, v, c and not z, n == v, n == v and not z)[cond >> 1]
        out |= (bool(true) != bool(cond & 1)) << flags
    return out


HOLDING = [_holding(cond) for cond in range(16)]


def _compare(op, a, b, size):
    """The flags after a - b (cmp) or a + b (cmn)."""
    if op == 'cmp':
        b = ones(size) - b   # a - b is a + ~b + 1
    total = a + b + (op == 'cmp')
    result = total & ones(size)
    overflow = (a ^ result) & (b ^ result)
    return (result >> size - 1) << 3 | (not result) << 2 | (total > ones(size)) << 1 | overflow >> size - 1


def _compiled_flags(mod, record, slots):
    """The set of flags the record allows, as a function like those of _compiled; ALL_FLAGS where it is unknown."""
    op, args, size, *params = record
    if op == 'ccmp':
        add, cond, otherwise = params
        a, b, *before = args
        compare = _compiled_flags(mod, ('cmn' if add else 'cmp', (a, b), size), slots)
        earlier = _compiled_flags(mod, before[0], slots) if before else lambda numbers: ALL_FLAGS

        def conditional(numbers):
            flags = earlier(numbers)
            out = 1 << otherwise if flags & ~HOLDING[cond] else 0
            return out | compare(numbers) if flags & HOLDING[cond] else out
        return conditional
    parts = [_compiled(mod, a, slots) for a in args]

    def flags(numbers):
        try:
            values = [part(numbers) for part in parts]
        except _Unknown:
            return ALL_FLAGS
        return 1 << (_compare(op, *values, size) if op != 'tst'
                     else (values[0] >> size - 1) << 3 | (not values[0]) << 2)
    return flags


# ---------------------------------------------------------------- path conditions

class _FlagsAre:
    """A B.cond went this way: cond holds, or not, for the flags of a record."""

    def __init__(self, record, cond, holds):
        self.record = record
        self.cond = cond if holds else cond ^ 1

    def excludes(self, mod, slots):
        """A function of numbers as in _compiled: they contradict the condition."""
        flags, allowed = _compiled_flags(mod, self.record, slots), HOLDING[self.cond]
        return lambda numbers: not flags(numbers) & allowed

    def bound(self):
        """(expression, the numbers it can have) as the condition proves it, or None: x <= n, x < n and x == n."""
        op, args, _, *params = self.record
        if op == 'ccmp':
            add, _, otherwise = params
            if add or HOLDING[self.cond] >> otherwise & 1:
                return None   # the way is open without the compare
        elif op != 'cmp':
            return None
        a, b = args[:2]
        n, equal, below, up_to = number(b), 0, 3, 9   # EQ, LO, LS
        if n is None:
            a, n, below, up_to = b, number(a), 8, 2   # HI, HS with the number on the left
        if n is None or number(a) is not None:
            return None
        allowed = {equal: range(n, n + 1), below: range(n), up_to: range(n + 1)}.get(self.cond)
        if not allowed or len(allowed) > MAX_COUNT:
            return None
        return a[1][0] if a[0] in ('zext', 'sext') else a, allowed


class _ZeroIs:
    """A CBZ or CBNZ went this way: e is zero, or not."""

    def __init__(self, e, holds):
        self.e, self.holds = e, holds

    def excludes(self, mod, slots):
        value = _compiled(mod, self.e, slots)
        return _unless_unknown(lambda numbers: (value(numbers) == 0) != self.holds)

    def bound(self):
        return (self.e, range(1)) if self.holds and number(self.e) is None else None


class _BitIs:
    """A TBZ or TBNZ went this way: bit n of e is set, or not."""

    def __init__(self, e, n, holds):
        self.e, self.n, self.holds = e, n, holds

    def excludes(self, mod, slots):
        value = _compiled(mod, self.e, slots)
        return _unless_unknown(lambda numbers: (value(numbers) >> self.n & 1) != self.holds)

    def bound(self):
        return None


def _unless_unknown(test):
    def tested(numbers):
        try:
            return test(numbers)
        except _Unknown:
            return False
    return tested


def _condition(st, w, taken):
    """What the conditional branch w proves in state st when it is taken or not, or None."""
    if _is(w, B_COND):
        return _FlagsAre(st.flags, w & 15, taken) if st.flags is not None else None
    r, opposite = w & 31, bool(w >> 24 & 1)   # CBNZ, TBNZ
    if _is(w, CBZ):
        return _ZeroIs(st.get(r, 64 if w >> 31 else 32), taken != opposite)
    return _BitIs(st.get(r), w >> 26 & 32 | bits(w, 19, 5), taken == opposite)


def _follow(mod, path, facts=()):
    """(state, conditions) where the path [(block, last instruction, taken)] ends, before its last instruction."""
    st, conditions = _state_from(dict(facts)), []
    for i, (start, last, taken) in enumerate(path, 1):
        for a in range(start, last, 4):
            w = mod.word(a)
            effect(w)(st, w, a)
        w = mod.word(last)
        if taken is not None:
            if (condition := _condition(st, w, taken)) is not None:
                conditions.append(condition)
        elif i < len(path) and not _is(w, BR, B, *CONDITIONAL):
            effect(w)(st, w, last)
    return st, conditions


# ---------------------------------------------------------------- solving

MAX_DOMAIN = 256   # numbers a value may have by the way it is made


def _domain(e):
    """The numbers e can have by the way it is made, whatever its unknown parts are, in ascending order; None for no
    useful limit."""
    op, args, *params = e
    if op == 'const':
        return params
    if op == 'oneof':
        return sorted(params[1])
    if op in ('and', 'field', 'lsr'):   # some bits of something: all numbers with only those
        if op == 'and':
            mask = number(args[1])
        elif op == 'field':
            size, signed, _, width, at = params
            mask = None if signed or at and width > 8 else ones(width) << at
        else:
            mask = ones(params[0] - params[1])
        if mask is None or mask.bit_count() > 10:
            return None
        out = [0]
        while out[-1] != mask:
            out.append(out[-1] - mask & mask)
        return out
    if op == 'load':
        size, signed, *_ = params
        return range(256) if size == 1 and not signed else None
    if op == 'insert':
        size, start, width, at = params
        old = _domain(args[0])
        if old is None or width > 4 or len(old) << width > MAX_DOMAIN:
            return None
        return sorted({VALUE[op](a, i << start, *params) for a in old for i in range(1 << width)})
    if op in ('orr', 'add', 'eor', 'select'):
        a, b = _domain(args[0]), _domain(args[1])
        if a is None or b is None:
            return None
        if op == 'select':
            return sorted({*a, *b}) if len(a) + len(b) <= MAX_DOMAIN else None
        return sorted({VALUE[op](x, y, *params) for x in a for y in b}) if len(a) * len(b) <= MAX_DOMAIN else None
    if op in ('zext', 'low', 'lsl'):
        of = _domain(args[0])
        return None if of is None else sorted({VALUE[op](a, *params) for a in of})
    return None


def _in_addresses(e, within=False):
    """The subexpressions of the addresses that e loads from; within: e is part of one itself. An address inside another
    comes twice."""
    if within and (e[0] not in LEAVES or e[0] == 'oneof'):
        yield e
    for a in e[1]:
        yield from _in_addresses(a, within or e[0] == 'load')


def _candidates(e, conditions, by_making):
    """[(subexpression, the numbers it can have)] to try for e, those with the fewest numbers first: from the path
    conditions and, with by_making, from the way the parts of the addresses in e are made."""
    found = [bound for bound in (condition.bound() for condition in conditions) if bound is not None]
    if by_making:
        # A mask may allow many more numbers than the table has entries. If the path has a check, of whatever value, only
        # smaller sets than that are taken.
        most = min((len(allowed) for _, allowed in found if len(allowed) > 1), default=MAX_COUNT)
        for part in _in_addresses(e):
            allowed = _domain(part)
            if allowed is not None and len(allowed) <= most:
                found.append((part, allowed))
    first = {}
    for part, allowed in sorted(found, key=lambda candidate: len(candidate[1])):
        first.setdefault(part, allowed)
    return list(first.items())


def _solve(mod, e, conditions, by_making, work):
    """The numbers e has over all numbers of one to three candidates that the conditions allow, or None if no such set
    of candidates fixes e."""
    try:
        return {_compiled(mod, e, {})(())}
    except _Unknown:
        pass
    candidates = _candidates(e, conditions, by_making)
    for count in 1, 2, 3:
        for chosen in itertools.combinations(candidates if count == 1 else candidates[:MAX_CANDIDATES], count):
            size = 1
            for _, allowed in chosen:
                size *= len(allowed)
            if size > MAX_COUNT:
                continue
            slots = {part: i for i, (part, _) in enumerate(chosen)}
            value = _compiled(mod, e, slots)
            excluded = [condition.excludes(mod, slots) for condition in conditions]
            out = set()
            for numbers in itertools.product(*(allowed for _, allowed in chosen)):
                work.spend(1)
                if any(test(numbers) for test in excluded):
                    continue
                try:
                    out.add(value(numbers))
                except _Unknown:
                    if out:
                        return None   # they fix e only sometimes
                    break
            else:
                if out:
                    return out
    return None


# ---------------------------------------------------------------- functions

class _Function:
    """Finds the tables of the function [entry, end)."""

    def __init__(self, mod, entry, end):
        self.mod, self.entry, self.end = mod, entry, end
        words = mod.words[(entry - mod.lo) // 4:(end - mod.lo) // 4]
        self.brs = [br for br in (entry + 4 * np.nonzero(_is(words, BR))[0]).tolist() if is_computed(mod, br, entry)]
        pads = _per_module(mod).pads
        i, j = bisect.bisect_left(pads, (entry,)), bisect.bisect_left(pads, (end,))
        self.pads = dict(pads[i:j])
        self.work = _Work()

    def tables(self):
        """{br: the set of its targets, or None} for the computed brs."""
        try:
            found = self._settled(self._grown()) if self.brs else None
        except _TooMuch:
            found = None
        return found or dict.fromkeys(self.brs)

    def _grown(self):
        """Tables found from nothing: what is found gives new blocks and ways, and with those more may be found."""
        tables = {}
        for _ in range(MAX_ROUNDS):
            grown = False
            for br, targets in self._round(tables).items():
                if targets is not None and not targets <= tables.get(br, set()):
                    tables[br] = tables.get(br, set()) | targets
                    grown = True
            if not grown:
                break
        return tables

    def _settled(self, tables):
        """The tables that still hold when each br without one may go to any block, or None if that does not settle.
        Then each table is proved from ways into its code that include the targets of all others."""
        given_up = set()
        for _ in range(MAX_ROUNDS):
            assumed = {br: tables.get(br) for br in self.brs}
            found = self._round(assumed)
            holds = True
            for br in self.brs:
                if found[br] is None:
                    if br in tables:
                        del tables[br]
                        given_up.add(br)
                        holds = False
                elif br not in given_up and not found[br] <= (assumed[br] or set()):
                    tables[br] = tables.get(br, set()) | found[br]
                    holds = False
            if holds:
                return {br: found[br] if assumed[br] is not None else None for br in self.brs}
        return None

    def _round(self, tables):
        """{br: targets or None} with the ways between blocks that tables gives. Facts are only worked out when a br
        needs them."""
        blocks = Blocks(self.mod, self.entry, self.end, tables, self.pads)
        facts, out = None, {}
        for br in self.brs:
            out[br] = self._targets(blocks, {}, br)
            if out[br] is None:
                if facts is None:
                    facts = blocks.facts(self.work)
                if facts:
                    out[br] = self._targets(blocks, facts, br)
        return out

    def _targets(self, blocks, facts, br):
        """The targets of br over all paths to it, or None. A path that does not fix them is extended by each block
        before it; if one of those has no answer either, the way the index is made may still bound it here."""
        mod, register, paths = self.mod, bits(self.mod.word(br), 5, 5), itertools.count(1)

        def over(path):
            if next(paths) > MAX_PATHS:
                return None
            self.work.spend(1 + sum((last - start) // 4 for start, last, _ in path))
            st, conditions = _follow(mod, path, facts.get(path[0][0], ()))
            value = st.get(register)
            out = _solve(mod, value, conditions, False, self.work)
            if out is not None:
                return out
            before = blocks.before(path[0][0]) if len(path) <= MAX_DEPTH else None
            if before:
                out = set()
                for way in before:
                    targets = over([way, *path])
                    if targets is None:
                        break
                    out |= targets
                else:
                    return out
            return _solve(mod, value, conditions, True, self.work)

        out = over([(blocks.block(br), br, None)])
        return out if out and all(map(mod.in_text, out)) else None


def tables(mod, entry, end):
    """{br: the set of its targets, or None if they are not proved} for the computed brs in [entry, end)."""
    known = _per_module(mod)
    if known.last is None or known.last[0] != (entry, end):
        known.last = (entry, end), _Function(mod, entry, end).tables()
    return known.last[1]


def table_targets(mod, br, entry, end):
    """The targets of the br, sorted, anywhere in .text; None if they are not proved."""
    targets = tables(mod, entry, end).get(br)
    return None if targets is None else sorted(targets)


def resolve(mod, br, entry, end):
    """The targets of the br in the function [entry, end), sorted, or None: not proved, or one lies outside."""
    targets = table_targets(mod, br, entry, end)
    return targets if targets and entry <= targets[0] and targets[-1] < end else None


def is_computed(mod, br, entry):
    """The br goes to an address made by arithmetic on something loaded or on an address in the module, as with a jump
    table, or to a fixed one. A pointer loaded as a whole (a virtual or tail call) is not computed. Only the straight
    code before the br in the function that begins at entry is looked at."""
    w = mod.word(br)
    if not _is(w, BR):
        return False
    start = br
    while start > max(entry, br - 4 * MAX_BLOCK) and not _is(mod.word(start - 4), *LEAVING, *CONDITIONAL):
        start -= 4
    st, _ = _follow(mod, [(start, br, None)])
    e = st.get(bits(w, 5, 5))
    if number(e) is not None:
        return mod.in_text(number(e))
    if e[0] not in ('add', 'sub'):
        return False
    located = unknown = False
    parts = [e]
    while parts:
        op, args, *params = parts.pop()
        located |= op == 'load' or op == 'const' and mod.in_image(params[0])
        unknown |= op == 'load' or op in ('reg', 'any')
        parts += args
    return located and unknown
