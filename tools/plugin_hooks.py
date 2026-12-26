"""How a mod's plugin hooks the game: what the words mean that its init wrote into main.

Plugins are built with exlaunch, which hooks a function by putting a branch over one of its instructions. What it leaves
in the plugin tells how the hook wants to go on, and so what the lift has to make of it. The kinds of a Hook:

  inline    a `b` to a stub: stur x30, [sp, #-0x10]; bl <one of HOOK_IMPLS>; ldur x30, [sp, #-0x10]; b <trampoline>; .quad
            <callback>. The callback runs, then the trampoline: the instruction that was there, and a jump back
  replace   a `b` over the first instruction of a function, into the plugin's own function. `trampoline` is then where the
            plugin can still call the game's: the lost instruction, and a jump behind it
  branch    a `b` inside a function. The plugin comes back where it likes
  call      a `bl`: another function for one call
  code      any other word, and any over a `br` or `ret`. Together they are new code in the middle of the game's
  data      a word of main's data

A trampoline cannot hold the lost instruction as it was when that refers to something by its distance. `relocations`
has what exlaunch and ZGW write instead. The lift never runs a trampoline, so this only makes sure that a hook is what it
looks like: a trampoline that does something else as well would be lost.
"""
from dataclasses import dataclass, field

import patches
from modcode import CONDITIONAL, NOP, branch, reference
from plugin_record import ADR_X30_16, BR_X17, BRK, LDR_X17_8, LDR_X17_12, loaded_slot

STUR_X30, LDUR_X30 = 0xF81F03FE, 0xF85F03FE   # stur x30, [sp, #-0x10]; ldur x30, [sp, #-0x10]
STUB_SIZE = 24
# What a stub may call. Each saves the registers its callback may look at, calls it and puts them back, but for the
# flags (recomp/flags.py); the last one takes d0 to d15 along.
HOOK_IMPLS = ('exl_inline_hook_impl', 'exl_inline_float_hook_impl', 'exl_inline_hook_with_fp_impl')


@dataclass
class Hook:
    """Addresses are the guest's; `at` is the place in main, from its start."""
    at: int
    old: int
    new: int
    kind: str
    target: int = None        # in the plugin: of replace, branch, call, and data that points at its code
    stub: int = None          # inline
    impl: int = None
    callback: int = None
    trampoline: int = None    # inline, replace
    relocated: str = ''       # for people: how the trampoline begins
    to: set = field(default_factory=set)      # code: where it leads in plugins
    back: set = field(default_factory=set)    # code: where it leads in main, from main's start

    @property
    def on_header(self):
        """The plugin has no place for this version of the game, which leaves the start of main: no code, but a number
        that nothing runs. The hook does nothing on a console either."""
        return self.at == 0


# ---- the instruction that a hook covers, somewhere else
B = 0x14000000
ANY = (0, 0)
FAR_ENOUGH = 9   # words of the longest relocation


def aimed(word, kind, at, target):
    """word, which refers to something by its distance, made to refer to target from `at`; None when that is too far."""
    if kind in ('adr', 'adrp'):
        distance = (target >> 12) - (at >> 12) if kind == 'adrp' else target - at
        width, field_of = 21, (distance & 3) << 29 | (distance >> 2 & 0x7FFFF) << 5
        keep = 0x9F00001F
    else:
        distance = target - at >> 2
        width, shift = {'b': (26, 0), 'bl': (26, 0), 'tbz': (14, 5)}.get(kind, (19, 5))
        field_of, keep = (distance & (1 << width) - 1) << shift, ~((1 << width) - 1 << shift)
    return word & keep | field_of if -1 << width - 1 <= distance < 1 << width - 1 else None


def quad(value):
    return [value & 0xFFFFFFFF, value >> 32]


def constant(register, value, known=4):
    """movz and three movk; only the first `known` of the 16-bit parts matter."""
    return [((0xF2800000 if part else 0xD2800000) | part << 21 | (value >> 16 * part & 0xFFFF) << 5 | register,
             0xFFFFFFFF if part < known else 0xFFE0001F) for part in range(4)]


def nops(at, before_quad):
    """The nop exlaunch puts first when its .quad, so many bytes further, would not be at a multiple of 8."""
    return [NOP] if (at + before_quad) % 8 else []


