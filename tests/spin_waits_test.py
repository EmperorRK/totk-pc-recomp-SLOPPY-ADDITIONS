"""tools/spin_waits.py on small loops assembled for this test; no game files.

    python tests/spin_waits_test.py      (needs capstone)
"""
import struct
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))

from spin_waits import Search  # noqa: E402

RET = 0xD65F03C0

# 0: ldr w8, [x0]; cbz w8, 0
FLAG = [0xB9400008, 0x34FFFFE8, RET]

# 0: ldr w8, [x0]; cbnz w8, 0                      until the lock looks free
# 8: ldaxr w8, [x0]; cbz w8, 18; clrex; b 8        18: stxr w9, w20, [x0]; cbnz w9, 8       take it
# 20: ldr w10, [x1]; cbz w10, 34; ldr w11, [x2]; add w11, w11, #1; str w11, [x2]             work, if there is any
# 34: stlr wzr, [x0]; cbz w10, 0                   release it, and again if there was none
LOCKED_LOOK = [0xB9400008, 0x35FFFFE8, 0x885FFC08, 0x34000068, 0xD5033F5F, 0x17FFFFFD, 0x88097C14, 0x35FFFF69,
               0xB940002A, 0x3400008A, 0xB940004B, 0x1100056B, 0xB900004B, 0x889FFC1F, 0x34FFFE4A, RET]

# 0: ldaxr w8, [x0]; add w8, w8, #1; stlxr w9, w8, [x0]; cbnz w9, 0; ldr w10, [x1]
# 14: ldxr w8, [x0]; sub w8, w8, #1; stxr w9, w8, [x0]; cbnz w9, 14; cbz w10, 0
VISITORS = [0x885FFC08, 0x11000508, 0x8809FC08, 0x35FFFFA9, 0xB940002A, 0x885F7C08, 0x51000508, 0x88097C08,
            0x35FFFFA9, 0x34FFFEEA, RET]

# 0: ldaxr x8, [x24]; cbnz x8, 18; stxr w9, x20, [x24]; cbnz w9, 0; mov w9, #1; b 20
# 18: mov w9, wzr; clrex        20: cbnz w9, 2c; cmp x8, x20; b.ne 0
TRY_LOCK = [0xC85FFF08, 0xB50000A8, 0xC8097F14, 0x35FFFFA9, 0x52800029, 0x14000003, 0x2A1F03E9, 0xD5033F5F,
            0x35000069, 0xEB14011F, 0x54FFFEC1, RET]


def search(words, patched=()):
    return Search(struct.pack(f'<{len(words)}I', *words) + bytes(64), 4 * len(words), patched)


def waits(words, patched=()):
    """{head: the branches back} of the waits in a piece of code."""
    return {w['head']: w['back'] for w in search(words, patched).all()}


