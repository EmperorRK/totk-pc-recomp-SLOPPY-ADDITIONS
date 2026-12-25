"""Unit tests for installer/merge.py (discovery, FNV-1a stamp key, calibration) and guilogic.Model live ETA."""
import os
import re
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

    def test_keys_above_the_first_section_count(self):
        # The game's section headers only group (runtime/cfg.c), so its order there is the order.
        with tempfile.TemporaryDirectory() as td:
            dest = Path(td)
            (dest / 'totk.ini').write_text('mods_order = b|a\n[display]\nTOTK_MODS_DISABLED = c\n[mods]\nmods_no_code =\n',
                                           encoding='utf-8')
            self.assertEqual(merge.read_ini_mods(dest), (['b', 'a'], {'c'}, 'auto'))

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

    def test_runtime_key_matches_c_fnv(self):
        inputs = [merge.TkclInput('ZGW-1.0.8.tkcl', Path('ZGW-1.0.8.tkcl'), 2680077376, 0)]
        with tempfile.TemporaryDirectory() as td:
            k = merge.runtime_key(Path(td), inputs, False)
        self.assertEqual(len(k), 8)
        # Recompute independently matching runtime/mods_merge.c mods_merge_resolve()
        h = 0x811C9DC5
        for b in b'\0\0ZGW-1.0.8.tkcl\x002680077376\x00':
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
            pid = merge.prepare_id(inputs[0], 'abc123')
            folder = merge.prepared_dir(dest, pid)
            (folder / 'romfs').mkdir(parents=True)
            (folder / merge.INDEX_NAME).touch()
            (folder / merge.PREPARE_STAMP).write_text('game=\n')
            merge.write_stamp(mroot, inputs, 'abc123', merge.archives_key(inputs, 'abc123'),
                              {'a.tkcl': pid}, 0, [], [])
            self.assertTrue(merge.merge_is_current(dest, inputs, 'abc123'))
            self.assertFalse(merge.merge_is_current(dest, inputs, 'different_helper_id'))

            # Changing archive size invalidates the stamp immediately
            (dest / 'mods' / 'a.tkcl').write_bytes(b'hello world')
            inputs2 = merge.discover_tkcl_mods(dest)
            self.assertFalse(merge.merge_is_current(dest, inputs2, 'abc123'))

    def test_prepare_settings_and_missing_index(self):
        with tempfile.TemporaryDirectory() as td:
            dest = Path(td)
            (dest / 'mods').mkdir()
            (dest / 'mods/a.tkcl').touch()
            (dest / 'totk.ini').write_text('[language]\nlang = de\n[mods]\nmods_options = a.tkcl=\n')
            m, = merge.discover_all_tkcl(dest)
            self.assertEqual(merge.game_locale(dest), 'EUde')
            self.assertEqual(merge.read_ini_mod_options(dest), {'a.tkcl': ''})
            pid = merge.prepare_id(m, '', 'EUde', '')
            self.assertNotEqual(pid, merge.prepare_id(m, '', 'EUde'))
            self.assertNotEqual(pid, merge.prepare_id(m, '', 'USen', ''))
            folder = merge.prepared_dir(dest, pid)
            (folder / 'romfs').mkdir(parents=True)
            (folder / merge.PREPARE_STAMP).write_text('game=\n')
            self.assertEqual(merge.unprepared(dest), [m])
            (folder / merge.INDEX_NAME).touch()
            self.assertFalse(merge.unprepared(dest))

    def test_mixed_priority_and_same_size_folder_edit(self):
        with tempfile.TemporaryDirectory() as td:
            dest = Path(td)
            folder = dest / 'mods/B/RomFS'
            folder.mkdir(parents=True)
            pack = folder / 'test.pack.zs'
            pack.write_bytes(b'abc')
            (dest / 'mods/A.tkcl').touch()
            inputs = merge.discover_tkcl_mods(dest)
            indexes = {'A.tkcl': {pack.name: '3:123', 'sound.bwav': '1:234'}}
            (folder / 'sound.bwav').touch()
            shared, _, before = merge.folder_conflicts(dest, indexes)
            self.assertEqual(shared, [pack.name])
            key = merge.runtime_key(dest, inputs, True)
            (dest / 'totk.ini').write_text('[mods]\nmods_order = B|A.tkcl\n')
            self.assertNotEqual(key, merge.runtime_key(dest, inputs, True))
            t = pack.stat().st_mtime + 5
            pack.write_bytes(b'def')
            os.utime(pack, (t, t))
            self.assertNotEqual(before, merge.folder_conflicts(dest, indexes)[2])
            (dest / 'totk.ini').write_text('[mods]\nmods_disabled = B\n')
            self.assertFalse(merge.folder_conflicts(dest, indexes)[0])

    def test_sound_and_effect_tables_are_shared_files(self):
        # Two folder mods with sounds or effects of their own each ship the game's whole table; the merge combines them.
        with tempfile.TemporaryDirectory() as td:
            dest = Path(td)
            paths = ['ELink2/elink2.Product.110.belnk.zs', 'SLink2/slink2.Product.110.bslnk.zs']
            for name in ('A', 'B'):
                for rel in paths:
                    f = dest / 'mods' / name / 'romfs' / rel
                    f.parent.mkdir(parents=True, exist_ok=True)
                    f.write_bytes(name.encode())
            self.assertEqual(merge.folder_conflicts(dest)[0], paths)

    def test_mergeable_types_match_the_game(self):
        source = (ROOT / 'runtime/mods_merge.c').read_text(encoding='utf-8')
        table = source.split('merge_exts[] = {', 1)[1].split('};', 1)[0]
        self.assertEqual(tuple(re.findall(r'"([^"]+)"', table)), merge.MERGEABLE_EXTS)

    def test_calibration_ema(self):
        with tempfile.TemporaryDirectory() as td:
            dest = Path(td)
            merge.update_calibration(dest, 100_000_000, 10.0)   # 10 MB/s
            merge.update_calibration(dest, 200_000_000, 10.0)   # 20 MB/s -> EMA = 0.4*20 + 0.6*10 = 14.0
            bench = merge._load_bench(dest)
            self.assertEqual(bench['runs'], 2)
            self.assertAlmostEqual(bench['mb_per_s'], 14.0, places=1)


