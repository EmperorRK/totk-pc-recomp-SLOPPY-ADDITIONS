"""What the tools share that build the code of mods into the game: tools/cheats.py (cheat files), tools/exefs_patches.py
(patch files) and tools/exefs_plugins.py (plugins). Where a mod keeps such files and how the runtime names them, how
to read one A64 instruction word, and the rules for putting other instructions in place of the game's.

The game's code is lifted to C before it runs, so an instruction cannot be replaced in memory. A `site` line of the
patch file (recomp/patches.py) makes the lifter emit both ways through that place, the game's and the mod's, and the
runtime picks one.
"""
import struct
import sys
from collections import namedtuple
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'recomp'))
import flags  # noqa: E402
from arm64 import Unsupported  # noqa: E402
from lifter import lift  # noqa: E402
from nso import Nso  # noqa: E402

TITLE = '0100F2C0115B6000'


# ---- the mods folder
def fnv(data):
    """FNV-1a 32 of data as 8 hex digits: how status files and the runtime (runtime/mods.c) name a file or a text."""
    h = 0x811C9DC5
    for byte in data:
        h = (h ^ byte) * 0x01000193 & 0xFFFFFFFF
    return f'{h:08X}'


def mod_folders(mods):
    """The folder of every mod, by name: those in mods, and the ones the setup unpacked from archives."""
    mods = Path(mods)
    unpacked = mods.parent / 'build-cache' / 'mods-merged'
    places = [mods] + [unpacked / 'extracted'] * (unpacked / 'merge.stamp').is_file()
    return sorted((d for p in places if p.is_dir() for d in p.iterdir() if d.is_dir()), key=lambda d: d.name)


def part_places(part):
    """Where in a mod its exefs or cheats folder may be: on top, or as on an SD card with Atmosphere."""
    return (part, *(f'{above}{TITLE}/{part}' for above in ('atmosphere/contents/', 'contents/', '')))


def mod_part(mod, part):
    """The first of these places the mod has (runtime/mods.c mods_find_part), or None."""
    return next((mod / p for p in part_places(part) if (mod / p).is_dir()), None)


def write_lines(path, lines):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(''.join(line + '\n' for line in lines), encoding='utf-8')


# ---- A64 instruction words
NOP, RET = 0xD503201F, 0xD65F03C0
Ref = namedtuple('Ref', 'kind address')   # what an instruction refers to by its own place


def signed(value, bits):
    return value - (value >> bits - 1 << bits)


def reference(word, pc):
    """The address a word at pc refers to relative to pc, and by what: 'b', 'bl', 'b.cond', 'cbz' (and cbnz), 'tbz'
    (and tbnz), 'adr', 'adrp' or 'ldr' (a literal load of any kind). None for all other instructions."""
    top = word >> 24
    if top & 0x7C == 0x14:
        return Ref('bl' if word >> 31 else 'b', pc + 4 * signed(word & 0x3FFFFFF, 26))
    if top & 0x7E == 0x36:
        return Ref('tbz', pc + 4 * signed(word >> 5 & 0x3FFF, 14))
    middle = word >> 5 & 0x7FFFF
    if top & 0x1F == 0x10:
        distance = signed(middle << 2 | word >> 29 & 3, 21)
        return Ref('adrp', (pc >> 12) + distance << 12) if word >> 31 else Ref('adr', pc + distance)
    kind = ('b.cond' if top == 0x54 and not word & 0x10 else 'cbz' if top & 0x7E == 0x34 else 'ldr' if top & 0x3B == 0x18
            else None)
    return Ref(kind, pc + 4 * signed(middle, 19)) if kind else None


CONDITIONAL = {'b.cond', 'cbz', 'tbz'}


def branch(word, pc):
    """The reference of a direct branch or call; None for any other instruction."""
    ref = reference(word, pc)
    return ref if ref and ref.kind in CONDITIONAL | {'b', 'bl'} else None