def changed(words, **at):
    """The code with other words at some offsets, given as _14=word."""
    words = list(words)
    for offset, word in at.items():
        words[int(offset[1:], 16) // 4] = word
    return words


class IsAWait(unittest.TestCase):
    def test_flag(self):
        self.assertEqual(waits(FLAG), {0: [4]})

    def test_lock_around_the_look(self):
        found = {w['head']: w for w in search(LOCKED_LOOK).all()}
        self.assertEqual({head: w['back'] for head, w in found.items()}, {0: [4, 0x38], 8: [0x14]})
        self.assertNotIn(0x30, found[0]['code'])   # the way that does the work is no part of the wait
        self.assertEqual(found[0]['does'], ['takes a lock or counter'])

    def test_counter_raised_and_lowered(self):
        self.assertEqual(waits(VISITORS), {0: [0x24]})

    def test_failed_try_of_a_lock(self):   # the other way took the lock, sets w9 to 1 and leaves
        self.assertEqual(waits(TRY_LOCK), {0: [0x28]})

    def test_same_store_each_round(self):   # str w3, [x1]; ldr w8, [x0]; cbz w8, 0
        self.assertEqual(waits([0xB9000023, 0xB9400008, 0x34FFFFC8, RET]), {0: [8]})

    def test_register_moved_and_moved_back(self):   # add x1, x1, #8; ldr w8, [x1]; sub x1, x1, #8; cbz w8, 0
        self.assertEqual(waits([0x91002021, 0xB9400028, 0xD1002021, 0x34FFFFA8, RET]), {0: [12]})


class IsNone(unittest.TestCase):
    def none(self, words, patched=()):
        self.assertNotIn(0, waits(words, patched))

    def test_counts_down(self):   # ldr w8, [x0]; subs w1, w1, #1; b.ne 0
        self.none([0xB9400008, 0x71000421, 0x54FFFFC1, RET])

    def test_walks_a_list(self):   # ldr x0, [x0]; cbnz x0, 0
        self.none([0xF9400000, 0xB5FFFFE0, RET])

    def test_reads_nothing(self):   # str xzr, [x8]; b 0
        self.none([0xF900011F, 0x17FFFFFF])

    def test_calls(self):   # ldr w8, [x0]; bl 104; cbz w8, 0
        self.none([0xB9400008, 0x9400003F, 0x34FFFFC8, RET])

    def test_stores_what_it_read(self):   # ldr w8, [x0]; str w8, [x1]; cbz w8, 0
        self.none([0xB9400008, 0xB9000028, 0x34FFFFC8, RET])

    def test_register_moved_too_far_back(self):   # as above with sub x1, x1, #4
        self.none([0x91002021, 0xB9400028, 0xD1001021, 0x34FFFFA8, RET])

    def test_counter_only_raised(self):   # the second change adds too
        self.none(changed(VISITORS, _18=0x11000508))

    def test_counters_of_two_places(self):   # the second change is at [x1]: ldxr w8, [x1] and stxr w9, w8, [x1]
        self.none(changed(VISITORS, _14=0x885F7C28, _1c=0x88097C28))

    def test_lock_kept(self):   # a nop for the release: only the first look is left as a way back
        self.assertEqual(waits(changed(LOCKED_LOOK, _34=0xD503201F))[0], [4])

    def test_inner_loop_that_counts(self):
        # mov x3, #64; 4: ldr w4, [x1]; subs x3, x3, #1; b.ne 4; ldr w8, [x0]; cbz w8, 0
        self.none([0xD2800803, 0xB9400024, 0xF1000463, 0x54FFFFC1, 0xB9400008, 0x34FFFF68, RET])

    def test_inner_loop_that_stores(self):   # 0: ldr w8, [x0]; str w3, [x1]; cbz w8, 0; ldr w9, [x2]; cbz w9, 0
        self.assertEqual(waits([0xB9400008, 0xB9000023, 0x34FFFFC8, 0xB9400049, 0x34FFFF89, RET]), {0: [8, 0x10]})
        # The same with an instruction before the inner loop: only that one is a wait.
        self.assertEqual(waits([0xD503201F, 0xB9400008, 0xB9000023, 0x34FFFFC8, 0xB9400049, 0x34FFFF69, RET]), {4: [12]})

    def test_releases_a_lock_it_did_not_take(self):
        # ldxr w8, [x0]; stxr w9, wzr, [x0]; cbnz w9, 0; ldr w10, [x1]; cbz w10, 0
        self.none([0x885F7C08, 0x88097C1F, 0x35FFFFC9, 0xB940002A, 0x34FFFF8A, RET])

    def test_takes_another_lock_than_it_looked_at(self):
        # ldxr w8, [x0]; cbnz w8, 1c; stxr w9, w20, [x1]; cbnz w9, 0; stlr wzr, [x1]; ldr w10, [x2]; cbz w10, 0
        self.none([0x885F7C08, 0x350000C8, 0x88097C34, 0x35FFFFA9, 0x889FFC3F, 0xB940004A, 0x34FFFF4A, RET])

    def test_patched_place(self):
        self.none(FLAG, {4})
        self.assertNotIn(0x38, waits(LOCKED_LOOK, {0x20})[0])

    def test_too_far_apart(self):   # 512 bytes back is the most
        body = [0xD503201F] * 127
        self.assertEqual(waits([0xB9400008, *body, 0x34FFF008, RET]), {0: [512]})
        self.none([0xB9400008, *body, 0xD503201F, 0x34FFEFE8, RET])


if __name__ == '__main__':
    unittest.main()
