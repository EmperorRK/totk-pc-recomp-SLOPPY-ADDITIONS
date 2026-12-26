"""Builds the cheats that write instructions, from the mods' Atmosphere cheat files.

Most cheats write data, and runtime/cheat_vm.c runs those while the game plays. A cheat that writes over the game's
instructions has to be built in: this turns it into a patch set (recomp/patches.py), whose switch the game's cheat menu
has. It takes the cheats of every mod, whether the mod is on or not, since the runtime decides that later.

  python tools/cheats.py --exefs <dir> --mods <mods folder> --patches <patch file> --out <patch file> --status <file>

A mod's cheat file is cheats/<build id>.txt (mod_part), the build id being the first 8 bytes of main's. --out becomes
--patches with the sets `cheat_<hash>` (switch TOTK_CHEAT_<HASH>) and their sites after it. --status is what
runtime/cheats.c reads to know what became of each cheat, one line of five fields with tabs between:

  <hash of "<mod>/<name>"> <hash of its words> <kind> <buttons, hex> <why it is unsupported>

A name that comes again in a file counts as "<name>#2" and so on. The kinds:
  code         writes instructions: a set the player switches
  master       the same under a {name}: a set that is always on
  key          the same while buttons are held, in the form 8<buttons>, writes, 21000000, the game's own words, 20000000:
               the runtime switches the set with the buttons
  restore      writes only what the game has there anyway, to undo another cheat: nothing to do
  data         for the cheat VM
  heading      a title without opcodes
  unsupported  neither the VM nor the lifter can take it

What this tool and runtime/cheats.c read out of a file must agree to the byte, or the runtime takes the cheat for one
that was not built.
"""
import argparse
import re
import sys
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from modcode import Main, convert, fnv, mod_folders, mod_part, site_line, write_lines  # noqa: E402


# ---- the files
class Cheat:
    def __init__(self, name, master, line):
        self.name, self.master, self.line = name, master, line
        self.words = []
        self.key = ''       # its hash
        self.kind, self.note, self.buttons = '', '', 0
        self.sites = {}     # {place in main: [words]}

    def content(self):
        return fnv(' '.join(f'{w:08X}' for w in self.words).encode())


def build_id(main):
    """The build id as cheat files have it in their names."""
    with open(main, 'rb') as f:
        return f.read(0x48)[0x40:].hex().upper()


def cheat_files(mods, bid):
    """[(mod, its cheat file for this build)], by mod name."""
    found = []
    for mod in mod_folders(mods):
        folder = mod_part(mod, 'cheats')
        names = sorted(folder.iterdir()) if folder else []
        found += [(mod.name, f) for f in names if f.name.lower() == f'{bid}.txt'.lower() and f.is_file()][:1]
    return found


def read(path):
    """The text of a cheat file. Bytes that are no UTF-8 are kept for the hash of a name (os.fsencode's way)."""
    return path.read_bytes().decode('utf-8-sig', errors='surrogateescape')


def parse(text, mod):
    """The cheats of a file's text, in its order. Tokens that are not 8 hex digits are comments."""
    cheats, names = [], Counter()
    for number, line in enumerate(re.split(r'\r\n|\r|\n', text), 1):
        line = line.strip(' \t')
        if len(line) > 1 and line[0] in '[{' and line[-1] in ']}':
            cheat = Cheat(line[1:-1].strip(' \t'), line[0] == '{', number)
            names[cheat.name] += 1
            again = f'#{names[cheat.name]}' if names[cheat.name] > 1 else ''
            cheat.key = fnv(f'{mod}/{cheat.name}{again}'.encode(errors='surrogateescape'))
            cheats.append(cheat)
        elif cheats:
            cheats[-1].words += [int(w, 16) for w in re.split('[ \t]+', line) if re.fullmatch('[0-9A-Fa-f]{8}', w)]
    return cheats


# ---- opcodes
WIDTHS = (1, 2, 4, 8)


def opcode(word):
    """(type, words, why the VM cannot run it) of the opcode this word starts. The type is the first hex digit, two of
    them from C0 on, and three where the VM knows none."""
    first, second, third, sixth = word >> 28, word >> 24 & 15, word >> 20 & 15, word >> 8 & 15
    wide = second == 8   # an 8-byte value takes two words
    bad = f'opcode {word:08X} is not supported'
    width = '' if second in WIDTHS else f'opcode {word:08X} has a bad width'
    if first in (0, 1):    # store, compare
        return first, 3 + wide, width
    if first in (2, 8):    # end or else, buttons
        return first, 1, ''
    if first == 3:         # loop, its end
        return first, 1 if second else 2, ''
    if first == 4:         # set a register
        return first, 3, ''
    if first == 5:         # load
        return first, 2, bad.replace(' is', ' (load from a register offset) is') if word >> 12 & 15 > 1 else width
    if first == 6:         # store at a register
        return first, 3, width
    if first == 7:         # arithmetic with a number
        return first, 2, width
    if first == 9:         # arithmetic with a register or a number
        return first, 1 if not sixth else 2 + wide, width
    if first == 10:        # store a register
        return first, 1 + (sixth in (2, 4, 5)), bad if sixth > 5 else width
    if first != 12:
        return word >> 20, 1, bad
    if second == 0:        # compare a register with memory, a register or a number
        words = 1 + (sixth in (0, 2)) + (sixth == 4) * (1 + (third == 8))
        return 0xC0, words, bad if sixth > 5 else '' if third in WIDTHS else f'opcode {word:08X} has a bad width'
    return word >> 24, 1, '' if second < 4 else bad   # C1 to C3: saved and static registers