class PortugueseBaseLayerTest(unittest.TestCase):
    """The imported Portuguese text sits under the mods: with Portuguese chosen on 1.2.1 the merge targets EUen, starts
    from the imported archive and takes a folder mod's message archive (any locale) in."""

    def make(self, td, lang, *, pack=True, version=None):
        dest = Path(td)
        romfs = dest / 'mods/ZGW/romfs'
        (romfs / 'Mals').mkdir(parents=True)
        (romfs / 'Mals/USen.Product.121.sarc.zs').write_bytes(b'zgw text')
        (romfs / 'Event').mkdir()
        (romfs / 'Event/Dye.bfevfl.zs').write_bytes(b'flow')
        (dest / 'romfs').mkdir()
        (dest / 'romfs/romfs.bin').write_bytes(b'game')
        if pack:
            merge.ptbr_pack_path(dest).parent.mkdir(parents=True)
            merge.ptbr_pack_path(dest).write_bytes(b'portugues')
        (dest / 'totk.ini').write_text(f'[language]\nlang = {lang}\n', encoding='utf-8')
        if version:
            (dest / 'totk-install.json').write_text(f'{{"format": 1, "version": "{version}", "steps": {{}}}}', encoding='utf-8')
        return dest

    def test_locale_and_base(self):
        with tempfile.TemporaryDirectory() as td:
            dest = self.make(td, 'pt-BR')
            self.assertEqual(merge.game_locale(dest), 'EUen')
            self.assertEqual(merge.ptbr_base(dest), merge.ptbr_pack_path(dest))
            (dest / 'totk.ini').write_text('[language]\nlang = pt\n', encoding='utf-8')
            self.assertEqual(merge.game_locale(dest), 'EUen')
            self.assertIsNotNone(merge.ptbr_base(dest))
        with tempfile.TemporaryDirectory() as td:
            # English (EUen) with the import present: the mods' text stays on the game's English
            dest = self.make(td, 'en-GB')
            self.assertEqual(merge.game_locale(dest), 'EUen')
            self.assertIsNone(merge.ptbr_base(dest))
        with tempfile.TemporaryDirectory() as td:
            # 1.4.3 ships Brazilian Portuguese (USpt) itself
            dest = self.make(td, 'pt-BR', version='1.4.3')
            self.assertEqual(merge.game_locale(dest), 'USpt')
            self.assertIsNone(merge.ptbr_base(dest))

    def test_one_folder_mod_merges_onto_portuguese(self):
        with tempfile.TemporaryDirectory() as td:
            dest = self.make(td, 'pt-BR')
            shared, involved, items = merge.folder_conflicts(dest)
            self.assertEqual(shared, [merge.PTBR_TARGET])
            self.assertEqual([f.name for f in involved], ['ZGW'])
            self.assertEqual([rel for rel, _ in items[0][1]], ['Mals/USen.Product.121.sarc.zs'])
        with tempfile.TemporaryDirectory() as td:
            # without the import the game reads its British English (EUen): the mod's US English text merges onto it
            # (TextBaseLayerTest); in US English, which the mod ships, one folder mod merges nothing
            self.assertEqual(merge.folder_conflicts(self.make(td, 'pt-BR', pack=False))[0], [merge.PTBR_TARGET])
            self.assertIsNone(merge.ptbr_base(Path(td)))
        with tempfile.TemporaryDirectory() as td:
            self.assertFalse(merge.folder_conflicts(self.make(td, 'en-US'))[0])

    def test_archive_and_folder_share_the_text(self):
        with tempfile.TemporaryDirectory() as td:
            dest = self.make(td, 'pt-BR')
            indexes = {'A.tkcl': {merge.PTBR_TARGET: '9:1', 'Pack/X.pack.zs': '3:2'}}
            self.assertEqual(merge.folder_conflicts(dest, indexes)[0], [merge.PTBR_TARGET])

    def test_keys_follow_the_layer(self):
        with tempfile.TemporaryDirectory() as td:
            dest = self.make(td, 'pt-BR')
            _, _, items = merge.folder_conflicts(dest)
            game, key = merge.game_key(dest), merge.mods_key([], 'EUen', None, items, dest=dest)
            self.assertIn('|ptbr=', game)
            (dest / 'totk.ini').write_text('[language]\nlang = en-GB\n', encoding='utf-8')
            self.assertNotIn('|ptbr=', merge.game_key(dest))
            self.assertNotEqual(key, merge.mods_key([], 'EUen', None, items, dest=dest))
            (dest / 'totk.ini').write_text('[language]\nlang = pt-BR\n', encoding='utf-8')
            merge.ptbr_pack_path(dest).write_bytes(b'portugues, outra vez')
            self.assertNotEqual(game, merge.game_key(dest))
            self.assertNotEqual(key, merge.mods_key([], 'EUen', None, items, dest=dest))
            merge.ptbr_pack_path(dest).unlink()
            # without the import the game reads its British English, and the mod's text merges onto that instead
            self.assertNotIn('|ptbr=', merge.game_key(dest))
            self.assertNotEqual(key, merge.mods_key([], 'EUen', None, merge.folder_conflicts(dest)[2], dest=dest))


