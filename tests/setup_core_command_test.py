"""Setup without a window and the programs that start it, with pretend parts and files. No game data.

    python tests/setup_core_command_test.py [llvm/bin folder of a release: also builds and tries TotK-Setup.exe]
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import types
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
from installer.core import command, window  # noqa: E402
from installer.core.engine import Failed, Part  # noqa: E402

LLVM = sys.argv.pop(1) if len(sys.argv) > 1 and Path(sys.argv[1]).is_dir() else None


class Made(Part):
    def __init__(self, name, problem=None, optional=False):
        self.name, self.problem, self.optional, self.outputs = name, problem, optional, (name,)

    def make(self, job):
        job.progress(1, 2, 'files')
        if self.problem:
            raise Failed(self.problem, 'why')
        (job.folder / self.name).write_text('')


class CommandTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(ignore_cleanup_errors=True)
        self.addCleanup(tmp.cleanup)
        self.tmp, self.game, self.said, self.seen = Path(tmp.name), Path(tmp.name) / 'game', [], None
        self.parts = [Made('data'), Made('compile')]
        self.answer = {'base': 'b', 'update': 'u', 'keys': 'k', 'version': '1.4.3', 'updates': {}, 'problems': []}

        def parts_for(setup):
            self.seen = setup
            return self.parts
        for patch in (mock.patch.object(window.find, 'find', lambda places: dict(self.answer)),
                      mock.patch.object(window.find, 'cover', lambda *a: None),
                      mock.patch.object(window.checks, 'problem', lambda *a: None),
                      mock.patch.object(window, 'parts_for', parts_for)):
            patch.start()
            self.addCleanup(patch.stop)

    def run_it(self, **given):
        options = types.SimpleNamespace(**{**dict.fromkeys(('base', 'update', 'keys', 'firmware', 'lang')), 'dlss': False,
                                           'fsr': False, **given})
        self.said.clear()
        return command.run(options, self.game, self.said.append, self.tmp / 'state')

    FILES = {'base': 'x/base.xci', 'update': 'x/update.nsp', 'keys': 'x/prod.keys'}

    def test_install_and_again(self):
        self.assertEqual(self.run_it(**self.FILES, lang='ja'), 0)
        self.assertEqual(self.seen.language, 'ja')
        self.assertEqual(self.said[-1], 'progress 1 Ready to play')
        shares = [float(line.split()[1]) for line in self.said]
        self.assertEqual(shares, sorted(shares))
        self.assertTrue(all(line.startswith('progress 0.') for line in self.said[:-1]))
        (self.game / 'totk-install.json').write_text(json.dumps({'version': '1.4.3', 'lang': 'ja'}))
        self.assertEqual(self.run_it(), 0)          # an update by the launcher: no files
        self.assertEqual(self.said, ['progress 1 Already built'])
        self.assertEqual(self.seen.language, 'ja')

    def test_files_it_cannot_use(self):
        self.answer['problems'] = [{'file': 'x/update.nsp', 'reason': 'damaged', 'detail': 'a'}]
        self.assertEqual(self.run_it(**self.FILES), 1)
        self.assertTrue(self.said[1].startswith('wrong-input update A game file is damaged.'), self.said)
        self.answer['problems'] = [{'file': None, 'reason': 'base_missing', 'detail': ''}]
        self.assertEqual(self.run_it(**self.FILES), 1)
        self.assertTrue(self.said[1].startswith('wrong-input game '), self.said)
        self.assertEqual(self.run_it(), 1)          # nothing there and nothing given
        self.assertTrue(self.said[1].startswith('wrong-input game '), self.said)

    def test_trouble_at_work(self):
        self.parts = [Made('looks', 'looks', True), Made('data')]
        self.assertEqual(self.run_it(**self.FILES), 0)
        self.assertIn('The colour looks could not be made', self.said[-2])
        self.parts = [Made('compile', 'compile')]
        self.assertEqual(self.run_it(**self.FILES), 1)
        self.assertIn('The game could not be built', self.said[-1])

    def test_stop(self):
        class Endless(Made):
            def make(part, job):
                threading.Timer(0.1, self.seen.stop).start()
                while True:
                    job.progress(1, 9, 'files')
        self.parts = [Endless('data')]
        self.assertEqual(self.run_it(**self.FILES), 3)

    def test_command_line(self):
        for arguments in ([], ['--dest', 'x', '--lang', 'klingon'], ['--dest', 'x', '--launcher-prepare']):
            with self.assertRaises(SystemExit) as caught, mock.patch('sys.stderr'):
                command.main(arguments)
            self.assertEqual(caught.exception.code, 2)

    @unittest.skipUnless(LLVM and sys.platform == 'win32', 'needs the compiler of a release')
    def test_the_starter(self):
        def build(source, out, *more):
            out.parent.mkdir(exist_ok=True, parents=True)
            subprocess.run([f'{LLVM}/clang.exe', '-Os', '-municode', '-Wall', '-Werror', *more, source, '-o', out], check=True)
        here = self.tmp / 'a folder é'
        (self.tmp / 'tell.c').write_text(r'''
            #include <windows.h>
            #include <stdio.h>
            int wmain(void) { wchar_t at[999]; GetCurrentDirectoryW(999, at); wchar_t to[999]; GetModuleFileNameW(0, to, 990);
            wcscat(to, L".txt"); FILE *f = _wfopen(to, L"w, ccs=UTF-8"); fwprintf(f, L"%ls\n%ls", at, GetCommandLineW());
            fclose(f); return 7; }''')
        starter = here / 'TotK-Setup.exe'
        build(ROOT / 'installer/core/start.c', starter, '-mwindows')
        run = lambda more: subprocess.run(f'"{starter}" {more}', cwd=self.tmp, timeout=20).returncode
        self.assertEqual(run('--play'), 2)
        build(self.tmp / 'tell.c', here / 'game/totk.exe')
        self.assertEqual(run('--play --x "a b"'), 7)
        told = (here / 'game/totk.exe.txt').read_text(encoding='utf-8-sig').splitlines()
        self.assertEqual(told, [str((here / 'game').resolve()), f'"{here}\\game\\totk.exe" --x "a b"'])
        shutil.copytree(here / 'game', here / 'python')
        os.rename(here / 'python/totk.exe', here / 'python/pythonw.exe')
        for typed, passed in (('--rebuild "x y"', '--rebuild "x y"'), ('C:\\dropped.nsp', ''), ('', '')):
            said = here / 'python/pythonw.exe.txt'
            said.unlink(missing_ok=True)
            self.assertEqual(run(typed), 0)
            told = []
            for _ in range(400):        # the starter does not wait for it
                if said.is_file() and len(told := said.read_text(encoding='utf-8-sig').splitlines()) == 2:
                    break
                time.sleep(0.05)
            self.assertEqual(len(told), 2, typed)
            self.assertTrue(told[1].endswith(f'-m installer.core.window {passed}'), told)
            self.assertEqual(Path(told[0]), here.resolve())


if __name__ == '__main__':
    unittest.main()
