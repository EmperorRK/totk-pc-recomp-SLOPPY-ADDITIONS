"""Builds the ExeFS patch files of the mods into the game: IPS, IPS32 and IPSwitch text (.pchtxt) files for its main.

A console patches main in memory before it starts. Lifted code cannot be patched that way, so what a file writes goes
two ways here:

  into code   a patch set of recomp/patches.py, which the runtime switches with the mod (runtime/mods_exefs.c). Its rules
              are those of the cheats (modcode.py convert): an instruction for another, and a branch into a small code
              cave becomes the cave's words. Larger caves are lifted as functions of their own (new_code).
  into data   lines of --data. The runtime stores them into main before the game's first instruction, which is what
              emulators and Atmosphere do with the whole file.

  python tools/exefs_patches.py --exefs <dir> --mods <mods folder> --patches <patch file> --out <patch file>
                                --status <file> --data <file>
  python tools/exefs_patches.py --exefs <dir> --status <file> --data <file> --folded <gen>/main/folded.txt

A mod keeps its files in its exefs folder (modcode.py mod_part) and in atmosphere/exefs_patches/<name>/. A file is for
this main when it names main's build id, an IPS file in its own name and a .pchtxt in its @nsobid line; zeros at the end
may be left out. Places in an IPS file count from the start of the NSO, whose header is 0x100 bytes; a .pchtxt adds its
`@flag offset_shift` to that. A .pchtxt line counts between @enabled and @disabled, and @stop ends the file.

--out is --patches with a set `mod_<file hash>` (switch TOTK_MODPATCH_<HASH>) for every file that writes code. The sets
are off and `ordered`: of several files that patch one place, the mod highest on the Mods tab wins.

--status has a line for every file, five fields with tabs between:

  <hash of "<mod>/<path in it>"> <hash of its bytes> <kind> <the port's sets it patches over, or "-"> <note>

  code, data   it is built in (code: with or without data). The note `data <n>` says how many bytes its lines in --data
               hold: with fewer there, the runtime keeps the mod's patches off
  other        for another main
  empty        writes nothing that main does not have already
  unsupported  the note says why. A file is built in whole or not at all, as half a patch is worse than none

--data has a line for every run of bytes:

  <hash of the path> <hash of its bytes> <place in main, hex> <bytes, hex> [base|text]

  base         an 8-byte number to which the dynamic linker adds main's own address (DT_RELR); the runtime does
  text         words of a code cave, which the lifted code may read as data; stored over zeros only

Without --data, a file that needs lines there is unsupported.

The second form runs after the lift. The lifter reads some tables of main while it makes the C code, so a change to them
at run time would come too late; recomp/gen.py lists their places in folded.txt. Files that write there turn unsupported.
"""
import argparse
import re
import struct
import sys
from collections import Counter, namedtuple
from itertools import islice
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from modcode import (Main, branch, check_site, convert, fnv, mod_folders, mod_part, part_places, reference,  # noqa: E402
                     site_line, write_lines)
import nso  # noqa: E402

NSO_HEADER = 0x100
EXEFS_PLACES = part_places('exefs')
DATA_HEADER = '# file hash, content hash, offset in main, bytes[, base|text] (tools/exefs_patches.py)'
RUN_MAX = 256   # bytes in a line of --data: runtime/mods_exefs.c reads lines of up to 1024 characters
# The Descend that comes with the port: its patch files, and the hash its lines have in place of a file's, which
# runtime/mods.c knows as DESCEND_KEY
DESCEND_DIR = Path(__file__).resolve().parents[1] / 'recomp' / 'descend'
DESCEND_KEY = fnv(b'descend')


def patch_files(mods):
    """[(mod, path in the mod, file)] of all patch files, by mod name."""
    out = []
    for mod in mod_folders(mods):
        exefs, named = mod_part(mod, 'exefs'), mod / 'atmosphere' / 'exefs_patches'
        folders = [exefs] if exefs else []
        folders += sorted(d for d in named.iterdir() if d.is_dir()) if named.is_dir() else []
        out += [(mod.name, f.relative_to(mod).as_posix(), f) for d in folders for f in sorted(d.iterdir())
                if f.suffix.lower() in ('.ips', '.pchtxt') and f.is_file()]
    return out


