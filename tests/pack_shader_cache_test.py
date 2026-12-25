"""tools/pack_shader_cache.py on made-up caches: the format the game reads, adding to a pack, damaged files and packs,
and reading ahead, which may be faster and never different. Standard library only.

    python tests/pack_shader_cache_test.py
"""
import contextlib
import hashlib
import io
import random
import struct
import sys
import tempfile
import threading
import unittest
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import pack_shader_cache as packer  # noqa: E402

SUFFIX = {1: '.spv', 2: '.res.json', 3: '.use', 4: '.in'}
MIB = 1 << 20


def name(*seed):
    return hashlib.sha256(repr(seed).encode()).digest()


def game_reads(path):
    """{(kind, name): contents}, refusing what runtime/gfx_shader.c pack_open refuses."""
    data = path.read_bytes()
    magic, count, _ = struct.unpack_from('<8sII', data)
    assert magic == b'TKSPACK1'
    keys, contents = [], {}
    for i in range(count):
        entry_name, kind, size, offset = struct.unpack_from('<32sIIQ', data, 16 + 48 * i)
        assert 16 + 48 * count <= offset and offset + size <= len(data), 'contents outside the file'
        keys.append((kind, entry_name))
        contents[kind, entry_name] = data[offset:offset + size]
    assert keys == sorted(set(keys)), 'entries out of order'
    return contents


class CacheTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)
        self.cache = self.folder / 'shader-cache'
        self.cache.mkdir()
        self.pack_file = self.cache / packer.PACK
        output = contextlib.redirect_stdout(io.StringIO())
        self.output = output.__enter__()
        self.addCleanup(output.__exit__, None, None, None)

    def path(self, kind, key, cache=None):
        folder = (cache or self.cache) / ('in' if kind == 4 else '.')
        folder.mkdir(parents=True, exist_ok=True)
        return folder / (key.hex() + SUFFIX[kind])

    def fill(self, seeds, cache=None):
        """Four files per seed; returns what a pack of them has to hold."""
        held = {}
        for seed in seeds:
            for kind in SUFFIX:
                key = name(seed, kind)
                data = bytes([kind]) * 20 if kind == 3 else repr((seed, kind)).encode() * 9
                self.path(kind, key, cache).write_bytes(data)
                held[kind, key] = data
        return held


class PackTest(CacheTest):
    def test_all_files_go_in_and_nothing_else_is_touched(self):
        held = self.fill(range(40))
        strangers = [self.cache / 'notes.txt', self.cache / (name(1).hex() + '.code'),
                     self.cache / (name(2).hex() + '.in')]   # an input outside in/ is none
        for path in strangers:
            path.write_bytes(b'mine')
        self.assertEqual(packer.pack(self.cache), (160, 160, 0, self.pack_file.stat().st_size))
        self.assertEqual(game_reads(self.pack_file), held)
        self.assertEqual(sorted(self.cache.iterdir()), sorted([self.pack_file, *strangers]))

    def test_new_files_are_added_and_win(self):
        held = self.fill(['old'])
        packer.pack(self.cache)
        held |= self.fill(['new'])
        changed = 2, name('old', 2)
        self.path(*changed).write_bytes(b'changed')
        held[changed] = b'changed'
        self.assertEqual(packer.pack(self.cache)[:3], (8, 5, 0))
        self.assertEqual(game_reads(self.pack_file), held)

    def test_half_written_files_never_replace_or_enter(self):
        held = self.fill(['a'])
        packer.pack(self.cache)
        for kind, key in ((3, name('a', 3)), (3, name('b', 3))):
            self.path(kind, key).write_bytes(b'short')
        self.path(1, name('c', 1)).write_bytes(b'')
        self.assertEqual(packer.pack(self.cache)[:3], (4, 0, 2))
        self.assertEqual(game_reads(self.pack_file), held)
        self.assertTrue(self.path(3, name('b', 3)).exists(), 'deleted a file that is not in the pack')

    def test_keep(self):
        held = self.fill(['a'])
        packer.pack(self.cache, keep=True)
        self.assertEqual(game_reads(self.pack_file), held)
        self.assertTrue(all(self.path(*key).exists() for key in held))

    def test_nothing_new_leaves_the_pack_alone(self):
        self.fill(['a'])
        packer.pack(self.cache)
        before = self.pack_file.stat()
        self.assertEqual(packer.pack(self.cache), (4, 0, 0, before.st_size))
        self.assertEqual(self.pack_file.stat().st_mtime_ns, before.st_mtime_ns)

    def test_a_stopped_run_loses_nothing(self):
        held = self.fill(range(300))

        def stop(phase, done, total):
            raise KeyboardInterrupt
        with self.assertRaises(KeyboardInterrupt):
            packer.pack(self.cache, progress=stop)
        self.assertEqual([p for p in self.cache.iterdir() if p.name.startswith(packer.PACK)], [])
        self.assertTrue(all(self.path(*key).exists() for key in held))
        packer.pack(self.cache)
        self.assertEqual(game_reads(self.pack_file), held)


