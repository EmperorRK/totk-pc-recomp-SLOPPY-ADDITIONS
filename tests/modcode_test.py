"""tools/modcode.py and tools/cheats.py without a game: a small main of our own, and what must come out of it.

  python tests/modcode_test.py
"""
import random
import struct
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import cheats  # noqa: E402
import modcode as mc  # noqa: E402

ADD, SUBS = 0x91000400, 0xF1000421   # add x0, x0, #1; subs x1, x1, #1
TEXT, WORDS, CAVE, END = 0x1000, 64, 0x1100, 0x1400


class SmallMain(mc.Main):
    """64 words `add x0, x0, #1` at 0x1000, then zeros up to 0x1400, where the data starts."""

    def __init__(self, **at):
        image = bytearray(END + 0x100)
        struct.pack_into(f'<{WORDS}I', image, TEXT, *[ADD] * WORDS)
        for place, word in at.items():
            struct.pack_into('<I', image, int(place[1:], 16), word)
        self.image, self.text, self.code_end = bytes(image), (TEXT, WORDS * 4), END


def jump(at, to, link=False):
    return (0x94000000 if link else 0x14000000) | (to - at) // 4 & 0x3FFFFFF


class Words(unittest.TestCase):
    def test_references(self):
        pc = 0x12344
        for word, kind, address in (
                (0x14000002, 'b', pc + 8), (0x17FFFFFF, 'b', pc - 4), (0x15FFFFFF, 'b', pc + 0x7FFFFFC),
                (0x94000001, 'bl', pc + 4), (0x96000000, 'bl', pc - 0x8000000),
                (0x54000040, 'b.cond', pc + 8), (0x54FFFFE1, 'b.cond', pc - 4), (0x547FFFE0, 'b.cond', pc + 0xFFFFC),
                (0x34000040, 'cbz', pc + 8), (0xB5FFFFE3, 'cbz', pc - 4),
                (0x36000040, 'tbz', pc + 8), (0xB7FFFFE0, 'tbz', pc - 4), (0x3703FFE0, 'tbz', pc + 0x7FFC),
                (0x37040000, 'tbz', pc - 0x8000),
                (0x10000020, 'adr', pc + 4), (0x30000001, 'adr', pc + 1), (0x70FFFFE0, 'adr', pc - 1),
                (0x90000000, 'adrp', 0x12000), (0xB0000003, 'adrp', 0x13000), (0xF0FFFFE0, 'adrp', 0x11000),
                (0x18000040, 'ldr', pc + 8), (0x58FFFFE1, 'ldr', pc - 4), (0x98000020, 'ldr', pc + 4),
                (0x1C000020, 'ldr', pc + 4), (0x9C000020, 'ldr', pc + 4)):
            self.assertEqual(mc.reference(word, pc), (kind, address), f'{word:08X}')
            self.assertEqual(mc.branch(word, pc) is not None, kind not in ('adr', 'adrp', 'ldr'))
        for word in (0x54000050, 0xD503201F, 0xD65F03C0, ADD, 0xF9400000, 0xB8000000, 0x38000000, 0xD61F0000, 0):
            self.assertIsNone(mc.reference(word, pc), f'{word:08X}')

    def test_store_behind_a_test(self):
        store = 0xB9000005   # str w5, [x0]
        self.assertTrue(mc.skips_store(0x34000045, store))
        self.assertTrue(mc.skips_store(0xB5000045, 0xF9000005))
        for test, after in ((0x34000046, store), (0x34000065, store), (0x34000055, store), (0x34000045, 0xB9400005),
                            (0x34000045, 0xB8000005), (0x36000045, store)):
            self.assertFalse(mc.skips_store(test, after), f'{test:08X} {after:08X}')

    def test_hash(self):
        self.assertEqual([mc.fnv(b''), mc.fnv(b'a'), mc.fnv(b'foobar')], ['811C9DC5', 'E40C292C', 'BF9CF968'])


