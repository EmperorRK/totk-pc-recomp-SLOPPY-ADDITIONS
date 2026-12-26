"""recomp/nso.py on NSO files made here: plain and compressed segments, every relocation table, the symbol count from
either hash table, and the error for each kind of damaged file. No game files.

Usage: nso_test.py
"""
import struct
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(ROOT / 'tests'), str(ROOT / 'tools'), str(ROOT / 'recomp')]
import lz4.block  # noqa: E402
from nso import (DT_GNU_HASH, DT_HASH, DT_NEEDED, DT_NULL, DT_RELR, DT_RELRSZ, DT_STRTAB, DT_SYMTAB, Nso, NsoError,  # noqa: E402
                 R_AARCH64_GLOB_DAT, R_AARCH64_JUMP_SLOT, R_AARCH64_RELATIVE)


BUILD_ID = bytes(range(1, 9)) + bytes(24)


def pack(text, ro, data, bss=0x1000):
    """A plain NSO with .text at 0, .rodata at 0x1000 and .data at 0x2000."""
    parts, at, places = (text, ro, data), 0x100, b''
    for number, part in enumerate(parts):
        places += struct.pack('<4I', at, number * 0x1000, len(part), bss if number == 2 else 0)
        at += len(part)
    return b'NSO0'.ljust(16, b'\0') + places + BUILD_ID + struct.pack('<3I', *map(len, parts)).ljust(0xA0, b'\0') + b''.join(parts)


def put(area, at, data):
    area[at:at + len(data)] = data


def reloc_module():
    """One relocation of each kind: tables at 0x1200 (RELA), 0x1300 (JMPREL) and 0x1400 (RELR) for words at 0x2100."""
    ro, data = bytearray(0x500), bytearray(0x300)
    put(ro, 0x100, b'MOD0' + struct.pack('<6i', 0x2000 - 0x1100, 0, 0, -0x1100, -0x1100, 0))
    for at, rows in ((0x200, [(0x2100, R_AARCH64_RELATIVE, 8), (0x2108, R_AARCH64_GLOB_DAT, 0)]), (0x300, [(0x2110, R_AARCH64_JUMP_SLOT, 0)])):
        put(ro, at, b''.join(struct.pack('<3Q', *row) for row in rows))
    put(ro, 0x400, struct.pack('<Q', 0x2118))
    # DT_RELA, DT_RELASZ, DT_JMPREL, DT_PLTRELSZ, DT_RELR, DT_RELRSZ
    put(data, 0, struct.pack('<14Q', 7, 0x1200, 8, 48, 23, 0x1300, 2, 24, 36, 0x1400, 35, 8, 0, 0))
    put(data, 0x118, struct.pack('<Q', 0x30))
    return pack(struct.pack('<4I', 0x14000002, 0x1100, 0x52802008, 0xD65F03C0), ro, data)


def compressed(raw):
    """The plain NSO raw with its three segments as LZ4 blocks."""
    head, body = bytearray(raw[:0x100]), b''
    struct.pack_into('<I', head, 0xC, 7)
    for i in range(3):
        start, _, size = struct.unpack_from('<3I', raw, 0x10 + 16 * i)
        block = lz4.block.compress(raw[start:start + size], store_size=False)
        struct.pack_into('<I', head, 0x10 + 16 * i, 0x100 + len(body))
        struct.pack_into('<I', head, 0x60 + 4 * i, len(block))
        body += block
    return bytes(head) + body


def module(dyn, ro=b'', bss=0x1000):
    """An NSO whose .rodata is MOD0 at 0x1000 and ro from 0x1100 on, with the dynamic entries dyn at 0x2000."""
    mod0 = (b'MOD0' + struct.pack('<6i', 0x1000, 0, 0, 0, 0, 0)).ljust(0x100, b'\0')
    return pack(struct.pack('<2I', 0, 0x1000), mod0 + ro, b''.join(struct.pack('<QQ', *e) for e in dyn), bss)