def jumps(at, to):
    """What a jump from `at` can look like: [words]"""
    return [[aimed(B, 'b', at, to)], nops(at, 8) + [LDR_X17_8, BR_X17, *quad(to)]]


def relocated_literal(word, at):
    """A load of a number that stands beside the code. The number follows, whatever it is: main's is not in the record."""
    vector, size = word >> 26 & 1, word >> 30
    if size == 3:
        if not vector:
            yield [], 0   # prfm, a hint: left out
        return
    size = (4, 8, 16)[size] if vector else (4, 8, 4)[size]
    for count in range(4):
        if (at + 4 * count + 8) % size == 0:
            words = [NOP] * count + [word & 0xFF00001F | 2 << 5, B | 1 + size // 4] + [ANY] * (size // 4)
            yield words, len(words)


def relocations(word, site, at):
    """[(words, how many of them come before the jump back)] for all that can stand at `at` for the word at site; None in
    place of the count when they come back by themselves. A word is a number, or (number, the bits that matter)."""
    ref = reference(word, site)
    if not ref:
        yield [word], 1
        return
    kind, target = ref
    yield [aimed(word, kind, at, target)], 1
    if kind == 'ldr':
        yield from relocated_literal(word, at)
    elif kind == 'bl':
        yield constant(30, site + 4) + [aimed(B, 'b', at + 16, target)], None   # ZGW: the function returns to the game
        words = nops(at, 12) + [LDR_X17_12, ADR_X30_16, BR_X17, *quad(target)]
        yield words, len(words)
    elif kind == 'b':
        words = nops(at, 8) + [LDR_X17_8, BR_X17, *quad(target)]
        yield words, len(words)
    elif kind in CONDITIONAL:
        # ZGW: over the jump back to the one that is taken
        yield [aimed(word, kind, at, at + 8), aimed(B, 'b', at + 4, site + 4), aimed(B, 'b', at + 8, target)], 1
        pad = nops(at, 16)
        test = aimed(word, kind, 0, 8)
        # exlaunch takes the distance for a positive number, so a branch back gets a place far behind the function. The
        # lift runs the game's own branch, which goes to the right one.
        bits = 14 if kind == 'tbz' else 19
        for goal in {target, site + 4 * (word >> 5 & (1 << bits) - 1)}:
            words = pad + [test, B | 5, LDR_X17_8, BR_X17, *quad(goal)]
            yield words, len(words)
    else:
        words = nops(at, 8) + [0x58000040 | word & 31, B | 3, *quad(target)]
        yield words, len(words)
        if kind == 'adrp':   # ZGW: the page as a number. The upper half is where main is loaded, which may differ
            yield constant(word & 31, target, known=2), 4


def stands(plugin, at, words):
    """Whether these words are in the plugin's code at `at`."""
    for i, word in enumerate(words):
        value, bits = word if isinstance(word, tuple) else (word, 0xFFFFFFFF)
        there = plugin.word(at + 4 * i)
        if value is None or there is None or (there ^ value) & bits:
            return False
    return True


def never_goes_on(word):
    """b, br, blr, ret: ZGW fills the trampolines of these with brk, not with a jump back."""
    return word >> 26 == 5 or is_register_branch(word)


def is_register_branch(word):
    return word & 0xFE1F0000 == 0xD61F0000 and word >> 21 & 15 < 3


def trampoline(plugin, at, word, site, traps=True):
    """(the words that stand for the lost one or None, whether the jump back is behind them, how many come before it).
    traps: whether brk will do for the jump back, behind a word that never goes on."""
    found = None
    for words, count in relocations(word, site, at):
        if not stands(plugin, at, words):
            continue
        if count is None:
            return words, True, len(words)
        behind = at + 4 * count
        if any(stands(plugin, behind, jump) for jump in jumps(behind, site + 4)) or \
                traps and never_goes_on(word) and plugin.word(behind) == BRK:
            return words, True, count
        found = found or (words, False, count)
    return found or (None, False, 0)


def original(plugin, word, site):
    """Where a plugin that replaced a function keeps the way to the game's own: the first place in its code with the lost
    word at site and the jump back; None without one."""
    starts = {end - 4 * n for end in plugin.jumps.get(site + 4, ()) for n in range(FAR_ENOUGH + 1)}
    ref = reference(word, site)
    if ref and ref.kind == 'bl':
        starts |= {at - 16 for at in plugin.jumps.get(ref.address, ())}
    for at in sorted(starts):
        if at in plugin.text[:-4] and trampoline(plugin, at, word, site, traps=False)[1]:
            return at
    return None


def is_stub(words):
    """Whether these four words are those of exlaunch's stub."""
    return len(words) == 4 and (words[0], words[2]) == (STUR_X30, LDUR_X30) and words[1] >> 26 == 0x25 and words[3] >> 26 == 5


# ---- the words the init wrote
class Reader:
    """Makes the hooks of a record. svcs: those that new code may have. reasons: why it cannot be built in."""

    def __init__(self, record, impls, svcs):
        self.record, self.main = record, record.main
        self.impls, self.svcs = impls, svcs
        self.hooks, self.reasons = [], []
        for write in record.writes:
            self.write(write)
        if any(hook.kind == 'code' for hook in self.hooks):
            NewCode(self)

    def refuse(self, at, why):
        self.reasons.append(f'main+{at:#x}{why}')

    def write(self, write):
        at, old, new, module = write['offset'], write['old'], write['new'], self.record.by_name.get(write['module'])
        change = f'{write["module"]}+{at:#x} {old:#010x} -> {new:#010x}'
        if module and module.name == 'sdk' and not module.plugin and at < module.data:
            # ZGW hooks the file functions of the sdk. The port has its own in their place (runtime/fs_host.c), so
            # nothing would come by; runtime/plugin_init.c takes these words back at every start.
            return
        if module is not self.main or not module or at % 4:
            self.reasons.append(f'a write outside main: {change}')
        elif at < self.main.text_end:
            hook = self.in_code(at, old, new, bool(write.get('fn_start')))
            self.hooks += [hook] if hook else []
        elif at < self.main.data:
            # the lift took .rodata for constant
            self.reasons.append(f"a write into main's .rodata: {change}")
        else:
            hook = Hook(at, old, new, 'data')
            pointer = self.main.base >> 32 << 32 | new   # the lower half of one; the upper is always the same
            if at % 8 == 0 and self.record.code_at(pointer):
                hook.target = pointer
            self.hooks.append(hook)

    def in_code(self, at, old, new, starts_function):
        site = self.main.base + at
        jump = branch(new, site)
        plugin = self.record.code_at(jump.address) if jump and jump.kind in ('b', 'bl') else None
        if not plugin or old & 0xFFFFFC1F in (0xD61F0000, 0xD65F0000):
            return Hook(at, old, new, 'code')
        target = jump.address
        index = (target - plugin.base) // 4
        words = plugin.words[index:index + 4]
        if target % 4 == 0 and target + STUB_SIZE <= plugin.text.stop and is_stub(words):
            if jump.kind == 'b':
                return self.inline(Hook(at, old, new, 'inline', stub=target), plugin, site, words)
            self.refuse(at, f': bl {self.record.name(target)} into an inline-hook stub')   # its x30 would be lost
            return None
        kind = 'call' if jump.kind == 'bl' else 'replace' if starts_function else 'branch'
        hook = Hook(at, old, new, kind, target=target)
        if kind == 'replace':
            hook.trampoline = original(plugin, old, site)
        return hook

    def inline(self, hook, plugin, site, words):
        name, stub = self.record.name, hook.stub
        hook.impl = branch(words[1], stub + 4).address
        hook.trampoline = branch(words[3], stub + 12).address
        hook.callback = plugin.pointer(stub + 16)
        if hook.impl not in self.impls:
            self.refuse(hook.at, f': the stub calls {hook.impl:#x}, not {" or ".join(HOOK_IMPLS)}')
        if not plugin.has(hook.callback):
            self.refuse(hook.at, f": the stub's callback {hook.callback:#x} is outside {plugin.name}'s .text")
        holder = self.record.code_at(hook.trampoline)
        if not holder:
            self.refuse(hook.at, f": the trampoline {hook.trampoline:#x} is outside a plugin's .text")
            return hook
        first = holder.word(hook.trampoline)
        stands_for, comes_back, count = trampoline(holder, hook.trampoline, hook.old, site)
        hook.relocated = f'{first:#010x}' + (f' +{count - 1} words' if stands_for is not None and count != 1 else '')
        if stands_for is None:
            self.refuse(hook.at, f': the trampoline {name(hook.trampoline)} starts with {first:#010x}, not the original '
                                 f'{hook.old:#010x} relocated')
        elif not comes_back:
            behind = hook.trampoline + 4 * count
            self.refuse(hook.at, f": the trampoline's word after the relocated original, {holder.word(behind) or 0:#010x} "
                                 f'at {name(behind)}, is no b to the site + 4')
        return hook


WAY_BACK = 32   # bytes behind new code


class NewCode:
    """Where the `code` hooks of a Reader lead. The lift makes a second copy of the function they are in, with their words
    in it, and needs a start of a function wherever that copy goes: `to` in the plugins, `back` in main."""

    def __init__(self, reader):
        self.reader, self.main, self.record = reader, reader.main, reader.record
        self.hooks = {h.at: h for h in reader.hooks if h.kind == 'code'}
        self.stubs = {h.stub for h in reader.hooks if h.kind == 'inline'}
        stretch = []
        for at in sorted(self.hooks):
            if stretch and stretch[-1] + 4 != at:
                self.stretch(stretch)
                stretch = []
            stretch.append(at)
        self.stretch(stretch)

    def stretch(self, places):
        base = self.main.base
        for at, (_, target) in patches.region_targets({base + at: self.hooks[at].new for at in places}).items():
            self.leads(at - base, target)
        for at in places:
            self.word(at)
        # A hook that ran the lost words itself has the way back to the game as a number in its data (SageWheel)
        first, end = places[0], places[-1] + 4
        for plugin in self.record.readable:
            limit = min(end + WAY_BACK, self.main.text_end - 1)
            low, high = base + first, base + limit
            self.hooks[first].back |= {n - base for n in plugin.stored if low < n <= high and n % 4 == 0}

    def leads(self, at, target):
        plugin = self.record.code_at(target)
        if target % 4 or not plugin and target not in self.main.text:
            self.reader.refuse(at, f": the new code branches to {target:#x}, outside main's and the plugin's code")
        elif target in self.stubs:   # a stub is lifted to return where it goes on to its trampoline
            self.reader.refuse(at, f': the new code branches into the inline-hook stub {self.record.name(target)}')
        elif plugin:
            self.hooks[at].to.add(target)
        else:
            self.hooks[at].back.add(target - self.main.base)

    def word(self, at):
        word, pc = self.hooks[at].new, self.main.base + at
        if word & 0xFFE0001F == 0xD4000001 and word >> 5 & 0xFFFF not in self.reader.svcs:
            self.reader.refuse(at, f': the new code has svc {word >> 5 & 0xFFFF:#x}')
        ref = reference(word, pc)
        if ref and ref.kind == 'ldr':
            vector, size = word >> 26 & 1, word >> 30
            size, start = (4, 8, 4, 0)[size] if not vector else (4, 8, 16, 4)[size], ref.address - self.main.base
            if any(p in self.hooks for p in range(start & ~3, start + size, 4)):
                self.reader.refuse(at, ': the new code loads a literal from words the init wrote, which main does not '
                                       'keep at play')
        slot = self.slot(at)
        plugin = next((p for p in self.record.readable if slot and p.pointer(slot) is not None), None)
        if plugin:
            target = plugin.pointer(slot)
            if plugin.has(target) and target % 4 == 0 and target not in self.stubs:
                self.hooks[at].to.add(target)

    def slot(self, at):
        """The address that `ldr x, [xN, #n]` at `at` loads from, when an adrp before it in the same new code made xN."""
        word = self.hooks[at].new
        register = word >> 5 & 31
        if word & 0xFFC00000 != 0xF9400000:
            return None
        while at - 4 in self.hooks:
            at -= 4
            before = self.hooks[at].new
            if before & 31 == register:
                return loaded_slot(before, word & ~31, self.main.base + at, register, 0)
        return None


def hook_impls(record):
    """{address: name} of the functions of HOOK_IMPLS in the plugins that ran."""
    return {m.base + value: name for m in record.plugins if m.nso
            for name, _, _, value, _ in m.nso.exports() if name in HOOK_IMPLS}