# ---- the game's code
class Main:
    """The game's main, unpacked."""

    def __init__(self, path):
        self.nso = Nso(str(path))
        self.image = self.nso.image = bytes(self.nso.image)
        self.text = self.nso.text   # (offset, size)
        self.code_end = self.nso.rodata[0]   # the zeros between .text and here can hold code too

    def in_text(self, at):
        return at % 4 == 0 and 0 <= at - self.text[0] < self.text[1]

    def in_code(self, at):
        return at % 4 == 0 and self.text[0] <= at < self.code_end

    def word(self, at):
        return int.from_bytes(self.image[at:at + 4], 'little')

    def insn(self, word, at):
        """The lifter's view of a word at `at`; ValueError for one it does not know."""
        try:
            return lift(word, CODE_BASE + at)
        except Unsupported:
            raise ValueError(f'main+{at:X}: {word:08X} is not an instruction the lifter knows') from None

    def kind(self, word, at):
        return self.insn(word, at).kind

    def flags_set(self, word, at):
        """What kind of CPU flags the instruction leaves behind (recomp/flags.py), None for none."""
        insn = self.insn(word, at)
        code = {'op': insn.code, 'bcond': insn.cond}.get(insn.kind)
        return flags.effect(code or '')[1]


CODE_BASE = 0x7000000000   # any base will do, as only the kind of an instruction and its flags are asked for
REPLACEABLE = ('op', 'bl', 'b', 'bcond')


def check_site(main, at, words):
    """ValueError when these words cannot stand in for the game's at `at`: the lifter needs to know where control goes
    from there. Returns whether they also leave the same flags."""
    kind = main.kind(main.word(at), at)
    if kind not in REPLACEABLE:
        raise ValueError(f'main+{at:X} is a {kind}, which a patch cannot replace')
    kind = main.kind(words[-1], at)
    if kind not in (*REPLACEABLE, 'ret'):
        raise ValueError(f'main+{at:X} gets a {kind}')
    game, new = main.flags_set(main.word(at), at), [k for k in (main.flags_set(w, at) for w in words) if k]
    return new == [game] * (game is not None)


CAVE_WORDS = 64


def cave_words(caves, start, ends):
    """The words of a code cave from start to the first one of which ends(word, address) is true."""
    body, at = [], start
    while at in caves:
        if ends(caves[at], at):
            return body
        body.append(caves[at])
        if len(body) > CAVE_WORDS:
            raise ValueError(f'a code cave of more than {CAVE_WORDS} instructions')
        at += 4
    raise ValueError(f'the cheat branches to main+{at:X}, which it does not write')


def skips_store(word, after):
    """word leaves out the store after it when the stored register is zero (or is not): the store alone will do."""
    is_cbz_over_one = word & 0x7EFFFFE0 == 0x34000040
    return is_cbz_over_one and after & 0x3B400000 == 0x39000000 and (word ^ after) & 0x1F == 0


def inlined(caves, start, ends):
    """The words of a cave as they can run at the place that branches there."""
    body = cave_words(caves, start, ends)
    body = [w for w, after in zip(body, body[1:] + [0]) if not skips_store(w, after)]
    if any(reference(w, 0) or w >> 25 == 0x6B for w in body):   # 0x6B: branches through a register
        raise ValueError(f'the code cave at main+{start:X} has a branch or pc-relative instruction')
    return body or [NOP]


def convert(main, writes):
    """{place: [words]} for a mod's instruction writes {place: word}; ValueError when the lifter cannot take them.
    Words over main's zeros are code caves. A branch into one becomes the cave's own words."""
    caves = {at: w for at, w in writes.items() if not main.word(at)}
    sites = {}
    for at, word in sorted(writes.items()):
        game = main.word(at)
        if at in caves or word == game:
            continue
        if not main.in_text(at):
            raise ValueError(f'main+{at:X} is past the end of the code')
        words, jump = [word], branch(word, at)
        if jump and jump.address in caves and jump.kind == 'bl':
            words = inlined(caves, jump.address, lambda w, a: w == RET)
        elif jump and jump.address in caves and jump.kind == 'b':
            words = inlined(caves, jump.address, lambda w, a: reference(w, a) == ('b', at + 4))
        if not check_site(main, at, words):
            # A NOP in place of `adds` or `subs` of one register by a number: add or take 0, which leaves the register
            # alone and still sets the flags.
            if words != [NOP] or game & 0x3F000000 != 0x31000000 or (game ^ game >> 5) & 0x1F:
                raise ValueError(f'main+{at:X}: the cheat changes the CPU flags differently from the game')
            words = [game & ~(0xFFF << 10)]
        sites[at] = words
    return sites


def site_line(name, main, at, words):
    return f'site {name} main {at:x} {main.word(at):08x} ' + ' '.join(f'{w:08x}' for w in words)
