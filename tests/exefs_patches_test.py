"""tools/exefs_patches.py on modules it makes itself: code writes become sites, data writes become runs of the data file
as emulators apply a patch file before the dynamic linker (plain bytes, DT_RELR words rebased, writes into words an
explicit-addend relocation fills dropped), the writes it refuses (outside the image, into the linker's tables or a
lazily bound pointer), the status and data files, and the check after the lift against the bytes recomp/gen.py lists in
folded.txt, with gen.py run on a module with one jump table; code caves the inline rules refuse, lifted as new code
(new_code) and run through gen.py. No game files.

Run with .venv (lz4 and numpy, as recomp/): python tests/exefs_patches_test.py
"""
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import exefs_patches as ep  # noqa: E402

BUILD_ID = bytes.fromhex('0123456789abcdef') + bytes(24)
BID_NAME = '0123456789ABCDEF'   # an IPS file name may leave the build id's trailing zeros out
MOV_W8_100, MOV_W8_200, RET = 0x52802008, 0x52804008, 0xD65F03C0
R_RELATIVE, R_GLOB_DAT, R_JUMP_SLOT = 1027, 1025, 1026
MAIN_BASE = 0x7000000000   # main's base in the layout (recomp/layout.py FIRST_BASE), in the names of lifted functions


def nso(text, ro, data, bss=0x1000):
    """An uncompressed NSO with .text at 0, .rodata at 0x1000 and .data at 0x2000."""
    segs = [(0x0, text), (0x1000, ro), (0x2000, data)]
    hdr = bytearray(0x100)
    hdr[0:4] = b'NSO0'
    off = 0x100
    for i, (mem, d) in enumerate(segs):
        struct.pack_into('<IIII', hdr, 0x10 + 0x10 * i, off, mem, len(d), bss if i == 2 else 0)
        struct.pack_into('<I', hdr, 0x60 + 4 * i, len(d))
        off += len(d)
    hdr[0x40:0x60] = BUILD_ID
    return bytes(hdr) + b''.join(d for _, d in segs)


def put(buf, off, data):
    buf[off:off + len(data)] = data


def reloc_module():
    """fn at 0x8 (mov w8, #0x100; ret); .rodata: constants at 0x1000, MOD0 at 0x1100 and the relocation tables at
    0x1200 (RELA: a RELATIVE word at 0x2100, a GLOB_DAT word at 0x2108), 0x1300 (JMPREL: a JUMP_SLOT word at 0x2110)
    and 0x1400 (RELR: the word at 0x2118, addend 0x30); .data: .dynamic at 0x2000, plain bytes at 0x2200."""
    text = struct.pack('<4I', 0x14000002, 0x1100, MOV_W8_100, RET)
    ro = bytearray(0x500)
    put(ro, 0x000, b'constant bytes!!')
    put(ro, 0x100, b'MOD0' + struct.pack('<6i', 0x2000 - 0x1100, 0, 0, -0x1100, -0x1100, 0))
    put(ro, 0x200, struct.pack('<QQq', 0x2100, R_RELATIVE, 0x8) + struct.pack('<QQq', 0x2108, R_GLOB_DAT, 0))
    put(ro, 0x300, struct.pack('<QQq', 0x2110, R_JUMP_SLOT, 0))
    put(ro, 0x400, struct.pack('<Q', 0x2118))
    data = bytearray(0x300)
    dyn = [(7, 0x1200), (8, 48), (23, 0x1300), (2, 24), (0x24, 0x1400), (0x23, 8), (0, 0)]
    put(data, 0x000, b''.join(struct.pack('<QQ', t, v) for t, v in dyn))
    put(data, 0x118, struct.pack('<Q', 0x30))
    put(data, 0x200, b'ABCDEFGH')
    return nso(text, bytes(ro), bytes(data))


