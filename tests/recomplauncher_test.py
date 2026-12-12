"""RecompLauncher support: recomplauncher.json against the setup it drives, and installer/recomplauncher.py's translation
of the setup's events into the launcher's lines. No game files, no tools; stdlib only.

Run: python tests/recomplauncher_test.py
"""
import json
import re
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
from installer import recomplauncher as rl, selfupdate, steps, updatecheck  # noqa: E402
from installer.events import load_catalog  # noqa: E402

MANIFEST = json.loads((ROOT / 'recomplauncher.json').read_text(encoding='utf-8'))


class ManifestTest(unittest.TestCase):
    def test_paths_name_the_game_folder_the_setup_installs_to(self):
        text = json.dumps(MANIFEST)
        for path in re.findall(r'\{install\}/([^"/]+)', text):
            self.assertEqual(path, rl.GAME_DIR)
        self.assertEqual(MANIFEST['folders']['game'], [{'path': '{install}/' + rl.GAME_DIR}])

    def test_start_and_prepare_run_the_shipped_programs(self):
        # The launcher's guide: start.program is the program the release ships (TotK-Setup.exe --play, AppRun --play),
        # never the built game; the AppImage entry stands for its AppRun.
        launcher = (ROOT / 'installer' / 'launcher' / 'launcher.c').read_text(encoding='utf-8')
        apprun = (ROOT / 'tools' / 'make_release_linux.py').read_text(encoding='utf-8')
        release = (ROOT / 'tools' / 'make_release.py').read_text(encoding='utf-8')
        self.assertEqual(MANIFEST['start'], {'program': ['TotK-Setup.exe', 'TotK-Setup-x86_64.AppImage'],
                                             'args': ['--play']})
        self.assertIn('L"--play"', launcher)
        self.assertIn(f'"$HERE/{rl.GAME_DIR}/totk"', apprun)
        self.assertIn('if [ "$1" = "--play" ]', apprun)
        # RecompLauncher runs the first name its install folder holds. The AppImage goes first, and the AppImage ships
        # no recomplauncher.cmd: one in the unpacked AppImage made the launcher run the setup step under Proton.
        self.assertEqual(MANIFEST['prepare']['program'], ['TotK-Setup-x86_64.AppImage', 'recomplauncher.cmd'])
        self.assertIn("'recomplauncher.cmd'", release)
        start = release.index('def build_sources(')
        self.assertNotIn('write_recomplauncher', release[start:release.index('\ndef ', start)])
        self.assertNotIn('recomplauncher.cmd', apprun)
        self.assertIn('if [ "$1" = "--launcher-prepare" ]', apprun)

    def test_both_windows_builders_ship_the_manifest(self):
        # The fork's releases come from make_custom_setup.py. Release 1.3.6.3 was built without the manifest because only
        # make_release.py wrote it, and RecompLauncher reads recomplauncher.json from the release download alone.
        for name in ('make_release.py', 'make_custom_setup.py'):
            src = (ROOT / 'tools' / name).read_text(encoding='utf-8')
            body = src[src.index('def main('):]
            with self.subTest(builder=name):
                self.assertIn('write_recomplauncher(out)', body)
                self.assertLess(body.index('write_recomplauncher(out)'), body.index('write_manifest('))

    @unittest.skipUnless(sys.platform == 'win32', 'recomplauncher.cmd runs under cmd.exe')
    def test_the_setup_step_names_the_full_download_when_python_is_missing(self):
        # Release 1.3.7.1: RecompLauncher installed the small update download, which has no python\; cmd said only "The
        # system cannot find the path specified." and exited with 3, the setup's "cancelled".
        import subprocess
        sys.path.insert(0, str(ROOT / 'tools'))
        import make_release
        version = (ROOT / 'VERSION').read_text(encoding='utf-8').strip()
        with tempfile.TemporaryDirectory() as d:
            make_release.write_recomplauncher(Path(d))
            r = subprocess.run(['cmd', '/c', str(Path(d) / 'recomplauncher.cmd'), '--launcher-prepare'],
                               capture_output=True, text=True, timeout=60)
        self.assertEqual(r.returncode, make_release.RECOMPLAUNCHER_MISSING_PYTHON)
        self.assertNotIn(r.returncode, (0, 1, 2, 3))   # the setup's own codes (installer/recomplauncher.py)
        self.assertIn(f'Install SLOPPY-ADDITIONS-{version}-windows.zip', r.stdout)
        self.assertNotIn('cannot find the path', r.stdout + r.stderr)

    def test_keys_are_asked_for_by_the_encrypted_formats(self):
        # The launcher's guide (SETUP-INPUTS.md, "Keys, only for XCI/NSP"): prod.keys is a key input of this game, not
        # the old shared switch.prod-keys, and the formats that need it name it in requires.
        inputs = {i['id']: i for i in MANIFEST['inputs']}
        self.assertNotIn('shared', inputs['keys'])
        self.assertEqual(inputs['keys']['formats'], [{'type': 'file', 'extensions': ['keys']}])
        for id_ in ('game', 'update'):
            for fmt in inputs[id_]['formats']:
                with self.subTest(input=id_, extensions=fmt['extensions']):
                    self.assertEqual(fmt['requires'], ['keys'])

    def test_title_ids_are_the_setups(self):
        inputs = {i['id']: i for i in MANIFEST['inputs']}
        self.assertEqual(inputs['game']['check']['ids'], ['0100F2C0115B6000'])
        self.assertEqual(inputs['update']['check']['ids'], [steps.UPDATE_TITLE_ID])

    def test_input_ids_are_the_ones_errors_name(self):
        ids = {i['id'] for i in MANIFEST['inputs']}
        self.assertLessEqual(set(rl.INPUT_IDS.values()) | set(rl.ERROR_INPUTS.values()), ids)

    def test_prepare_arguments_parse(self):
        args = []
        for a in MANIFEST['prepare']['args']:
            args.append(a.replace('{input:', 'X').replace('}', ''))
        for option in MANIFEST['prepare']['options']:
            args += option['args']
        with mock.patch.object(rl, 'prepare', side_effect=lambda a: a) as run:
            parsed = rl.main(args)
        run.assert_called_once()
        self.assertEqual((parsed.base, parsed.update, parsed.keys, parsed.firmware), ('Xgame', 'Xupdate', 'Xkeys',
                                                                                     'Xfirmware'))
        self.assertTrue(parsed.dlss and parsed.fsr)

    def test_settings_write_keys_the_game_reads(self):
        example = (ROOT / 'totk.ini.example').read_text(encoding='utf-8')
        sections = set(re.findall(r'^\[(.+)\]$', example, re.MULTILINE))
        for setting in MANIFEST['settings']:
            for choice in setting['choices']:
                for key in choice['set']:
                    section, name = key.split('/')
                    with self.subTest(key=key):
                        self.assertIn(section, sections)
                        self.assertRegex(example, rf'(?m)^# {re.escape(name)} = ')

    def test_languages_are_the_setups(self):
        setting = next(s for s in MANIFEST['settings'] if s['id'] == 'language')
        codes = [c['set']['language/lang'] for c in setting['choices']]
        self.assertEqual(sorted(codes), sorted(steps.ini.LANGUAGES))


