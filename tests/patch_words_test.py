"""The word forms of a patch line that stand for instructions (recomp/patches.py): @page, @load and @host.

python tests/patch_words_test.py
"""
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'recomp'))
import patches

BASE, SITE = 0x8000000, 0x100
MAIN = [('main', BASE, 0x100000)]   # the patch page follows it


class Words(unittest.TestCase):
    def lift_words(self, text):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / 'patches.txt'
            path.write_text(f'set a A 0\nsite a main {SITE:x} d503201f {text}\n')
            return patches.load(path, MAIN).for_module('main', BASE)[BASE + SITE][0][1]

    def test_words(self):
        for text, want in (('@page:x9', [0x90000809]),
                           ('@load:w10+98', [0x9000080A, 0xB940994A]),   # adrp x10; ldr w10, [x10, #0x98]
                           ('@load:x3+30', [0x90000803, 0xF9401863]),    # adrp x3; ldr x3, [x3, #0x30]
                           ('@host:f80', [0x940403A0]),                  # bl from +0x100 to +0x100f80
                           ('1e2703e1 @host:0', [0x1E2703E1, 0x9403FFC0])):
            self.assertEqual(self.lift_words(text), want, text)

    def test_mistakes(self):
        for text in ('@host:f84', '@host:2000', '@host:', '@load:w10+99', '@load:x3+34', '@load:w31+0', '@load:s1+0',
                     '@load:w1+1000', '@load:w1', '@page:w1', '@nope:1', 'nop'):
            with self.assertRaises(patches.PatchError, msg=text):
                self.lift_words(text)


if __name__ == '__main__':
    unittest.main()
