"""What recomp/gen.py works out about a module before it lifts it: where its functions start, how they are shared out over
C files, and which function each of its PLT stubs leads to.

A function goes from its start to the next one. The starts are
- what the file names (recomp/module.py Module.seeds);
- the targets of BL;
- addresses that code forms with ADR, or ADRP and ADD, which are mostly callbacks. Not the ADR of a jump table, whose
  address is a case in the middle of its function;
- `entry` lines of the patch table;
- the targets of branches that leave their function, as tail calls do. Such a start cuts the function it is in, and
  with that other branches may leave theirs, so this repeats until nothing is added.
A start too many costs a tail call where the code ran on. One that is missing would stop the game, because rt_dispatch
only knows function starts.

The searches run over all the words of a module at once, as numpy arrays.
"""
import hashlib
from pathlib import Path

import numpy as np

import jumptables
import patches
from arm64 import bits, ones, pc_relative, sext
from module import Module
from nso import Nso

ADR = 0x9F000000, 0x10000000
ADRP = 0x9F000000, 0x90000000
ADD_IMMEDIATE = 0xFFC00000, 0x91000000                                    # 64 bits, the number not shifted
ADD_REGISTER = (0xFF200000, 0x8B000000), (0xFFE00000, 0x8B200000)         # 64 bits, shifted or extended
BR = 0xFFFFFC1F, 0xD61F0000
BL = 0xFC000000, 0x94000000

PAIR_REACH = 8       # instructions from an ADRP to its ADD
TABLE_REACH = 16     # and from the ADR of a jump table to its BR,
TABLE_ADD_REACH = 4  # or to the ADD of the entry, however far away the BR is


def open_module(name, path, base, table, plugin=False):
    """The module as the patch table has it (recomp/patches.py): a plugin of a `plugin` line comes from its image after
    the init, and the words its `code` and `entry` lines put behind .text are lifted too."""
    offsets = [*table.codes.get(name, ()), *table.entries.get(name, ())]
    if name not in table.plugins:
        end = None
        if offsets:
            nso = Nso(str(path))
            if max(offsets) >= sum(nso.text):   # a patch file's new code (tools/exefs_patches.py far_convert)
                end = nso.rodata[0]
        mod = Module(name, path, base, plugin=plugin, code_end=end)
        mod.entries = sorted(base + offset for offset in table.entries.get(name, ()))
        return mod
    line = table.plugins[name]
    image = Path(line['image']).read_bytes()
    stubs = line['stubs']
    # The fourth word of a hook's stub branches to the trampoline: lifted as a ret
    mod = Module(name, path, base, plugin=True, image=image, rets=[stub + 12 for stub in stubs],
                 seeds=sorted(stubs | line['seeds']))
    start, size = mod.nso.text
    if hashlib.sha256(image[start:start + size]).hexdigest() != line['sha256']:
        raise patches.PatchError(f'{name}: {line["image"]} is not the image whose .text the patch table names')
    for stub in stubs:
        word = int.from_bytes(image[stub + 12:stub + 16], 'little')
        if word >> 26 != 5 or not mod.in_text(base + stub):
            raise patches.PatchError(f'{name}+{stub:#x}: no inline-hook stub (its fourth word {word:08x} is no b)')
    return mod


# ---------------------------------------------------------------- function starts

def _find(words, *patterns):
    """The indices of the words that match a (mask, value)."""
    return np.flatnonzero(np.logical_or.reduce([words & mask == value for mask, value in patterns]))


def _page_distance(words):
    """The number in ADR and ADRP words."""
    return sext(bits(words, 5, 19) << 2 | bits(words, 29, 2), 21)


def _adr_targets(words, lo):
    """The addresses ADR makes, without those of jump tables."""
    at, jumps = _find(words, ADR), _find(words, BR)
    next_jump = np.append(jumps, len(words) + TABLE_REACH + 1)[np.searchsorted(jumps, at)]
    of_table = next_jump - at <= TABLE_REACH
    for k in range(1, TABLE_ADD_REACH + 1):
        w = words[np.minimum(at + k, len(words) - 1)]
        adds = np.logical_or.reduce([w & mask == value for mask, value in ADD_REGISTER])
        of_table |= adds & (bits(w, 5, 5) == bits(words[at], 0, 5))
    at = at[~of_table]
    return lo + 4 * at + _page_distance(words[at])


