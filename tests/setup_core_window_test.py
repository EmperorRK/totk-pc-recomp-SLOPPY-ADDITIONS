"""The Setup window's server with pretend parts and files: every page's state, stop, failure, the token. No game data, no browser.

    python tests/setup_core_window_test.py
"""
import json
import os
import re
import sys
import tempfile
import threading
import time
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
from installer.companion import instance  # noqa: E402
from installer.core import pickers, window  # noqa: E402
from installer.core.engine import Failed, Part  # noqa: E402


class Pretend(Part):
    outputs = ('one',)
    name, problem, gate = 'data', None, None

    def make(self, job):
        while self.gate and not self.gate.is_set():
            job.progress(3, 10, 'bytes')
            time.sleep(0.01)
        if self.problem:
            raise Failed(self.problem, 'more')
        (job.folder / 'one').write_text('1')


class WindowTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(ignore_cleanup_errors=True)
        self.addCleanup(tmp.cleanup)
        self.tmp = Path(tmp.name)
        self.app = window.App(self.tmp / 'state')
        self.app.serve()
        threading.Thread(target=self.app.httpd.serve_forever, kwargs={'poll_interval': 0.05}, daemon=True).start()
        self.addCleanup(self.app.httpd.server_close)
        self.addCleanup(self.app.httpd.shutdown)
        self.app.setup.dest = str(self.tmp / 'game')
        self.part, self.pc, self.made = Pretend(), None, []
        self.answer = {'base': 'b', 'update': 'u', 'keys': 'k', 'version': '1.4.3', 'updates': {'1.2.1': 'o', '1.4.3': 'u'},
                       'problems': []}
        for patch in (mock.patch.object(window.find, 'find', lambda places: dict(self.answer)),
                      mock.patch.object(window.find, 'cover', lambda *a: b'\xff\xd8\xff'),
                      mock.patch.object(window.checks, 'problem', lambda *a: self.pc),
                      mock.patch.object(window.finishparts, 'shortcuts', lambda *a: self.made.append(a)),
                      mock.patch.object(window, 'parts_for', lambda setup: [self.part])):
            patch.start()
            self.addCleanup(patch.stop)

    def call(self, path='', body=None):
        status, answer = instance.call(self.app.port, self.app.token, 'POST' if body else 'GET', '/api/setup' + path, body, 10)
        self.assertEqual(status, 200, answer)
        return answer

    def until(self, page):
        for _ in range(500):
            view = self.call()
            if view['page'] == page and not view['busy']:
                return view
            time.sleep(0.01)
        self.fail(f'{view["page"]} instead of {page}: {view["problem"]}')

    def look(self):
        self.call('/path', {'what': 'folder', 'path': str(self.tmp)})

    def test_install(self):
        self.look()
        self.assertTrue(self.until('files')['cover'])
        self.assertEqual(self.call('/do', {'what': 'choose', 'version': '1.2.1', 'language': 'ja-JP'})['version'], '1.2.1')
        self.assertEqual(self.app.setup.found['update'], 'o')
        self.call('/do', {'what': 'install'})
        self.assertEqual([p['state'] for p in self.until('done')['parts']], ['done'])
        self.assertEqual(self.made, [(str(self.tmp / 'game'), True)])
        self.assertIn('game', json.loads((self.tmp / 'state/setup.json').read_text())['dest'])
        self.assertEqual(window.Setup(self.tmp / 'state').language, 'ja-JP')
        self.assertTrue(self.app.should_exit() in (True, False))

    def test_stop_and_a_second_setup(self):
        self.part.gate = threading.Event()
        self.look()
        self.until('files')
        self.call('/do', {'what': 'install'})
        self.until('work')
        self.app.first_window = 0
        self.assertFalse(self.app.should_exit())        # no window, but at work
        other = window.Setup(self.tmp / 'state2')
        other.dest, other.found = self.app.setup.dest, dict(self.answer)
        for _ in range(200):
            if (self.tmp / 'game/build-cache/parts.json').parent.is_dir() and self.call()['parts']:
                break
            time.sleep(0.01)
        other.install()
        while other.page == 'work':
            time.sleep(0.01)
        self.assertEqual(other.problem['reason'], 'folder_busy')
        self.call('/do', {'what': 'stop'})
        self.until('files')

    def test_problems(self):
        self.answer['problems'] = [{'file': 'x', 'reason': 'damaged', 'detail': ''}]
        self.look()
        self.assertEqual(self.until('bad')['problem']['reason'], 'damaged')
        self.answer['problems'] = []
        self.call('/do', {'what': 'again'})
        self.until('files')
        self.pc = {'reason': 'old_vulkan', 'detail': 'x'}
        self.call('/do', {'what': 'install'})
        self.assertEqual(self.until('bad')['problem']['reason'], 'old_vulkan')
        self.assertFalse((self.tmp / 'game/one').exists())
        self.pc = None
        self.call('/do', {'what': 'files'})
        self.part.problem = 'disk_full'
        self.call('/do', {'what': 'install'})
        self.assertEqual(self.until('bad')['problem']['reason'], 'disk_full')
        self.assertIn('disk_full', self.call('/log')['text'])
        self.assertEqual(self.call('/path', {'what': 'folder', 'path': str(self.tmp / 'no')}), {'missing': True})
        with mock.patch.object(pickers, 'folder', side_effect=pickers.NoPicker('x')):
            self.assertTrue(self.call('/pick', {'what': 'folder', 'title': 't'})['none'])

    def test_only_with_the_token(self):
        self.assertEqual(instance.call(self.app.port, 'wrong', 'GET', '/api/setup')[0], 403)
        self.assertEqual(instance.call(self.app.port, 'wrong', 'POST', '/api/setup/do', {'what': 'install'})[0], 403)

    def test_own_folder(self):
        full, empty = self.tmp / 'full', self.tmp / 'empty'
        empty.mkdir()
        full.mkdir()
        (full / 'a').write_text('')
        self.assertEqual(window.own_folder(full), full / window.NAME)
        self.assertEqual(window.own_folder(empty), empty)

    def test_every_text_the_page_uses(self):
        text = json.loads((window.TEXT / 'en.json').read_text(encoding='utf-8'))
        code = (ROOT / 'installer/companion/web/setup.js').read_text(encoding='utf-8')
        used = set(re.findall(r"(?:say|row)\('(\w+)'", code)) | set(re.findall(r"button\('\w*', '(\w+)'", code))
        self.assertEqual({name for name in used if name not in text and not name.endswith('_')}, set())


if __name__ == '__main__':
    unittest.main()