# ---- reading a file: [(place in main, bytes)], in the order of the file
def ips_writes(raw):
    sizes = {b'PATCH': (3, b'EOF'), b'IPS32': (4, b'EEOF')}.get(raw[:5])
    if not sizes:
        raise ValueError('not an IPS or IPS32 file')
    width, end = sizes
    at, out = 5, []

    def take(count):
        nonlocal at
        at += count
        if at > len(raw):
            raise ValueError('the IPS file is cut short')
        return raw[at - count:at]

    # The end mark is also a place a record could have, so it counts only where nothing but a 3-byte length can follow
    while not (raw.startswith(end, at) and len(raw) - at - len(end) <= 3):
        place, size = int.from_bytes(take(width), 'big'), int.from_bytes(take(2), 'big')
        if size:
            data = take(size)
        else:
            repeat = int.from_bytes(take(2), 'big')
            data = take(1) * repeat
        out.append((place - NSO_HEADER, data))
    return out


def pchtxt_lines(text):
    """The lines of a .pchtxt up to its @stop, without the blanks around them. Comments are still there."""
    for line in text.splitlines():
        line = line.strip()
        if line.startswith('@stop'):
            return
        yield line


def pchtxt_build(text):
    ids = [line[8:].split('//')[0].strip() for line in pchtxt_lines(text) if line.startswith('@nsobid-')]
    return ids[-1] if ids else ''


# A place and its value: text in quotes (which may hold // and \"), or anything else without blanks
PCHTXT_WRITE = re.compile(r'([0-9A-Fa-f]+)\s+("(?:[^"\\]|\\.)*"|(?:(?!//)\S)+)\s*(?://.*)?')


def pchtxt_value(value):
    if value[0] == '"':
        if len(value) < 2 or value[-1] != '"':
            raise ValueError(f'a string without its closing quote: {value}')
        return value[1:-1].encode().decode('unicode_escape').encode('latin-1')
    if len(value) % 2 or re.search('[^0-9A-Fa-f]', value):
        raise ValueError(f'not a hex value: {value}')
    return bytes.fromhex(value)


def pchtxt_writes(text):
    on, shift, out = False, 0, []
    for line in pchtxt_lines(text):
        if line.startswith('@'):
            words = line.split('//')[0].split() or ['']
            if words[0].startswith(('@enabled', '@disabled')):
                on = words[0].startswith('@enabled')
            elif words[0].startswith('@flag') and words[1:2] == ['offset_shift'] and len(words) > 2:
                shift = int(words[2], 0)
        elif on:
            write = PCHTXT_WRITE.fullmatch(line)   # other lines are titles
            if write:
                out.append((int(write[1], 16) + shift - NSO_HEADER, pchtxt_value(write[2])))
    return out


def is_build(name, build_id):
    """Whether name, which may lack zeros at its end, is this build id (both in hex)."""
    return bool(re.fullmatch('[0-9A-Fa-f]{1,64}', name)) and name.lower().rstrip('0') == build_id.lower().rstrip('0')


def writes_for(path, raw, build_id):
    """What a patch file writes; None when it is for another main."""
    if path.suffix.lower() == '.ips':
        return ips_writes(raw) if is_build(path.stem, build_id) else None
    text = raw.decode('utf-8-sig', errors='replace')
    return pchtxt_writes(text) if is_build(pchtxt_build(text), build_id) else None


# ---- writes into code
NEW_CODE_MAX = 65536   # words
NewCode = namedtuple('NewCode', 'words entries caves')   # caves: every word written over zeros


def made_address(caves, at):
    """The address that `adr`, or `adrp` and the `add` behind it, puts in a register: how code hands on a callback."""
    word, ref = caves[at], reference(caves[at], at)
    if ref and ref.kind == 'adr':
        return ref.address
    add, register = caves.get(at + 4, 0), word & 31
    if ref and ref.kind == 'adrp' and add & 0xFF8003FF == 0x91000000 | register << 5 | register:
        return ref.address + ((add >> 10 & 0xFFF) << (12 if add >> 22 & 1 else 0))
    return None


def ends_flow(word):
    returns_or_jumps = word & 0xFFFFFC1F in (0xD65F0000, 0xD61F0000)
    return returns_or_jumps or word == 0xD69F03E0 or word >> 26 == 5   # ret, br; eret; b