class DamagedPackTest(CacheTest):
    def test_it_is_made_anew(self):
        held = self.fill(['a'])
        entry = struct.pack('<32sIIQ', name('x'), 1, 10, 64)
        for what, damaged in {'garbage': b'garbage', 'no index': b'TKSPACK1' + struct.pack('<II', 4096, 0),
                              'half an index': b'TKSPACK1' + struct.pack('<II', 2, 0) + entry,
                              'contents missing': b'TKSPACK1' + struct.pack('<II', 1, 0) + entry}.items():
            with self.subTest(what):
                self.pack_file.write_bytes(damaged)
                packer.pack(self.cache, keep=True)
                self.assertEqual(game_reads(self.pack_file), held)

    def test_an_impossible_count_is_never_read(self):
        for count, file_size in ((0xFFFFFFFF, None), ((1 << 24) + 1, 1 << 40)):
            with self.subTest(count):
                f = mock.MagicMock(wraps=io.BytesIO(b'TKSPACK1' + struct.pack('<II', count, 0)))
                f.__enter__.return_value = f
                f.fileno = mock.Mock(return_value=0)
                size = mock.Mock(st_size=file_size or 16)
                with mock.patch.object(packer, 'open', return_value=f, create=True), \
                        mock.patch.object(packer.os, 'fstat', return_value=size):
                    self.assertEqual(packer.read_pack(self.pack_file), {})
                self.assertEqual([call.args for call in f.read.call_args_list], [(16,)])


class ReadAheadTest(CacheTest):
    def same_pack(self, seeds=range(120), **how):
        """Packs one cache file by file and a copy of it with 8 readers; the bytes have to be the same."""
        self.fill(seeds)
        other = self.folder / 'other'
        self.fill(seeds, other)
        expected = packer.pack(self.cache, read_workers=1)
        self.assertEqual(packer.pack(other, read_workers=8), expected)
        self.assertEqual((other / packer.PACK).read_bytes(), self.pack_file.read_bytes())

    def test_same_pack_as_file_by_file(self):
        self.same_pack()

    def test_threads_that_do_not_start(self):
        started = []

        def submit(pool, work, *args):
            if len(started) > 40:
                raise RuntimeError("can't start new thread")
            started.append(args)
            return real(pool, work, *args)
        real = ThreadPoolExecutor.submit
        with mock.patch.object(ThreadPoolExecutor, 'submit', submit):
            self.same_pack()
        self.assertIn('file by file', self.output.getvalue())

    def test_threads_without_memory(self):
        calls, real, main = [0], packer.read_loose, threading.current_thread()

        def read(path):
            if threading.current_thread() is not main:
                calls[0] += 1
                if calls[0] > 30:
                    raise MemoryError
            return real(path)
        with mock.patch.object(packer, 'read_loose', read):
            self.same_pack()
        self.assertIn('file by file', self.output.getvalue())

    def test_it_stays_within_its_limits(self):
        r = random.Random(5)
        files = [(i, i, r.choice([1, MIB, 9 * MIB, 31 * MIB, 100 * MIB])) for i in range(200)]
        held = set()   # read, or being read, and not yet handed out

        class Pool:
            def __init__(self, workers):
                pass

            def submit(self, work, path):
                held.add(path)
                return mock.Mock(cancelled=lambda: False, result=lambda: b'%d' % path)

            def shutdown(self, **_):
                pass
        with mock.patch.object(packer, 'ThreadPoolExecutor', Pool):
            for i, (key, data) in enumerate(packer.ReadAhead(files, 8, 32 * MIB).contents()):
                self.assertEqual((key, data), (i, b'%d' % i))
                self.assertLessEqual(len(held), 16)
                self.assertTrue(sum(files[h][2] for h in held) <= 32 * MIB or len(held) == 1, held)
                held.remove(key)

    def test_how_many_readers(self):
        plenty = 8 << 30
        for cpus, readers in {None: 1, 1: 1, 2: 1, 4: 2, 6: 3, 16: 8, 64: 8}.items():
            self.assertEqual(packer.read_workers(cpus, plenty), readers)
            self.assertEqual(packer.read_workers(cpus, None), readers)
        self.assertEqual(packer.read_workers(16, packer.LOW_FREE_RAM), 8)
        self.assertEqual(packer.read_workers(16, packer.LOW_FREE_RAM - 1), 1)
        with mock.patch.object(packer.hostmem, 'available_ram', side_effect=OSError):
            self.assertGreaterEqual(packer.machine_read_workers()[0], 1)


if __name__ == '__main__':
    unittest.main()