def _pair_targets(words, lo):
    """The addresses ADRP and ADD make together; the ADRP is the last one before the ADD that sets its register."""
    adds = _find(words, ADD_IMMEDIATE)
    register, pages = bits(words[adds], 5, 5), np.full(len(adds), -1)
    for k in range(PAIR_REACH, 0, -1):   # the nearest one comes last and stays
        w = words[np.maximum(adds - k, 0)]
        pages = np.where((adds >= k) & (w & ADRP[0] == ADRP[1]) & (bits(w, 0, 5) == register), adds - k, pages)
    adds, pages = adds[pages >= 0], pages[pages >= 0]
    return (lo + 4 * pages & ~0xFFF) + (_page_distance(words[pages]) << 12) + bits(words[adds], 10, 12)


def _close(starts, sources, targets):
    """(starts, rounds) with the targets of the branches that leave their function."""
    rounds = 0
    while True:
        rounds += 1
        function = np.searchsorted(starts, sources, side='right')   # 0: before the first one
        leaves = (function > 0) & (function != np.searchsorted(starts, targets, side='right'))
        more = np.union1d(starts, targets[leaves])
        if len(more) == len(starts):
            return starts, rounds
        starts = more


def _entry_starts(mod, starts, jumps):
    """The starts that `entry` lines add: the addresses themselves, and all cases of the jump tables in the functions
    they cut. Such a table may have cases on both sides of the cut, and a br out of its function reaches starts only.
    Prints a warning if a table there is not resolved. jumps: the addresses of the BRs."""
    found, seen = set(mod.entries), set()
    for entry in mod.entries:
        if not mod.in_text(entry):
            raise SystemExit(f'{mod.name}: the entry {entry:#x} is outside its .text')
        k = np.searchsorted(starts, entry, side='right')
        start, end = int(starts[k - 1]), int(starts[k]) if k < len(starts) else mod.hi
        if entry == start or start in seen:
            continue
        seen.add(start)   # new code of a mod can have thousands of entries in a few functions
        for br in jumps[(jumps >= start) & (jumps < end)].tolist():
            cases = jumptables.resolve(mod, br, start, end)
            if cases:
                found.update(cases)
            elif jumptables.is_computed(mod, br, start):
                print(f'{mod.name}: warning: the entry {entry:#x} lies in the function {start:#x} with an unresolved table '
                      f'jump at {br:#x}', flush=True)
    return np.array(sorted(found), dtype=np.int64)


def discover(mod):
    """(the addresses of mod's functions in ascending order, statistics)."""
    words, lo = mod.words.astype(np.int64), mod.lo
    seeds = np.array(mod.seeds(), dtype=np.int64)
    calls = _find(words, BL)
    called = lo + 4 * (calls + sext(words[calls] & ones(26), 26))
    formed = np.concatenate([_adr_targets(words, lo), _pair_targets(words, lo)])
    called, formed = (np.unique(a[(a >= lo) & (a < mod.hi) & (a % 4 == 0)]) for a in (called, formed))
    starts = np.unique(np.concatenate([seeds, called, formed]))
    stats = {'seeds': len(seeds), 'bl_targets': len(called), 'materialised_targets': len(formed),
             'initial_starts': len(starts)}
    sources, targets = mod.direct_branches()
    inside = (targets >= lo) & (targets < mod.hi)
    sources, targets = sources[inside], targets[inside]
    starts, stats['rounds'] = _close(starts, sources, targets)
    if mod.entries:
        stats['entries'] = len(mod.entries)
        entries = _entry_starts(mod, starts, lo + 4 * _find(words, BR))
        starts, rounds = _close(np.union1d(starts, entries), sources, targets)
        stats['rounds'] += rounds
    stats['functions'] = len(starts)
    return starts, stats


def checked_starts(name, base, starts, copies, table):
    """The starts as a set, once the patch table's seeds and entries of the module are among them. copies: {address: ...} of
    the `orig` trampolines, which hold the copy of a function and have none of their own."""
    starts = set(starts.tolist())
    named = {base + offset for offset in table.entries.get(name, ())}
    if name in table.plugins:
        named.update(base + offset for offset in table.plugins[name]['seeds'])
    missing = sorted(named - starts - set(copies))
    if missing:
        raise SystemExit(f'{name}: the seeds {", ".join(map(hex, missing))} are no function starts')
    return starts


