"""installer/companion: the window shell (server, token and Host checks, the event stream, single instance, window
placement and its recovery when a monitor is gone). No browser, no game files; stdlib only.

Run: python tests/companion_test.py
"""
import http.client
import json
import os
import socket
import sys
import tempfile
import threading
import time
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
from installer.companion import instance, paths, placement, server  # noqa: E402


def request(app, method, path, token=None, body=None, host=None, ctype='application/json'):
    conn = http.client.HTTPConnection('127.0.0.1', app.port, timeout=5)
    headers = {'Host': host or f'127.0.0.1:{app.port}'}
    if token is not None:
        headers['X-Companion-Token'] = token
    data = None
    if body is not None:
        data = body if isinstance(body, bytes) else json.dumps(body).encode()
        headers['Content-Type'] = ctype
    conn.request(method, path, body=data, headers=headers)
    r = conn.getresponse()
    raw = r.read()
    conn.close()
    try:
        return r.status, json.loads(raw)
    except ValueError:
        return r.status, raw


class Served(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.state = Path(self.tmp.name)
        self.app = server.App(self.state, idle_exit=0.3, first_window=0.5)
        self.app.serve()
        self.thread = threading.Thread(target=self.app.httpd.serve_forever, kwargs={'poll_interval': 0.05}, daemon=True)
        self.thread.start()

    def tearDown(self):
        self.app.httpd.shutdown()
        self.app.httpd.server_close()
        self.tmp.cleanup()


class ServerTest(Served):
    def test_token_and_host(self):
        self.assertEqual(request(self.app, 'GET', '/api/ping', self.app.token)[0], 200)
        self.assertEqual(request(self.app, 'GET', '/api/ping')[0], 403)
        self.assertEqual(request(self.app, 'GET', '/api/ping', 'x' * 32)[0], 403)
        self.assertEqual(request(self.app, 'GET', '/api/ping', self.app.token, host='attacker.example')[0], 403)
        self.assertEqual(request(self.app, 'GET', f'/api/ping?t={self.app.token}')[0], 200)
        self.assertEqual(request(self.app, 'GET', '/api/ping', self.app.token, host=f'localhost:{self.app.port}')[0], 200)

    def test_post_needs_json(self):
        st, _ = request(self.app, 'POST', '/api/show', self.app.token, body=b'page=home', ctype='text/plain')
        self.assertEqual(st, 415)
        st, _ = request(self.app, 'POST', '/api/show', self.app.token, body=b'{bad', ctype='application/json')
        self.assertEqual(st, 400)

    def test_static_stays_in_web(self):
        st, body = request(self.app, 'GET', '/')
        self.assertEqual(st, 200)
        self.assertIn(b'TotK Companion', body)
        for bad in ('/../server.py', '/%2e%2e/server.py', '/..%5cserver.py', '/web/../../server.py'):
            self.assertEqual(request(self.app, 'GET', bad)[0], 404, bad)
        self.assertEqual(request(self.app, 'GET', '/app.js')[0], 200)

    def test_info_labels_the_version(self):
        # The window shows players the bare number (AGENTS.md, "Writing"); the full string stays for reports.
        with mock.patch.object(server, 'version', return_value='1.5.1-custom+2942e30c'):
            st, info = request(self.app, 'GET', '/api/info', self.app.token)
        self.assertEqual((st, info['version'], info['label']), (200, '1.5.1-custom+2942e30c', '1.5.1'))
        with mock.patch.object(server, 'version', return_value='1.5.1-map-story+2942e30c'):
            self.assertEqual(request(self.app, 'GET', '/api/info', self.app.token)[1]['label'], '1.5.1 (map-story)')

    def test_unknown_call(self):
        self.assertEqual(request(self.app, 'GET', '/api/nothing', self.app.token)[0], 404)

    def test_show_without_window_opens_one(self):
        opened = []
        self.app.opener = opened.append
        st, ans = request(self.app, 'POST', '/api/show', self.app.token, {'page': 'report'})
        self.assertEqual((st, ans['result'], opened), (200, 'opened', ['report']))
        request(self.app, 'POST', '/api/show', self.app.token, {'page': '../../etc'})
        self.assertEqual(opened[-1], 'home')

    def test_events_push_and_idle_exit(self):
        self.assertFalse(self.app.should_exit())
        time.sleep(0.6)
        self.assertTrue(self.app.should_exit(), 'no window ever connected: exits after first_window')
        sock = socket.create_connection(('127.0.0.1', self.app.port))
        sock.sendall(f'GET /api/events?t={self.app.token} HTTP/1.1\r\nHost: 127.0.0.1:{self.app.port}\r\n\r\n'.encode())
        got = b''
        while b'event: hello' not in got:
            got += sock.recv(4096)
        self.assertFalse(self.app.should_exit())
        self.assertEqual(request(self.app, 'POST', '/api/show', self.app.token, {'page': 'saves'})[1]['result'], 'shown')
        while b'"saves"' not in got:
            got += sock.recv(4096)
        self.assertIn(b'event: show', got)
        sock.close()
        self.app.publish('status', {})   # the write to the closed socket ends the stream
        deadline = time.time() + 5
        while self.app.window_count() and time.time() < deadline:
            self.app.publish('status', {})
            time.sleep(0.05)
        self.assertEqual(self.app.window_count(), 0)
        time.sleep(0.4)
        self.assertTrue(self.app.should_exit(), 'the last window closed: exits after idle_exit')

    def test_window_rect_saved(self):
        st, _ = request(self.app, 'POST', '/api/window', self.app.token, {'x': 10, 'y': 20, 'w': 900, 'h': 700})
        self.assertEqual(st, 200)
        self.assertEqual(placement.load(self.state), (10, 20, 900, 700))
        st, _ = request(self.app, 'POST', '/api/window', self.app.token, {'x': 10, 'y': 20, 'w': 5, 'h': 5})
        self.assertEqual(st, 400)
        st, _ = request(self.app, 'POST', '/api/window', self.app.token, {'x': 'a'})
        self.assertEqual(st, 400)
        self.assertEqual(placement.load(self.state), (10, 20, 900, 700))


class InstanceTest(Served):
    def test_hand_over_to_running(self):
        instance.write(self.state, self.app.port, self.app.token, os.getpid())
        opened = []
        self.app.opener = opened.append
        self.assertEqual(instance.hand_over(self.state, 'mods'), os.getpid())
        self.assertEqual(opened, ['mods'])

    def test_stale_file(self):
        instance.write(self.state, self.app.port, 'not-the-token', 1)
        self.assertIsNone(instance.hand_over(self.state, 'home'))
        free = socket.socket()
        free.bind(('127.0.0.1', 0))
        port = free.getsockname()[1]
        free.close()
        instance.write(self.state, port, 'x', 1)
        self.assertIsNone(instance.hand_over(self.state, 'home'))
        (self.state / instance.NAME).write_text('{broken', encoding='utf-8')
        self.assertIsNone(instance.hand_over(self.state, 'home'))

    def test_clear_only_own(self):
        instance.write(self.state, 1, 'newer', 2)
        instance.clear(self.state, 'older')
        self.assertIsNotNone(instance.read(self.state))
        instance.clear(self.state, 'newer')
        self.assertIsNone(instance.read(self.state))


class PlacementTest(unittest.TestCase):
    MONS = [(0, 0, 1920, 1040, True), (1920, 0, 4480, 1400, False)]

    def test_kept_when_visible(self):
        self.assertEqual(placement.resolve((2000, 100, 1000, 800), self.MONS), (2000, 100, 1000, 800))
        self.assertEqual(placement.resolve((-500, 10, 800, 600), self.MONS), (-500, 10, 800, 600))

    def test_monitor_gone(self):
        # stored on the second monitor, which is unplugged now: centred on the primary one
        x, y, w, h = placement.resolve((2000, 100, 1000, 800), self.MONS[:1])
        self.assertEqual((w, h), (1000, 800))
        self.assertTrue(placement.visible((x, y, w, h), self.MONS[:1]))
        self.assertEqual((x, y), ((1920 - 1000) // 2, (1040 - 800) // 2))

    def test_title_bar_off_screen(self):
        # the window's body shows but its title bar is above every monitor: it could not be moved
        self.assertFalse(placement.visible((100, -200, 800, 600), self.MONS))
        x, y, _, _ = placement.resolve((100, -200, 800, 600), self.MONS)
        self.assertGreaterEqual(y, 0)
        # only a sliver of the title bar shows: too little to grab
        self.assertFalse(placement.visible((1860, 1000, 800, 600), self.MONS[:1]))

    def test_smaller_screen_clamps(self):
        x, y, w, h = placement.resolve((5000, 5000, 3000, 2000), [(0, 0, 1280, 720, True)])
        self.assertLessEqual(w, 1280)
        self.assertLessEqual(h, 720)
        self.assertTrue(placement.visible((x, y, w, h), [(0, 0, 1280, 720, True)]))

    def test_unknown_monitors(self):
        self.assertEqual(placement.resolve((5, 5, 900, 700), []), (None, None, 900, 700))
        self.assertEqual(placement.resolve(None, []), (None, None) + placement.DEFAULT)

    def test_load_rejects_junk(self):
        with tempfile.TemporaryDirectory() as t:
            self.assertIsNone(placement.load(Path(t)))
            (Path(t) / placement.NAME).write_text('{"x": 1, "y": 2, "w": "wide", "h": 3}', encoding='utf-8')
            self.assertIsNone(placement.load(Path(t)))

    @unittest.skipUnless(sys.platform == 'win32', 'Windows monitor list')
    def test_real_monitors(self):
        mons = placement.monitors()
        self.assertTrue(mons and any(m[4] for m in mons))


class BrowserTest(unittest.TestCase):
    @unittest.skipUnless(sys.platform == 'win32', 'Windows browser search')
    def test_edge_first(self):
        from unittest import mock
        from installer.companion import browser
        with tempfile.TemporaryDirectory() as t:
            edge = Path(t) / 'Microsoft' / 'Edge' / 'Application' / 'msedge.exe'
            edge.parent.mkdir(parents=True)
            edge.write_bytes(b'')
            other = Path(t) / 'other-chromium.exe'
            env = {'ProgramFiles(x86)': t, 'ProgramFiles': '', 'LOCALAPPDATA': ''}
            with mock.patch.dict(os.environ, env), \
                    mock.patch.object(browser, '_app_path', lambda exe: other if exe == 'chrome.exe' else None):
                os.environ.pop(browser.ENV, None)
                self.assertEqual(browser.find(), edge, 'Edge in its folder wins over a registered chrome.exe')
                edge.unlink()
                self.assertEqual(browser.find(), other)
            with mock.patch.dict(os.environ, {browser.ENV: 'none'}):
                self.assertEqual(browser.find(), 'none')


class ShortcutTest(unittest.TestCase):
    def test_linux_desktop_entry_quotes_paths(self):
        from installer.core import finishparts
        text = finishparts.desktop_entry('A', ['/opt/My $Game', '100%'], '/opt/My $Game', 'i')
        self.assertIn('Exec=/usr/bin/env -- "/opt/My \\\\$Game" "100%%"\n', text)
        self.assertIn('Path=/opt/My $Game\n', text)

    def test_the_menu_gets_the_game_and_the_companion_the_desktop_the_game(self):
        from installer.core import finishparts
        with tempfile.TemporaryDirectory() as t:
            menu, desk, made = Path(t) / 'menu', Path(t) / 'desk', []
            with mock.patch.multiple(finishparts, _menu=lambda: menu, _desktop=lambda: desk, WINDOWS=True,
                                     companion_command=lambda folder: ['companion'],
                                     _link=lambda path, command, *rest: made.append((path, command[0]))):
                finishparts.shortcuts(Path(t), True)
            game = Path(t) / finishparts.GAME
            self.assertEqual(made, [(menu / f'{finishparts.SHORTCUT}.lnk', game),
                                    (menu / f'{finishparts.COMPANION}.lnk', 'companion'),
                                    (desk / f'{finishparts.SHORTCUT}.lnk', game)])

    @unittest.skipUnless(os.name == 'nt', 'Windows shortcuts')
    def test_a_windows_shortcut_holds_its_command(self):
        from installer.core import finishparts
        with tempfile.TemporaryDirectory() as t:
            link = finishparts._link(Path(t) / 'Zelda é.lnk', [sys.executable, '--install', r'C:\My Games\TotK'], t, sys.executable)
            data = link.read_bytes()
            self.assertIn(r'--install "C:\My Games\TotK"'.encode('utf-16-le'), data)


class PathsTest(unittest.TestCase):
    def test_install_of(self):
        with tempfile.TemporaryDirectory() as t:
            inst = Path(t) / 'TotK'
            (inst / 'build-kit' / 'installer' / 'companion').mkdir(parents=True)
            (inst / 'totk-install.json').write_text('{}', encoding='utf-8')
            self.assertEqual(paths.install_of(inst / 'build-kit' / 'installer' / 'companion'), inst.resolve())
            self.assertIsNone(paths.install_of(Path(t) / 'elsewhere'))

    def test_state_override(self):
        old = os.environ.get(paths.ENV_HOME)
        os.environ[paths.ENV_HOME] = '/x/y'
        try:
            self.assertEqual(paths.state_dir(), Path('/x/y'))
        finally:
            if old is None:
                del os.environ[paths.ENV_HOME]
            else:
                os.environ[paths.ENV_HOME] = old


if __name__ == '__main__':
    unittest.main(verbosity=1)