class TextBaseLayerTest(unittest.TestCase):
    """The game's text for its language sits under the mods: a folder mod that ships message archives for other
    languages only (the ZGW converter's mods\\ZGW has Mals/USen alone) is merged onto the archive the game reads, so its
    added menus such as the dye shop's Advanced Customisation reach every language."""

    def make(self, td, lang, *, mals=('USen',), version=None, index=None):
        dest = Path(td)
        romfs = dest / 'mods/ZGW/romfs'
        (romfs / 'Mals').mkdir(parents=True)
        for loc in mals:
            (romfs / f'Mals/{loc}.Product.121.sarc.zs').write_bytes(b'zgw text ' + loc.encode())
        (romfs / 'Pack').mkdir()
        (romfs / 'Pack/Zgw.pack.zs').write_bytes(b'pack')
        (dest / 'romfs').mkdir()
        (dest / 'romfs/romfs.bin').write_bytes(b'game')
        if index is not None:
            files = ',\n'.join(f'{{"path": "{p}", "offset": 0, "size": 1}}' for p in index)
            (dest / 'romfs/index.json').write_text(f'{{"status": "pass", "files": [\n{files}\n]}}', encoding='utf-8')
        if lang is not None:
            (dest / 'totk.ini').write_text(f'[language]\nlang = {lang}\n', encoding='utf-8')
        if version:
            (dest / 'totk-install.json').write_text(f'{{"format": 1, "version": "{version}", "steps": {{}}}}',
                                                     encoding='utf-8')
        return dest

    def test_each_language_reads_its_archive(self):
        for lang, target in (('es', 'Mals/EUes.Product.121.sarc.zs'), ('es-419', 'Mals/USes.Product.121.sarc.zs'),
                             ('en-GB', 'Mals/EUen.Product.121.sarc.zs'), ('fr-CA', 'Mals/USfr.Product.121.sarc.zs'),
                             ('ja', 'Mals/JPja.Product.121.sarc.zs'), ('zh-Hant', 'Mals/TWzh.Product.121.sarc.zs')):
            with self.subTest(lang=lang), tempfile.TemporaryDirectory() as td:
                dest = self.make(td, lang)
                self.assertEqual(merge.text_target(dest), target)
                self.assertTrue(merge.text_base_needed(dest))
                shared, involved, items = merge.folder_conflicts(dest)
                self.assertEqual(shared, [target])
                self.assertEqual([f.name for f in involved], ['ZGW'])
                # only the messages take part: the mod's other files are served as they are
                self.assertEqual([rel for rel, _ in items[0][1]], ['Mals/USen.Product.121.sarc.zs'])

    def test_mod_language_needs_no_merge(self):
        for lang in ('en-US', None):   # no language set: the setup and the game's merge check take US English
            with self.subTest(lang=lang), tempfile.TemporaryDirectory() as td:
                dest = self.make(td, lang)
                self.assertFalse(merge.text_base_needed(dest))
                self.assertEqual(merge.folder_conflicts(dest), ([], [], []))
        with tempfile.TemporaryDirectory() as td:
            # a mod that ships the language's own archive replaces it whole, as before
            dest = self.make(td, 'es', mals=('USen', 'EUes'))
            self.assertFalse(merge.text_base_needed(dest))
            self.assertEqual(merge.folder_conflicts(dest), ([], [], []))
        with tempfile.TemporaryDirectory() as td:
            # a folder mod without messages, or switched off, leaves the game's text alone
            dest = self.make(td, 'es', mals=())
            self.assertFalse(merge.text_base_needed(dest))
            dest = Path(td)
            (dest / 'mods/ZGW/romfs/Mals/USen.Product.121.sarc.zs').write_bytes(b'zgw')
            self.assertTrue(merge.text_base_needed(dest))
            (dest / 'totk.ini').write_text('[language]\nlang = es\n[mods]\nmods_disabled = ZGW\n', encoding='utf-8')
            self.assertFalse(merge.text_base_needed(dest))
            self.assertEqual(merge.folder_conflicts(dest), ([], [], []))

    def test_target_follows_the_game_files(self):
        with tempfile.TemporaryDirectory() as td:
            # 1.4.3 names its archives Product.142; the extraction's index names them, whatever the version
            dest = self.make(td, 'es', version='1.4.3', index=['Mals/EUes.Product.142.sarc.zs',
                                                                'Mals/USen.Product.142.sarc.zs', 'Pack/A.pack.zs'])
            self.assertEqual(merge.text_target(dest), 'Mals/EUes.Product.142.sarc.zs')
            self.assertEqual(merge.folder_conflicts(dest)[0], ['Mals/EUes.Product.142.sarc.zs'])
        with tempfile.TemporaryDirectory() as td:
            dest = self.make(td, 'pt-BR', version='1.4.3')   # no index: 1.4.x names are Product.142
            self.assertEqual(merge.text_target(dest), 'Mals/USpt.Product.142.sarc.zs')

    def test_archive_and_folder_share_the_text(self):
        with tempfile.TemporaryDirectory() as td:
            dest = self.make(td, 'es')
            # a .tkcl prepared for Spanish writes EUes; the folder's English joins it there
            indexes = {'A.tkcl': {'Mals/EUes.Product.121.sarc.zs': '9:1', 'Pack/X.pack.zs': '3:2'}}
            self.assertEqual(merge.folder_conflicts(dest, indexes)[0], ['Mals/EUes.Product.121.sarc.zs'])

    def test_switching_language_merges_again(self):
        with tempfile.TemporaryDirectory() as td:
            dest = self.make(td, 'es')
            _, _, items = merge.folder_conflicts(dest)
            es = (merge.mods_key([], merge.game_locale(dest), None, items, dest=dest), merge.runtime_key(dest, [], True))
            (dest / 'totk.ini').write_text('[language]\nlang = ja\n', encoding='utf-8')
            _, _, items = merge.folder_conflicts(dest)
            ja = (merge.mods_key([], merge.game_locale(dest), None, items, dest=dest), merge.runtime_key(dest, [], True))
            self.assertNotEqual(es[0], ja[0])
            self.assertNotEqual(es[1], ja[1])
            # back to the mod's own language: nothing to merge, so a stamp left from Spanish is not current
            (dest / 'totk.ini').write_text('[language]\nlang = en-US\n', encoding='utf-8')
            self.assertEqual(merge.folder_conflicts(dest)[0], [])

    def test_runtime_key_matches_c_with_language(self):
        # runtime/mods_merge.c merge_runtime_key hashes TOTK_LANG first; a language switch changes the key the stamp holds
        with tempfile.TemporaryDirectory() as td:
            dest = self.make(td, 'es')
            h = 0x811C9DC5
            for b in b'es\0\0ZGW\0folder\0':
                h = ((h ^ b) * 0x01000193) & 0xFFFFFFFF
            self.assertEqual(merge.runtime_key(dest, [], True), f'{h:08X}')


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