def reached(caves, starts):
    """({place: word} of the cave words the processor can get to from starts, the callbacks among those places)."""
    code, callbacks, todo = {}, set(), list(starts)
    while todo:
        at = todo.pop()
        if at in code:
            continue
        if at not in caves:
            raise ValueError(f'the new code runs from a cave into main+{at:X}, which the file does not write')
        word = code[at] = caves[at]
        if len(code) > NEW_CODE_MAX:
            raise ValueError(f'more than {NEW_CODE_MAX} words of new code')
        callback, jump = made_address(caves, at), branch(word, at)
        if callback in caves:
            callbacks.add(callback)
            todo.append(callback)
        if jump and jump.address in caves:
            todo.append(jump.address)
        if not ends_flow(word):
            todo.append(at + 4)
    return code, callbacks


def new_code(main, words):
    """(sites, NewCode) of a file whose caves cannot stand in for one instruction of the game: they branch, read data
    beside them, are long, or go on in the next gap between the game's functions. The words over the game's own become
    sites as they are, and the caves become code of the lift, which needs to know where functions start in it: where a
    stretch of it begins, and wherever something outside that stretch branches to. That can be in the game's code too,
    as the way back from a cave ends in the middle of a function."""
    caves = {at: w for at, w in words.items() if w and not main.word(at)}
    hooks = {at: w for at, w in sorted(words.items()) if main.word(at) not in (0, w)}
    for at, word in hooks.items():
        if not main.in_text(at):
            raise ValueError(f'main+{at:X} is past the end of the code')
        if not check_site(main, at, [word]):
            raise ValueError(f'main+{at:X}: the patch changes the CPU flags differently from the game')
    jumps = {jump.address for at, word in hooks.items() for jump in [branch(word, at)] if jump}
    code, callbacks = reached(caves, jumps & caves.keys())
    stretch = {}
    for at in sorted(code):
        stretch[at] = stretch.get(at - 4, at)
    entries = jumps | callbacks | set(stretch.values())
    for at, word in code.items():
        jump = branch(word, at)
        if jump and (jump.kind == 'bl' or stretch.get(jump.address) != stretch[at]):
            entries.add(jump.address)
    outside = [at for at in sorted(entries) if not main.in_code(at)]
    if outside:
        raise ValueError(f'the new code branches to main+{outside[0]:X}, outside main\'s code')
    return {at: [word] for at, word in hooks.items()}, NewCode(code, entries, caves)