# A module with one jump table (clang's compressed form), assembled from:
#        b fn                         ; 0x0
#        .word mod0                   ; 0x4: the MOD0 offset
#   fn:  cmp w0, #3                   ; 0x8
#        b.hi Ldefault
#        adrp x8, table               ; table = 0x1020: .byte 0, 2, 4, 6
#        add x8, x8, #0x20
#        adr x9, L0
#        ldrb w10, [x8, w0, uxtw]
#        add x9, x9, x10, lsl #2
#        br x9
#   L0..L3: mov w0, #10/20/30/40; ret ; Ldefault: mov w0, #0; ret
# .rodata: 32 bytes of text before the table, 21 after it, MOD0 at 0x1040 and a RELATIVE relocation to fn (the
# lifter's function seed); .data: .dynamic (DT_RELA) and the relocated word.
JT_TEXT = bytes.fromhex(
    '02000014401000001f0c0071e8010054080000b008810091890000100a49603829090a8b20011fd640018052c0035fd680028052'
    'c0035fd6c0038052c0035fd600058052c0035fd600008052c0035fd6')
JT_RO = bytes.fromhex(
    '756e746f7563686564206279746573206265666f726520746865207461626c6500020406627974657320616674657220746865'
    '207461626c65000000000000004d4f4430c00f00000000000000000000c0efffffc0efffff00000000000000003020000000000000'
    '03040000000000000800000000000000')
JT_DATA = struct.pack('<7Q', 7, 0x1060, 8, 24, 0, 0, 0)   # DT_RELA, DT_RELASZ, DT_NULL; the word the RELATIVE fills


MOV_W8_300 = 0x52806008
BL_8_TO_10, B_14_TO_38, BL_38_TO_40, LDR_W0_44_TO_4C = 0x94000002, 0x14000009, 0x94000002, 0x18000040


def words(*ws):
    return b''.join(struct.pack('<I', w) for w in ws)


def cave_module():
    """.text of 0x40 bytes: fn at 0x8 (mov w8, #0x100; ret), zeros at 0x10..0x2F, fn2 at 0x30 (the same), zeros at
    0x38..0x3F; the padding after .text up to .rodata at 0x1000 is zero too. .rodata: MOD0 at 0x1100 and a RELATIVE
    relocation to fn at 0x1200 (the lifter's function seed); .data: .dynamic."""
    text = struct.pack('<16I', 0x14000002, 0x1100, MOV_W8_100, RET, 0, 0, 0, 0, 0, 0, 0, 0, MOV_W8_100, RET, 0, 0)
    ro = bytearray(0x300)
    put(ro, 0x100, b'MOD0' + struct.pack('<6i', 0x2000 - 0x1100, 0, 0, -0x1100, -0x1100, 0))
    put(ro, 0x200, struct.pack('<QQq', 0x2100, R_RELATIVE, 0x8))
    data = bytearray(0x200)
    put(data, 0, b''.join(struct.pack('<QQ', t, v) for t, v in ((7, 0x1200), (8, 24), (0, 0))))
    return nso(text, bytes(ro), bytes(data))


# Code caves in the style of Ultimate Ascend: fn's first word calls a cave at 0x10, which jumps over fn2 into the gap at
# 0x38 (as its 1.4.x files do), which calls code in the padding after .text at 0x40; that code loads a literal at 0x4C,
# a cave word that is data, never run.
FAR_WRITES = {0x8: words(BL_8_TO_10), 0x10: words(MOV_W8_200, B_14_TO_38),
              0x38: words(BL_38_TO_40, RET, MOV_W8_300, LDR_W0_44_TO_4C, RET), 0x4C: words(0xCAFEF00D)}


def ips32(writes):
    """An IPS32 file of {image offset: bytes} (offsets count the NSO header, as emulators read them)."""
    body = b''.join((off + ep.NSO_HEADER).to_bytes(4, 'big') + len(d).to_bytes(2, 'big') + d
                    for off, d in sorted(writes.items()))
    return b'IPS32' + body + b'EEOF'


