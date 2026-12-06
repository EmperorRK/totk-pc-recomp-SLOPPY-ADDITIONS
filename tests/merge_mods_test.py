"""Unit tests for installer/merge.py (discovery, FNV-1a stamp key, calibration) and guilogic.Model live ETA."""
import os
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))

from installer import merge  # noqa: E402
from installer.guilogic import Catalog, Model  # noqa: E402


class MergeDiscoveryTest(unittest.TestCase):
    def test_order_and_disabled(self):
        with tempfile.TemporaryDirectory() as td:
            dest = Path(td)
            mods = dest / 'mods'
            mods.mkdir()
            (mods / 'b.tkcl').write_bytes(b'12345')
            (mods / 'a.tkcl').write_bytes(b'123')
            (mods / 'c.tkcl').write_bytes(b'1234567')
            (mods / 'folder_mod').mkdir()
            (dest / 'totk.ini').write_text('[mods]\nmods_order = c.tkcl|a.tkcl\nmods_disabled = a.tkcl\n',
                                            encoding='utf-8')
            found = merge.discover_tkcl_mods(dest)
            self.assertEqual([m.name for m in found], ['c.tkcl', 'b.tkcl'])
            self.assertEqual([m.size for m in found], [7, 5])

    @unittest.skipIf(os.name == 'nt', 'a Windows file name cannot hold "|"')
    def test_pipe_in_name_is_skipped(self):
        # runtime/mods.c marks a .tkcl whose name holds '|' as MOD_BAD_NAME and leaves it out of the merge key.
        with tempfile.TemporaryDirectory() as td:
            dest = Path(td)
            (dest / 'mods').mkdir()
            (dest / 'mods' / 'bad|name.tkcl').write_bytes(b'123')
            (dest / 'mods' / 'good.tkcl').write_bytes(b'1234')
            found = merge.discover_tkcl_mods(dest)
            self.assertEqual([m.name for m in found], ['good.tkcl'])

    def test_mods_key_matches_c_fnv(self):
        inputs = [merge.TkclInput('ZGW-1.0.8.tkcl', Path('ZGW-1.0.8.tkcl'), 2680077376, 0)]
        k = merge.mods_key(inputs)
        self.assertEqual(len(k), 8)
        # Recompute independently matching runtime/mods.c resolve_merged_archives()
        h = 0x811C9DC5
        for b in b'ZGW-1.0.8.tkcl\x002680077376\x00':
            h = ((h ^ b) * 0x01000193) & 0xFFFFFFFF
        self.assertEqual(k, f'{h:08X}')

    def test_stamp_round_trip_and_staleness(self):
        with tempfile.TemporaryDirectory() as td:
            dest = Path(td)
            (dest / 'mods').mkdir()
            (dest / 'mods' / 'a.tkcl').write_bytes(b'hello')
            inputs = merge.discover_tkcl_mods(dest)
            self.assertTrue(merge.pending_merge(dest))

            mroot = merge.merged_root(dest)
            (mroot / 'romfs').mkdir(parents=True)
            merge.write_stamp(mroot, inputs, 'abc123', {'game_version': 121, 'written_files': 10, 'written_bytes': 100})
            self.assertTrue(merge.merge_is_current(dest, inputs, 'abc123'))
            self.assertFalse(merge.merge_is_current(dest, inputs, 'different_helper_id'))

            # Changing archive size invalidates the stamp immediately
            (dest / 'mods' / 'a.tkcl').write_bytes(b'hello world')
            inputs2 = merge.discover_tkcl_mods(dest)
            self.assertFalse(merge.merge_is_current(dest, inputs2, 'abc123'))

    def test_calibration_ema(self):
        with tempfile.TemporaryDirectory() as td:
            dest = Path(td)
            merge.update_calibration(dest, 100_000_000, 10.0)   # 10 MB/s
            merge.update_calibration(dest, 200_000_000, 10.0)   # 20 MB/s -> EMA = 0.4*20 + 0.6*10 = 14.0
            bench = merge._load_bench(dest)
            self.assertEqual(bench['runs'], 2)
            self.assertAlmostEqual(bench['mb_per_s'], 14.0, places=1)


class LiveEtaTest(unittest.TestCase):
    def test_byte_weighted_eta_progression(self):
        cat = Catalog('en')
        m = Model()
        m.apply({'type': 'step', 'step': 'merge_mods', 'state': 'started', 't': 0.0})
        m.apply({'type': 'progress', 'step': 'merge_mods', 'phase': 'merge',
                 'done': 10, 'total': 1000, 'unit': 'files',
                 'bytes_done': 10_000_000, 'bytes_total': 1_000_000_000, 'est_s': 50.0, 't': 0.5})
        # Early (<2.5s and <3%): estimating
        self.assertEqual(m.eta_text(cat), cat('ui.eta_estimating'))

        # Advance smoothly at 20 MB/s (50s total)
        m.apply({'type': 'progress', 'step': 'merge_mods', 'phase': 'merge',
                 'done': 200, 'total': 1000, 'unit': 'files',
                 'bytes_done': 200_000_000, 'bytes_total': 1_000_000_000, 'est_s': 50.0, 't': 10.0})
        eta = m.eta_seconds()
        self.assertIsNotNone(eta)
        self.assertGreater(eta, 30.0)
        self.assertLess(eta, 50.0)
        self.assertIn('remaining', m.eta_text(cat).lower())

        # Done clears ETA
        m.apply({'type': 'step', 'step': 'merge_mods', 'state': 'done', 'seconds': 48.0, 't': 48.0})
        self.assertIsNone(m.eta_seconds())
        self.assertEqual(m.eta_text(cat), '')


if __name__ == '__main__':
    unittest.main()