class TranslatorTest(unittest.TestCase):
    def run_events(self, events):
        lines, now = [], [0.0]
        t = rl.Translator(lines.append, catalog=load_catalog(), clock=lambda: now[0])
        for e in events:
            now[0] += 10
            t.event(e)
        return lines

    def test_progress_counts_only_the_steps_the_plan_runs(self):
        lines = self.run_events([
            {'type': 'start', 'steps': ['check', 'extract', 'compile', 'cleanup']},
            {'type': 'plan', 'run': ['check', 'compile', 'cleanup']},
            {'type': 'step', 'step': 'check', 'state': 'started'},
            {'type': 'step', 'step': 'check', 'state': 'done'},
            {'type': 'step', 'step': 'extract', 'state': 'skipped'},
            {'type': 'step', 'step': 'compile', 'state': 'started'},
            {'type': 'progress', 'step': 'compile', 'phase': 'objects', 'done': 50, 'total': 100},
            {'type': 'step', 'step': 'compile', 'state': 'done'},
            {'type': 'step', 'step': 'cleanup', 'state': 'started'},
            {'type': 'step', 'step': 'cleanup', 'state': 'done'},
            {'type': 'end', 'result': 'ok'},
        ])
        shares = [float(line.split()[1]) for line in lines]
        self.assertTrue(all(line.startswith('progress ') for line in lines), lines)
        self.assertEqual(shares, sorted(shares))
        total = rl.WEIGHTS['check'] + rl.WEIGHTS['compile'] + rl.WEIGHTS['cleanup']
        self.assertAlmostEqual(shares[2], (rl.WEIGHTS['check'] + rl.WEIGHTS['compile'] / 2) / total, places=3)
        self.assertEqual(lines[-1], 'progress 1.000 ' + load_catalog()['ui.result_ok'])

    def test_a_run_with_nothing_to_build_says_already_built(self):
        # The launcher reruns the setup step after every release it installs; the guide's line tells it the game is
        # current without waiting for a build.
        lines = self.run_events([
            {'type': 'start', 'steps': ['check', 'extract', 'compile', 'cleanup']},
            {'type': 'plan', 'run': ['check', 'cleanup']},
            {'type': 'step', 'step': 'check', 'state': 'started'},
            {'type': 'step', 'step': 'check', 'state': 'done'},
            {'type': 'step', 'step': 'cleanup', 'state': 'started'},
            {'type': 'step', 'step': 'cleanup', 'state': 'done'},
            {'type': 'end', 'result': 'ok'},
        ])
        self.assertEqual(lines[-1], 'progress 1 Already built')
        self.assertEqual(rl.ALWAYS_STEPS, {'check', 'cleanup'})

    def test_refused_input_gives_wrong_input(self):
        cases = [({'id': 'check.keys_wrong', 'params': {'input': 'update'}}, 'update'),
                 ({'id': 'check.not_game_file', 'params': {'input': 'base'}}, 'game'),
                 ({'id': 'check.keys_unreadable', 'params': {}}, 'keys'),
                 ({'id': 'check.firmware_empty', 'params': {'path': 'x'}}, 'firmware'),
                 ({'id': 'check.disk_space', 'params': {'path': 'x', 'need_gb': 1, 'free_gb': 0}}, None)]
        for error, which in cases:
            with self.subTest(id=error['id']):
                lines = self.run_events([{'type': 'error', **error}, {'type': 'end', 'result': 'failed'}])
                wrong = [line for line in lines if line.startswith('wrong-input ')]
                self.assertEqual([w.split()[1] for w in wrong], [which] if which else [])
                self.assertNotIn('{', lines[0])


