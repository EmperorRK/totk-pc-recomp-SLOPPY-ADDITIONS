"""installer/core: the AES calls against published test vectors, and package reading with made-up files (no game data).

    python tests/setup_core_reader_test.py
"""
import random
import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from installer.core import aes  # noqa: E402
from installer.core.gamefiles import Keys, Package, Trouble  # noqa: E402
from installer.core.packed import Damaged, Packed  # noqa: E402

KEY = bytes.fromhex('2b7e151628aed2a6abf7158809cf4f3c')   # NIST SP 800-38A
TEXT = bytes.fromhex('6bc1bee22e409f96e93d7e117393172a')


def package(files):
    names, table, body = b'', b'', b''
    for name, data in files.items():
        table += struct.pack('<QQII', len(body), len(data), len(names), 0)
        names, body = names + name.encode() + b'\0', body + data
    return struct.pack('<4sIII', b'PFS0', len(files), len(names), 0) + table + names + body


class Reader(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.keys = Keys(self.file('keys', b'header_key = ' + b'00' * 32 + b'\nnot a key line\n'))

    def file(self, name, data):
        path = Path(self.tmp.name, name)
        path.write_bytes(data)
        return path

    def reason(self, call):
        with self.assertRaises(Trouble) as caught:
            call()
        return caught.exception.reason

    def test_aes_vectors(self):
        self.assertEqual(aes.ecb(KEY, bytes.fromhex('3ad77bb40d7a3660a89ecaf32466ef97')), TEXT)
        start = bytes.fromhex('f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff')
        block = int.from_bytes(start[8:], 'big')
        self.assertEqual(aes.Counter(KEY).decrypt(start[:8], block * 16, bytes.fromhex('874d6191b620e3261bef6864990db6ce')),
                         TEXT)
        self.assertEqual(aes.xts(b'\x11' * 16 + b'\x22' * 16, bytes.fromhex(   # IEEE 1619 vector 2
            'c454185e6a16936e39334038acef838bfb186fff7480adc4289382ecd6d394f0'), 0x3333333333 << 88, 32), b'\x44' * 32)

    def test_listing_and_wrong_files(self):
        data = package({'a.nca': b'x' * 700, 'b.tik': b'yy'})
        with Package(self.file('good', data), self.keys) as p:
            self.assertEqual((p.kind, [size for _, size in p.entries.values()]), ('nsp', [700, 2]))
        self.assertEqual(self.reason(lambda: Package(self.file('short', data[:-100]), self.keys)), 'damaged')
        self.assertEqual(self.reason(lambda: Package(self.file('text', b'hello' * 200), self.keys)), 'not_a_package')
        with Package(self.file('packed', package({'a.ncz': b'x' * 700})), self.keys) as p:
            self.assertEqual(self.reason(p.program), 'damaged')
        with Package(self.file('zeros', package({'a.nca': bytes(0xC00)})), self.keys) as p:
            self.assertIn(self.reason(p.program), ('keys_wrong',))

    def packed(self, blocks):
        """A made-up archive: a plain section, two encrypted ones, and the same compressed."""
        try:
            from compression import zstd
        except ImportError:
            self.skipTest('needs Python 3.14')
        rnd = random.Random(1)
        body = b''.join(rnd.randbytes(5000) + bytes(9000) + b'text ' * 1000 for _ in range(12))
        body = body[:len(body) // 16 * 16]
        cuts = [0, 32768, 100000 // 16 * 16, len(body)]
        table, whole = b'', bytearray(body)
        for i, (kind, prefix) in enumerate(((1, bytes(8)), (3, b'12345678'), (4, b'abcdefgh'))):
            start, end = 0x4000 + cuts[i], 0x4000 + cuts[i + 1]
            table += struct.pack('<QQQQ16s16s', start, end - start, kind, 0, KEY, prefix + bytes(8))
            if kind != 1:
                whole[cuts[i]:cuts[i + 1]] = aes.Counter(KEY).decrypt(prefix, start, body[cuts[i]:cuts[i + 1]])
        head = rnd.randbytes(0x4000)
        data = head + struct.pack('<8sQ', b'NCZSECTN', 3) + table
        if blocks:
            parts = [body[i:i + 16384] for i in range(0, len(body), 16384)]
            small = [c if len(c := zstd.compress(p)) < len(p) else p for p in parts]
            data += struct.pack('<8sBBBBIQ', b'NCZBLOCK', 2, 1, 0, 14, len(parts), len(body))
            data += struct.pack(f'<{len(small)}I', *map(len, small)) + b''.join(small)
        else:
            data += zstd.compress(body)
        return head + bytes(whole), data

    def test_compressed_archives(self):
        for blocks in (False, True):
            whole, data = self.packed(blocks)
            archive = Packed(lambda at, size: data[at:at + size], len(data), self.tmp.name)
            self.addCleanup(archive.close)
            self.assertEqual((archive.size, archive.stream), (len(whole), not blocks))
            for at, size in ((0, 100), (0x3FF0, 40), (150003, 5000), (0x4000 + 32760, 17), (7, len(whole) - 7), (0, len(whole))):
                self.assertEqual(archive.read(at, size), whole[at:at + size], (blocks, at, size))
            short = Packed(lambda at, size: data[:-9000][at:at + size], len(data) - 9000, self.tmp.name)
            self.addCleanup(short.close)
            with self.assertRaises(Damaged):
                short.read(0, len(whole))

    def test_keys(self):
        self.assertEqual(self.reason(lambda: Keys(self.file('none', b''))), 'keys_no_header_key')
        self.assertEqual(self.reason(lambda: self.keys.numbered('titlekek', 3)), 'keys_too_old')


if __name__ == '__main__':
    unittest.main()
