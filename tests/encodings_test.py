"""The encoding tables of recomp/lifter.py and recomp/symexec.py: no word matches two rows by accident, and a few words of
every kind give the C they should. Needs no game files."""
import sys
import unittest
from collections import Counter
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'recomp'), str(ROOT / 'tools')]
import arm64  # noqa: E402
import ctext  # noqa: E402
import emit  # noqa: E402
import lifter  # noqa: E402
import symexec  # noqa: E402
import vlocals  # noqa: E402


def overlaps(rows):
    """Pairs of rows that share words, unless the first one is a special case of the second."""
    return [(a[:3], b[:3]) for i, a in enumerate(rows) for b in rows[i + 1:]
            if not (a[1] ^ b[1]) & a[0] & b[0] and a[0] & b[0] != b[0]]


class Tables(unittest.TestCase):
    def test_values_fit_their_masks(self):
        for rows in lifter.ROWS, symexec.INSTRUCTIONS:
            self.assertEqual([hex(row[1]) for row in rows if row[1] & ~row[0]], [])

    def test_rows_do_not_overlap(self):
        self.assertEqual(overlaps(lifter.ROWS), [])
        self.assertEqual(overlaps(symexec.INSTRUCTIONS), [])

    def test_only_the_modified_immediates_are_a_special_case(self):
        rows = lifter.ROWS
        nested = {(a[2], b[2]) for i, a in enumerate(rows) for b in rows[i + 1:] if not (a[1] ^ b[1]) & a[0] & b[0]}
        self.assertEqual(nested, {('modified immediate', 'shift by immediate')})

    def test_find_is_the_first_match(self):
        for row in lifter.ROWS:
            w = row[1] | ~row[0] & 0x01234567
            first = next(r for r in lifter.ROWS if w & r[0] == r[1])
            self.assertIs(lifter.ENCODINGS.find(w), first)


class Bitmasks(unittest.TestCase):
    def test_every_valid_immediate_once(self):
        """The Arm manual counts 5,334 different 64-bit and 1,302 different 32-bit immediates."""
        for width, count in (64, 5334), (32, 1302):
            found = set()
            for v in range(1 << 13):
                try:
                    found.add(arm64.bitmask_immediate(v >> 12, v & 63, v >> 6 & 63, width))
                except arm64.Unsupported:
                    pass
            self.assertEqual(len(found), count)
            self.assertNotIn(0, found)
            self.assertNotIn(arm64.ones(width), found)


class Lift(unittest.TestCase):
    PC = 0x7100001000

    def check(self, word, code):
        self.assertEqual(lifter.lift(word, self.PC).code, code)

    def test_operations(self):
        self.check(0x91004020, 'c->x[0] = (uint64_t)(c->x[1] + 0x10ull);')                      # add x0, x1, #16
        self.check(0x910003FD, 'c->x[29] = (uint64_t)(c->sp + 0x0ull);')                        # mov x29, sp
        self.check(0x7100043F, '(void)(subs32(c, (uint32_t)c->x[1], 0x1ull));')                 # cmp w1, #1
        self.check(0xF8408C41, '{ uint64_t ea = c->x[2] + 8; uint64_t v = LD64(ea); c->x[2] = ea; '
                               'c->x[1] = (uint64_t)(v); }')                                    # ldr x1, [x2, #8]!
        self.check(0x1E222820, 'fp_op_s(c, FOP_ADD, 0, 1, 2);')                                 # fadd s0, s1, s2

    def test_branches(self):
        b, cbz, blr = (lifter.lift(w, self.PC) for w in (0x17FFFFFF, 0xB4000043, 0xD63F0100))
        self.assertEqual((b.kind, b.target), ('b', self.PC - 4))
        self.assertEqual((cbz.kind, cbz.target, cbz.cond), ('bcond', self.PC + 8, 'c->x[3] == 0'))
        self.assertEqual((blr.kind, blr.target), ('blr', 'c->x[8]'))

    def test_missing_ones_are_named(self):
        for word, name in (0x1EE22820, 'FP two sources'), (0x33E425AF, 'unallocated'):
            with self.assertRaisesRegex(arm64.Unsupported, f'^{name} {word:08x}$'):
                lifter.lift(word, self.PC)
        self.assertEqual(lifter.lift(0, self.PC).kind, 'trap')

    def test_slots_say_read_and_write(self):
        text = lifter.lift(0x8B020020, self.PC).text   # add x0, x1, x2
        self.assertEqual([ord(slot) for slot in ctext.SLOT.findall(text)], [ctext.WRITE, ctext.READ + 1, ctext.READ + 2])


class VectorLocals(unittest.TestCase):
    """recomp/vlocals.py on the slots of V registers."""
    PC = 0x7100000000

    def fill(self, words, count=8, trust=False):
        self.stats = Counter()
        return vlocals.fill(' '.join(lifter.lift(w, self.PC).open_v for w in words), count, trust, self.stats)

    def test_forms(self):
        for word, code, local in (
                (0x1E604020, 'c->v[0] = VS64(1);', 'VSET(0, VS64(1))'),                                    # fmov d0, d1
                (0x9EAF0020, '((sa64 *)&c->v[0])[1] = c->x[1];', 'VLSET(0, vu64, 1, c->x[1])'),            # fmov v0.d[1], x1
                (0x6E0C0420, '((sa32 *)&c->v[0])[1] = ((sa32 *)&c->v[1])[0];',                             # mov v0.s[1], v1.s[0]
                 'VLSET(0, vu32, 1, VLANE(1, vu32, 0))')):
            self.assertEqual(lifter.lift(word, self.PC).code, code)
            self.assertEqual(self.fill([word])[1], local + ';')

    def test_four_registers_wrap_round(self):
        declarations, _, last = self.fill([0x4C40043F])   # ld4 {v31.8h-v2.8h}, [x1]
        self.assertIn('VMASK = 0x80000007u', declarations)
        self.assertEqual(last.count('VSYNC_OUT_D'), 4)

    def test_most_named_registers_win(self):
        declarations, _, last = self.fill([0x1E622820, 0x1E632820], count=1)   # fadd d0, d1, d2; fadd d0, d1, d3
        self.assertIn('VMASK = 0x1u', declarations)                            # v0 and v1 twice: the lower number
        self.assertEqual(last, 'VSYNC_OUT_D(0);')

    def test_calls_and_exits(self):
        body = lifter.lift(0x1E604028, self.PC).open_v + emit.calling('f(c);') + emit.leaving('return;')   # fmov d8, d1
        stats = Counter()
        self.assertEqual(vlocals.fill(body, 8, True, stats)[1],
                         'VSET(8, VS64(1));{ VSYNC_OUT_D(8); f(c); VSYNC_IN(1); vd_ = 0; }{ VSYNC_OUT_D(8); return; }')
        self.assertEqual((stats['v_call_syncs'], stats['v_exit_syncs']), (1, 1))

    def test_no_vector_registers(self):
        self.assertEqual(vlocals.fill(emit.leaving('return;'), 8, False, Counter()), ('', 'return;', ''))


if __name__ == '__main__':
    unittest.main()
