"""Mod lists (installer/companion/modlist.py): what a shared file holds, and the profile a loaded one makes.

    python tests/companion_modlist_test.py
"""
import json
import sys
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
from companion_play_test import Base  # noqa: E402
from installer.companion import modlist, mods, play  # noqa: E402


class ModListTest(Base):
    def setUp(self):
        super().setUp()
        self.put('A', 'romfs/Actor/a.bin', b'one')
        self.put('B', 'exefs/b.ips', b'patch')
        patcher = mock.patch.object(modlist, '_game', return_value='1.4.3')
        patcher.start()
        self.addCleanup(patcher.stop)

    def put(self, mod, rel, data):
        f = self.inst / 'mods' / mod / rel
        f.parent.mkdir(parents=True, exist_ok=True)
        f.write_bytes(data)

    def states(self, data):
        return {m['name']: (m['state'], m['have']) for m in modlist.compare(self.inst, data)['mods']}

    def test_a_shared_list_names_only_what_is_on_and_no_path(self):
        data = modlist.share(self.inst, play.MAIN)
        self.assertEqual([m['name'] for m in data['mods']], ['B'], 'A is off')
        self.assertEqual((data['name'], data['game']), ('Main', '1.4.3'))
        self.assertNotIn(Path(self.tmp.name).name, json.dumps(data))
        self.ini.write_text('[mods]\nmods_disabled = A|B\n', encoding='utf-8')
        with self.assertRaises(mods.Refused):
            modlist.share(self.inst, play.MAIN)

    def test_loading_makes_a_profile_and_leaves_the_one_in_use(self):
        self.put('T.tkcl', 'x', b'')                 # a folder by that name serves for the order and options
        self.ini.write_text('[mods]\nmods_order = B|A|T.tkcl\nmods_options = T.tkcl=x,y\nmods_no_code = B\n', encoding='utf-8')
        data = json.loads(json.dumps(modlist.share(self.inst, play.MAIN)))
        self.put('Mine', 'romfs/m', b'm')
        before = self.text()
        pid = modlist.create(self.inst, data, 'From a friend')
        self.assertEqual(self.text(), before)
        play.select(self.inst, pid)
        self.assertEqual(self.state(), (['B', 'A', 'T.tkcl', 'Mine'], {'Mine'}))
        self.assertIn('mods_options = T.tkcl=x,y\n', self.text())
        self.assertIn('mods_no_code = B\n', self.text())

    def test_same_other_name_different_and_missing(self):
        self.ini.write_text('[mods]\nmods_order = B|A\n', encoding='utf-8')
        data = modlist.share(self.inst, play.MAIN)
        self.assertEqual(self.states(data), {'A': ('same', 'A'), 'B': ('same', 'B')})
        self.put('B', 'exefs/b.ips', b'PATCH')       # same size, other code
        (self.inst / 'mods' / 'A').rename(self.inst / 'mods' / 'A renamed')
        self.assertEqual(self.states(data), {'A': ('same', 'A renamed'), 'B': ('different', 'B')})
        pid = modlist.create(self.inst, data, 'Two')
        self.assertEqual(play.load(self.inst)[1]['mods']['mods_order'], 'B|A renamed')
        self.assertTrue(pid)
        self.put('A renamed', 'romfs/Actor/a.bin', b'other size')
        self.assertEqual(self.states(data)['A'], ('missing', None))
        only = dict(data, mods=[m for m in data['mods'] if m['name'] == 'A'])
        with self.assertRaisesRegex(mods.Refused, 'None of these mods'):
            modlist.create(self.inst, only, 'Nothing')

    def test_a_list_for_another_game_version(self):
        data = dict(modlist.share(self.inst, play.MAIN), game='1.2.1')
        self.assertTrue(modlist.compare(self.inst, data)['other_game'])

    def test_the_source_goes_along_until_the_mod_changes(self):
        modlist.remember_source(self.inst, 'B', {'mod': 12, 'file': 34})
        data = modlist.share(self.inst, play.MAIN)
        self.assertEqual(data['mods'][0]['source'], {'mod': 12, 'file': 34})
        self.assertEqual(modlist.compare(self.inst, data)['mods'][0]['url'], 'https://gamebanana.com/mods/12')
        self.put('B', 'exefs/b.ips', b'another')
        self.assertNotIn('source', modlist.share(self.inst, play.MAIN)['mods'][0])
        modlist.remember_source(self.inst, 'B', None)
        self.assertEqual(modlist._sources(self.inst), {})

    def test_an_install_for_a_list_is_off_and_remembers_its_source(self):
        pack = Path(self.tmp.name) / 'pack.zip'
        import zipfile
        with zipfile.ZipFile(pack, 'w') as z:
            z.writestr('romfs/Actor/n.bin', b'n')
        s = mods.stage(self.inst, pack, '1.4.3', source={'mod': 5, 'file': 6})
        mods.install_staged(self.inst, s['stage'], 0, name='New', on=False)
        self.assertEqual(self.state(), (['New', 'B', 'A'], {'A', 'New'}))
        self.assertEqual(modlist._sources(self.inst)['New']['file'], 6)

    def test_damaged_and_hostile_files_are_refused(self):
        good = modlist.share(self.inst, play.MAIN)
        mod = good['mods'][0]
        for bad in (None, [], {}, dict(good, format='x'), dict(good, version=99), dict(good, version=True), dict(good, mods=[]),
                    dict(good, mods=[mod, mod]), dict(good, mods=['B']), dict(good, mods=[dict(mod, name='a|b')]),
                    dict(good, mods=[dict(mod, name='a\nmods_dir = x')]), dict(good, mods=[dict(mod, options=['a|b'])]),
                    dict(good, mods=[dict(mod, options=['a\nb'])]), dict(good, name=''), dict(good, mods=[mod] * 501)):
            with self.subTest(bad=str(bad)[:80]), self.assertRaises(mods.Refused):
                modlist.compare(self.inst, bad)
        odd = modlist.read(dict(good, extra=1, mods=[dict(mod, path='C:/x', source={'mod': '1/../2', 'file': 3})]))
        self.assertEqual(set(odd['mods'][0]), {'name', 'fingerprint', 'no_code'}, 'unknown fields and a bad source are left out')
        self.assertEqual(self.states(dict(good, mods=[dict(mod, name='../B', fingerprint='0')])), {'../B': ('missing', None)})

    def test_an_edit_that_keeps_the_size_is_another_version(self):
        f = self.inst / 'mods' / 'A' / 'romfs' / 'x.bin'
        f.parent.mkdir(parents=True, exist_ok=True)
        seen = set()
        for data in (b'1' * 9, b'2' * 9, b'1' * (1 << 20), b'2' + b'1' * ((1 << 20) - 1), b'1' * ((1 << 20) - 1) + b'2'):
            f.write_bytes(data)
            seen.add(modlist.fingerprint(self.inst / 'mods' / 'A'))
        self.assertEqual(len(seen), 5)

    def test_a_list_from_main_suggests_a_free_name(self):
        data = modlist.share(self.inst, play.MAIN)
        self.assertEqual(modlist.compare(self.inst, data)['name'], 'Main 2')
        play.create(self.inst, 'Main 2')
        self.assertEqual(modlist.compare(self.inst, data)['name'], 'Main 3')


if __name__ == '__main__':
    unittest.main()
