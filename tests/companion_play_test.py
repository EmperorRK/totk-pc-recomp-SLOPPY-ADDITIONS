"""installer/companion Play page: profiles (save folder and mod list each) in temporary installs, the totk.ini keys that
select one, what a switch keeps, refusals while the game runs, and the start of the game (a fake process).

Run: python tests/companion_play_test.py
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(ROOT / 'tests'))
from installer import cli  # noqa: E402
from installer.companion import (api_mods, manager, mods, play, profiles, ready, saves, server,  # noqa: E402
                                 startset)  # noqa: E402
from companion_saves_test import UID, make_profile  # noqa: E402
from companion_test import request  # noqa: E402

INI = '[graphics]\nfullscreen = 0\n\n[mods]\nmods_order = B|A\nmods_disabled = A\n# mods_options =\n'


class Base(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        env = mock.patch.dict(os.environ)
        env.start()
        self.addCleanup(env.stop)
        os.environ.pop('TOTK_PROFILE_DIR', None)
        os.environ.pop('TOTK_MODS_DIR', None)
        self.inst = Path(self.tmp.name) / 'game'
        self.main = make_profile(self.inst / 'profile', rupees=100)
        play.exe_of(self.inst).write_bytes(b'x')
        self.ini = self.inst / 'totk.ini'
        self.ini.write_text(INI, encoding='utf-8')
        for n in 'AB':
            (self.inst / 'mods' / n).mkdir(parents=True)

    def text(self):
        return self.ini.read_text(encoding='utf-8')

    def state(self):
        order, off = mods.order_and_disabled(self.inst)
        return order, off

    def by_name(self, name):
        return next(p for p in play.view(self.inst)['profiles'] if p['name'] == name)


class ProfilesTest(Base):
    def test_an_install_without_profiles_is_main_and_nothing_is_written(self):
        before = sorted(p.name for p in self.inst.iterdir())
        v = play.view(self.inst)
        self.assertEqual([(p['name'], p['current'], p['mods']) for p in v['profiles']],
                         [('Main', True, {'on': 1, 'all': 2})])
        self.assertEqual(sorted(p.name for p in self.inst.iterdir()), before)
        self.assertEqual(self.text(), INI)

    def test_switching_keeps_each_profiles_saves_and_mods(self):
        pid = play.create(self.inst, 'Vanilla', with_mods=False)
        self.assertEqual(self.text(), INI, 'creating does not switch')
        play.select(self.inst, pid)
        self.assertEqual(profiles.profile_of(self.inst), self.inst / 'profiles' / pid)
        self.assertEqual(self.state(), (['B', 'A'], {'A', 'B'}))
        self.assertIn('fullscreen = 0', self.text())
        mods.set_state(self.inst, ['A', 'B'], ['B'])        # edited while Vanilla is in use
        play.select(self.inst, play.MAIN)
        self.assertEqual(profiles.profile_of(self.inst), self.main)
        self.assertNotIn('profile_dir', self.text())
        self.assertEqual(self.state(), (['B', 'A'], {'A'}))
        play.select(self.inst, pid)
        self.assertEqual(self.state(), (['A', 'B'], {'B'}))

    def test_a_mod_installed_later_is_off_in_the_other_profiles(self):
        pid = play.create(self.inst, 'Other')
        (self.inst / 'mods' / 'New').mkdir()
        (self.inst / 'mods' / 'A').rmdir()
        play.select(self.inst, pid)
        self.assertEqual(self.state(), (['B', 'New'], {'New'}))
        play.select(self.inst, play.MAIN)
        self.assertEqual(self.state(), (['B', 'New'], set()), 'it was on in the profile it was installed in')

    def test_options_and_no_code_belong_to_the_profile(self):
        self.ini.write_text(INI + 'mods_options = B.tkcl=x\nmods_no_code = B\n', encoding='utf-8')
        pid = play.create(self.inst, 'Other')
        play.select(self.inst, pid)
        self.ini.write_text(self.text().replace('B.tkcl=x', 'B.tkcl=y'), encoding='utf-8')
        play.select(self.inst, play.MAIN)
        self.assertIn('mods_options = B.tkcl=x\n', self.text())
        play.select(self.inst, pid)
        self.assertIn('mods_options = B.tkcl=y\n', self.text())
        self.assertIn('mods_no_code = B\n', self.text())

    def test_copied_saves_are_whole_and_separate(self):
        pid = play.create(self.inst, 'Copy', copy_saves=True)
        dest = self.inst / 'profiles' / pid
        self.assertEqual(saves.tree_hash(dest / 'save' / UID), saves.tree_hash(self.main / 'save' / UID))
        self.assertEqual(profiles.active_user(dest), profiles.active_user(self.main))
        (dest / 'save' / UID / 'slot_00' / 'progress.sav').write_bytes(b'changed')
        self.assertNotEqual(saves.tree_hash(dest / 'save' / UID), saves.tree_hash(self.main / 'save' / UID))

    def test_a_pending_game_commit_is_not_copied(self):
        (self.main / 'save-tx' / 'ready-1').mkdir(parents=True)
        with self.assertRaises(manager.Refused):
            play.create(self.inst, 'Copy', copy_saves=True)
        self.assertEqual(list((self.inst / 'profiles').iterdir()), [], 'nothing half made stays')

    def test_names(self):
        play.create(self.inst, '  Two   words ')
        for bad in ('', ' ', 'main', 'TWO WORDS', 'x' * 41, None):
            with self.assertRaises(manager.Refused, msg=repr(bad)):
                play.create(self.inst, bad)
        play.rename(self.inst, play.MAIN, 'My game')
        self.assertTrue(self.by_name('My game')['current'])

    def test_remove_moves_the_saves_aside(self):
        pid = play.create(self.inst, 'Old: one?', copy_saves=True)
        for refused in (play.MAIN, 'nothing'):
            with self.assertRaises(manager.Refused):
                play.remove(self.inst, refused)
        play.select(self.inst, pid)
        with self.assertRaises(manager.Refused):
            play.remove(self.inst, pid)
        play.select(self.inst, play.MAIN)
        moved = Path(play.remove(self.inst, pid))
        self.assertEqual(moved.parent, self.inst / 'profiles-removed')
        self.assertTrue(profiles.users_in(moved))
        self.assertEqual(len(play.view(self.inst)['profiles']), 1)
        self.assertTrue(profiles.users_in(self.main))

    def test_everything_refuses_while_the_game_runs_on_any_profile(self):
        pid = play.create(self.inst, 'Other')
        for held in (self.main, self.inst / 'profiles' / pid):
            before = self.text()
            with saves.lock(held):
                self.assertTrue(play.view(self.inst)['running'])
                for call in (lambda: play.select(self.inst, pid), lambda: play.create(self.inst, 'X'),
                             lambda: play.rename(self.inst, pid, 'X'), lambda: play.remove(self.inst, pid),
                             lambda: play.start(self.inst, popen=self.fail)):
                    with self.assertRaises(manager.Refused):
                        call()
            self.assertEqual(self.text(), before)
        self.assertEqual(len(play.view(self.inst)['profiles']), 2)

    def test_mods_page_locks_every_profile_and_makes_no_missing_folder(self):
        gone, other = play.create(self.inst, 'Gone'), play.create(self.inst, 'Other')
        shutil.rmtree(self.inst / 'profiles' / gone)
        app = mock.Mock(install=self.inst, profile=None)
        with api_mods._locked(app):
            self.assertTrue(saves.in_use(self.main))
            self.assertTrue(saves.in_use(self.inst / 'profiles' / other))
        self.assertFalse((self.inst / 'profiles' / gone).exists())
        with self.assertRaises(manager.Refused):
            play.select(self.inst, gone)

    def test_a_failed_switch_leaves_the_old_profile(self):
        pid = play.create(self.inst, 'Other', with_mods=False)
        with mock.patch.object(play.os, 'replace', wraps=os.replace) as replace:
            replace.side_effect = lambda a, b: (_ for _ in ()).throw(OSError('full')) if Path(b) == self.ini \
                else os.rename(a, b) if not Path(b).exists() else (Path(b).unlink(), os.rename(a, b))
            with self.assertRaises(OSError):
                play.select(self.inst, pid)
        self.assertEqual(self.text(), INI)
        self.assertTrue(self.by_name('Main')['current'])

    def test_a_damaged_list_is_not_overwritten(self):
        play.create(self.inst, 'Other')
        path = self.inst / 'profiles' / 'profiles.json'
        path.write_text('{"profiles": [', encoding='utf-8')
        with self.assertRaises(manager.Refused):
            play.create(self.inst, 'Third')
        self.assertEqual(path.read_text(encoding='utf-8'), '{"profiles": [')


class BuildingTest(Base):
    def refused(self):
        self.assertTrue(play.view(self.inst)['building'])
        app = mock.Mock(install=self.inst, profile=None)
        for call in (lambda: play.start(self.inst, popen=self.fail), lambda: play.create(self.inst, 'X'),
                     lambda: play.rename(self.inst, play.MAIN, 'X'), lambda: api_mods._locked(app).__enter__()):
            with self.assertRaises(manager.Refused):
                call()

    def test_nothing_changes_while_the_setup_holds_its_lock(self):
        self.assertIsNone(cli.hold_build_lock(self.inst), 'a first install has no build-cache')
        cache = self.inst / 'build-cache'
        self.assertFalse(cache.exists())
        cache.mkdir()
        held = cli.hold_build_lock(self.inst)
        self.refused()
        self.assertIsNone(cli.hold_build_lock(self.inst, tries=2), 'a busy lock does not stop a setup')
        held.release()
        self.assertFalse(play.view(self.inst)['building'])

    def test_the_moment_before_the_setup_starts(self):
        skip = self.inst / 'build-cache' / 'rebuild.skip'
        skip.parent.mkdir()
        skip.write_text('1234ABCD')
        self.refused()
        old = skip.stat().st_mtime - play.REBUILD_STARTS - 1
        os.utime(skip, (old, old))
        self.assertFalse(play.view(self.inst)['building'])


class IniTest(Base):
    def test_profile_dir_is_read_as_the_game_reads_it(self):
        for text, want in (('profile_dir = a\n', 'a'), ('TOTK_Profile_Dir="b c"\n', 'b c'),
                           ('profile_dir = a\n[x]\nprofile_dir =\n', 'a'), ('profile_dir=a\nprofile_dir = b', 'b'),
                           ('# profile_dir = a\n', None), ('\ufeffprofile_dir = a\r\n', 'a')):
            self.ini.write_text(text, encoding='utf-8', newline='')
            self.assertEqual(profiles.ini_profile_dir(self.inst), want, text)
        self.ini.unlink()
        self.assertEqual(profiles.profile_of(self.inst), self.main)

    def test_repeated_lines_do_not_bring_an_old_value_back(self):
        self.ini.write_text('mods_disabled = A\nprofile_dir = profile\n' + INI + 'profile_dir = profile\n', encoding='utf-8')
        pid = play.create(self.inst, 'Other')
        play.select(self.inst, pid)
        self.assertEqual(self.text().count('profile_dir'), 1)
        self.assertEqual(self.text().count('mods_disabled'), 1)

    def test_mains_own_profile_dir_comes_back(self):
        make_profile(self.inst / 'my saves')
        self.ini.write_text('\ufeffprofile_dir = my saves\r\n' + INI, encoding='utf-8', newline='')
        pid = play.create(self.inst, 'Other')
        play.select(self.inst, pid)
        play.select(self.inst, play.MAIN)
        self.assertEqual(profiles.profile_of(self.inst), self.inst / 'my saves')
        self.assertTrue(self.ini.read_bytes().startswith(b'\xef\xbb\xbf'))

    def test_a_foreign_folder_or_the_environment_stops_a_switch(self):
        pid = play.create(self.inst, 'Other')
        self.ini.write_text(INI + 'profile_dir = elsewhere\n', encoding='utf-8')
        self.assertEqual(Path(play.view(self.inst)['folder']), self.inst / 'elsewhere')
        with self.assertRaises(manager.Refused):
            play.select(self.inst, pid)
        self.ini.write_text(INI, encoding='utf-8')
        os.environ['TOTK_PROFILE_DIR'] = 'profile'
        with self.assertRaises(manager.Refused):
            play.select(self.inst, pid)


class StartTest(Base):
    def test_start_runs_the_installs_game_in_its_folder(self):
        seen = {}
        play.start(self.inst, popen=lambda cmd, **kw: seen.update(cmd=cmd, **kw))
        self.assertEqual((seen['cmd'], seen['cwd']), ([str(play.exe_of(self.inst))], str(self.inst)))
        self.assertIsNotNone(self.by_name('Main')['last_played'])
        play.exe_of(self.inst).unlink()
        self.assertFalse(play.view(self.inst)['ready'])
        with self.assertRaises(manager.Refused):
            play.start(self.inst, popen=self.fail)

    def test_play_time(self):
        for text, want in (('total_seconds 75\n', 75), ('\ufefftotal_seconds 5', 5), ('bad', None)):
            (self.main / 'playtime.txt').write_text(text, encoding='utf-8')
            self.assertEqual(self.by_name('Main')['play_seconds'], want)

    def test_calls(self):
        app = server.App(Path(self.tmp.name) / 'state', install=self.inst)
        app.serve()
        threading.Thread(target=app.httpd.serve_forever, kwargs={'poll_interval': 0.05}, daemon=True).start()
        self.addCleanup(app.httpd.server_close)
        self.addCleanup(app.httpd.shutdown)
        call = lambda method, path, body=None: request(app, method, path, app.token, body)
        self.assertEqual(call('POST', '/api/map/marks', {'id': 'cave', 'done': True})[0], 200)
        fresh = call('POST', '/api/play/create', {'name': 'New game'})[1]
        st, made = call('POST', '/api/play/create', {'name': 'Mod free', 'saves': 'copy', 'mods': 'none'})
        self.assertEqual(st, 200)
        app.profile = self.main                                     # as after a pick on the Saves page
        self.assertEqual(call('POST', '/api/play/select', {'id': made['id']})[0], 200)
        self.assertEqual(Path(call('GET', '/api/info')[1]['profile']), self.inst / 'profiles' / made['id'])
        self.assertEqual(call('GET', '/api/map/marks')[1]['marks'], {'cave': True}, 'copied with the saves')
        self.assertEqual(call('POST', '/api/play/select', {'id': fresh['id']})[0], 200)
        self.assertEqual(call('GET', '/api/map/marks')[1]['marks'], {}, 'a new game starts without marks')
        self.assertEqual(call('POST', '/api/play/select', {'id': made['id']})[0], 200)
        self.assertEqual(call('POST', '/api/play/remove', {'id': made['id']})[0], 409)
        proc = mock.Mock(spec=subprocess.Popen)
        proc.poll.return_value = None
        with mock.patch.object(play, 'start', return_value=proc) as start:
            self.assertEqual(call('POST', '/api/play/start', {})[0], 200)
            self.assertEqual(call('POST', '/api/play/start', {})[0], 409, 'a second click starts nothing')
            self.assertEqual(start.call_count, 1)
        self.assertTrue(call('GET', '/api/play')[1]['running'])
        proc.poll.return_value = 3
        v = call('GET', '/api/play')[1]
        self.assertEqual((v['running'], v['exit_code']), (False, 3))


class StartSettingsTest(Base):
    def shown(self):
        return {s['key']: s['value'] for s in startset.view(self.text())}

    def test_the_table_is_the_games(self):
        """Every value and default the page offers is one runtime/cfg_table.c has."""
        metas = {m[0].lower(): (m[1], m[2]) for m in re.findall(
            r'^    \{"(\w+)", "([^"]*)", (NULL|"[^"]*"), (?:LIVE|RESTART), (?:NULL|"[^"]*")\},', (ROOT / 'runtime' / 'cfg_table.c').read_text(encoding='utf-8'), re.M)}
        for _, key, _, _, default, choices in startset.SETTINGS:
            if key == startset.RAY_TRACING:
                levels = metas['rt_preset'][1].strip('"').split('|')
                self.assertTrue({v for v, _ in choices} <= set(levels))
                continue
            game_default, allowed = metas[key]
            if default is not None:
                self.assertEqual(default, game_default, key)
                self.assertIn(default, [v for v, _ in choices], key)
            allowed = allowed.strip('"')
            for value, _ in choices:
                if '..' in allowed:
                    low, high = map(int, allowed.split('..'))
                    self.assertTrue(low <= int(value) <= high, (key, value))
                elif allowed != 'NULL':
                    self.assertIn(value, allowed.split('|'), key)
        source = (ROOT / 'runtime' / 'vk_hwrt.c').read_text(encoding='utf-8')
        levels = {n: (m, sky, gi) for n, m, sky, gi in re.findall(r'\{"(\w+)", "(\w+)", (\d+), (\d+)\}', source)}
        self.assertEqual(levels, startset.RT_LEVELS)

    def test_a_change_writes_only_its_own_lines(self):
        play.set_start(self.inst, {'scene_upscaler': 'dlss', 'hdr': '0'})
        self.assertIn('scene_upscaler = dlss\n', self.text())
        self.assertNotIn('hdr', self.text(), 'the default it already had')
        self.assertTrue(self.text().startswith(INI.rstrip('\n')))
        before = self.text()
        for bad in ({'scene_upscaler': 'x'}, {'fps_limit': '30'}, {'mods_order': 'A'}, {'hdr': '1\nmods_disabled = B'}):
            with self.assertRaises(manager.Refused, msg=repr(bad)):
                play.set_start(self.inst, bad)
        with saves.lock(self.main), self.assertRaises(manager.Refused):
            play.set_start(self.inst, {'hdr': '1'})
        self.assertEqual(self.text(), before)

    def test_ray_tracing_is_the_menus_level(self):
        play.set_start(self.inst, {'ray_tracing': 'medium'})
        self.assertEqual(startset.values(self.text(), startset.RT_KEYS),
                         {'hwrt': 'both', 'hwrt_sky': '60', 'rtgi': '0', 'rt_preset': 'medium'})
        self.assertEqual(self.shown()['ray_tracing'], 'medium')
        self.ini.write_text(self.text().replace('rtgi = 0', 'rtgi = 40'), encoding='utf-8')
        self.assertEqual(self.shown()['ray_tracing'], 'custom')
        play.set_start(self.inst, {'ray_tracing': 'off'})
        self.assertEqual(self.shown()['ray_tracing'], 'off')
        self.assertIn('rtgi = 40', self.text(), 'off keeps the parts, as the menu does')

    def test_values_the_page_does_not_know_stay(self):
        self.ini.write_text(INI + '[display]\noutput_res = 1234x700\nTOTK_HDR = "1"\ndlaa = 1\n', encoding='utf-8')
        shown = self.shown()
        self.assertEqual((shown['output_res'], shown['hdr'], shown['scene_upscaler']), ('1234x700', '1', 'dlss'))
        play.set_start(self.inst, {'output_res': '1234x700', 'scene_upscaler': 'off'})
        self.assertEqual(self.shown()['scene_upscaler'], 'off')
        play.set_start(self.inst, {'output_res': ''})
        self.assertNotIn('output_res', self.text())

    def test_a_handheld_shows_its_own_default(self):
        with mock.patch.object(startset, '_handheld', return_value='deck'):
            self.assertEqual(self.shown()['scene_upscaler'], '')

    def test_each_profile_keeps_its_own(self):
        play.set_start(self.inst, {'scene_upscaler': 'fsr3', 'ray_tracing': 'high'})
        pid = play.create(self.inst, 'Other')
        play.select(self.inst, pid)
        self.assertEqual(self.shown()['scene_upscaler'], 'fsr3', 'a new profile starts with the settings in use')
        play.set_start(self.inst, {'scene_upscaler': 'dlss', 'ray_tracing': 'off', 'draw_distance': 'balanced'})
        self.ini.write_text(self.text().replace('fullscreen = 0', 'fullscreen = 1'), encoding='utf-8')
        play.select(self.inst, play.MAIN)
        now = self.shown()
        self.assertEqual((now['scene_upscaler'], now['ray_tracing'], now['draw_distance']), ('fsr3', 'high', 'off'))
        self.assertIn('fullscreen = 1', self.text(), 'everything else is shared')
        play.select(self.inst, pid)
        now = self.shown()
        self.assertEqual((now['scene_upscaler'], now['ray_tracing'], now['draw_distance']), ('dlss', 'off', 'balanced'))

    def test_a_profile_from_before_takes_over_the_settings_in_use(self):
        pid = play.create(self.inst, 'Old')
        entries = play.load(self.inst)
        del entries[1]['start']
        play._store(self.inst, entries)
        play.set_start(self.inst, {'hdr': '1'})
        play.select(self.inst, pid)
        self.assertEqual(self.shown()['hdr'], '1')


class SafeStartTest(Base):
    def test_it_runs_on_a_copy_and_writes_no_setting(self):
        calls = []
        before, tree = self.text(), saves.tree_hash(self.main / 'save' / UID)
        for _ in range(2):   # the second one replaces the first one's copy
            play.safe_start(self.inst, popen=lambda *a, **k: calls.append(k['env']))
            (self.inst / 'safe-start' / 'save' / UID / 'slot_00' / 'progress.sav').write_bytes(b'played')
        env, safe = calls[1], self.inst / 'safe-start'
        self.assertEqual(env['TOTK_PROFILE_DIR'], str(safe))
        self.assertEqual(set(env['TOTK_MODS_DISABLED'].split('|')), {'A', 'B'})
        self.assertEqual((env['TOTK_SCENE_UPSCALER'], env['TOTK_HWRT'], env['TOTK_MODS_REBUILD']), ('off', 'off', 'off'))
        self.assertEqual((self.text(), saves.tree_hash(self.main / 'save' / UID)), (before, tree))
        self.assertEqual([p['name'] for p in play.view(self.inst)['profiles']], ['Main'])
        with saves.lock(safe):
            self.assertTrue(play.view(self.inst)['running'], 'a safe start counts as the running game')
            with self.assertRaises(manager.Refused):
                play.safe_start(self.inst, popen=self.fail)
        self.assertTrue((safe / 'save' / UID).is_dir())

    def test_the_overrides_are_keys_of_the_game(self):
        source = (ROOT / 'runtime' / 'cfg_table.c').read_text(encoding='utf-8')
        for key, value in play.SAFE_SETTINGS.items():
            allowed = re.search(r'^    \{"' + key + r'", "[^"]*", (NULL|"[^"]*"),', source, re.M).group(1).strip('"')
            self.assertTrue(allowed == 'NULL' or value in allowed.split('|'), key)


class ReadyTest(Base):
    def setUp(self):
        super().setUp()
        self.cache = self.inst / 'build-cache'
        self.cache.mkdir()
        (self.cache / 'rebuild.txt').write_text('kit/python.exe\n-c\nx\n', encoding='utf-8')
        self.cheats = ready._tools()[0]

    def due(self):
        return ready.rebuild_due(self.inst)

    def built(self, name, rel, path, kind):
        key, content = self.cheats.fnv(rel.encode()), self.cheats.fnv(path.read_bytes())
        (self.cache / name).write_text(f'{key}\t{content}\t{kind}\t-\t\n', encoding='utf-8')

    def test_nothing_to_do(self):
        self.assertIsNone(self.due())

    def test_patches_plugins_and_what_the_build_knows(self):
        ips, sub = self.inst / 'mods/B/exefs/AB.ips', self.inst / 'mods/B/exefs/subsdk9'
        ips.parent.mkdir()
        ips.write_bytes(b'PATCH')
        self.assertEqual(self.due()['mods'], ['B'])
        self.built('exefs.status', 'B/exefs/AB.ips', ips, 'other')
        self.assertIsNone(self.due())
        ips.write_bytes(b'PATCH2')
        self.assertEqual(self.due()['mods'], ['B'], 'the file changed after the build')
        ips.unlink()
        sub.write_bytes(b'plugin')
        self.assertEqual(self.due()['mods'], ['B'])
        self.built('plugins.status', 'B/exefs/subsdk9', sub, 'plugin')
        self.assertIsNone(self.due())
        shutil.copy(self.cache / 'plugins.status', self.cache / 'plugins.stale')
        self.assertEqual(self.due()['mods'], ['B'])
        (self.cache / 'plugins.stale').unlink()
        mods.set_state(self.inst, ['B', 'A'], ['A', 'B'])
        self.assertIsNone(self.due(), 'built and switched off')
        shutil.rmtree(self.inst / 'mods/B')
        self.assertTrue(self.due()['gone'])

    def test_a_disabled_mod_waits_for_nothing(self):
        (self.inst / 'mods/A/exefs').mkdir()
        (self.inst / 'mods/A/exefs/AB.ips').write_bytes(b'PATCH')
        self.assertIsNone(self.due())

    def test_code_cheats(self):
        (self.inst / 'exefs').mkdir()
        (self.inst / 'exefs/main').write_bytes(b'NSO0' + bytes(0x3c) + bytes(range(32)))
        folder = self.inst / 'mods/B/cheats'
        folder.mkdir()
        cheat = folder / '0001020304050607.txt'
        cheat.write_text('[Data]\n04100000 00001000 00000001\n', encoding='utf-8')
        self.assertIsNone(self.due(), 'the game runs a data cheat without a rebuild')
        cheat.write_text('[Code]\n04000000 00001000 D503201F\n', encoding='utf-8')
        self.assertEqual(self.due()['mods'], ['B'])
        c = self.cheats.parse(cheat.read_text(), 'B')[0]
        content = self.cheats.fnv(' '.join(f'{w:08X}' for w in c.words).encode())
        (self.cache / 'cheats.status').write_text(f'{c.key}\t{content}\tcode\t0\t\n', encoding='utf-8')
        self.assertIsNone(self.due())

    def test_folder_mods_that_share_a_file_and_new_archives_are_merged(self):
        for n in 'AB':
            (self.inst / 'mods' / n / 'romfs/Pack').mkdir(parents=True)
            (self.inst / 'mods' / n / 'romfs/Pack/x.pack.zs').write_bytes(n.encode())
        self.assertIsNone(self.due(), 'A is off')
        mods.set_state(self.inst, ['B', 'A'], [])
        self.assertTrue(self.due()['merge'])
        mods.set_state(self.inst, ['B', 'A'], ['A'])
        (self.inst / 'mods/New.tkcl').write_bytes(b'x')
        self.assertTrue(self.due()['merge'])

    def test_a_rebuild_that_did_not_finish(self):
        (self.inst / 'mods/B/exefs').mkdir()
        (self.inst / 'mods/B/exefs/AB.ips').write_bytes(b'PATCH')
        (self.cache / 'cheats.status').write_text('', encoding='utf-8')
        self.assertFalse(self.due()['failed'])
        (self.cache / 'rebuild.skip').write_text('0', encoding='utf-8')
        os.utime(self.cache / 'cheats.status', (1, 1))
        self.assertTrue(self.due()['failed'])

    def test_rebuild_now_runs_the_setups_command_and_starts_nothing(self):
        calls = []
        ready.rebuild(self.inst, popen=lambda cmd, **k: calls.append((cmd, k['cwd'])))
        self.assertEqual(calls, [([str(self.inst / 'kit/python.exe'), '-c', 'x', '--no-start'], str(self.inst))])

    def test_update_view(self):
        layout = mock.Mock(root=Path(self.tmp.name))
        (Path(self.tmp.name) / 'VERSION').write_text('1.8.0-custom+abc', encoding='utf-8')
        folder = self.cache / 'update'
        folder.mkdir()
        with mock.patch.object(ready.layouts, 'find', return_value=layout), \
                mock.patch.object(ready.selfupdate, 'supported', return_value=None):
            self.assertEqual(ready.update_view(self.inst)['state'], '')
            for state, latest, want in (('available', '1.9.0', 'available'), ('ready', '1.8.0', 'current')):
                (folder / 'status.json').write_text(f'{{"state": "{state}", "latest": "{latest}"}}', encoding='utf-8')
                v = ready.update_view(self.inst)
                self.assertEqual((v['state'], v['local']), (want, '1.8.0'))
            with self.assertRaises(manager.Refused):
                ready.update_run(self.inst, 'apply', popen=self.fail)
        with mock.patch.object(ready.selfupdate, 'supported', return_value='a source build'):
            self.assertEqual(ready.update_view(self.inst), {'state': 'unsupported'})
            with self.assertRaises(manager.Refused):
                ready.update_run(self.inst, 'check', popen=self.fail)


if __name__ == '__main__':
    unittest.main()
