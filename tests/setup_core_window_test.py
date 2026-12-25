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
from installer.core import fontparts  # noqa: E402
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
        self.enterContext(mock.patch.dict(os.environ, {window.recent.ENV: str(self.tmp / 'recent.json')}))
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
        self.assertEqual(self.call('/do', {'what': 'choose', 'version': '1.2.1', 'language': 'ja'})['version'], '1.2.1')
        self.assertEqual(self.app.setup.found['update'], 'o')
        self.call('/do', {'what': 'install'})
        self.assertEqual([p['state'] for p in self.until('done')['parts']], ['done'])
        self.assertEqual(self.made, [(str(self.tmp / 'game'), True)])
        self.assertIn('game', json.loads((self.tmp / 'state/setup.json').read_text())['dest'])
        self.assertEqual(window.Setup(self.tmp / 'state').language, 'ja')
        self.assertTrue(self.app.should_exit() in (True, False))

    def test_an_update_starts_with_what_the_earlier_setup_knew(self):
        game, base = self.tmp / 'old game', self.tmp / 'base.nsp'
        game.mkdir()
        base.write_text('')
        (game / 'totk-install.json').write_text(json.dumps({'version': '1.2.1', 'lang': 'nl'}))
        window.recent.save(game, {'base': str(base), 'keys': str(self.tmp / 'gone.keys')})
        setup = window.Setup(self.tmp / 'other')
        self.assertEqual((setup.dest, setup.places, setup.language), (str(game), [str(base)], 'nl'))

    def test_the_companion_finds_the_last_game(self):
        self.answer['keys'] = str(self.tmp / 'prod.keys')
        (self.tmp / 'prod.keys').write_text('')
        self.look()
        self.until('files')
        self.call('/do', {'what': 'install'})
        self.until('done')
        self.assertEqual({k: window.recent.read().get(k) for k in ('dest', 'keys', 'base')},
                         {'dest': str(self.tmp / 'game'), 'keys': self.answer['keys'], 'base': None})

    def test_fonts_for_chinese_and_korean(self):
        self.look()
        self.assertIsNone(self.until('files')['fonts'])
        self.assertEqual(self.call('/do', {'what': 'choose', 'language': 'ko'})['fonts'], 'missing')
        empty, firmware = self.tmp / 'empty', self.tmp / 'Firmware' / '18'
        empty.mkdir()
        self.call('/path', {'what': 'firmware', 'path': str(empty)})
        self.assertEqual(self.call()['fonts'], 'wrong')
        (firmware / '0a.nca').mkdir(parents=True)
        (firmware / '0a.nca' / '00').write_bytes(b'x')
        (firmware / '0b.nca').write_bytes(b'x')
        self.assertEqual(len(fontparts.archives(firmware)), 2)
        self.call('/path', {'what': 'firmware', 'path': str(firmware)})
        self.assertEqual(self.call()['fonts'], 'firmware')
        # Beside the game files it is found without being asked for
        self.app.setup.firmware = None
        self.look()
        self.assertEqual(self.until('files')['firmware'], str(firmware))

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

    def rebuild(self, **options):
        game = self.tmp / 'game'
        game.mkdir(exist_ok=True)
        (game / 'totk-install.json').write_text(json.dumps({'version': '1.2.1', 'lang': 'de', 'inputs': {'base': {'name': 'b'}}}))
        (game / 'totk.ini').write_text('[language]\nlang = pt-BR\n')
        self.played = []
        play = mock.patch.object(window, 'play', lambda folder: self.played.append(folder) or True)
        play.start()
        self.addCleanup(play.stop)
        self.app.setup = window.Rebuild(self.tmp / 'state', game, **options)
        self.app.setup.begin()

    def test_rebuild(self):
        self.rebuild()
        self.assertEqual(self.until('left')['language'], 'pt-BR')       # what the player chose in the game
        self.assertEqual((self.played, self.made), ([str(self.tmp / 'game')], []))
        self.app.setup.left -= 10
        self.assertTrue(self.app.should_exit())
        self.rebuild(start=False)
        self.until('left')
        self.assertEqual(self.played, [])

    def test_rebuild_with_trouble(self):
        self.part.problem = 'compile'
        self.rebuild(update=True)
        view = self.until('bad')
        self.assertEqual((view['problem']['reason'], view['rebuild'], view['playable']), ('compile', 'update', False))
        self.assertIn('compile: more', (self.tmp / 'game/logs/update-fail.log').read_text())
        self.call('/do', {'what': 'play'})
        self.assertEqual(len(self.played), 1)
        self.part.problem, self.part.optional = 'looks', True
        self.call('/do', {'what': 'install'})
        self.assertEqual(self.until('done')['warnings'][0]['reason'], 'looks')      # it has to be read first
        self.assertEqual(len(self.played), 1)

    def test_rebuild_waits_for_the_game_and_stops(self):
        with mock.patch.object(window, 'held', lambda program: True):
            self.rebuild()
            self.until('work')
            self.call('/do', {'what': 'stop'})
            self.assertEqual(self.until('bad')['problem']['reason'], 'rebuild_stopped')
        self.assertFalse((self.tmp / 'game/one').exists())

    def test_rebuild_of_an_empty_folder(self):
        self.app.setup = window.Rebuild(self.tmp / 'state', self.tmp)
        self.app.setup.begin()
        self.assertEqual(self.until('bad')['problem']['reason'], 'no_install')

    def test_without_a_browser(self):
        app, told = self.app, []

        def tell(url):
            app.started -= 1000         # long past the time a server without a window ends
            told.append((url, app.should_exit()))
        app.without_window(tell, wait=0.3)
        self.assertEqual(told, [(app.url(), False)])
        self.assertFalse(app.should_exit())
        app.ever_connected = True
        app.without_window(tell, wait=0.3)
        self.assertEqual(len(told), 1)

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

    def test_every_language_says_the_same(self):
        english = json.loads((window.TEXT / 'en.json').read_text(encoding='utf-8'))
        marks = lambda text: sorted(re.findall(r'\{\w+\}', text if isinstance(text, str) else ' '.join(text)))
        files = sorted(f.stem for f in window.TEXT.glob('*.json') if f.stem != 'en')
        self.assertEqual(files, ['de', 'es', 'fr', 'it', 'ja', 'ko', 'nl', 'pt-BR', 'ru', 'vi', 'zh-Hans'])
        for name in files:
            pairs = json.loads((window.TEXT / f'{name}.json').read_text(encoding='utf-8'), object_pairs_hook=list)
            text = dict(pairs)
            self.assertEqual((len(pairs), list(text)), (len(english), list(english)), name)
            for key, words in english.items():
                self.assertEqual((type(text[key]), marks(text[key])), (type(words), marks(words)), f'{name} {key}')
                self.assertTrue(all(text[key]) and (isinstance(words, str) or len(text[key]) == 2), f'{name} {key}')

    def test_the_language_of_the_texts(self):
        for asked, got in {'de-AT': 'de', 'pt-PT': 'pt-BR', 'zh-TW': 'zh-Hans', 'zh-Hans': 'zh-Hans', 'xx': 'en', '../en': 'en', '': 'en'}.items():
            self.assertEqual(window.words(asked)['lang'], got, asked)
        self.assertEqual(window.words('xx', 'nl-NL')['lang'], 'nl')


if __name__ == '__main__':
    unittest.main()
