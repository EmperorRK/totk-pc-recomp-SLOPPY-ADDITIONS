"""Tests for installer/romfslite.py (TKMM's RomfsLiteEX export joined into romfs) and the merge step that runs it."""
import os
import subprocess
import sys
import tempfile
import types
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))

from installer import romfslite  # noqa: E402
from installer.core import buildparts, modparts  # noqa: E402
from installer.core.engine import Engine  # noqa: E402


def put(p, data=b'x'):
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_bytes(data)


def tree(root):
    return {p.relative_to(root).as_posix(): p.read_bytes() for p in Path(root).rglob('*') if p.is_file()}


def lz4_literals(data):
    """data as one LZ4 block of literals."""
    n, head = len(data), b''
    if n < 15:
        head = bytes([n << 4])
    else:
        head, rest = b'\xf0', n - 15
        head += b'\xff' * (rest // 255) + bytes([rest % 255])
    return head + data


def nso(rodata, packed):
    seg = lz4_literals(rodata) if packed else rodata
    h = bytearray(0x100)
    h[:4] = b'NSO0'
    h[0x0C] = 2 if packed else 0
    for at, v in ((0x20, 0x100), (0x28, len(rodata)), (0x64, len(seg))):
        h[at:at + 4] = v.to_bytes(4, 'little')
    return bytes(h) + seg


class JoinTest(unittest.TestCase):
    def setUp(self):
        t = tempfile.TemporaryDirectory()
        self.addCleanup(t.cleanup)
        self.dest = Path(t.name)
        self.mod = self.dest / 'mods' / 'ZGW'

    def export(self, root=None):
        lite = (root or self.mod) / 'RomfsLiteEX'
        put(lite / 'TKMM001/Pack/Actor/a.pack.zs', b'one')
        put(lite / 'TKMM001/UI/both.bin', b'first')
        put(lite / 'TKMM002/UI/both.bin', b'second')
        put(lite / 'TKMM010/UI/ten.bin', b'ten')

    JOINED = {'Pack/Actor/a.pack.zs': b'one', 'UI/both.bin': b'first', 'UI/ten.bin': b'ten'}

    def test_parts_become_romfs(self):
        self.export()
        seen = []
        r = romfslite.join(self.mod, lambda d, t: seen.append((d, t)))
        self.assertEqual((r['files'], r['duplicates'], seen[-1]), (3, 1, (4, 4)))
        self.assertEqual(tree(self.mod / 'romfs'), self.JOINED)
        self.assertFalse((self.mod / 'RomfsLiteEX').exists() or (self.mod / romfslite.JOINING).exists())
        self.assertIsNone(romfslite.join(self.mod))

    def test_atmosphere_layout(self):
        root = self.mod / 'atmosphere' / 'contents' / romfslite.TITLE
        self.export(root)
        romfslite.join(self.mod)
        self.assertEqual(tree(root / 'romfs'), self.JOINED)

    def test_parts_win_over_a_plain_romfs(self):
        self.export()
        put(self.mod / 'romfs/UI/both.bin', b'plain')
        put(self.mod / 'romfs/own.bin', b'own')
        romfslite.join(self.mod)
        self.assertEqual(tree(self.mod / 'romfs'), {**self.JOINED, 'own.bin': b'own'})

    def test_newer_export_replaces_the_joined_one(self):
        put(self.mod / 'RomfsLiteEX/TKMM001/gone.bin')
        romfslite.join(self.mod)
        self.export()
        romfslite.join(self.mod)
        self.assertEqual(tree(self.mod / 'romfs'), self.JOINED)

    def test_every_interruption_goes_on(self):
        class Stop(Exception):
            pass
        for again in (False, True):
            for stop_at in range(40):
                mod = self.dest / 'mods' / f'M{again}{stop_at}'
                if again:
                    put(mod / 'RomfsLiteEX/TKMM001/gone.bin')
                    romfslite.join(mod)
                self.export(mod)
                calls = [0]

                def retry(action, what):
                    if calls[0] == stop_at:
                        raise Stop
                    calls[0] += 1
                    return action()
                try:
                    romfslite.join(mod, retry=retry)
                    finished = True
                except Stop:
                    finished = False
                    self.assertTrue(romfslite.parts_root(mod), 'unfinished work must still be seen')
                    romfslite.join(mod)
                self.assertEqual(tree(mod / 'romfs'), self.JOINED, (again, stop_at))
                if finished:
                    break
            self.assertTrue(finished)

    def test_switch_only_plugins_leave(self):
        self.export()
        zgw = nso(b'ZGW_Exefs says UltraCam', True)
        for packed in (False, True):
            put(self.mod / 'exefs/subsdk2', zgw)
            put(self.mod / 'exefs/subsdk3', nso(b'the UltraCam plugin with some text', packed))
            put(self.mod / 'exefs/subsdk4', nso(b'wxlm', packed))
            put(self.mod / 'exefs/subsdk5', nso(b'another mod', packed))
            put(self.mod / 'RomfsLiteEX/TKMM001/a')
            r = romfslite.join(self.mod)
            self.assertEqual(r['skipped'], [('subsdk3', 'UltraCam'), ('subsdk4', 'WiiXLaunch')])
            self.assertEqual(sorted(p.name for p in (self.mod / 'exefs').iterdir()), ['subsdk2', 'subsdk5'])
            self.assertEqual(sorted(p.name for p in (self.mod / 'switch-only').iterdir()), ['subsdk3', 'subsdk4'])

    @unittest.skipUnless(os.name == 'nt', 'junctions')
    def test_a_junction_is_left_alone(self):
        other = self.dest / 'tkmm' / 'Merged'
        self.export(other)
        before = tree(other)
        self.mod.mkdir(parents=True)
        subprocess.run(['cmd', '/c', 'mklink', '/J', str(self.mod / 'RomfsLiteEX'), str(other / 'RomfsLiteEX')],
                       check=True, capture_output=True)
        with self.assertRaises(romfslite.PartsError):
            romfslite.join(self.mod)
        self.assertEqual(tree(other), before)

    def test_split_mods_skips_disabled(self):
        self.export()
        put(self.dest / 'mods/Plain/romfs/a')
        self.assertEqual([p.name for p in romfslite.split_mods(self.dest)], ['ZGW'])
        self.assertEqual(romfslite.split_mods(self.dest, {'ZGW'}), [])

    def test_merge_part_joins_split_mods(self):
        self.export()
        class _Merge(modparts.Merge):
            needs = after = ()
        part = _Merge(buildparts.Kit(ROOT), '1.4.3', 'en-US')
        self.assertFalse(part.ready(self.dest))
        warnings = Engine(self.dest, [part]).run()
        self.assertEqual(warnings, {})
        self.assertEqual(tree(self.mod / 'romfs'), self.JOINED)

    def test_failure_warns_mod_link(self):
        self.export()
        class _Merge(modparts.Merge):
            needs = after = ()
        part = _Merge(buildparts.Kit(ROOT), '1.4.3', 'en-US')
        with mock.patch.object(romfslite, 'join', side_effect=romfslite.PartsError('why')):
            warnings = Engine(self.dest, [part]).run()
        self.assertIn('mods', warnings)
        self.assertEqual(warnings['mods'].reason, 'mod_link')

    def test_skin_source_in_atmosphere_layout(self):
        root = self.mod / 'atmosphere' / 'contents' / romfslite.TITLE
        put(root / 'romfs/TexToGo/ZeldaV3_RaulSkin_Alb.0.txtg')
        part = modparts.Zgw(buildparts.Kit(ROOT), '1.4.3', 'en-US', self.dest)
        self.assertEqual(part.mod(), ('ZGW', root / 'romfs'))


if __name__ == '__main__':
    unittest.main()
