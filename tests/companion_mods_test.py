"""installer/companion Mods page (C07) on synthetic mods in temporary installs: the game's order, the totk.ini keys
(read back by installer/merge.py as the setup does), the recogniser, unpacking .zip and .7z (the system's libarchive
tar) into staging, install, replace, remove and put back, unsafe archives, the profile lock, and the GameBanana
client against a fake server.

Run: python tests/companion_mods_test.py
"""
import hashlib
import io
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import types
import unittest
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
from installer import merge  # noqa: E402
from installer.companion import api_mods, gamebanana, mods, saves, server  # noqa: E402

BID = '277178b7dba1b6d4949a84778d4abc58b31b34f5'


def put(path, data=b'x'):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data if isinstance(data, bytes) else data.encode())
    return path


def zip_of(src, dest, links=()):
    with zipfile.ZipFile(dest, 'w') as z:
        for p in sorted(Path(src).rglob('*')):
            if p.is_file():
                z.write(p, p.relative_to(src).as_posix())
        for name, target in links:
            info = zipfile.ZipInfo(name)
            info.external_attr = (0o120777 << 16)
            z.writestr(info, target)
    return dest


class Base(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.t = Path(self.tmp.name)
        self.inst = self.t / 'game'
        put(self.inst / 'totk.exe')
        put(self.inst / 'totk-install.json', json.dumps({'version': '1.2.1', 'release': '1.4.9'}))
        head = bytearray(0x60)
        head[:4] = b'NSO0'
        head[0x40:0x40 + 20] = bytes.fromhex(BID)
        put(self.inst / 'exefs' / 'main', bytes(head))
        put(self.inst / 'totk.ini', '[graphics]\nfullscreen = 0\n\n[mods]\n# mods_order =\n# mods_disabled =\n')
        self.mods = self.inst / 'mods'

    def tearDown(self):
        self.tmp.cleanup()

    def mod(self, name, *files):
        for f in files or ('romfs/Pack/a.pack.zs',):
            put(self.mods / name / f)


class OrderTest(Base):
    def test_order_like_the_game_and_keys_read_back_by_merge(self):
        self.mod('Zeta')
        self.mod('Alpha')
        self.mod('Mid')
        put(self.mods / 'Pack.tkcl')
        (self.mods / '.texpack-import-1-2').mkdir()
        put(self.inst / 'totk.ini', (self.inst / 'totk.ini').read_text() + 'mods_order = Mid|Zeta\n')
        names = [m['name'] for m in mods.listing(self.inst)['mods']]
        self.assertEqual(names, ['Mid', 'Zeta', 'Alpha', 'Pack.tkcl'])   # named first, then the rest by name
        mods.set_state(self.inst, ['Pack.tkcl', 'Alpha', 'Mid', 'Zeta'], ['Mid'])
        order, disabled, _ = merge.read_ini_mods(self.inst)
        self.assertEqual((order, disabled), (['Pack.tkcl', 'Alpha', 'Mid', 'Zeta'], {'Mid'}))
        text = (self.inst / 'totk.ini').read_text()
        self.assertIn('fullscreen = 0', text)
        self.assertEqual(len(re.findall(r'(?m)^mods_order =', text)), 1)
        listed = mods.listing(self.inst)['mods']
        self.assertEqual([(m['name'], m['enabled']) for m in listed][:3], [('Pack.tkcl', True), ('Alpha', True), ('Mid', False)])
        with self.assertRaises(mods.Refused):
            mods.set_state(self.inst, ['Ghost'], [])

    def test_skips_links_and_preserves_unordered_disabled_mods(self):
        self.mod('A')
        self.mod('B')
        put(self.inst / 'totk.ini', '[mods]\nmods_disabled = B\n')
        mods.remove(self.inst, 'A')
        self.assertEqual(mods.order_and_disabled(self.inst), (['B'], {'B'}))
        with self.assertRaises(mods.Refused):
            mods.put_back(self.inst, '..')
        with self.assertRaises(mods.Refused):
            mods.set_state(self.inst, [], [])
        if os.name == 'nt':
            subprocess.run(['powershell', '-NoProfile', '-Command',
                            'New-Item -ItemType Junction -Path Link -Target B'], cwd=self.mods,
                           capture_output=True, check=True)
        else:
            (self.mods / 'Link').symlink_to(self.mods / 'B', target_is_directory=True)
        self.assertEqual(mods._entries(self.mods), ['B'])

    def test_last_start_verdict_from_the_log(self):
        self.mod('ZGW')
        put(self.inst / 'logs' / 'totk.log', '[host] mods: ZGW: on, romfs exefs subsdk, ok\n'
                                               '[host] mods: 2 folders in x\n')
        m = mods.listing(self.inst)['mods'][0]
        self.assertEqual(m['last'], {'on': True, 'parts': ['romfs', 'exefs', 'subsdk'], 'verdict': 'ok'})


class RecogniseTest(Base):
    def verdict(self, name, *files):
        self.mod(name, *files)
        return mods.recognise(self.mods / name, self.inst, '1.2.1')

    def test_verdicts(self):
        self.assertEqual(self.verdict('Plain'), ('ok', []))
        self.assertEqual(self.verdict('Atmo', f'atmosphere/contents/{mods.TITLE}/romfs/UI/x.bfarc')[0], 'ok')
        self.assertEqual(self.verdict('Patch', f'exefs/{BID.upper()}.ips')[0], 'ok')
        self.assertEqual(self.verdict('Pch', 'exefs/fps.pchtxt')[0], 'untested')
        v, why = self.verdict('Old', 'exefs/' + '0' * 40 + '.ips')
        self.assertEqual(v, 'untested')
        self.assertIn('another game version', why[0])
        v, why = self.verdict('Rstb', 'romfs/System/Resource/ResourceSizeTable.Product.140.rsizetable.zs')
        self.assertEqual(v, 'untested')
        self.assertIn('made for game 1.4.0', why[0])
        self.assertEqual(self.verdict('Both', 'romfs/System/Resource/ResourceSizeTable.Product.140.rsizetable.zs',
                                      'romfs/System/Resource/ResourceSizeTable.Product.121.rsizetable.zs')[0], 'ok')
        self.assertEqual(self.verdict('Plug', 'exefs/subsdk9', 'romfs/a')[0], 'untested')
        self.assertEqual(self.verdict('UltraCam 1.2', 'exefs/subsdk9')[0], 'refused')
        self.assertEqual(self.verdict('Wrap', 'romfs/a', 'readme/WiiXLaunch.txt')[0], 'refused')
        self.assertEqual(self.verdict('Docs', 'readme.txt')[0], 'refused')
        self.assertEqual(self.verdict('Split', 'RomfsLiteEX/TKMM001/UltraCam/a.ini', 'RomfsLiteEX/TKMM002/a',
                                      f'exefs/{BID.upper()}.ips')[0], 'ok')   # TKMM's export: the setup joins it
        self.assertEqual(mods.describe(self.mods / 'Split')['parts'], ['romfs', 'exefs'])
        put(self.mods / 'A.tkcl')
        self.assertEqual(mods.recognise(self.mods / 'A.tkcl', self.inst, '1.2.1')[0], 'ok')
        put(self.mods / 'Proj' / '.tkproj', '{}')
        put(self.mods / 'Proj' / 'romfs' / 'a')
        self.assertEqual(mods.recognise(self.mods / 'Proj', self.inst, '1.2.1')[0], 'ok')


class InstallTest(Base):
    def stage_zip(self, build, name='Pkg.zip', links=()):
        src = self.t / 'src'
        shutil.rmtree(src, ignore_errors=True)
        build(src)
        return mods.stage(self.inst, zip_of(src, self.t / name, links), '1.2.1')

    def test_zip_install_replace_remove_put_back(self):
        st = self.stage_zip(lambda s: put(s / 'Cool Mod v2' / 'romfs' / 'Pack' / 'a.pack.zs', b'new'))
        self.assertEqual([(c['name'], c['verdict']) for c in st['candidates']], [('Cool Mod v2', 'ok')])
        self.assertFalse(self.mods.exists(), 'nothing is in the mods folder before Install')
        self.mod('Other')
        mods.install_staged(self.inst, st['stage'], 0, name='Cool Mod')
        self.assertEqual((self.mods / 'Cool Mod' / 'romfs' / 'Pack' / 'a.pack.zs').read_bytes(), b'new')
        self.assertEqual(merge.read_ini_mods(self.inst)[0][:2], ['Cool Mod', 'Other'])   # on top
        st = self.stage_zip(lambda s: put(s / 'romfs' / 'Pack' / 'a.pack.zs', b'v3'), 'Cool Mod.zip')
        self.assertEqual(st['candidates'][0]['name'], 'Cool Mod')
        with self.assertRaises(mods.Refused):
            mods.install_staged(self.inst, st['stage'], 0)
        r = mods.install_staged(self.inst, st['stage'], 0, replace=True)
        self.assertTrue(r['replaced'].startswith('Cool Mod ('))
        self.assertEqual((self.mods / 'Cool Mod' / 'romfs' / 'Pack' / 'a.pack.zs').read_bytes(), b'v3')
        moved = mods.remove(self.inst, 'Cool Mod')
        self.assertNotIn('Cool Mod', [m['name'] for m in mods.listing(self.inst)['mods']])
        self.assertNotIn('Cool Mod', merge.read_ini_mods(self.inst)[0])
        self.assertEqual(len(mods.listing(self.inst)['removed']), 2)
        self.assertEqual(mods.put_back(self.inst, moved), 'Cool Mod')
        self.assertEqual((self.mods / 'Cool Mod' / 'romfs' / 'Pack' / 'a.pack.zs').read_bytes(), b'v3')
        self.assertFalse((self.inst / mods.STAGING).exists(), 'staging is cleaned up')

    def test_bare_romfs_options_and_untested(self):
        st = self.stage_zip(lambda s: (put(s / 'Pack' / 'a.pack.zs'), put(s / 'UI' / 'b.bfarc')), 'Bare Mod.zip')
        self.assertEqual([(c['name'], c['verdict']) for c in st['candidates']], [('Bare Mod', 'ok')])
        mods.install_staged(self.inst, st['stage'], 0)
        self.assertTrue((self.mods / 'Bare Mod' / 'romfs' / 'UI' / 'b.bfarc').is_file())
        st = self.stage_zip(lambda s: (put(s / 'Pkg' / 'Option A' / 'romfs' / 'a'), put(s / 'Pkg' / 'Option B' / 'romfs' / 'b'),
                                       put(s / 'Pkg' / 'readme.txt')))
        self.assertEqual(sorted(c['name'] for c in st['candidates']), ['Option A', 'Option B'])
        st = self.stage_zip(lambda s: put(s / 'Cam' / 'exefs' / 'subsdk9'))
        self.assertEqual(st['candidates'][0]['verdict'], 'untested')
        with self.assertRaises(mods.Refused):
            mods.install_staged(self.inst, st['stage'], 0)

    def test_unsafe_archives(self):
        bad = self.t / 'slip.zip'
        with zipfile.ZipFile(bad, 'w') as z:
            z.writestr('../../evil/romfs/a', 'x')
        with self.assertRaises(mods.Refused):
            mods.stage(self.inst, bad, '1.2.1')
        with self.assertRaises(mods.Refused):
            self.stage_zip(lambda s: put(s / 'M' / 'romfs' / 'a'), links=[('M/romfs/link', '../../../outside')])
        self.assertFalse((self.t / 'evil').exists())
        self.assertEqual(list((self.inst / mods.STAGING).glob('*/')) if (self.inst / mods.STAGING).exists() else [], [])

    @unittest.skipUnless(mods.system_tar(), 'no libarchive tar')
    def test_7z_through_system_tar(self):
        src = self.t / 'src7'
        put(src / 'Seven' / 'romfs' / 'Pack' / 'a.pack.zs', b'7z!')
        arc = self.t / 'Seven.7z'
        r = subprocess.run([mods.system_tar(), '--format', '7zip', '-cf', str(arc), '-C', str(src), 'Seven'],
                           capture_output=True, text=True)
        if r.returncode:
            self.skipTest(f'this tar cannot write 7z: {r.stderr.strip()}')
        st = mods.stage(self.inst, arc, '1.2.1')
        self.assertEqual([(c['name'], c['verdict']) for c in st['candidates']], [('Seven', 'ok')])
        mods.install_staged(self.inst, st['stage'], 0)
        self.assertEqual((self.mods / 'Seven' / 'romfs' / 'Pack' / 'a.pack.zs').read_bytes(), b'7z!')


GROUPS = [
    {'name': 'Speed', 'description': '', 'type': 'SingleRequired', 'options': [
        {'id': 'fast', 'name': 'Fast', 'description': '', 'default_selected': True},
        {'id': 'slow', 'name': 'Slow', 'description': '', 'default_selected': False}]},
    {'name': 'Extras', 'description': '', 'type': 'Multi', 'options': [
        {'id': 'hat', 'name': 'Hat', 'description': '', 'default_selected': False},
        {'id': 'cape', 'name': 'Cape', 'description': '', 'default_selected': True}]},
]


class OptionsTest(Base):
    """Options of TKMM archives and packing TKMM projects, with the merge helper replaced by a fake: inspect returns
    GROUPS, pack writes the archive. The real helper is checked by tools/tkmerge's own runs."""
    def setUp(self):
        super().setUp()
        self.calls = []

        def fake(args, timeout):
            self.calls.append(args[0])
            if args[0] == 'inspect':
                return {'mods': [{'name': 'Demo', 'version': '2.0', 'option_groups': GROUPS}]}
            out = Path(args[args.index('--out') + 1])
            src = Path(args[args.index('--project') + 1])
            out.write_bytes(b'TKCL' + (src / '.tkproj').read_bytes())
            return {'type': 'pack'}
        self._real = mods._run_helper
        mods._run_helper = fake
        self.addCleanup(setattr, mods, '_run_helper', self._real)

    def project(self, base):
        put(base / '.tkproj', '{"Mod":{"Name":"Demo"}}')
        put(base / 'options' / 'Speed' / 'info.json', '{}')
        put(base / 'options' / 'Speed' / 'Slow' / 'romfs' / 'speed.txt', 'slow')

    def test_effective_follows_the_game(self):
        g = [{**x, 'options': [{**o, 'default': o['default_selected']} for o in x['options']]} for x in GROUPS]
        self.assertEqual(mods.effective(g, None), ['fast', 'cape'])
        self.assertEqual(mods.effective(g, ['slow', 'hat']), ['slow', 'hat'])
        self.assertEqual(mods.effective(g, []), ['fast'])                   # a required group falls back to its default
        self.assertEqual(mods.effective(g, ['fast', 'slow']), ['fast'])     # a single-choice group keeps one

    def test_choose_store_and_reset(self):
        put(self.mods / 'Demo.tkcl')
        put(self.mods / 'Other.tkcl')
        o = mods.options(self.inst, 'Demo.tkcl')
        self.assertEqual((o['custom'], o['chosen'], o['title']), (False, ['fast', 'cape'], 'Demo'))
        for bad in (['nope'], ['fast', 'slow'], ['hat'], 'fast'):
            with self.assertRaises(mods.Refused):
                mods.set_options(self.inst, 'Demo.tkcl', bad)
        o = mods.set_options(self.inst, 'Demo.tkcl', ['slow'])
        self.assertEqual((o['custom'], o['chosen']), (True, ['slow']))
        mods.set_options(self.inst, 'Other.tkcl', ['fast', 'hat'])
        self.assertEqual(merge.read_ini_mod_options(self.inst), {'Demo.tkcl': 'slow', 'Other.tkcl': 'fast,hat'})
        mods.set_options(self.inst, 'Demo.tkcl', None)
        self.assertEqual(merge.read_ini_mod_options(self.inst), {'Other.tkcl': 'fast,hat'})
        self.assertEqual(mods.options(self.inst, 'Demo.tkcl')['chosen'], ['fast', 'cape'])
        self.assertIn('fullscreen = 0', (self.inst / 'totk.ini').read_text(encoding='utf-8'))
        with self.assertRaises(mods.Refused):
            mods.options(self.inst, 'Missing.tkcl')

    def test_options_are_saved_while_the_game_runs(self):
        put(self.mods / 'Demo.tkcl')
        profile = self.inst / 'profile'
        profile.mkdir(exist_ok=True)
        skip = self.inst / 'build-cache' / 'rebuild.skip'
        put(skip, '0123ABCD')
        os.utime(skip, (1, 1))
        app = types.SimpleNamespace(install=self.inst, profile=profile)
        with saves.lock(profile):
            code, out = api_mods._set_options(app, {}, {'name': 'Demo.tkcl', 'chosen': ['slow']})
            self.assertEqual((code, out['chosen'], out['rebuild']), (200, ['slow'], True))
            self.assertEqual(api_mods._state(app, {}, {'order': ['Demo.tkcl'], 'disabled': []})[0], 409)
        self.assertEqual(merge.read_ini_mod_options(self.inst), {'Demo.tkcl': 'slow'})
        self.assertFalse(skip.exists())      # a failed merge of the same choice is tried again
        with saves.lock(self.inst / 'build-cache'):   # the setup is merging
            self.assertEqual(api_mods._set_options(app, {}, {'name': 'Demo.tkcl', 'chosen': ['fast']})[0], 409)

    def test_option_save_keeps_a_change_the_game_makes_meanwhile(self):
        put(self.mods / 'Demo.tkcl')
        ini_file, real, hits = self.inst / 'totk.ini', mods.ini.set_key, []

        def racing(text, *a, **k):
            if not hits:
                hits.append(1)
                ini_file.write_text(ini_file.read_text(encoding='utf-8') + 'late_key = 1\n', encoding='utf-8')
            return real(text, *a, **k)
        mods.ini.set_key = racing
        try:
            mods.set_options(self.inst, 'Demo.tkcl', ['slow'])
        finally:
            mods.ini.set_key = real
        self.assertIn('late_key = 1', ini_file.read_text(encoding='utf-8'))
        self.assertEqual(merge.read_ini_mod_options(self.inst), {'Demo.tkcl': 'slow'})

    def test_pack_installed_keeps_place_and_switch(self):
        self.mod('Top')
        self.project(self.mods / 'Proj')
        self.mod('Low')
        mods.set_state(self.inst, ['Top', 'Proj', 'Low'], ['Proj'])
        self.assertTrue(next(m for m in mods.listing(self.inst)['mods'] if m['name'] == 'Proj')['project'])
        r = mods.pack_installed(self.inst, 'Proj')
        self.assertEqual(r['name'], 'Proj.tkcl')
        order, disabled = mods.order_and_disabled(self.inst)
        self.assertEqual((order[:3], set(disabled)), (['Top', 'Proj.tkcl', 'Low'], {'Proj.tkcl'}))
        self.assertTrue((self.mods / 'Proj.tkcl').read_bytes().startswith(b'TKCL'))
        self.assertFalse((self.mods / 'Proj').exists())
        self.assertTrue(next(m for m in mods.listing(self.inst)['mods'] if m['name'] == 'Proj.tkcl')['archive'])
        with self.assertRaises(mods.Refused):
            mods.pack_installed(self.inst, 'Top')

    def test_variants_and_projects_from_one_package(self):
        src = self.t / 'src'
        put(src / 'Pkg' / 'Option A' / 'romfs' / 'a')
        put(src / 'Pkg' / 'Option B' / 'romfs' / 'b')
        self.project(src / 'Pkg' / 'Project')
        st = mods.stage(self.inst, zip_of(src, self.t / 'Pkg.zip'), '1.2.1')
        names = [c['name'] for c in st['candidates']]
        self.assertEqual(sorted(names), ['Option A', 'Option B', 'Project'])
        ix = {n: i for i, n in enumerate(names)}
        self.assertTrue(mods.staged_is_project(self.inst, st['stage'], ix['Project']))
        self.assertFalse(mods.staged_is_project(self.inst, st['stage'], ix['Option A']))
        mods.install_staged(self.inst, st['stage'], ix['Option A'], keep=True)
        mods.install_staged(self.inst, st['stage'], ix['Project'], keep=True)
        mods.install_staged(self.inst, st['stage'], ix['Option B'])
        self.assertEqual(sorted(m['name'] for m in mods.listing(self.inst)['mods']), ['Option A', 'Option B', 'Project.tkcl'])
        self.assertEqual(self.calls, ['pack'])
        self.assertFalse((self.inst / mods.STAGING).exists(), 'the last install cleans the stage')


class LockTest(Base):
    def test_writes_refused_while_the_game_holds_the_lock(self):
        self.mod('A')
        prof = self.t / 'explicit-profile'
        prof.mkdir()
        code = ('import sys, time; sys.path.insert(0, sys.argv[1]); from installer.companion import saves; '
                'l = saves.lock(sys.argv[2]); print("held", flush=True); time.sleep(30)')
        p = subprocess.Popen([sys.executable, '-c', code, str(ROOT), str(prof)], stdout=subprocess.PIPE, text=True)
        try:
            self.assertEqual(p.stdout.readline().strip(), 'held')
            app = server.App(self.t / 'state', install=self.inst, profile=prof)
            st, r = api_mods._list(app, {}, None)
            self.assertEqual((st, r['running']), (200, True))
            before = (self.inst / 'totk.ini').read_bytes()
            for fn, body in ((api_mods._state, {'order': ['A'], 'disabled': ['A']}), (api_mods._remove, {'name': 'A'})):
                st, r = fn(app, {}, body)
                self.assertEqual(st, 409)
                self.assertIn('Close the game', r['error'])
            self.assertEqual((self.inst / 'totk.ini').read_bytes(), before)
            self.assertTrue((self.mods / 'A').is_dir())
        finally:
            p.kill()
            p.wait()
            p.stdout.close()


class FakeResponse(io.BytesIO):
    def __init__(self, data, url):
        super().__init__(data)
        self.url = url

    def geturl(self):
        return self.url

    def __enter__(self):
        return self

    def __exit__(self, *a):
        self.close()


class GameBananaTest(unittest.TestCase):
    PAYLOAD = b'PK-not-really'

    def opener(self, routes):
        seen = []

        def open_(req, timeout=None):
            seen.append(req.full_url)
            for prefix, (data, final) in routes.items():
                if req.full_url.startswith(prefix):
                    return FakeResponse(data if isinstance(data, bytes) else json.dumps(data).encode(), final or req.full_url)
            raise OSError('no route ' + req.full_url)
        open_.seen = seen
        return open_

    def info(self, clean=True, md5=None, size=None):
        return {'name': 'X', 'files': [{'id': 5, 'file': 'x.zip', 'size': size or len(self.PAYLOAD),
                                        'md5': md5 or hashlib.md5(self.PAYLOAD).hexdigest(), 'clean': clean,
                                        'kind_ok': True}]}

    def test_feed_and_mod(self):
        o = self.opener({gamebanana.API + '/Game/7617/Subfeed': ({'_aMetadata': {'_bIsComplete': True}, '_aRecords': [
            {'_idRow': 1, '_sModelName': 'Mod', '_sName': 'A', '_aSubmitter': {'_sName': 'me'},
             '_aPreviewMedia': {'_aImages': [{'_sBaseUrl': 'https://images.gamebanana.com/img/ss/mods', '_sFile220': 'a.jpg'}]}},
            {'_idRow': 2, '_sModelName': 'Question', '_sName': 'Q'}]}, None),
            gamebanana.API + '/Mod/1': ({'_sName': 'A', '_aGame': {'_idRow': 7617}, '_sText': '<b>Hi</b><br>there',
                                         '_aFiles': [{'_idRow': 9, '_sFile': 'a.rar', '_nFilesize': 3, '_sAvResult': 'clean',
                                                      '_sAnalysisResult': 'ok', '_sMd5Checksum': 'ab'}]}, None),
            gamebanana.API + '/Mod/3': ({'_sName': 'B', '_aGame': {'_idRow': 1}}, None)})
        f = gamebanana.feed(opener=o)
        self.assertEqual([m['name'] for m in f['mods']], ['A'])
        self.assertEqual(f['mods'][0]['image'], 'https://images.gamebanana.com/img/ss/mods/a.jpg')
        m = gamebanana.mod(1, opener=o)
        self.assertEqual((m['text'], m['files'][0]['clean'], m['files'][0]['kind_ok']), ('Hi\nthere', True, True))
        with self.assertRaises(gamebanana.Unavailable):
            gamebanana.mod(3, opener=o)

    def test_download_checks(self):
        with tempfile.TemporaryDirectory() as t:
            ok = self.opener({'https://gamebanana.com/dl/5': (self.PAYLOAD, 'https://files.gamebanana.com/mods/x.zip')})
            p = gamebanana.download(self.info(), 5, t, opener=ok)
            self.assertEqual(p.read_bytes(), self.PAYLOAD)
            for info, op in ((self.info(md5='0' * 32), ok), (self.info(size=3), ok), (self.info(clean=False), ok),
                             (self.info(), self.opener({'https://gamebanana.com/dl/5': (self.PAYLOAD, 'https://evil.example/x.zip')}))):
                p.unlink(missing_ok=True)
                with self.assertRaises(gamebanana.Unavailable):
                    gamebanana.download(info, 5, t, opener=op)
                self.assertEqual(list(Path(t).iterdir()), [], 'a refused download leaves no file')


if __name__ == '__main__':
    unittest.main(verbosity=1)
