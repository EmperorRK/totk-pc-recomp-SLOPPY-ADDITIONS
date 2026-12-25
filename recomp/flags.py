"""NZCV in C locals, for the functions recomp/emit.py emits.

The lifter's C treats the condition flags as the guest does: each instruction that sets them packs N, Z, C and V into
c->nzcv (subs64() and the like in runtime/cpu.h), and each one that tests them unpacks them (COND_xx(c)). Almost all of
that is a compare followed by its branch. Compilers use the flags within a function only: AAPCS64 neither passes them to
a callee nor promises them back from one. So an emitted function has flags of its own, `Flags F` (runtime/cpu.h), which
clang keeps in host registers or removes.

F holds them in one of two forms. An instruction of a plain kind (sub, add or logic, of 32 or 64 bits) leaves its operands
in F.a and F.b, and a test computes its condition from those: `cmp x1, x2; b.lt` becomes a signed compare. All else (CCMP,
FCMP, ADCS, MSR NZCV) writes the packed form, F.nz. plan() finds the definitions that reach each test. When all are of
one plain kind, the test uses that kind. Otherwise it uses F.nz, and the plain definitions among them write F.nz as well.

c->nzcv matters where a function starts or ends in the middle of another one. Discovery makes a start of every branch
target and every address the code takes, so control may fall or jump from one emitted function into the next with live
flags. A tail exit therefore publishes the flags in c->nzcv, and a function whose tests can see the flags of its entry
starts F.nz from there. Calls and returns publish nothing.

A test that could see what a callee left uses the flags from before the call. In TotK such tests lie behind calls that do
not return (asserts), so that path never runs; Plan.after_call counts them.

Hooks of mods break the rule about calls. exlaunch's inline hook saves x0 to x29 around the callback but not NZCV, and the
game's code goes on with the callback's flags (Challenge Mode's callbacks end in a cmp for the b.eq at the hooked site).
So flags pass through the calls and returns of a plugin module (plan's `through`), and through a hook (plan's `hooks`).

plan() knows an instruction only by its effect: whether it tests the flags, and the kind it sets. effect(), Plan.rewrite()
and fcmp_cond() are the ones that read C text.
"""
import re

from flow import forward, members

PACKED = 'nz'
KIND = {'subs': 'sub', 'adds': 'add', 'logic': 'logic'}   # C helper of the lifter -> the kind it sets, without its size

# Every way the lifter's C touches the flags. The (void) in front of a helper marks CCMP and CCMN, whose helper call is
# one of two arms: `if (COND_xx(c)) (void)subs64(c, a, b); else c->nzcv = ...;`
ACCESS = re.compile(r'COND_(?P<cond>[A-Z]{2})\(c\)'
                    r'|(?P<void>\(void\))?\b(?P<op>subs|adds|logic|adcs|sbcs|adc|sbc)(?P<size>32|64)\(c, '
                    r'|(?P<set>c->nzcv = )|(?P<get>\(c->nzcv\))')
CONDITION = re.compile(r'COND_([A-Z]{2})\(c\)')


class FlagError(Exception):
    """The C of an instruction uses the flags in a way this module does not know."""


def accesses(code):
    """The matches of ACCESS in code. Most instructions have none, which three substring tests tell faster."""
    return list(ACCESS.finditer(code)) if 'c->nzcv' in code or 'COND_' in code or '(c, ' in code else ()


def effect(code):
    """(whether code tests the flags, the kind of flags it sets or None) for the C of one instruction."""
    tests, kinds = False, []
    for m in accesses(code):
        op = m['op']
        tests |= bool(m['cond'] or m['get'] or op and op not in KIND)   # ADC, SBC and their S forms add the carry
        if m['set'] or op in ('adcs', 'sbcs'):
            kinds.append(PACKED)
        elif op in KIND:
            kinds.append(KIND[op] + m['size'])
    if PACKED in kinds:   # also a CCMP, which either compares or sets a constant
        return tests, PACKED
    if len(kinds) > 1:
        raise FlagError(f'several flag definitions in one instruction: {code}')
    return tests, kinds[0] if kinds else None