# ---------------------------------------------------------------- C files

# The bytes of C an instruction makes, measured over main, subsdk0 and sdk of 1.2.1. A function comes out within 7 % for
# half of them, which is enough to make files of about one size.
INTEGER_BYTES, SIMD_BYTES, SIMD_MEMORY_BYTES = 62, 75, 48
FUNCTION_BYTES = 38   # around the instructions
LABEL_BYTES = 10      # more for each instruction of a function with a BR: cases of its switch, or labels


def estimate_sizes(mod, starts):
    """About how many bytes of C each function makes."""
    words, first = mod.words, (starts - mod.lo) // 4
    if not len(first):
        return first
    group = words & 0x0E000000   # bits 27-25 tell the encoding groups apart
    bytes_of = np.where(group == 0x0E000000, SIMD_BYTES, np.where(group == 0x0C000000, SIMD_MEMORY_BYTES, INTEGER_BYTES))
    has_br = np.add.reduceat(words & BR[0] == BR[1], first, dtype=np.int64) > 0
    count = np.diff(first, append=len(words))
    return np.add.reduceat(bytes_of, first, dtype=np.int64) + FUNCTION_BYTES + has_br * count * LABEL_BYTES


def partition(sizes, most, most_bytes, big):
    """[(first, end)]: the functions of each C file, by their index in sizes, in order. A file has at most most functions and
    about most_bytes; a function above big has one to itself, so that the large ones compile side by side."""
    files, first, total = [], 0, 0
    for i, size in enumerate(sizes.tolist()):
        alone = size > big
        if i > first and (alone or i - first == most or total + size > most_bytes):
            files.append((first, i))
            first, total = i, 0
        total += size
        if alone:
            files.append((i, i + 1))
            first, total = i + 1, 0
    if first < len(sizes):
        files.append((first, len(sizes)))
    return files


# ---------------------------------------------------------------- PLT stubs (gen.py --plt-direct)

# The words of a stub; runtime/loader.c find_plt knows them by the same ones. The third, add x16, x16, #slot, is not looked at.
PLT_ADRP, PLT_LDR, PLT_BR = (0x9F00001F, 0x90000010), (0xFFC003FF, 0xF9400211), (0xFFFFFFFF, 0xD61F0220)   # x16, x17
R_AARCH64_JUMP_SLOT = 1026


def plt_stubs(mod, starts):
    """[(stub, the GOT slot it jumps through)] of the stubs among the starts, by address."""
    words, stubs = mod.words, []
    if len(words) < 4:
        return stubs
    match = [words[k:len(words) - 3 + k] & mask == value for k, (mask, value) in ((0, PLT_ADRP), (1, PLT_LDR), (3, PLT_BR))]
    for i in np.flatnonzero(np.logical_and.reduce(match)).tolist():
        stub = mod.lo + 4 * i
        if stub in starts:
            stubs.append((stub, pc_relative(int(words[i]), stub) + 8 * bits(int(words[i + 1]), 10, 12)))
    return stubs


def symbol_defs(mod):
    """{name: address} of what the module exports. The first of two with one name counts, as for runtime/loader.c."""
    return {name: mod.base + value for name, _, _, value, _ in reversed(mod.nso.exports())}


def jump_slots(mod):
    """{GOT slot: (symbol name, the module's own definition of it or None)}"""
    symbols, slots = mod.nso.syms, {}
    for offset, kind, index, _ in mod.nso.relocs:
        if kind == R_AARCH64_JUMP_SLOT and 0 < index < len(symbols):
            name, _, section, value, _ = symbols[index]
            slots[mod.base + offset] = name, mod.base + value if section else None
    return slots


def plt_bindings(stubs, slots, defs, order, starts):
    """{stub: the function its symbol resolves to}, by the rules of runtime/loader.c resolve: the module's own definition,
    or that of the first module in load order. The runtime may still put a host function in the slot, so the C tests the
    slot before it goes there (runtime/pltdirect.h). defs: {module: symbol_defs}; order: the module names; starts: all
    function starts. A stub that resolves to none of them is left out."""
    bound = {}
    for stub, slot in stubs:
        name, target = slots.get(slot, (None, None))
        if target is None:
            target = next((defs[m][name] for m in order if name in defs.get(m, ())), None)
        if target in starts:
            bound[stub] = target
    return bound
