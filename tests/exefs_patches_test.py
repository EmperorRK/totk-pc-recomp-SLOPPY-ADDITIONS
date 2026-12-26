"""tools/exefs_patches.py: does a mod's patch file do in the lifted game what it does on a console? No game files.

On a console the file changes main in memory before its dynamic linker runs, and then the changed code runs. Random patch
files for random small modules go two ways here:
  the console     the bytes of the file are written, the relocations applied, and Unicorn runs the functions
  the port        the original code runs with the `site` and `code` lines of the tool in it, one instruction at a time, and
                  its `data` lines are stored after the relocations, as runtime/mods_exefs.c does
Memory and registers must come out the same. The code caves of the files have what mods' caves have: branches, calls,
callbacks, literals, jumps over the game's functions into the next gap. The port's way also stops where the C would have
nothing: at zeros without a `code` line, or behind a branch to a place that is no function start.

What the tool has to refuse, the formats of the files, and its command line with the check after the lift have cases of
their own.

Usage: exefs_patches_test.py [--cases N] [--seed S]
"""
import argparse
import contextlib
import io
import random
import struct
import sys
import tempfile
import traceback
from pathlib import Path
from unittest import mock

import unicorn as uc
from unicorn import arm64_const as A

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / folder) for folder in ('tests', 'tools', 'recomp')]
import exefs_patches as ep  # noqa: E402
import modcode  # noqa: E402
from made_nso import GLOB_DAT, JUMP_SLOT, RELATIVE, RET, Made, branch, words  # noqa: E402

BASE, U64 = 0x7000000000, (1 << 64) - 1
SYMBOL = BASE + 0x123450                # what every symbol resolves to
TITLE = '0100F2C0115B6000'
NAME = '0123456789ABCDEF'               # the build id of made_nso without its zeros
XREG = [getattr(A, f'UC_ARM64_REG_X{i}') for i in range(31)]
CALLBACK = 17                           # the register that callbacks go through


class Failed(Exception):
    pass


def need(true, message):
    if not true:
        raise Failed(message)


# ---------------------------------------------------------------- modules and patch files