class NsoTest(unittest.TestCase):
    def load(self, raw):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / 'main'
            path.write_bytes(raw)
            return Nso(str(path))

    def test_fields(self):
        plain = self.load(reloc_module())
        for n in (plain, self.load(compressed(reloc_module()))):
            self.assertEqual((n.text, n.rodata, n.data, n.bss_size), ((0, 16), (0x1000, 0x500), (0x2000, 0x300), 0x1000))
            self.assertEqual(n.size, 0x4000)   # 0x3300 rounded up to a page
            self.assertEqual(n.image, plain.image)
            self.assertEqual(n.build_id, BUILD_ID.rstrip(b'\0').hex())
            self.assertEqual((n.dynamic, n.eh_start), (0x2000, 0))
            self.assertEqual(n.relocs, [(0x2100, R_AARCH64_RELATIVE, 0, 8), (0x2108, R_AARCH64_GLOB_DAT, 0, 0),
                                        (0x2110, R_AARCH64_JUMP_SLOT, 0, 0), (0x2118, R_AARCH64_RELATIVE, 0, 0x30)])
            self.assertEqual(n.syms, [])

    def test_relr_bitmaps(self):
        words = [0x2100, 1 << 1 | 1 << 63 | 1, 1 << 2 | 1, 0x2800]
        n = self.load(module([(DT_RELR, 0x1100), (DT_RELRSZ, 32), (DT_NULL, 0)], struct.pack('<4Q', *words)))
        at = [0x2100, 0x2108, 0x2108 + 62 * 8, 0x2108 + 64 * 8, 0x2800]
        self.assertEqual([r[0] for r in n.relocs], at)

    def test_symbols(self):
        ro = bytearray(0x200)
        put(ro, 0, b'\0lib.so\0used\0made\0')   # strings at 0x1100
        sym = struct.Struct('<IBBHQQ')
        put(ro, 0x40, sym.pack(0, 0, 0, 0, 0, 0) + sym.pack(8, 0x12, 0, 0, 0, 0) + sym.pack(13, 0x12, 0, 1, 0x40, 8))
        put(ro, 0x100, struct.pack('<2I', 1, 3))   # DT_HASH: one bucket, three chain words
        # DT_GNU_HASH: two buckets, symbols from 1 on, one bloom word; one chain of the symbols 1 and 2
        put(ro, 0x140, struct.pack('<4IQ2I2I', 2, 1, 1, 0, 0, 1, 0, 0x10, 0x21))
        base = [(DT_NEEDED, 1), (DT_STRTAB, 0x1100), (DT_SYMTAB, 0x1140)]
        for table in ((DT_HASH, 0x1200), (DT_GNU_HASH, 0x1240)):
            n = self.load(module(base + [table, (DT_NULL, 0)], bytes(ro)))
            self.assertEqual(n.needed, ['lib.so'])
            self.assertEqual(n.symbol_count(), 3)
            self.assertEqual(n.imports(), [('used', 0x12, 0, 0, 0)])
            self.assertEqual(n.exports(), [('made', 0x12, 1, 0x40, 8)])
        put(ro, 0x140 + 24, struct.pack('<2I', 0, 0))   # empty buckets: only the symbols before the first hashed one
        self.assertEqual(self.load(module(base + [table, (DT_NULL, 0)], bytes(ro))).symbol_count(), 1)

    def test_damaged_files(self):
        good = reloc_module()
        cut = compressed(good)
        for raw, message in ((b'', 'not an NSO'), (b'NRO0' + good[4:], 'not an NSO'), (good[:-1], 'ends inside .data'),
                             (cut[:0x100] + b'\xff' * (len(cut) - 0x100), r'\.text does not decompress'),
                             (good.replace(b'MOD0', b'MOD1'), 'no MOD0'),
                             (module([(DT_NEEDED, 0)] * 0x300, bss=0), 'no end')):
            with self.subTest(message), self.assertRaisesRegex(NsoError, message):
                self.load(raw)


if __name__ == '__main__':
    unittest.main()