class Sites(unittest.TestCase):
    def refused(self, why, main, writes):
        with self.assertRaisesRegex(ValueError, why):
            mc.convert(main, writes)

    def test_edges_of_the_code(self):
        main = SmallMain()
        self.assertEqual([main.in_text(a) for a in (0xFFC, 0x1000, 0x1002, 0x10FC, 0x1100)], [False, True, False, True, False])
        self.assertEqual([main.in_code(a) for a in (0xFFC, 0x1000, 0x1002, 0x13FC, 0x1400)], [False, True, False, True, False])
        self.assertEqual(mc.convert(main, {0x1000: mc.NOP, 0x10FC: mc.RET, 0x1004: ADD}), {0x1000: [mc.NOP], 0x10FC: [mc.RET]})
        self.refused(r'main\+1200 is past the end', SmallMain(_1200=ADD), {0x1200: mc.NOP})

    def test_caves(self):
        main, sub = SmallMain(), 0xD1000400
        called = {0x1010: jump(0x1010, CAVE, True), CAVE: sub, CAVE + 4: 0x34000045, CAVE + 8: 0xB9000005, CAVE + 12: mc.RET}
        self.assertEqual(mc.convert(main, called), {0x1010: [sub, 0xB9000005]})
        jumped = {0x1010: jump(0x1010, CAVE), CAVE: sub, CAVE + 4: jump(CAVE + 4, 0x1014)}
        self.assertEqual(mc.convert(main, jumped), {0x1010: [sub]})
        self.assertEqual(mc.convert(main, {0x1010: jump(0x1010, CAVE, True), CAVE: mc.RET}), {0x1010: [mc.NOP]})
        self.refused(r'branches to main\+1108, which', main, {**jumped, CAVE + 4: sub})
        self.refused('has a branch', main, {**jumped, CAVE + 4: jump(CAVE + 4, 0x1018), CAVE + 8: jump(CAVE + 8, 0x1014)})
        self.refused('has a branch', main, {0x1010: jump(0x1010, CAVE, True), CAVE: 0xD61F0000, CAVE + 4: mc.RET})
        for words, fits in ((64, True), (65, False)):
            long = {0x1010: jump(0x1010, CAVE, True), **{CAVE + 4 * i: sub for i in range(words)}, CAVE + 4 * words: mc.RET}
            if fits:
                self.assertEqual(len(mc.convert(main, long)[0x1010]), 64)
            else:
                self.refused('more than 64', main, long)

    def test_flags(self):
        main = SmallMain(_1010=SUBS, _1014=0xF1000420)
        self.assertEqual(mc.convert(main, {0x1010: mc.NOP}), {0x1010: [0xF1000021]})
        self.assertEqual(mc.convert(main, {0x1010: 0xF1000821}), {0x1010: [0xF1000821]})
        self.refused('CPU flags', main, {0x1014: mc.NOP})
        self.refused('CPU flags', main, {0x1010: ADD})
        self.refused('CPU flags', main, {0x1000: SUBS})

    def test_words_that_cannot_stand_in(self):
        main = SmallMain(_1010=mc.RET)
        self.refused(r'main\+1010 is a ret', main, {0x1010: mc.NOP})
        self.refused(r'main\+1000 gets a blr', main, {0x1000: 0xD63F0000})
        self.refused('DA2BE125 is not an instruction', main, {0x1000: 0xDA2BE125})