class Plan:
    """What each instruction does with the flags in F and in c->nzcv. A kind in a list below names the form to read."""

    def __init__(self, n):
        self.used = False           # the function tests or sets flags at all; without it nothing else here is set
        self.reader = [None] * n    # the kind the tests of an instruction use
        self.pack = [False] * n     # it sets a plain kind and writes F.nz too
        self.exit = [None] * n      # the kind to publish at its tail exit
        self.pre = [None] * n       # the kind to publish before its call or hook
        self.takes = [False] * n    # F.nz is loaded from c->nzcv after its call or hook
        self.entry = False          # the function's entry flags reach a test, an exit or a hook
        self.entry_read = False     # they reach a test
        self.after_call = 0         # tests that a callee's flags could reach

    def decl(self):
        """The declaration of F at the top of the function."""
        return 'Flags F = {.nz = c->nzcv};' if self.entry else 'Flags F = {0};'

    @staticmethod
    def _store(kind):
        return f'c->nzcv = fnz_{kind}(&F); ' if kind else ''

    def publish(self, i):
        """The statement before the tail exit of instruction i, or ''."""
        return self._store(self.exit[i])

    def give(self, i):
        """The statement before the call or hook of instruction i, or ''."""
        return self._store(self.pre[i])

    def take(self, i):
        """The statement after the call or hook of instruction i, or ''."""
        return ' F.nz = c->nzcv;' if self.used and self.takes[i] else ''

    def rewrite(self, i, code):
        """The C of instruction i on F instead of c->nzcv."""
        reads, sets = effect(code)
        if not reads and not sets:
            if 'c->nzcv' in code:
                raise FlagError(f'unknown use of the flags: {code}')
            return code
        kind = self.reader[i]
        if reads and not kind:
            raise FlagError(f'a flag test without a plan: {code}')

        def on_f(m):
            op, size = m['op'], m['size']
            if m['cond']:
                return f'fc_{kind}(&F, CC_{m["cond"]})'
            if m['get']:
                return f'(fnz_{kind}(&F))'
            if m['set']:
                return 'F.nz = '
            if op in KIND:
                if sets != PACKED:
                    return f'{m["void"] or ""}f{KIND[op]}{size}(&F, '
                if m['void']:
                    return f'F.nz = nz_{KIND[op]}{size}('
                raise FlagError(f'a plain and a packed flag definition in one instruction: {code}')
            carry = f'fc_{kind}(&F, CC_CS), '
            return f'{m["void"] or ""}{op}{size}f({"&F, " if op.endswith("s") else ""}{carry}'

        out = ACCESS.sub(on_f, code)
        if 'c->nzcv' in out:
            raise FlagError(f'unknown use of the flags: {code}')
        return f'{out} F.nz = fnz_{sets}(&F);' if self.pack[i] and sets != PACKED else out