class SelfUpdateTest(unittest.TestCase):
    """Under RecompLauncher (RECOMPLAUNCHER=1) the game and the setup window leave updates to the launcher."""

    def test_launcher_managed(self):
        self.assertTrue(updatecheck.launcher_managed({'RECOMPLAUNCHER': '1'}))
        self.assertFalse(updatecheck.launcher_managed({}))
        self.assertFalse(updatecheck.launcher_managed({'RECOMPLAUNCHER': '0'}))

    def test_in_game_update_refuses_under_the_launcher(self):
        layout = SimpleNamespace(dev=False)
        with mock.patch.dict('os.environ', {'RECOMPLAUNCHER': '1'}),                 mock.patch.object(selfupdate.layouts, 'uses_kit', return_value=True):
            self.assertIn('RecompLauncher', selfupdate.supported(layout))
        with mock.patch.dict('os.environ', {}, clear=True),                 mock.patch.object(selfupdate.layouts, 'uses_kit', return_value=True):
            self.assertIsNone(selfupdate.supported(layout))

    def test_game_and_setup_window_check_the_variable(self):
        update_c = (ROOT / 'runtime' / 'update.c').read_text(encoding='utf-8')
        menu = (ROOT / 'runtime' / 'ui' / 'menu.cpp').read_text(encoding='utf-8')
        gui = (ROOT / 'installer' / 'gui.py').read_text(encoding='utf-8')
        self.assertIn('getenv("RECOMPLAUNCHER")', update_c)
        self.assertIn('known = !update_launcher_managed()', update_c)
        self.assertIn('update_launcher_managed()', update_c[update_c.index('void update_boot('):])
        self.assertIn('if (update_launcher_managed()) {', menu)
        self.assertIn('check_updates=not updatecheck.launcher_managed()', gui)


class LanguageTest(unittest.TestCase):
    def test_ini_choice_then_recorded_then_system(self):
        with tempfile.TemporaryDirectory() as d:
            dest = Path(d)
            with mock.patch.object(rl, 'windows_ui_language', return_value='de'):
                self.assertEqual(rl.game_language(dest), 'de')
                (dest / 'totk-install.json').write_text('{}')
                self.assertIsNone(rl.game_language(dest))
                (dest / 'totk.ini').write_text('[language]\nlang = zh-CN\n')
                self.assertEqual(rl.game_language(dest), 'zh-Hans')

    def test_unpicked_files_stay_off_the_command(self):
        args = SimpleNamespace(base=None, update=None, keys='k', firmware=None, dlss=False, fsr=True)
        with tempfile.TemporaryDirectory() as d, mock.patch.object(rl, 'game_language', return_value=None):
            command = rl.setup_command(args, Path(d), Path(d) / 'game')
        self.assertNotIn('--base', command)
        self.assertNotIn('--lang', command)
        self.assertEqual(command[command.index('--keys') + 1], 'k')
        self.assertIn('--fsr', command)
        self.assertNotIn('--dlss', command)


class CheckDestTest(unittest.TestCase):
    """A first install takes a folder that holds only totk.ini (the launcher's settings) and refuses any other file."""

    def check(self, dest):
        ctx = SimpleNamespace(layout=SimpleNamespace(root=dest, missing=lambda cpu: []), reporter=None, dest=dest,
                              temp=dest / 'build-cache' / 'work', mode='install', state={},
                              options=SimpleNamespace(lang='xx', firmware=None))
        with self.assertRaises(steps.InstallError) as e:
            steps.Check().run(ctx)
        return e.exception.id

    def test_totk_ini_alone_is_accepted(self):
        with tempfile.TemporaryDirectory() as d:
            dest = Path(d)
            (dest / 'totk.ini').write_text('[display]\nfullscreen = 1\n')
            self.assertEqual(self.check(dest), 'check.lang_unknown')   # past the empty-folder check
            (dest / 'other.txt').write_text('x')
            self.assertEqual(self.check(dest), 'check.dest_not_empty')


if __name__ == '__main__':
    unittest.main()