class Classify(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        path = Path(cls.tmp.name) / 'main'
        path.write_bytes(reloc_module())
        cls.m = ep.Main(path)
        cls.md = ep.MainData(cls.m)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def run_file(self, writes, md=True):
        return ep.classify(self.m, self.md if md else None, self.m.nso.build_id, Path(f'{BID_NAME}.ips'),
                           ips32(writes))[:5]

    def test_relocated_words(self):
        self.assertEqual(self.md.words, {0x2100: 'other', 0x2108: 'other', 0x2110: 'lazy', 0x2118: 'base'})

    def test_code_only(self):
        kind, note, sites, runs, dropped = self.run_file({0x8: struct.pack('<I', MOV_W8_200)})
        self.assertEqual((kind, note, runs, dropped), ('code', '', [], 0))
        self.assertEqual(sites, {0x8: [MOV_W8_200]})

    def test_data_only(self):
        kind, note, sites, runs, dropped = self.run_file({0x1000: b'\xAA\xBB', 0x2200: b'XY'})
        self.assertEqual((kind, sites, dropped), ('data', {}, 0))
        self.assertEqual(runs, [(0x1000, b'\xAA\xBB', ''), (0x2200, b'XY', '')])

    def test_code_and_data(self):
        kind, _, sites, runs, _ = self.run_file({0x8: struct.pack('<I', MOV_W8_200), 0x1004: b'\x01'})
        self.assertEqual(kind, 'code')
        self.assertEqual(sites, {0x8: [MOV_W8_200]})
        self.assertEqual(runs, [(0x1004, b'\x01', '')])

    def test_same_bytes_are_nothing(self):
        kind, _, _, runs, _ = self.run_file({0x1000: b'constant'})
        self.assertEqual((kind, runs), ('empty', []))

    def test_explicit_addend_words_change_nothing(self):
        kind, _, _, runs, dropped = self.run_file({0x2100: b'\x11\x22\x33\x44', 0x2108: b'\x55'})
        self.assertEqual((kind, runs, dropped), ('empty', [], 5))

    def test_relr_word_is_rebased(self):
        kind, _, _, runs, _ = self.run_file({0x2118: b'\x31'})
        self.assertEqual(kind, 'data')
        self.assertEqual(runs, [(0x2118, struct.pack('<Q', 0x31), 'base')])
        self.assertEqual(self.run_file({0x2118: b'\x30'})[0], 'empty')

    def test_long_runs_are_split(self):
        _, _, _, runs, _ = self.run_file({0x2200: bytes(i % 255 + 1 for i in range(ep.RUN_MAX)) + b'\xFF'})
        self.assertEqual([(o, len(d)) for o, d, _ in runs], [(0x2200, ep.RUN_MAX), (0x2200 + ep.RUN_MAX, 1)])

    def test_refused_writes(self):
        for writes, why in (({0x2110: b'\x01'}, 'binds lazily'), ({0x2000: b'\x01'}, 'linker\'s tables'),
                            ({0x1208: b'\x01'}, 'linker\'s tables'), ({0x4000: b'\x01'}, 'outside main\'s image'),
                            ({-0x80: b'\x01'}, 'outside main\'s image')):
            kind, note, sites, runs, _ = self.run_file({0x8: struct.pack('<I', MOV_W8_200), **writes})
            self.assertEqual((kind, sites, runs), ('unsupported', {}, []), note)
            self.assertIn(why, note)

    def test_data_without_a_data_file(self):
        kind, note, _, _, _ = self.run_file({0x1000: b'\xAA'}, md=False)
        self.assertEqual(kind, 'unsupported')
        self.assertIn('only code patches are supported', note)

    def test_pchtxt(self):
        text = (f'@nsobid-{BID_NAME}\n@flag offset_shift 0x100\n@enabled\n'
                f'00001000 AABB\n00002200 "XY"\n@disabled\n00002204 CC\n')
        kind, _, _, runs, _, _ = ep.classify(self.m, self.md, self.m.nso.build_id, Path('x.pchtxt'), text.encode())
        self.assertEqual(kind, 'data')
        self.assertEqual(runs, [(0x1000, b'\xAA\xBB', ''), (0x2200, b'XY', '')])


class Far(unittest.TestCase):
    """Code caves the inline rules refuse, as new code of the lift (new_code)."""

    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        path = Path(cls.tmp.name) / 'main'
        path.write_bytes(cave_module())
        cls.m = ep.Main(path)
        cls.md = ep.MainData(cls.m)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def run_file(self, writes, md=True):
        return ep.classify(self.m, self.md if md else None, self.m.nso.build_id, Path(f'{BID_NAME}.ips'),
                           ips32(writes))

    def test_caves_become_new_code(self):
        kind, note, sites, runs, dropped, far = self.run_file(FAR_WRITES)
        self.assertEqual((kind, note, runs, dropped), ('code', '', [], 0))
        self.assertEqual(sites, {0x8: [BL_8_TO_10]})
        codes, entries, gaps = far
        # the literal at 0x4C is no code; every word the file writes over zeros is stored, the literal too
        self.assertEqual(sorted(codes), [0x10, 0x14, 0x38, 0x3C, 0x40, 0x44, 0x48])
        self.assertEqual(entries, {0x10, 0x38, 0x40})
        self.assertEqual(ep.data_of(ep.Verdict(kind, note, sites, runs, dropped, far), 'K', 'C')[0],
                         [f'K\tC\t{at:x}\t{run.hex()}\ttext' for at, run in (
                             (0x10, words(MOV_W8_200, B_14_TO_38)),
                             (0x38, words(BL_38_TO_40, RET, MOV_W8_300, LDR_W0_44_TO_4C, RET, 0xCAFEF00D)))])

    def test_needs_a_data_file(self):
        kind, note, *_ = self.run_file(FAR_WRITES, md=False)
        self.assertEqual(kind, 'unsupported')
        self.assertNotIn('new code', note)

    def test_refused(self):
        for writes, why in (
                # the cave at 0x28 runs on into fn2, which the file does not write
                ({0x8: words(0x94000008), 0x28: words(MOV_W8_200, MOV_W8_300)}, 'runs from a cave into main+30'),
                # a branch to .rodata
                ({0x8: words(BL_8_TO_10), 0x10: words(0x140003FC)}, 'outside main\'s code'),
                # the hook turns fn's ret into a call
                ({0xC: words(0x94000001), 0x10: words(MOV_W8_200, B_14_TO_38), 0x38: words(RET)}, 'a ret')):
            kind, note, sites, runs, _, far = self.run_file(writes)
            self.assertEqual((kind, sites, runs, far), ('unsupported', {}, [], None), note)
            self.assertIn(why, note)


class Formats(unittest.TestCase):
    """The bytes the three formats stand for."""

    def test_ips(self):
        body = b'\x00\x10\x00\x00\x02AB' + b'\x00\x10\x10\x00\x00\x00\x03C'
        want = [(0xF00, b'AB'), (0xF10, b'CCC')]
        self.assertEqual(ep.ips_writes(b'PATCH' + body + b'EOF'), want)
        self.assertEqual(ep.ips_writes(b'PATCH' + body + b'EOF' + bytes(3)), want)   # with the length some tools add
        self.assertEqual(ep.ips_writes(b'PATCHEOF\x00\x02ABEOF'), [(0x454F46 - 0x100, b'AB')])
        self.assertEqual(ep.ips_writes(b'IPS32\x01\x00\x01\x00\x00\x00\x01\x02zEEOF'), [(0x1000000, b'z' * 0x102)])
        for raw in (b'PATCH' + body, b'PATCH' + body[:-1], b'PATCH' + body[:6], b'PATCH'):
            with self.assertRaisesRegex(ValueError, 'cut short'):
                ep.ips_writes(raw)
        with self.assertRaisesRegex(ValueError, 'not an IPS'):
            ep.ips_writes(b'PATCX' + body + b'EOF')

    def test_pchtxt(self):
        text = '\n'.join(('00001000 00', '@enabled // on', '[Title]', '60 is a title', '00001000 aabb // why', '00001002 CC//x',
                          '@flag print_values', '@flag offset_shift 0x100 // the header', '00001000 "a//b\\"\\x41\\n" // text',
                          '@disabled', '00001000 11', '@enabled', '@other', '1000 22 // back on', '@stop', '00001000 33'))
        self.assertEqual(ep.pchtxt_writes(text), [(0xF00, b'\xAA\xBB'), (0xF02, b'\xCC'), (0x1000, b'a//b"A\n'), (0x1000, b'\x22')])
        for line, why in (('0 abc', 'not a hex'), ('0 fps', 'not a hex'), ('0 "abc', 'closing quote'), ('0 "', 'closing quote')):
            with self.assertRaisesRegex(ValueError, why):
                ep.pchtxt_writes('@enabled\n' + line)

    def test_builds(self):
        self.assertEqual(ep.pchtxt_build('@nsobid-AB // x\n@nsobid-CD\n@stop\n@nsobid-EF'), 'CD')
        self.assertEqual([ep.is_build(name, 'ab10' + '0' * 60) for name in ('AB1', 'ab10', 'ab1' + '0' * 61, 'ab1' + '0' * 62, 'ab', '', 'xy')],
                         [True, True, True, False, False, False, False])
        # what a file for another main holds does not matter
        self.assertIsNone(ep.writes_for(Path('x.pchtxt'), b'@nsobid-CD\n@enabled\n0 fps', 'ab'))
        self.assertIsNone(ep.writes_for(Path('cd.ips'), b'junk', 'ab'))


class Parts(unittest.TestCase):
    def test_callbacks(self):
        adrp, at = 0xB0000003, 0x1FFC   # adrp x3 to 0x2000, for a word at 0x1FFC
        for word, add, want in ((0x10000043, 0, at + 8), (adrp, 0x91008063, 0x2020), (adrp, 0x91408063, 0x22000),
                                (adrp, 0x917FFC63, 0x2000 + 0xFFF000), (adrp, 0x91008064, None), (adrp, 0x91008083, None),
                                (adrp, 0xD1008063, None), (adrp, 0x91808063, None), (0xD503201F, 0x91008063, None)):
            self.assertEqual(ep.made_address({at: word, at + 4: add}, at), want, f'{word:08X} {add:08X}')
        self.assertIsNone(ep.made_address({at: adrp}, at))

    def test_a_callback_starts_a_function(self):
        # 0x100: adr x0, 0x10C; b 0x110; (data); 0x10C: ret; 0x110: cbz x0, 0x118; ret; 0x118: ret
        caves = dict(zip(range(0x100, 0x11C, 4), (0x10000060, 0x14000003, 7, RET, 0xB4000040, RET, RET)))
        code, callbacks = ep.reached(caves, [0x100])
        self.assertEqual((sorted(code), callbacks), ([0x100, 0x104, 0x10C, 0x110, 0x114, 0x118], {0x10C}))

    def test_flow_ends(self):
        self.assertEqual([ep.ends_flow(w) for w in (RET, 0xD65F0260, 0xD61F0200, 0xD69F03E0, 0x14000001, 0x17FFFFFF, 0x94000001,
                                                    0x54000040, 0xD63F0200, 0xD503201F)], [True] * 6 + [False] * 4)

    def test_relr_bits(self):
        md = object.__new__(ep.MainData)
        md.image = bytes(8) + struct.pack('<4Q', 0x100, 1 | 1 << 1 | 1 << 63, 1 | 1 << 2, 0x1000) + b'x' * 7
        dyn = {ep.nso.DT_RELR: 8, ep.nso.DT_RELRSZ: 32}
        self.assertEqual(list(md.relr(dyn)), [0x100, 0x108, 0x108 + 62 * 8, 0x108 + 63 * 8 + 8, 0x1000])
        self.assertEqual(list(md.relr({})), [])

    def test_port_sets(self):
        text = 'set a X 1\nsite a main 10 0 1\nsite b main 10 0 1 # c\nsite cheat_1 main 10 0 1\nsite mod_1 main 10 0 1\n' \
               'site a sdk 10 0 1\n#site c main 10 0\nsite a main\ncode a main 14 0 1\nsite a main FC 0'
        self.assertEqual(ep.builtin_sites(text), {0x10: ['a', 'b'], 0xFC: ['a']})

    def test_runs(self):
        self.assertEqual(ep.runs_of({5: 1, 3: 2, 4: 3, 9: 4}, 'm'), [(3, bytes([2, 3, 1]), 'm'), (9, b'\4', 'm')])
        self.assertEqual(ep.RUN_MAX, 256)
        self.assertEqual([ep.too_late(a, b, [(4, 8), (20, 24)], 0) is None for a, b in ((0, 4), (0, 5), (7, 9), (8, 20), (23, 30), (24, 30))],
                         [True, False, False, True, False, True])


class Tool(unittest.TestCase):
    """The command line: build, then the check after the lift."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.d = Path(self.tmp.name)
        (self.d / 'exefs').mkdir()
        (self.d / 'patches.txt').write_text('# no sets of the port\n')

    def tearDown(self):
        self.tmp.cleanup()

    def mod_file(self, mod, writes):
        f = self.d / 'mods' / mod / 'exefs' / f'{BID_NAME}.ips'
        f.parent.mkdir(parents=True, exist_ok=True)
        f.write_bytes(ips32(writes))

    def tool(self, *args):
        r = subprocess.run([sys.executable, str(ROOT / 'tools' / 'exefs_patches.py'), '--exefs', str(self.d / 'exefs'),
                            *map(str, args)], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        return r.stdout

    def build(self):
        self.tool('--mods', self.d / 'mods', '--patches', self.d / 'patches.txt', '--out', self.d / 'out.txt',
                  '--status', self.d / 'exefs.status', '--data', self.d / 'exefs.data')
        status = {f[0]: f for f in (line.split('\t') for line in (self.d / 'exefs.status').read_text().splitlines())}
        data = [line.split('\t') for line in (self.d / 'exefs.data').read_text().splitlines()
                if not line.startswith('#')]
        return status, data

    def key(self, mod):
        return ep.fnv(f'{mod}/exefs/{BID_NAME}.ips'.encode())

    def test_build_and_check(self):
        (self.d / 'exefs' / 'main').write_bytes(reloc_module())
        self.mod_file('Code', {0x8: struct.pack('<I', MOV_W8_200), 0x2200: b'Q'})
        self.mod_file('Data', {0x1000: b'\xAA', 0x2118: b'\x31'})
        self.mod_file('Bad', {0x2110: b'\x01'})
        status, data = self.build()
        code, dat, bad = self.key('Code'), self.key('Data'), self.key('Bad')
        self.assertEqual([status[k][2] for k in (code, dat, bad)], ['code', 'data', 'unsupported'])
        self.assertEqual([status[k][4] for k in (code, dat)], ['data 1', 'data 9'])   # bytes its data lines hold
        self.assertIn(f'set mod_{code.lower()} TOTK_MODPATCH_{code} 0 ordered', (self.d / 'out.txt').read_text())
        self.assertEqual(sorted((f[0], f[2], f[3], f[4:]) for f in data),
                         sorted([(code, '2200', '51', []), (dat, '1000', 'aa', []),
                                 (dat, '2118', '3100000000000000', ['base'])]))
        # after the lift: .rodata bytes the lifted code read make the Data file unsupported; the Code file's data is
        # in .data, which the lifter never reads
        folded = self.d / 'folded.txt'
        folded.write_text('# test\n1000 1001\n')
        self.tool('--status', self.d / 'exefs.status', '--data', self.d / 'exefs.data', '--folded', folded)
        status2 = {f[0]: f for f in (line.split('\t') for line in (self.d / 'exefs.status').read_text().splitlines())}
        self.assertEqual(status2[code][2], 'code')
        self.assertEqual(status2[dat][2:4], ['unsupported', '-'])
        self.assertIn('jump table', status2[dat][4])
        left = [line.split('\t')[0] for line in (self.d / 'exefs.data').read_text().splitlines()
                if not line.startswith('#')]
        self.assertEqual(left, [code])

    def test_check_without_the_lift_list(self):
        (self.d / 'exefs' / 'main').write_bytes(reloc_module())
        self.mod_file('Ro', {0x1000: b'\xAA'})
        self.mod_file('Rw', {0x2200: b'Q'})
        self.build()
        self.tool('--status', self.d / 'exefs.status', '--data', self.d / 'exefs.data', '--folded',
                  self.d / 'missing.txt')
        status = {f[0]: f[2] for f in (line.split('\t') for line in (self.d / 'exefs.status').read_text().splitlines())}
        self.assertEqual((status[self.key('Ro')], status[self.key('Rw')]), ('unsupported', 'data'))

    def test_jump_table_through_the_lift(self):
        """recomp/gen.py lists the jump table's bytes in folded.txt; a write into them is refused, one beside them
        is kept."""
        (self.d / 'exefs' / 'main').write_bytes(nso(JT_TEXT, JT_RO, JT_DATA))
        r = subprocess.run([sys.executable, str(ROOT / 'recomp' / 'gen.py'), '--exefs', str(self.d / 'exefs'),
                            '--out', str(self.d / 'gen'), '--modules', 'main', '--jobs', '1'],
                           capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        folded = self.d / 'gen' / 'main' / 'folded.txt'
        self.assertEqual(ep.read_ranges(folded), [(0x1020, 0x1024)])
        self.mod_file('Table', {0x1022: b'\x00'})
        self.mod_file('Beside', {0x1024: b'B'})
        self.build()
        self.tool('--status', self.d / 'exefs.status', '--data', self.d / 'exefs.data', '--folded', folded)
        status = {f[0]: f[2] for f in (line.split('\t') for line in (self.d / 'exefs.status').read_text().splitlines())}
        self.assertEqual((status[self.key('Table')], status[self.key('Beside')]), ('unsupported', 'data'))

    def test_new_code_through_the_lift(self):
        """A file whose caves are new code: `code` and `entry` lines in the patch table, `text` data lines, and gen.py
        lifts the new code (into the padding after .text too) as functions of the set."""
        (self.d / 'exefs' / 'main').write_bytes(cave_module())
        self.mod_file('Far', FAR_WRITES)
        status, data = self.build()
        far = self.key('Far')
        self.assertEqual(status[far][2], 'code')
        out = (self.d / 'out.txt').read_text()
        name = f'mod_{far.lower()}'
        for a, w in ((0x10, MOV_W8_200), (0x40, MOV_W8_300), (0x48, RET)):
            self.assertIn(f'code {name} main {a:x} 00000000 {w:08x}', out)
        self.assertNotIn(f'code {name} main 4c ', out)
        self.assertIn('entry main 10 38 40', out)
        self.assertEqual([(f[2], f[4:]) for f in data], [('10', ['text']), ('38', ['text'])])
        r = subprocess.run([sys.executable, str(ROOT / 'recomp' / 'gen.py'), '--exefs', str(self.d / 'exefs'),
                            '--out', str(self.d / 'gen'), '--modules', 'main', '--jobs', '1',
                            '--patches', str(self.d / 'out.txt')], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        c = ''.join(p.read_text() for p in (self.d / 'gen' / 'main').rglob('*.c'))
        for a in (0x10, 0x38, 0x40):
            self.assertRegex(c, f'fw\\d+_{MAIN_BASE + a:x}', f'no function of the set at main+{a:x}')

    def test_builtin_descend(self):
        """The built-in Descend (--descend): the file for main's build becomes the set `descend`, on by default and not
        ordered, under the file hash of "descend" in the status and data files; a file for another build is left out,
        and a mod that patches its sites lists it as the port's set it replaces."""
        (self.d / 'exefs' / 'main').write_bytes(cave_module())
        folder = self.d / 'descend'
        folder.mkdir()
        lines = ''.join(f'{a:08X} {b.hex().upper()}\n' for a, b in sorted(FAR_WRITES.items()))
        (folder / '121.pchtxt').write_text(f'@nsobid-{BID_NAME}\n@flag offset_shift 0x100\n@enabled\n{lines}@stop\n')
        (folder / '143.pchtxt').write_text('@nsobid-0123456789ABCDEF\n@enabled\n00000010 00000000\n@stop\n')
        self.mod_file('Far', FAR_WRITES)
        self.tool('--mods', self.d / 'mods', '--patches', self.d / 'patches.txt', '--out', self.d / 'out.txt',
                  '--status', self.d / 'exefs.status', '--data', self.d / 'exefs.data', '--descend', folder)
        out = (self.d / 'out.txt').read_text()
        self.assertIn('set descend TOTK_DESCEND 1   #', out)
        self.assertIn(f'code descend main 10 00000000 {MOV_W8_200:08x}', out)
        status = {f[0]: f for f in (line.split('\t') for line in (self.d / 'exefs.status').read_text().splitlines())}
        self.assertEqual(ep.DESCEND_KEY, '3FD9F805')   # runtime/mods.c DESCEND_KEY
        self.assertEqual(status[ep.DESCEND_KEY][2:4], ['code', '-'])
        self.assertTrue(status[ep.DESCEND_KEY][4].startswith('data '))
        self.assertEqual(status[self.key('Far')][3], 'descend')
        keys = {line.split('\t')[0] for line in (self.d / 'exefs.data').read_text().splitlines()
                if not line.startswith('#')}
        self.assertEqual(keys, {ep.DESCEND_KEY, self.key('Far')})
        # an empty folder leaves it out
        empty = self.d / 'none'
        empty.mkdir()
        self.tool('--mods', self.d / 'mods', '--patches', self.d / 'patches.txt', '--out', self.d / 'out.txt',
                  '--status', self.d / 'exefs.status', '--data', self.d / 'exefs.data', '--descend', empty)
        self.assertNotIn('descend', (self.d / 'out.txt').read_text().replace('# no sets', ''))


if __name__ == '__main__':
    unittest.main()
