"""The plugin's own code, as far as the build has to know it (tools/exefs_plugins.py): what its hooks can get to, where that
comes back into the game, which code the init made, and which loops wait for another thread."""
import struct
from dataclasses import dataclass, field

from modcode import CONDITIONAL, branch
from nso import R_AARCH64_JUMP_SLOT
from plugin_hooks import STUB_SIZE, is_register_branch, is_stub
from plugin_record import BR_X17, BRK, loaded_slot

YIELD = 0xD503203F
SPIN_WIN = 512   # bytes a waiting loop has at most (tools/spin_waits.py SPIN_WIN)


def is_svc(word):
    return word & 0xFFE0001F == 0xD4000001


def is_blr(word):
    return word & 0xFFFFFC1F == 0xD63F0000


def linked(plugin):
    """{address of a PLT stub: what it calls}: the name of an import, or the address of a function of the plugin itself,
    which the loader prefers (runtime/loader.c resolve). A stub is adrp x16; ldr x17, [x16, #n]; add x16; br x17."""
    if not plugin.nso:
        return {}
    slots = {}
    for offset, kind, symbol, _ in plugin.nso.relocs:
        if kind == R_AARCH64_JUMP_SLOT:
            name, _, section, value, _ = plugin.nso.syms[symbol]
            slots[plugin.base + offset] = plugin.base + value if section else name
    stubs = {}
    for i in range(len(plugin.words) - 4):
        if plugin.words[i + 3] == BR_X17:
            at = plugin.base + 4 * i
            slot = loaded_slot(plugin.words[i], plugin.words[i + 1], at, 16, 17)
            if slot in slots:
                stubs[at] = slots[slot]
    return stubs


@dataclass
class Reached:
    """What code can get to by going on, branching and calling. A call through a register can go anywhere: only counted."""
    svcs: set = field(default_factory=set)
    imports: set = field(default_factory=set)
    register_calls: int = 0
    outside: set = field(default_factory=set)    # places not in the plugin's code
    veneers: set = field(default_factory=set)    # where its jumps through a pointer in its data go


def reach(plugin, starts, stubs=()):
    """What is Reached from these addresses. stubs: exlaunch's, which count as returning where they go on to their
    trampoline. A veneer (adrp x17; ldr x17, [x17, #n]; br x17) goes where its pointer is after the init; the plugin may
    change that in the game, to something the lift finds by itself."""
    found, calls = Reached(), linked(plugin)
    returns = {stub + 12 for stub in stubs}

    def onward(at):
        """The places that come after the word at `at`."""
        if at in calls:
            if isinstance(calls[at], int):
                return [calls[at]]
            found.imports.add(calls[at])
            return []
        if at not in plugin.text:
            found.outside.add(at)
            return []
        if at in returns:
            return []
        word = plugin.word(at)
        if plugin.word(at + 8) == BR_X17:
            slot = loaded_slot(word, plugin.word(at + 4), at, 17, 17)
            goal = plugin.pointer(slot) if slot else None
            if goal is not None:
                found.veneers.add(goal)
                return [goal]
        if is_svc(word):
            found.svcs.add(word >> 5 & 0xFFFF)
        jump = branch(word, at)
        if jump:
            return [jump.address] if jump.kind == 'b' else [jump.address, at + 4]
        if is_blr(word):
            found.register_calls += 1
        elif is_register_branch(word) or word == 0 or word & 0xFFE0001F == BRK:
            return []
        return [at + 4]

    seen, todo = set(), list(starts)
    while todo:
        at = todo.pop()
        if at not in seen:
            seen.add(at)
            todo += onward(at)
    return found


def made_by_init(plugin, known=()):
    """Where code starts that the init wrote over zeros in the plugin's own code, but for the places in known. exlaunch
    builds trampolines there: some words of the game and a branch back. The plugin can point its veneers at any of them
    later, as Zonai Fieldworks does when one of its features is switched on. It also puts stubs there, one behind the
    other; the .quad at the end of a stub is a callback, not code that goes on into the next."""
    if plugin.image is None or plugin.before is None:
        return set()
    words, before = plugin.words, struct.unpack_from(f'<{len(plugin.words)}I', plugin.before)
    starts, goes_on, skip = set(), None, 0
    for i in (i for i, (now, old) in enumerate(zip(words, before)) if now and not old):
        if i < skip:
            continue
        at = plugin.base + 4 * i
        if is_stub(words[i:i + 4]) and i + STUB_SIZE // 4 <= len(words):
            starts.add(at)
            callback = plugin.pointer(at + 16)
            if plugin.has(callback):
                starts.add(callback)
            skip = i + STUB_SIZE // 4
            continue
        if i != goes_on:
            starts.add(at)
        ends = words[i] >> 26 == 5 or words[i] & 0xFFFFFC1F in (0xD61F0000, 0xD65F0000)
        goes_on = None if ends else i + 1
    return starts - set(known)


def waiting_loops(plugin):
    """{offset of a loop: [offsets of its branches back]} for the loops that wait for another thread: short ones with a
    `yield` in them and no call or svc. On a console the thread they wait for has a processor of its own. Here it may
    need the one that the loop keeps busy, and the game stood still when Zonai Fieldworks waited for a lock like that.
    The lift lets go of the processor at these branches (`spin` lines of recomp/patches.py)."""
    words, loops = plugin.words, {}
    for i in (i for i, word in enumerate(words) if word == YIELD):
        for j in range(i + 1, min(i + SPIN_WIN // 4 + 1, len(words))):
            jump = branch(words[j], 4 * j)
            if not jump or jump.kind not in CONDITIONAL | {'b'}:
                continue
            head = jump.address // 4
            if j - SPIN_WIN // 4 <= head <= i and not any(
                    w >> 26 == 0x25 or is_blr(w) or is_svc(w) for w in words[head:j]):
                loops.setdefault(4 * head, set()).add(4 * j)
    return {head: sorted(back) for head, back in loops.items()}