# ---- writes into data
class MainData:
    """What the dynamic linker does with main's data. The runtime stores a patch after that, a console before."""

    def __init__(self, main):
        self.image, self.start, self.end = main.image, main.code_end, main.nso.size
        n, dyn = main.nso, main.nso.dyn
        self.words = {}   # {place of an 8-byte word it fills: 'base' (adds main's address), 'lazy' or 'other'}
        tables = [(n.dynamic, self.dynamic_size(n.dynamic))]
        for table, size in ((nso.DT_RELA, nso.DT_RELASZ), (nso.DT_JMPREL, nso.DT_PLTRELSZ)):
            for at in range(dyn.get(table, 0), dyn.get(table, 0) + dyn.get(size, 0) // 24 * 24, 24):
                place, info = struct.unpack_from('<QQ', self.image, at)
                self.words[place] = 'lazy' if info & 0xFFFFFFFF == nso.R_AARCH64_JUMP_SLOT else 'other'
        self.words.update(dict.fromkeys(self.relr(dyn), 'base'))
        tables += [(dyn[table], dyn[size]) for table, size in (
            (nso.DT_RELA, nso.DT_RELASZ), (nso.DT_JMPREL, nso.DT_PLTRELSZ), (nso.DT_RELR, nso.DT_RELRSZ),
            (nso.DT_STRTAB, nso.DT_STRSZ)) if table in dyn and size in dyn]
        if nso.DT_SYMTAB in dyn:
            tables.append((dyn[nso.DT_SYMTAB], 24 * n.symbol_count()))
        self.tables = [range(at, at + size) for at, size in tables]   # what it reads

    def dynamic_size(self, at):
        entries = struct.iter_unpack('<QQ', self.image[at:at + (len(self.image) - at) // 16 * 16])
        return 16 * next(i for i, (tag, _) in enumerate(entries, 1) if tag == nso.DT_NULL)

    def relr(self, dyn):
        """The places of the DT_RELR table: an even number is a place, an odd one has a bit for each of the 63 words
        that follow."""
        at, size = dyn.get(nso.DT_RELR, 0), dyn.get(nso.DT_RELRSZ, 0)
        after = 0
        for (entry,) in struct.iter_unpack('<Q', self.image[at:at + size // 8 * 8]):
            if entry & 1:
                yield from (after + 8 * bit for bit in range(63) if entry >> bit + 1 & 1)
                after += 63 * 8
            else:
                yield entry
                after = entry + 8


def runs_of(data, mark=''):
    """[(place, bytes, mark)] of {place: byte}, a run for bytes in a row and none longer than RUN_MAX."""
    runs = []
    for at in sorted(data):
        if not runs or runs[-1][0] + len(runs[-1][1]) != at or len(runs[-1][1]) == RUN_MAX:
            runs.append((at, bytearray(), mark))
        runs[-1][1].append(data[at])
    return [(at, bytes(run), mark) for at, run, mark in runs]


def data_runs(md, writes):
    """({place: byte} outside main's code as runs for --data, how many of the bytes change nothing: the linker fills
    their words without looking at them)."""
    plain, rebased, lost = {}, {}, 0
    for at, byte in sorted(writes.items()):
        if not md.start <= at < md.end:
            raise ValueError(f'it writes outside main\'s image at main+{at:X}')
        if any(at in table for table in md.tables):
            raise ValueError(f'it writes the dynamic linker\'s tables at main+{at:X}')
        word = next((w for w in range(at - 7, at + 1) if w in md.words), None)
        if word is None:
            plain[at] = byte
        elif md.words[word] == 'base':
            rebased.setdefault(word, bytearray(md.image[word:word + 8]))[at - word] = byte
        elif md.words[word] == 'lazy':
            # A console holds the file's number plus main's address there until the game first calls the function
            raise ValueError(f'it writes a function pointer the dynamic linker binds lazily at main+{word:X}')
        else:
            lost += 1
    runs = runs_of({at: byte for at, byte in plain.items() if md.image[at:at + 1] != bytes([byte])})
    runs += [(at, bytes(word), 'base') for at, word in rebased.items() if word != md.image[at:at + 8]]
    return sorted(runs), lost


# ---- a file as a whole
Verdict = namedtuple('Verdict', 'kind note sites runs dropped new_code')


def classify(main, md, build_id, path, raw):
    """The Verdict on the patch file `path` with these bytes. md is None when there is no --data."""
    try:
        writes = writes_for(path, raw, build_id)
        if writes is None:
            return Verdict('other', '', {}, [], 0, None)
        code, data = {}, {}
        for place, part in writes:
            for at, byte in enumerate(part, place):
                word, shift = at & ~3, at % 4 * 8
                if main.in_code(word):
                    code[word] = code.get(word, main.word(word)) & ~(0xFF << shift) | byte << shift
                else:
                    data[at] = byte
        if data and md is None:
            raise ValueError(f'it writes main\'s data at main+{min(data):X} (only code patches are supported)')
        new = None
        try:
            sites = convert(main, code)
        except ValueError:
            if md is None or not any(w and not main.word(at) for at, w in code.items()):
                raise
            sites, new = new_code(main, code)
        runs, dropped = data_runs(md, data) if data else ([], 0)
        return Verdict('code' if sites else 'data' if runs else 'empty', '', sites, runs, dropped, new)
    except ValueError as why:
        return Verdict('unsupported', str(why), {}, [], 0, None)


def set_lines(name, main, verdict):
    """The lines of a patch set for recomp/patches.py, but for its `set` line."""
    lines = [site_line(name, main, at, words) for at, words in sorted(verdict.sites.items())]
    if verdict.new_code:
        lines += [f'code {name} main {at:x} 00000000 {w:08x}' for at, w in sorted(verdict.new_code.words.items())]
        entries = iter(sorted(verdict.new_code.entries))
        while row := list(islice(entries, 32)):
            lines.append('entry main ' + ' '.join(f'{at:x}' for at in row))
    return lines


def data_of(verdict, key, content):
    """(lines for --data, how many bytes they hold)"""
    caves = verdict.new_code.caves if verdict.new_code else {}
    runs = runs_of({at + i: byte for at, w in caves.items() for i, byte in enumerate(w.to_bytes(4, 'little'))}, 'text')
    runs += verdict.runs
    lines = [f'{key}\t{content}\t{at:x}\t{run.hex()}' + (f'\t{mark}' if mark else '') for at, run, mark in runs]
    return lines, sum(len(run) for _, run, _ in runs)


def builtin_sites(patches):
    """{place in main: [names]} of the port's own sets in the text of a patch file: all but cheats and mods."""
    out = {}
    for line in patches.splitlines():
        words = line.partition('#')[0].split()
        if len(words) > 3 and words[0] == 'site' and words[2] == 'main' and not words[1].startswith(('cheat_', 'mod_')):
            out.setdefault(int(words[3], 16), []).append(words[1])
    return out


# ---- the two commands
class Output:
    """What the files of one build add up to."""

    def __init__(self, main, md):
        self.main, self.md = main, md
        self.status, self.data = [], []

    def descend(self, folder):
        """The lines of the patch file for the port's own Descend: Ultimate Ascend's file for this main, on by default. A
        mod's copy of it patches the same places, which switches this one off (builtin_sites)."""
        for file in sorted(folder.glob('*.pchtxt')):
            raw = file.read_bytes()
            verdict = classify(self.main, self.md, self.main.nso.build_id, file, raw)
            if verdict.kind == 'other':
                continue
            if verdict.kind != 'code':
                raise SystemExit(f'exefs: built-in Descend {file.name}: {verdict.kind} {verdict.note}'.rstrip())
            lines, size = data_of(verdict, DESCEND_KEY, fnv(raw))
            self.data += lines
            self.status.append(f'{DESCEND_KEY}\t{fnv(raw)}\tcode\t-\tdata {size}')
            print(f'exefs: built-in Descend {file.name} ({len(verdict.sites)} sites, {len(lines)} data runs)')
            return ['', '# The built-in Descend (recomp/descend, tools/exefs_patches.py)',
                    f'set descend TOTK_DESCEND 1   # built-in Descend: Ultimate Ascend {file.name} (recomp/descend)',
                    *set_lines('descend', self.main, verdict), '']
        return []

    def mod_file(self, name, file, ports):
        """(kind, `set` line or none, its lines) of the patch file called name; ports: builtin_sites."""
        raw = file.read_bytes()
        key, content = fnv(name.encode()), fnv(raw)
        verdict = classify(self.main, self.md, self.main.nso.build_id, file, raw)
        over = list(dict.fromkeys(s for at in sorted(verdict.sites) for s in ports.get(at, ())))
        lines, size = data_of(verdict, key, content)
        self.data += lines
        note = f'data {size}' if lines else verdict.note.replace('\t', ' ')
        self.status.append(f'{key}\t{content}\t{verdict.kind}\t{",".join(over) or "-"}\t{note}')
        self.tell(name, verdict, over, size)
        if not verdict.sites:
            return verdict.kind, [], []
        label = name.encode('ascii', 'replace').decode()
        return (verdict.kind, [f'set mod_{key.lower()} TOTK_MODPATCH_{key} 0 ordered   # {label}'],
                set_lines(f'mod_{key.lower()}', self.main, verdict))

    @staticmethod
    def tell(name, verdict, over, size):
        new = verdict.new_code
        facts = [verdict.note,
                 verdict.sites and f'{len(verdict.sites)} sites' + (f', over {", ".join(over)}' if over else ''),
                 new and f'{len(new.words)} words of new code, {len(new.entries)} function starts',
                 size and f'{size} bytes of main\'s data',
                 verdict.dropped and f'{verdict.dropped} bytes into words the dynamic linker fills, which change nothing']
        facts = '; '.join(filter(None, facts))
        print(f'exefs: {verdict.kind:11} {name}' + (f' ({facts})' if facts else ''))


def build(args):
    main = Main(args.exefs / 'main')
    out = Output(main, MainData(main) if args.data else None)
    patches = args.patches.read_text(encoding='utf-8')
    patches += '\n'.join(out.descend(args.descend)) if args.data else ''
    ports, files = builtin_sites(patches), patch_files(args.mods)
    built = [out.mod_file(f'{mod}/{path}', file, ports) for mod, path, file in files]
    sets, lines = [s for _, head, _ in built for s in head], [s for *_, body in built for s in body]
    if sets:
        patches += '\n'.join(['', '# ExeFS patches of the mods folder (tools/exefs_patches.py)', *sets, *lines, ''])
    args.out.write_text(patches, encoding='utf-8')
    write_lines(args.status, out.status)
    if args.data:
        write_lines(args.data, [DATA_HEADER, *out.data])
    kinds = ', '.join(f'{n} {kind}' for kind, n in sorted(Counter(kind for kind, *_ in built).items()))
    print(f'exefs: {len(files)} patch files: {kinds}; {len(lines)} sites, {len(out.data)} data runs')


def read_ranges(path):
    """[(start, end)] of a folded.txt: two hex numbers in a line, # before a comment."""
    rows = [line.partition('#')[0].split() for line in path.read_text().splitlines()]
    return sorted((int(row[0], 16), int(row[1], 16)) for row in rows if len(row) == 2)


def too_late(start, end, folded, data_start):
    """Why a write to main from start to end does not reach the lifted code, or None. folded is None when the lift left
    no list: everything in .rodata may be in the code then."""
    if folded is None:
        return (f'it writes main+{start:X} in .rodata, and the lift left no list of the bytes it reads as constants'
                if start < data_start else None)
    hit = next((first for first, last in folded if first < end and start < last), None)
    return None if hit is None else (f'it writes main+{max(start, hit):X}, which the lifted code reads when the game is '
                                     f'built (a jump table): the change would not reach it')


def check_folded(args):
    if not (args.status.is_file() and args.data.is_file()):
        print('exefs: no status or data file: nothing to check')
        return
    folded = read_ranges(args.folded) if args.folded.is_file() else None
    with open(args.exefs / 'main', 'rb') as f:
        data_start = struct.unpack_from('<I', f.read(0x40), 0x34)[0]   # the NSO header: where .data goes
    lines, late = args.data.read_text(encoding='utf-8').splitlines(), {}
    for line in lines:
        fields = line.split('\t')
        if line.startswith('#') or len(fields) < 4:
            continue
        start = int(fields[2], 16)
        why = too_late(start, start + len(fields[3]) // 2, folded, data_start)
        if why:
            late.setdefault(fields[0], why)
    if not late:
        print(f'exefs: data writes checked against {".rodata" if folded is None else "the bytes the lift read"}: '
              f'none meets them')
        return
    status = [line.split('\t') for line in args.status.read_text(encoding='utf-8').splitlines()]
    for fields in status:
        if len(fields) > 4 and fields[0] in late:
            fields[2:] = ['unsupported', '-', late[fields[0]]]
            print(f'exefs: unsupported file {fields[0]} ({late[fields[0]]})')
    write_lines(args.status, ['\t'.join(fields) for fields in status])
    write_lines(args.data, [line for line in lines if line.split('\t')[0] not in late])


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--exefs', type=Path, required=True)
    ap.add_argument('--mods', type=Path, help='the mods folder next to totk.exe')
    ap.add_argument('--patches', type=Path, help='the patch file so far')
    ap.add_argument('--out', type=Path, help='the patch file with the mods\' patches added')
    ap.add_argument('--status', type=Path, required=True)
    ap.add_argument('--data', type=Path)
    ap.add_argument('--folded', type=Path, help='check --status and --data after the lift instead')
    ap.add_argument('--descend', type=Path, default=DESCEND_DIR, help='the patch files of the port\'s own Descend; an '
                                                                      'empty folder leaves it out')
    args = ap.parse_args()
    sys.stdout.reconfigure(errors='replace')
    if args.folded and args.data:
        check_folded(args)
    elif args.mods and args.patches and args.out and not args.folded:
        build(args)
    else:
        ap.error('--folded needs --data' if args.folded else '--mods, --patches and --out are needed to build')


if __name__ == '__main__':
    main()
