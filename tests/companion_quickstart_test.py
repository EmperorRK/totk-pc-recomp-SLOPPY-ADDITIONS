"""installer/companion quick start: --play with and without a profile, the reason a refused start leaves for the Play
page, and the desktop shortcut of a profile.

Run: python tests/companion_quickstart_test.py
"""
import os
import unittest
from pathlib import Path
from unittest import mock

from companion_play_test import Base
from installer import shortcuts
from installer.companion import __main__ as companion
from installer.companion import play, profiles, quickstart, server


class QuickStartTest(Base):
    def setUp(self):
        super().setUp()
        self.home = Path(self.tmp.name) / 'state'
        os.environ['TOTK_COMPANION_HOME'] = str(self.home)
        self.pid = play.create(self.inst, 'No mods', with_mods=False)
        self.game = mock.Mock()
        self.game.wait.return_value = 7
        for target, name, value in ((play, 'start', mock.Mock(return_value=self.game)),
                                    (companion.instance, 'hand_over', mock.Mock(return_value=1))):
            p = mock.patch.object(target, name, value)
            p.start()
            self.addCleanup(p.stop)

    def main_(self, *args):
        return companion.main(['--install', str(self.inst), '--play', *args])

    def test_it_plays_the_profile_in_use_and_waits_for_the_game(self):
        self.assertEqual(self.main_(), 7)
        self.assertEqual(profiles.profile_of(self.inst), self.main)
        companion.instance.hand_over.assert_not_called()

    def test_a_name_or_an_id_switches_first(self):
        for wanted in ('no MODS', self.pid):
            self.assertEqual(self.main_(wanted), 7)
            self.assertEqual(profiles.profile_of(self.inst), self.inst / 'profiles' / self.pid)
            play.select(self.inst, play.MAIN)

    def test_a_refused_start_opens_the_play_page_which_tells_why_once(self):
        self.assertEqual(self.main_('Gone'), 0)
        play.start.assert_not_called()
        self.assertEqual(companion.instance.hand_over.call_args.args[1], 'home')
        self.assertIn('is gone', quickstart.problem(self.home))
        self.assertIsNone(quickstart.problem(self.home))

    def test_the_game_running_refuses_a_switch(self):
        with play.locked(self.inst):
            self.main_('No mods')
        self.assertTrue(quickstart.problem(self.home))
        self.assertEqual(profiles.profile_of(self.inst), self.main)

    def test_the_shortcut_starts_the_profile_by_id(self):
        desk = Path(self.tmp.name) / 'Desktop'
        desk.mkdir()
        play.rename(self.inst, self.pid, 'What? "100%"')
        command = (Path('C:/kit/pythonw.exe'), ['-m', 'installer.companion', '--install', str(self.inst)])
        with mock.patch.object(shortcuts, 'companion_command', return_value=command), \
                mock.patch.object(shortcuts, '_folder', return_value=desk), \
                mock.patch.object(shortcuts, '_desktop_dir', return_value=desk), \
                mock.patch.object(shortcuts, '_save') as save:
            name = quickstart.shortcut(self.inst, self.pid)
        if os.name == 'nt':
            link, exe, args, icon = save.call_args.args
            self.assertEqual((link, exe, icon), (desk / name, command[0], play.exe_of(self.inst)))
            self.assertTrue(args.endswith('--play ' + self.pid), args)
        else:
            self.assertIn(f'"--play" "{self.pid}"', (desk / name).read_text(encoding='utf-8'))
        self.assertNotRegex(name, r'[?"]')

    def test_no_shortcut_without_the_build_kit(self):
        with mock.patch.object(shortcuts, 'companion_command', return_value=None), self.assertRaises(play.Refused):
            quickstart.shortcut(self.inst, play.MAIN)

    def test_the_desktop_entry_quotes_its_command(self):
        text = shortcuts.desktop_entry('A', ['/opt/My $Game', '100%'], 'i').decode()
        self.assertIn('Exec="/opt/My \\\\$Game" "100%%"\n', text)

    def test_the_page_call(self):
        self.main_('Gone')
        app = server.App(self.home, install=self.inst, idle_exit=0, first_window=0)
        app.serve()
        import threading
        threading.Thread(target=app.httpd.serve_forever, daemon=True).start()
        self.addCleanup(app.httpd.server_close)
        self.addCleanup(app.httpd.shutdown)
        status, answer = companion.instance.call(app.port, app.token, 'GET', '/api/play/problem')
        self.assertEqual(status, 200)
        self.assertIn('is gone', answer['problem'])


if __name__ == '__main__':
    unittest.main()