def plan(effects, succ, calls, exits, through=(), hooks=()):
    """The Plan of a function.

    effects[i]: effect() of instruction i; succ[i]: the instructions of the function that may follow it.
    calls: the calls. Their callees leave flags nobody uses.
    exits: the instructions that may leave for another function by a jump: a tail branch, running into the next function,
    a br through rt_dispatch. In a plugin module also its returns.
    through: the calls whose callee sees the flags and whose flags the caller goes on with (a plugin module's).
    hooks: the patched sites with an inline hook in front of the site's own word. The callback sees the flags, and the
    word sees the callback's. The hook only runs while its mod is on, so what follows may see either."""
    n = len(effects)
    p = Plan(n)
    p.used = any(tests or kind for tests, kind in effects)
    if not p.used:
        return p
    calls, through = set(calls), set(through)
    hooks = set(hooks) - calls   # with a hook in front of a call, the call's own callee has the last word

    # A fact is a definition of the flags: i for what instruction i sets (or the callee of a through call leaves), n + i
    # for what the hook at i leaves, and these two:
    entry, callee = 1 << 2 * n, 1 << 2 * n + 1
    keeps, adds = [True] * n, [0] * n
    for i, (_, kind) in enumerate(effects):
        if kind or i in through:
            keeps[i], adds[i] = False, 1 << i
        elif i in calls:
            keeps[i], adds[i] = False, callee
        elif i in hooks:
            adds[i] = 1 << n + i
    reach = [facts or 0 for facts in forward(succ, keeps, adds, entry)]

    def form(facts):
        """The kind in which the flags defined by facts can be read. With several kinds that is the packed one, and each
        definition is told to write it."""
        p.entry |= bool(facts & entry)
        own = [d for d in members(facts & (1 << n) - 1) if effects[d][1]]
        kinds = {effects[d][1] for d in own}
        if facts & ~sum(1 << d for d in own):   # from the entry, a hook or a through call: these come packed
            kinds.add(PACKED)
        if len(kinds) == 1:
            return kinds.pop()
        for d in own:
            p.pack[d] = True
        return PACKED

    def at(i):
        """The definitions a test or an exit in instruction i sees."""
        return (reach[i] | (1 << n + i if i in hooks else 0)) & ~callee

    for i, (tests, _) in enumerate(effects):
        if tests:
            p.reader[i] = form(at(i))
            p.entry_read |= bool(reach[i] & entry)
            p.after_call += bool(reach[i] & callee)
    # Flags that all come from the entry are still in c->nzcv, so nobody has to publish them.
    for i in exits:
        if at(i) & ~entry:
            p.exit[i] = form(at(i))
    for i in through | hooks:
        p.takes[i] = True
        before = reach[i] & ~callee
        if before & ~entry:
            p.pre[i] = form(before)
    return p


# ---- FCMP and the branch behind it

# FCMP and FCMPE in the C of recomp/simd_c.py. FCCMP has its condition in front of cmp_, so it does not match.
FCMP = re.compile(r'c->nzcv = cmp_(?P<type>[sd])\(c, (?P<a>VSF(?:32|64)\([^)]+\)), (?P<b>VSF(?:32|64)\([^)]+\)|0)\);')


def _fcmp_conditions():
    """Each condition as a C compare of the operands of the FCMP before it. FCMP has four outcomes (Arm ARM, FPCompare):
    NZCV is 0110 for equal, 1000 for less, 0010 for greater and 0011 for unordered. A condition holds for some of the
    four, and the compares below for the same ones, as C's ==, <, <=, > and >= are false for a NaN. The odd member of
    each pair of conditions is the negation of the even one or the other way round. tests/fcmp_cond_check.py compares
    the table with COND_xx of the packed flags. AL and NV are no conditions."""
    out = {}
    for name, negated, test in (('EQ', 'NE', '{a} == {b}'), ('CC', 'CS', '{a} < {b}'), ('MI', 'PL', '{a} < {b}'),
                                ('LS', 'HI', '{a} <= {b}'), ('GE', 'LT', '{a} >= {b}'), ('GT', 'LE', '{a} > {b}')):
        out[name], out[negated] = test, f'!({test})'
    out['VS'] = '__builtin_isunordered({a}, {b})'
    out['VC'] = '!' + out['VS']
    return out


FCMP_COND = _fcmp_conditions()


def fcmp_cond(fcmp, cond):
    """The condition cond, the `COND_xx(c)` of a B.cond, as a compare of the operands of the instruction before it, whose
    C is fcmp; None unless that is an FCMP. Only for a B.cond that nothing else reaches. The FCMP still sets the packed
    flags, for later tests and for the exits."""
    compare, test = FCMP.fullmatch(fcmp), CONDITION.fullmatch(cond)
    if not compare or not test or test[1] not in FCMP_COND:
        return None
    b = compare['b']
    if b == '0':
        b = '(float)0' if compare['type'] == 's' else '(double)0'
    return f'({FCMP_COND[test[1]].format(a=compare["a"], b=b)})'