class Module:
    """Functions with gaps of zeros behind them, and data with every kind of relocation."""

    def __init__(self, rnd, folder):
        self.rnd = rnd
        text, self.functions, self.gaps = bytearray(words(branch(0, 8), 0, RET, 0)), [], []
        for _ in range(rnd.randrange(3, 7)):
            start = len(text)
            text += words(*(self.op() for _ in range(rnd.randrange(3, 9))), RET)
            self.functions.append((start, len(text)))
            gap = 4 * rnd.randrange(0, 14)
            self.gaps.append((len(text), len(text) + gap))
            text += bytes(gap)
        rodata, data = rnd.randbytes(0x80), bytearray(rnd.randbytes(0x100))
        ro = -(-len(text) // 0x1000) * 0x1000
        self.gaps.append((len(text), min(ro, len(text) + 0x100)))        # the padding in front of .rodata
        at = ro + 0x1000                                                 # .data
        words_of_data = rnd.sample(range(0, 0x100, 8), 12)
        relocs = [(at + o, RELATIVE, rnd.randrange(0x1000)) for o in words_of_data[:3]] + \
                 [(at + o, GLOB_DAT, 8 * rnd.randrange(9)) for o in words_of_data[3:5]]
        slots, plain = [at + o for o in words_of_data[5:7]], sorted(at + o for o in words_of_data[7:9])
        # a RELR address with a bitmap for words behind it, and one alone
        first = at + 0x40
        taken = {o for o, *_ in relocs} | set(slots)
        packed = [k for k in range(1, 9) if first + 8 * k not in taken and rnd.random() < 0.5]
        self.relr = {first, *(first + 8 * k for k in packed)} - taken
        relr = [first, 1 | sum(1 << k for k in packed)] if first in self.relr else []
        if not relr:
            self.relr = {plain[0]}
            relr = [plain[0]]
        for o in self.relr:
            struct.pack_into('<Q', data, o - at, rnd.randrange(0x4000))
        made = Made(bytes(text), rodata=rodata, data=bytes(data), relocs=relocs, jump_slots=slots, relr=relr)
        need(made.data == at, 'the segments are not where the test expects them')
        self.path = folder / 'main'
        self.path.write_bytes(made.file)
        self.main = ep.Main(self.path)
        self.image = bytes(self.main.image)
        self.relocs, self.slots, self.ro, self.data = relocs, slots, ro, at
        # what the linker reads: a write there has to be refused
        self.tables = [(made.rela, made.slots + 24 * len(slots)), (made.relr, made.relr + 8 * len(relr)), (made.dynamic, made.pointers[0] if
                       made.pointers else made.dynamic + 16 * 7)]

    def op(self, literal=False):
        """An instruction on w0 to w7 that leaves flags and memory alone."""
        d, n, m = (self.rnd.randrange(8) for _ in range(3))
        return self.rnd.choice((0x52800000 | self.rnd.randrange(1 << 16) << 5 | d, 0x0B000000 | m << 16 | n << 5 | d,
                                0x4A000000 | m << 16 | n << 5 | d, 0x1B007C00 | m << 16 | n << 5 | d))

    def linked(self, image):
        """The image after the dynamic linker."""
        out = bytearray(image)
        for at in self.relr:
            struct.pack_into('<Q', out, at, struct.unpack_from('<Q', out, at)[0] + BASE & U64)
        for at, kind, addend in self.relocs:
            struct.pack_into('<Q', out, at, (BASE if kind == RELATIVE else SYMBOL) + addend)
        for at in self.slots:           # bound at the first call; until then what is there, plus the base
            struct.pack_into('<Q', out, at, struct.unpack_from('<Q', out, at)[0] + BASE & U64)
        return bytes(out)


class Patch:
    """A random patch file: writes, {offset: byte}."""

    def __init__(self, m, rnd):
        self.m, self.rnd, self.words = m, rnd, {}
        self.free = [list(range(start, end, 4)) for start, end in m.gaps]
        places = [a for start, end in m.functions for a in range(start, end - 4, 4)]
        for hook in rnd.sample(places, rnd.randrange(0, 4)):
            rnd.choice((self.replace, self.simple, self.call, self.large, self.large))(hook)
        self.writes = {a + k: b for a, w in self.words.items() for k, b in enumerate(words(w))}
        if rnd.random() < 0.3:         # some tools write only what differs
            self.writes = {o: b for o, b in self.writes.items() if b != m.image[o]}
        for _ in range(rnd.randrange(0, 5)):
            at = rnd.randrange(m.ro, len(m.image))
            for o in range(at, min(at + rnd.choice((rnd.randrange(1, 12), rnd.randrange(1, 12), 700)), len(m.image))):
                if not any(a <= o < b for a, b in m.tables) and not any(s <= o < s + 8 for s in m.slots):
                    self.writes[o] = rnd.randrange(256)

    def room(self, n):
        """n words of a gap, or None. The word behind them stays free, so that no cave runs on into another by mistake."""
        gaps = [g for g in self.free if len(g) > n]
        if not gaps:
            return None
        gap = self.rnd.choice(gaps)
        taken, gap[:n + 1] = gap[:n], []
        return taken

    def put(self, places, code):
        self.words.update(zip(places, code, strict=True))

    def replace(self, hook):
        self.words[hook] = self.m.op()

    def simple(self, hook):
        """b to a cave of plain instructions, and back"""
        n = self.rnd.randrange(1, 5)
        if cave := self.room(n + 1):
            self.words[hook] = branch(hook, cave[0])
            self.put(cave, [*(self.m.op() for _ in range(n)), branch(cave[-1], hook + 4)])

    def call(self, hook):
        n = self.rnd.randrange(1, 5)
        if cave := self.room(n + 1):
            self.words[hook] = branch(hook, cave[0], True)
            self.put(cave, [*(self.m.op() for _ in range(n)), RET])

    def large(self, hook):
        """A cave in pieces: a skip, a load of a literal, a compare, a call or a callback of a function, and maybe a jump into
        the next piece. The function lies in another gap, right in front of the cave, or in the cave: in the last two a
        function starts in the middle of a stretch of new code."""
        rnd, m = self.rnd, self.m
        target = cave = None
        where = rnd.choice(('none', 'gap', 'gap', 'front', 'inside'))
        if where == 'front' and (block := self.room(15) or self.room(11)):
            leaf, cave = block[:3], block[3:]
        else:
            leaf = self.room(3) if where == 'gap' else None
        if leaf:
            self.put(leaf, [m.op(), m.op(), RET])
            target = leaf[0]
        cave = cave or self.room(12) or self.room(8)
        inside = where == 'inside' and cave
        if inside:
            target = cave[-3 if len(cave) == 12 else -2]
        if not cave:
            if target:
                self.words[target], = [m.op()]
                self.words[hook] = branch(hook, target, True)
            return
        self.words[hook] = branch(hook, cave[0])
        code = [rnd.choice((0x34000000, 0x37180000)) | 2 << 5 | rnd.randrange(8), m.op()]     # cbz w?, +8 or tbnz w?, #3, +8
        if len(cave) == 12:
            code += [0x7100001F | rnd.randrange(8) << 5, 0x54000040 | rnd.randrange(14), m.op()]     # cmp w?, #0; b.cond +8
        at = cave[len(code)]
        code.append(0x18000000 | (cave[-1] - at) // 4 << 5 | rnd.randrange(8))   # ldr w?, the last word
        at = cave[len(code)]
        if target and rnd.random() < 0.5:
            code += [0x10000000 | (target - at >> 2 & 0x7FFFF) << 5 | CALLBACK, 0xD63F0000 | CALLBACK << 5]     # adr; blr
        else:
            code += [branch(at, target, True) if target else m.op(), m.op()]
        at, back = cave[len(code)], hook + 4
        if rnd.random() < 0.5 and (piece := self.room(2)):
            code.append(branch(at, piece[0]))
            self.put(piece, [m.op(), branch(piece[1], back)])
        else:
            code.append(branch(at, back))
        code += [m.op() for _ in range(len(cave) - len(code) - 1)]                # run only as the function inside
        if inside:
            code[-1] = RET
        self.put(cave, [*code, rnd.getrandbits(32)])


# ---------------------------------------------------------------- the formats

def pieces(writes, rnd, most=200):
    """[(offset, bytes)] in some order: runs of writes that follow each other, cut at random."""
    out = []
    for o in sorted(writes):
        if out and out[-1][0] + len(out[-1][1]) == o and len(out[-1][1]) < most and rnd.random() < 0.95:
            out[-1][1].append(writes[o])
        else:
            out.append((o, bytearray([writes[o]])))
    rnd.shuffle(out)
    return out


def ips(writes, rnd, wide=True):
    """IPS32, or IPS; runs of one byte come as such a record."""
    size, out = 4 if wide else 3, b'IPS32' if wide else b'PATCH'
    for at, content in pieces(writes, rnd):
        out += (at + 0x100).to_bytes(size, 'big')
        if len(set(content)) == 1:
            out += bytes(2) + len(content).to_bytes(2, 'big') + content[:1]
        else:
            out += len(content).to_bytes(2, 'big') + content
    return out + (b'EEOF' if wide else b'EOF')


def pchtxt(writes, rnd, name=NAME):
    shift = rnd.choice((0, 0x100, 0x20))
    lines = ['// a comment', f'@nsobid-{name.lower() if rnd.random() < 0.5 else name}', '@flag print_values', f'@flag offset_shift {shift:#x}',
             '', '[A title]', '00000100 FFFFFFFF    // before anything is enabled', '@enabled']
    for at, content in pieces(writes, rnd):
        value = '"' + ''.join(f'\\x{b:02x}' for b in content) + '"' if rnd.random() < 0.3 else content.hex()
        lines.append(f'{at + 0x100 - shift:08x} {value}' + rnd.choice(('', '  // why')))
    return '\r\n'.join([*lines, '@disabled', f'{0x208:08X} 00', '@stop', '@enabled', f'{0x208:08X} 01']).encode()


FORMATS = {f'{NAME}.ips': ips, f'{NAME.lower()}000000.ips': lambda w, r: ips(w, r, False), 'some name.pchtxt': pchtxt}


def classified(m, path, raw, data=True):
    return ep.classify(m.main, ep.MainData(m.main) if data else None, m.main.nso.build_id, Path(path), raw)


def text_runs(verdict):
    """The words of the caves as the data file has them: [(place, bytes, 'text')]."""
    lines, _ = ep.data_of(verdict._replace(runs=[]), 'K', 'C')
    return [(int(at, 16), bytes.fromhex(run), how) for _, _, at, run, how in (line.split('\t') for line in lines)]


# ---------------------------------------------------------------- running both

class Machine:
    """Unicorn with an image; one per use, as the code in it differs."""

    def __init__(self, image, state):
        self.mu = uc.Uc(uc.UC_ARCH_ARM64, uc.UC_MODE_ARM)
        self.mu.mem_map(BASE, -(-len(image) // 0x1000) * 0x1000)
        self.mu.mem_write(BASE, image)
        for reg, value in zip(XREG, state):
            self.mu.reg_write(reg, value)

    def registers(self):
        """w0 to w7. A call in place of a jump leaves another x30, which no function can use."""
        return [self.mu.reg_read(reg) for reg in XREG[:8]]


def on_console(image, function, state):
    machine = Machine(image, state)
    machine.mu.emu_start(BASE + function[0], BASE + function[1] - 4, count=2000)
    need(machine.mu.reg_read(A.UC_ARM64_REG_PC) == BASE + function[1] - 4, 'the test made a patch that does not come back')
    return machine.registers()


def in_port(m, image, function, state, sites, codes, entries):
    """The lines of the patch table in the original code. image: the memory, with the data lines."""
    machine, code = Machine(image, state), {}
    mu = machine.mu
    pc, end = function[0], function[1] - 4

    def step(a, w):
        """Runs w at a; gives where it goes."""
        if code.get(a) != w:
            mu.mem_write(BASE + a, words(w))
            mu.ctl_remove_cache(BASE + a, BASE + a + 4)
            code[a] = w
        mu.emu_start(BASE + a, 0, count=1)
        return mu.reg_read(A.UC_ARM64_REG_PC) - BASE

    for _ in range(2000):
        if pc == end:
            return machine.registers()
        original = m.main.word(pc) if m.main.in_code(pc) else 0
        body = sites.get(pc) or [codes.get(pc, original)]
        need(any(body), f'the port runs into nothing at main+{pc:x}')
        for i, w in enumerate(body):
            to = step(pc, w)
            need(to == pc + 4 or i == len(body) - 1, f'the site main+{pc:x} leaves in its middle')
        if to != pc + 4 and w != RET and (pc in sites or pc in codes):
            low, high = min(pc, to), max(pc, to)
            same_run = pc in codes and all(a in codes for a in range(low, high + 4, 4)) and w >> 26 != 0x25 and w & 0xFFFFFC1F != 0xD63F0000
            need(same_run or to in entries, f'main+{pc:x} goes to main+{to:x}, which is no function start')
        pc = to
    raise Failed('the port does not come back')


def check_random(cases, seed):
    """Random files: the same result both ways, in every format."""
    kinds = {}
    with tempfile.TemporaryDirectory() as d:
        for case in range(cases):
            rnd = random.Random(f'{seed} {case}')
            try:
                m = Module(rnd, Path(d))
                p = Patch(m, rnd)
                results = [classified(m, path, make(p.writes, rnd)) for path, make in FORMATS.items()]
                need(all(r == results[0] for r in results), 'the formats differ')
                kind, note, sites, runs, dropped, far = results[0]
                need(kind != 'unsupported', f'refused: {note}')
                codes, entries = (far.words, far.entries) if far else ({}, set())
                caves = text_runs(results[0])
                for name in kind, 'new code' if far else 'no new code':
                    kinds[name] = kinds.get(name, 0) + 1
                # memory
                patched = bytearray(m.image)
                for o, b in p.writes.items():
                    patched[o] = b
                console, port = m.linked(patched), bytearray(m.linked(m.image))
                for at, content, how in runs + caves:
                    need(0 < len(content) <= 256, f'a run of {len(content)} bytes')
                    if how == 'text':
                        need(not any(port[at:at + len(content)]) and at < m.ro, f'text at main+{at:x} over something else')
                    elif how:
                        content = (int.from_bytes(content, 'little') + BASE & U64).to_bytes(8, 'little')
                    port[at:at + len(content)] = content
                wrong = [o for o in range(m.ro, len(console)) if console[o] != port[o]]
                need(not wrong, f'memory differs at {[hex(o) for o in wrong[:9]]}')
                covered = {o for o, *_ in m.relocs}
                lost = sum(any(o <= at < o + 8 for o in covered) for at in p.writes)
                need(dropped == lost, f'{dropped} bytes said to change nothing, not {lost}')
                need(runs == sorted(runs) and (not runs or kind != 'empty'), 'the runs')
                # code
                need((kind == 'code') == any(console[o] != m.image[o] for a, b in m.functions for o in range(a, b)), f'kind {kind}')
                state = [rnd.choice((0, 1, rnd.getrandbits(32))) for _ in range(8)]
                for function in m.functions:
                    a, b = on_console(console, function, state), in_port(m, bytes(port), function, state, sites, codes, entries)
                    need(a == b, f'the function main+{function[0]:x} gives {b}, on a console {a}')
            except (Failed, uc.UcError) as e:
                raise Failed(f'case {case} of seed {seed}: {e}') from None
    need(kinds.get('new code', 0) > cases / 10 and kinds.get('no new code', 0) > cases / 10 and kinds.get('data', 0), f'too one-sided: {kinds}')
    return ', '.join(f'{n} {kind}' for kind, n in sorted(kinds.items()))


# ---------------------------------------------------------------- what is refused

def check_refusals():
    """A file with one write the port cannot follow gives nothing at all, with the reason; also files that are damaged."""
    rnd = random.Random(1)
    with tempfile.TemporaryDirectory() as d:
        while True:
            m = Module(rnd, Path(d))
            (start, end), gaps = m.functions[0], [g for g in m.gaps if g[1] - g[0] >= 16]
            if len(gaps) > 2:
                break
        good = {start + k: b for k, b in enumerate(words(m.op() ^ 1))}
        need(classified(m, f'{NAME}.ips', ips(good, rnd))[0] == 'code', 'the write that is to be refused with others')

        def code(at, *ws):
            return {at + k: b for k, b in enumerate(words(*ws))}
        cave, cave_end = gaps[0]
        large = {**code(start, branch(start, cave)), **code(cave, 0x34000040, m.op(), branch(cave + 8, start + 4))}
        cases = [({m.slots[0] + 3: 1}, 'binds lazily'), ({len(m.image): 1}, "outside main's image"), ({-0x40: 1}, "outside main's image"),
                 *(({at: m.image[at] ^ 1}, "linker's tables") for table in m.tables for at in (table[0], table[1] - 1)),
                 # a cave whose code runs on into a function, or out of the module
                 ({**code(start, branch(start, cave_end - 4)), **code(cave_end - 4, m.op())}, 'runs from a cave into'),
                 ({**code(start, branch(start, cave)), **code(cave, branch(cave, m.ro + 0x40))}, "outside main's code"),
                 # a ret, which the C cannot leave out, and other flags than the game's code expects
                 (code(end - 4, m.op()), 'a ret'), (code(start, 0x7100001F), 'flags'), (code(start, 0), None),
                 # the same beside a cave that becomes new code
                 ({**large, **code(start + 4, 0x7100001F)}, 'flags'), ({**large, **code(end - 4, m.op())}, 'a ret')]
        for writes, why in cases:
            kind, note, sites, runs, _, far = classified(m, f'{NAME}.ips', ips({**good, **writes}, rnd))
            if why is None:            # zeros are an instruction no program has
                need(kind != 'code' or sites[start] != [0], 'an undefined instruction is taken')
                continue
            need((kind, sites, runs, far) == ('unsupported', {}, [], None) and why in note, f'{writes}: {kind}, {note!r} and not {why!r}')
        kind, note, *_ = classified(m, f'{NAME}.ips', ips({m.ro: m.image[m.ro] ^ 1}, rnd), data=False)
        need(kind == 'unsupported' and 'only code patches' in note, f'without a data file: {kind}, {note}')
        need(classified(m, f'{NAME}.ips', ips(large, rnd))[5] and classified(m, f'{NAME}.ips', ips(large, rnd), data=False)[0] == 'unsupported',
             'new code without a data file, which has to hold its words')
        need(classified(m, f'{NAME}.ips', ips({o: m.image[o] for o in range(m.ro, m.ro + 9)}, rnd))[0] == 'empty', "the game's own bytes")
        # for another build
        for path, raw in ((f'{NAME[:-1]}0.ips', ips(good, rnd)), (f'{NAME}01.ips', ips(good, rnd)), ('readme.ips', ips(good, rnd)),
                          ('a.pchtxt', pchtxt(good, rnd, NAME[::-1])), ('a.pchtxt', b'@enabled\n00000200 00\n')):
            need(classified(m, path, raw)[0] == 'other', f'{path} {raw[:30]} is taken for this build')
        # cut off anywhere
        for wide in True, False:
            whole = ips({m.ro + 1: 5, **{m.ro + 0x40 + k: k for k in range(20)}, **{m.ro + 0x70 + k: 7 for k in range(9)}}, rnd, wide)
            for n in range(len(whole)):
                need(classified(m, f'{NAME}.ips', whole[:n])[0] == 'unsupported', f'a file of {n} of {len(whole)} bytes is taken')
        for bad in '00000200 "abc', '00000200 ABC', '00000200 xy':
            need(classified(m, 'a.pchtxt', f'@nsobid-{NAME}\n@enabled\n{bad}\n'.encode())[0] == 'unsupported', f'{bad} is taken')


# ---------------------------------------------------------------- the command line

def read(path):
    return [line.split('\t') for line in path.read_text(encoding='utf-8').splitlines() if not line.startswith('#')]


def check_program():
    """The files it takes from the mods folder, what it writes about them, the built-in Descend, and the check after the lift."""
    rnd = random.Random(2)
    with tempfile.TemporaryDirectory() as d:
        d = Path(d)
        (d / 'exefs').mkdir()
        m = Module(rnd, d / 'exefs')
        start, second = m.functions[0][0], m.functions[1][0]
        table, out, status, data, folded = (d / n for n in ('table.txt', 'out.txt', 'cache/exefs.status', 'cache/exefs.data', 'folded.txt'))
        table.write_text(f'set own T_OWN 0\nset cheat_1 T_C 0\nsite own main {start:x} 0 0\nsite cheat_1 main {start:x} 0 0\n'
                         f'site own sdk {second:x} 0 0\n')
        new = m.op() ^ 1

        def tool(*args):
            said = io.StringIO()
            said.reconfigure = lambda **_: None
            with mock.patch.object(sys, 'argv', ['x', '--exefs', str(d / 'exefs'), *map(str, args)]), contextlib.redirect_stdout(said):
                ep.main()
            return said.getvalue()

        def build(descend):
            tool('--mods', d / 'mods', '--patches', table, '--out', out, '--status', status, '--data', data, '--descend', descend)
            return {line[0]: line for line in read(status)}

        def mod(name, place, writes, make=ips):
            path = d / name / place
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(make(writes, rnd))
            return ep.fnv(f'{Path(name).name}/{place}'.encode()), ep.fnv(path.read_bytes())

        site, ro, rw = {start + k: b for k, b in enumerate(words(new))}, m.ro + 0x20, next(iter(sorted(m.relr)))
        flip = {ro: m.image[ro] ^ 1, ro + 1: m.image[ro + 1] ^ 1}
        code = mod('mods/Code', f'exefs/{NAME}.ips', {**site, m.ro: m.image[m.ro] ^ 1})
        both = mod('mods/Folders é', f'atmosphere/exefs_patches/b/{NAME}.IPS', site)
        plain = mod('mods/Folders é', f'atmosphere/contents/{TITLE}/exefs/x.pchtxt', flip, pchtxt)
        based = mod('mods/Based', f'exefs/{NAME}.ips', {rw: m.image[rw] ^ 1})
        bad = mod('mods/Bad', f'exefs/{NAME}.ips', {**site, m.slots[0]: 1})
        other = mod('mods/Other', f'exefs/{NAME[::-1]}.ips', site)
        mod('mods/Code', f'{TITLE}/exefs/{NAME}.ips', site)                   # behind a place that is taken first
        mod('mods/Code', 'exefs/notes.txt', site)
        mod('build-cache/mods-merged/extracted/Early', f'exefs/{NAME}.ips', site)
        none = d / 'none'
        none.mkdir()
        lines = build(none)
        need({(k, v[1], v[2], v[3]) for k, v in lines.items()} == {
            (*code, 'code', 'own'), (*both, 'code', 'own'), (*plain, 'data', '-'), (*based, 'data', '-'), (*bad, 'unsupported', '-'),
            (*other, 'other', '-')}, f'status: {lines}')
        need(lines[code[0]][4] == 'data 1' and lines[plain[0]][4] == 'data 2' and lines[based[0]][4] == 'data 8' and not lines[both[0]][4],
             'the bytes in the status do not fit')
        text = out.read_text(encoding='utf-8')
        need(text.startswith(table.read_text()), 'the table so far is lost')
        for key in code[0], both[0]:
            need(f'set mod_{key.lower()} TOTK_MODPATCH_{key} 0 ordered ' in text and
                 f'site mod_{key.lower()} main {start:x} {m.main.word(start):08x} {new:08x}\n' in text, f'the lines of the set {key}')
        need(text.count('\nset mod_') == 2 and text.isascii(), 'sets of files that have none')
        added = struct.unpack_from('<Q', m.image, rw)[0] ^ 1
        need(sorted(read(data)) == sorted([[*code, f'{m.ro:x}', f'{m.image[m.ro] ^ 1:02x}'],
                                           [*plain, f'{ro:x}', bytes(flip.values()).hex()],
                                           [*based, f'{rw:x}', added.to_bytes(8, 'little').hex(), 'base']]), f'data: {read(data)}')
        # merged archives count once their merge is complete
        (d / 'build-cache/mods-merged/merge.stamp').write_text('')
        need(len(build(none)) == 7, 'the merged mod is not found')

        # after the lift: a write into bytes the C has as constants
        def after(ranges):
            build(none)
            folded.write_text('# a comment\n' + ranges) if ranges is not None else folded.unlink(missing_ok=True)
            tool('--status', status, '--data', data, '--folded', folded)
            lines = {line[0]: line for line in read(status)}
            refused = {k for k, name in ((code[0], 'code'), (plain[0], 'plain'), (based[0], 'based')) if lines[k][2] == 'unsupported'}
            need({line[0] for line in read(data)} == {code[0], plain[0], based[0]} - refused, 'data lines of a refused file stay, or others go')
            need(all(lines[k][3] == '-' and lines[k][1] in (code[1], plain[1]) for k in refused), 'the status of a refused file')
            need(lines[bad[0]][2] == 'unsupported' and lines[both[0]][2] == 'code', 'other files are touched')
            return refused
        for ranges, refused in (('', set()), (f'{ro + 1:x} {ro + 9:x}\n', {plain[0]}), (f'{ro - 4:x} {ro + 1:x}\n', {plain[0]}),
                                (f'{ro + 2:x} {ro + 9:x}\n{m.ro + 1:x} {ro:x}\n', set()), (f'{m.ro:x} {m.ro + 1:x}\n', {code[0]}),
                                (None, {code[0], plain[0]})):          # without the list .rodata counts as a constant
            need(after(ranges) == refused, f'after a lift that took {ranges!r}: {after(ranges)}')

        # The built-in Descend is a set of the port: on, not ordered, and named as replaced by a mod with the same sites
        folder = d / 'descend'
        folder.mkdir()
        gap = next(g for g in m.gaps if g[1] - g[0] >= 16)
        cave = {start: branch(start, gap[0]), gap[0]: 0x34000040, gap[0] + 4: new, gap[0] + 8: branch(gap[0] + 8, start + 4)}
        cave = {a + k: b for a, w in cave.items() for k, b in enumerate(words(w))}
        (folder / 'a.pchtxt').write_bytes(pchtxt(site, rnd, NAME[::-1]))
        (folder / 'b.pchtxt').write_bytes(pchtxt(cave, rnd))
        need(ep.DESCEND_KEY == ep.fnv(b'descend') and f'0x{ep.DESCEND_KEY}u' in (ROOT / 'runtime/mods_exefs.c').read_text(encoding='utf-8'),
             'the runtime looks for Descend under another hash')
        lines, text = build(folder), out.read_text(encoding='utf-8')
        need(lines[ep.DESCEND_KEY][2:] == ['code', '-', 'data 12'] and lines[code[0]][3] == 'own,descend', f'Descend: {lines}')
        need('\nset descend TOTK_DESCEND 1 ' in text and 'ordered' not in next(line for line in text.splitlines() if 'set descend' in line)
             and f'\ncode descend main {gap[0] + 4:x} 00000000 {new:08x}\n' in text and '\nentry main ' in text, 'the lines of Descend')
        need([line[2:] for line in read(data) if line[0] == ep.DESCEND_KEY] == [
            [f'{gap[0]:x}', bytes(cave[gap[0] + k] for k in range(12)).hex(), 'text']], 'the data of Descend')
        (folder / 'b.pchtxt').write_bytes(pchtxt({m.slots[0]: 1}, rnd))
        try:
            build(folder)
            raise Failed('a built-in patch that does not fit is passed over')
        except SystemExit:
            pass


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--cases', type=int, default=600)
    ap.add_argument('--seed', type=int, default=1)
    args = ap.parse_args()
    failed = 0
    for name, check in (('random files', lambda: check_random(args.cases, args.seed)), ('refusals', check_refusals), ('program', check_program)):
        try:
            print(f'{name}: {check() or "ok"}', flush=True)
        except Failed as e:
            failed += 1
            print(f'{name}: FAILED: {e}', flush=True)
        except Exception:
            failed += 1
            print(f'{name}: FAILED\n{traceback.format_exc()}', flush=True)
    return int(failed > 0)


if __name__ == '__main__':
    sys.exit(main())