class Cheats(unittest.TestCase):
    def one(self, text, main=None):
        cheat, = cheats.parse(text, 'Mod')
        cheats.classify(main or SmallMain(), cheat)
        return cheat

    def test_text(self):
        text = '04000000 00000000 00000001\r\n [ A ] \r\n12345678 +1234567 1_234567 abcdef01\t9 (x)\r{A}\n[B\x85]\n[]\n[]x\n00000001\x0b00000002'
        self.assertEqual([(c.name, c.master, c.line, c.words) for c in cheats.parse(text, 'Mod')],
                         [('A', False, 2, [0x12345678, 0xABCDEF01]), ('A', True, 4, []), ('B\x85', False, 5, []), ('', False, 6, [])])
        self.assertEqual([c.key for c in cheats.parse('[A]\n[A]\n[A]', 'Mod')], [mc.fnv(b'Mod/A'), mc.fnv(b'Mod/A#2'), mc.fnv(b'Mod/A#3')])

    def test_name_that_is_no_utf8(self):
        with tempfile.TemporaryDirectory() as folder:
            file = Path(folder) / 'x.txt'
            file.write_bytes(b'\xef\xbb\xbf[caf\xe9]\n')
            self.assertEqual(cheats.parse(cheats.read(file), 'Mod')[0].key, mc.fnv(b'Mod/caf\xe9'))

    def test_build_id(self):
        with tempfile.TemporaryDirectory() as folder:
            file = Path(folder) / 'main'
            file.write_bytes(bytes(range(256)))
            self.assertEqual(cheats.build_id(file), '4041424344454647')

    def test_opcodes(self):
        for word, kind, words, bad in (
                (0x04000000, 0, 3, ''), (0x08000000, 0, 4, ''), (0x03000000, 0, 3, 'width'), (0x01000000, 0, 3, ''), (0x02000000, 0, 3, ''), (0x14000000, 1, 3, ''),
                (0x18000000, 1, 4, ''), (0x20000000, 2, 1, ''), (0x30000000, 3, 2, ''), (0x31000000, 3, 1, ''),
                (0x40000000, 4, 3, ''), (0x54001000, 5, 2, ''), (0x54002000, 5, 2, 'register offset'), (0x55000000, 5, 2, 'width'),
                (0x64000000, 6, 3, ''), (0x74000000, 7, 2, ''), (0x80000001, 8, 1, ''), (0x94000000, 9, 1, ''),
                (0x94000100, 9, 2, ''), (0x98000100, 9, 3, ''), (0xA4000000, 10, 1, ''), (0xA4000200, 10, 2, ''),
                (0xA4000300, 10, 1, ''), (0xA4000400, 10, 2, ''), (0xA4000500, 10, 2, ''), (0xA4000600, 10, 1, 'not supported'), (0xB0000000, 0xB00, 1, 'not'),
                (0xC0400000, 0xC0, 2, ''), (0xC0400100, 0xC0, 1, ''), (0xC0400200, 0xC0, 2, ''), (0xC0400400, 0xC0, 2, ''),
                (0xC0800400, 0xC0, 3, ''), (0xC0100400, 0xC0, 2, ''), (0xC0400500, 0xC0, 1, ''), (0xC0400600, 0xC0, 1, 'not'), (0xC0300000, 0xC0, 2, 'width'),
                (0xC1000000, 0xC1, 1, ''), (0xC3000000, 0xC3, 1, ''), (0xC4000000, 0xC4, 1, 'not'), (0xFFF00000, 0xFFF, 1, 'not')):
            got = cheats.opcode(word)
            self.assertEqual(got[:2], (kind, words), f'{word:08X}')
            self.assertTrue(bad in got[2] and bool(bad) == bool(got[2]), f'{word:08X} {got[2]}')
            self.assertEqual(cheats.vm_ok((kind, [word])), got[2] or None)

    def test_kinds(self):
        write, back = '04000000 00001010 D503201F ', f'04000000 00001010 {ADD:08X} '
        for text, kind in ((f'[a]\n{write}', 'code'), ('{a}\n' + write, 'master'), (f'[a]\n{back}', 'restore'), ('[a]\n', 'heading'),
                           ('[a]\n20000000', 'heading'), ('[a]\n04000000 00001400 00000001', 'data'), ('[a]\n04100000 00001010 1', 'unsupported'),
                           ('[a]\n04100000 00001010 00000001', 'data'), (f'[a]\n80000040 {write}21000000 {back}20000000', 'key'),
                           (f'[a]\n80000040 {write}20000000', 'unsupported'), (f'[a]\n80000040 {write}21000000 {write}20000000', 'unsupported'),
                           (f'[a]\n80000040 {write}21000000 20000000', 'unsupported'), ('[a]\n02000000 00001010 00000001', 'unsupported'),
                           ('[a]\n04000000 00001011 00000001', 'unsupported'), ('[a]\n04000001 00001010 00000001', 'data'),
                           (f'[a]\n80000040 {write}21000000 {back}04100000 00001010 00000001', 'unsupported'),
                           (f'[a]\n20000000 {write}21000000 {back}20000000', 'unsupported'), ('[a]\n02000000 00001012 00000001', 'unsupported'),
                           (f'[a]\n80000040 21000000 {back}20000000', 'unsupported'), (f'[a]\n{write}20000000', 'unsupported')):
            cheat = self.one(text)
            self.assertEqual((cheat.kind, cheat.buttons), (kind, 0x40 if kind == 'key' else 0), text)
        held = self.one(f'[a]\n8ABCDEF1 {write}21000000 {back}20000000')
        self.assertEqual((held.buttons, held.sites), (0xABCDEF1, {0x1010: [mc.NOP]}))
        wide = self.one('[a]\n08000000 00001010 D65F03C0 D503201F')
        self.assertEqual(wide.sites, {0x1010: [mc.NOP], 0x1014: [mc.RET]})

    def test_a_bad_word_spoils_its_own_cheat_only(self):
        good, bad = cheats.parse('[a]\n04000000 00001010 D503201F\n[b]\n04000000 00001010 DA2BE125', 'Mod')
        for cheat in (good, bad):
            cheats.classify(SmallMain(), cheat)
        self.assertEqual((good.kind, bad.kind), ('code', 'unsupported'))

    def test_any_words_give_an_answer(self):
        rng, main = random.Random(1), SmallMain()
        for _ in range(3000):
            cheat = cheats.Cheat('a', False, 1)
            cheat.words = [rng.choice([rng.getrandbits(32), 0x04000000, 0x1010, 0x1100, 0x20000000]) for _ in range(rng.randrange(8))]
            cheats.classify(main, cheat)
            self.assertTrue(cheat.kind)