def ops(words):
    """[(type, words)]; ValueError when the last one lacks words."""
    out, at = [], 0
    while at < len(words):
        kind, count, _ = opcode(words[at])
        out.append((kind, words[at:at + count]))
        at += count
    if at > len(words):
        raise ValueError(f'opcode {out[-1][1][0]:08X} is cut short')
    return out


def vm_ok(op):
    """Why runtime/cheat_vm.c cannot run it, or None."""
    return opcode(op[1][0])[2] or None


# ---- what a cheat is
def code_writes(main, op):
    """{place: word} of a store into main's code; None for any other opcode."""
    kind, words = op
    if kind != 0 or words[0] >> 20 & 15:   # the digit names the region: 0 is main
        return None
    at, width = (words[0] & 0xFF) << 32 | words[1], words[0] >> 24 & 15
    if not main.in_code(at & ~3):
        return None
    if at % 4 or width < 4:
        raise ValueError(f'a {width}-byte write into the code at main+{at:X}')
    low_first = reversed(words[2:])
    return {at + 4 * i: w for i, w in enumerate(low_first)}


def merged(writes):
    return {at: w for part in writes for at, w in part.items()}


def held_form(main, codes, writes):
    """(buttons, the writes) of a cheat in the form of the kind `key`, else None."""
    first = [f'{o[1][0]:08X}' for o in codes]
    if not (first[0][0] == '8' and first[-1][:2] == '20'):
        return None
    middle = next((i for i, f in enumerate(first) if f[:2] == '21'), 0)
    on, off = writes[1:middle], writes[middle + 1:-1]
    if not on or None in on + off:
        return None
    on, off = merged(on), merged(off)
    undone = on.keys() == off.keys() and all(main.word(at) == w for at, w in off.items())
    return (codes[0][1][0] & 0x0FFFFFFF, on) if undone else None


def judge(main, cheat):
    """(kind, sites, buttons); ValueError says why the cheat is unsupported."""
    codes = ops(cheat.words)
    if not codes or len(codes) == 1 and codes[0][0] == 2:   # a lone 20000000 stands under some titles
        return 'heading', {}, 0
    writes = [code_writes(main, o) for o in codes]
    if not any(writes):
        for why in filter(None, map(vm_ok, codes)):
            raise ValueError(why)
        return 'data', {}, 0
    if all(writes):
        writes = merged(writes)
        if all(main.word(at) == w for at, w in writes.items()):
            return 'restore', {}, 0
        return 'master' if cheat.master else 'code', convert(main, writes), 0
    held = held_form(main, codes, writes)
    if not held:
        raise ValueError('it mixes instruction writes with other cheat opcodes')
    return 'key', convert(main, held[1]), held[0]


def classify(main, cheat):
    try:
        cheat.kind, cheat.sites, cheat.buttons = judge(main, cheat)
    except ValueError as why:
        cheat.kind, cheat.note = 'unsupported', str(why)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--exefs', type=Path, required=True)
    ap.add_argument('--mods', type=Path, required=True, help='the mods folder next to totk.exe')
    ap.add_argument('--patches', type=Path, required=True, help='the patch file so far')
    ap.add_argument('--out', type=Path, required=True, help='the patch file with the cheats added')
    ap.add_argument('--status', type=Path, required=True)
    args = ap.parse_args()
    sys.stdout.reconfigure(errors='replace')   # names in a console that lacks their letters
    game = Main(args.exefs / 'main')
    files = cheat_files(args.mods, build_id(args.exefs / 'main'))
    cheats = [c for mod, f in files for c in parse(read(f), mod)]
    sets, sites, status = [], [], []
    for c in cheats:
        classify(game, c)
        print(f'cheats: {c.kind:11} {c.name}' + (f' ({c.note})' if c.note else ''))
        status.append(f'{c.key}\t{c.content()}\t{c.kind}\t{c.buttons:X}\t{c.note}')
        if c.sites:
            name, label = f'cheat_{c.key.lower()}', c.name.encode('ascii', 'replace').decode()
            sets.append(f'set {name} TOTK_CHEAT_{c.key} {int(c.kind == "master")}   # {label}')
            sites += [site_line(name, game, at, words) for at, words in sorted(c.sites.items())]
    patches = args.patches.read_text(encoding='utf-8')
    if sets:
        patches += '\n'.join(['', '# Cheats of the mods folder (tools/cheats.py)', *sets, *sites, ''])
    args.out.write_text(patches, encoding='utf-8')
    write_lines(args.status, status)
    kinds = ', '.join(f'{n} {kind}' for kind, n in sorted(Counter(c.kind for c in cheats).items()))
    print(f'cheats: {len(cheats)} in {len(files)} files ({", ".join(mod for mod, _ in files) or "none"}): {kinds}; '
          f'{len(sites)} sites')


if __name__ == '__main__':
    main()