class Folders(unittest.TestCase):
    def test_places(self):
        with tempfile.TemporaryDirectory() as folder:
            top = Path(folder)
            unpacked = top / 'build-cache' / 'mods-merged'
            for d in ('mods/b/cheats', f'mods/a/{mc.TITLE}/cheats', f'mods/a/contents/{mc.TITLE}/cheats', 'mods/d/exefs'):
                (top / d).mkdir(parents=True)
            (unpacked / 'extracted' / 'c' / 'cheats').mkdir(parents=True)
            names = [d.name for d in mc.mod_folders(top / 'mods')]
            (unpacked / 'merge.stamp').write_text('')
            self.assertEqual((names, [d.name for d in mc.mod_folders(top / 'mods')]), (['a', 'b', 'd'], ['a', 'b', 'c', 'd']))
            self.assertEqual(mc.mod_part(top / 'mods/a', 'cheats'), top / f'mods/a/contents/{mc.TITLE}/cheats')
            self.assertIsNone(mc.mod_part(top / 'mods/d', 'cheats'))
            for d, file in (('b', 'aabb.TXT'), ('b', 'AABB.txt.bak'), ('d', 'AABB.txt')):
                (top / 'mods' / d / ('cheats' if d == 'b' else 'exefs') / file).write_text('x')
            self.assertEqual([(m, f.name) for m, f in cheats.cheat_files(top / 'mods', 'AABB')], [('b', 'aabb.TXT')])
            mc.write_lines(top / 'new' / 'x', ['1', '2'])
            self.assertEqual((top / 'new' / 'x').read_text(), '1\n2\n')


if __name__ == '__main__':
    unittest.main()
