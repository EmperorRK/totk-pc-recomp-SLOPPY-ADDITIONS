"""installer/companion Report a problem (C08): the zip of a synthetic install whose logs and settings are full of
synthetic secrets and private paths. Nothing private may be in the zip, everything useful must be.

Run: python tests/companion_report_test.py
"""
import io
import json
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
from installer.companion import report  # noqa: E402

USER = 'jdoe-testuser'
PC = 'DESKTOP-TEST01'
KEY = '0123456789abcdef0123456789ABCDEF'
SHA = 'e5aa8d48e68cbb82ed4416c7b6b29a46fe4a998ee149d6dbf979164c628efcb6'


class ReportTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        t = Path(self.tmp.name)
        self.home = t / 'Users' / USER
        self.inst = self.home / 'Games' / 'TotK Recomp'
        self.keys = self.home / 'Switch' / 'prod.keys'
        (self.inst / 'logs').mkdir(parents=True)
        (self.inst / 'build-cache').mkdir()
        (self.inst / 'mods' / 'ZGW').mkdir(parents=True)
        (self.inst / 'mods' / 'Cheats').mkdir()
        (self.inst / 'profile' / 'save' / ('a' * 32) / 'slot_00').mkdir(parents=True)
        (self.inst / 'profile' / 'save' / ('a' * 32) / 'slot_00' / 'progress.sav').write_bytes(b'SAVEDATA')
        (self.keys.parent).mkdir(parents=True)
        self.keys.write_text(f'header_key = {KEY}\n')
        log = (f'version: SLOPPY ADDITIONS fork 1.4.9, game 1.2.1\n'
               f'cfg: read {self.inst}\\totk.ini: 4 keys\n'
               f'setup: keys {self.keys}\n'
               f'title key {KEY} for {USER}\n'
               f'RomFS index {self.inst}/romfs-index.bin: SHA-256 {SHA}\n'
               f'mail me at jdoe@example.com or {USER}@private-host.example\n'
               f'computer {PC.lower()}\n'
               f'other path {self.home}\\Documents\\notes.txt\n'
               'mods: ZGW: on, romfs exefs subsdk, ok\n'
               'crash: access violation at main+0x1234 in ActorSystem::update\n')
        (self.inst / 'logs' / 'totk.log').write_text(log * 3)
        (self.inst / 'logs' / 'totk.1.log').write_text('older run\n')
        (self.inst / 'logs' / 'totk.4.log').write_text('too old\n')
        (self.inst / 'build-cache' / 'plugins.status').write_text(f'ZGW: 103 hooks ok\n{self.inst}\\mods\\ZGW\n')
        (self.inst / 'build-cache' / 'exefs.data').write_bytes(b'\0' * 100)
        (self.inst / 'build-cache' / 'oops.sav.log').write_text('never')
        (self.inst / 'totk.ini').write_text(f'fullscreen = 0\nmods_order = ZGW\nrecent_keys_path = {self.keys}\n'
                                            f'texpack_dir = {self.home}\\Packs\n')
        (self.inst / 'totk-install.json').write_text(json.dumps({
            'format': 1, 'release': '1.4.9', 'lang': 'en-US',
            'inputs': {'base': {'name': 'My Private Dump.nsp', 'size': 1, 'sha256': SHA}},
            'steps': {'compile': {'finished': '2026-12-15T10:00:00Z', 'release': '1.4.9', 'key': KEY}}}))
        self.redact = report.Redactor(install=self.inst, home=self.home, user=USER, keys=self.keys, computer=PC)

    def tearDown(self):
        self.tmp.cleanup()

    def zip_text(self):
        data = report.build(report.collect(self.inst, self.redact))
        z = zipfile.ZipFile(io.BytesIO(data))
        return {n: z.read(n).decode('utf-8') for n in z.namelist()}

    def test_nothing_private(self):
        files = self.zip_text()
        blob = '\n'.join(files.values())
        for secret in (USER, KEY, KEY.lower(), 'prod.keys', str(self.keys), str(self.home), 'jdoe@example.com', PC,
                       'private-host',
                       'My Private Dump', 'SAVEDATA', str(self.inst)):
            self.assertNotIn(secret.lower(), blob.lower(), secret)
        self.assertNotIn('progress.sav', ' '.join(files))
        self.assertNotIn('build-cache/exefs.data', files)
        self.assertNotIn('build-cache/oops.sav.log', files)
        self.assertNotIn('logs/totk.4.log', files)

    def test_useful_parts_kept(self):
        files = self.zip_text()
        log = files['logs/totk.log']
        self.assertIn('mods: ZGW: on, romfs exefs subsdk, ok', log)
        self.assertIn('crash: access violation at main+0x1234', log)
        self.assertIn(SHA, log, 'a SHA-256 is not a key and stays')
        self.assertIn('<install>', log)
        self.assertIn('<home>\\Documents', log)
        self.assertIn('<keys>', log)
        self.assertIn('build-cache/plugins.status', files)
        self.assertIn('fullscreen = 0', files['settings.txt'])
        self.assertNotIn('recent_keys_path', files['settings.txt'])
        self.assertIn('left out', files['settings.txt'])
        self.assertIn('ZGW', files['mods.txt'])
        self.assertIn('release: 1.4.9', files['install.txt'])
        self.assertIn('README.txt', files)
        self.assertIn('logs/totk.1.log', files)

    def test_coop_privacy(self):
        kit = self.inst / 'build-kit'
        kit.mkdir()
        (kit / 'totk.ini.example').write_text('coop_password =\ncoop_room_code =\ncoop_host =\ncoop_mode = off\nmotion_server =\n')
        (self.inst / 'totk.ini').write_text('Coop_Password = a b=c!\ncoop_room_code = RIVER-1234\ncoop_host = castle.lan\ncoop_mode = join\nmotion_server = phone.lan/2\n')
        (self.inst / 'logs' / 'totk.1.log').write_text('session: connected to old.lan:5029, mods none\n'
                                                      'coop: player 1 connected from 192.0.2.25\n')
        files = self.zip_text()
        self.assertIn('coop_mode = join', files['settings.txt'])
        self.assertIn('motion_server = <private>', files['settings.txt'])
        for secret in ('a b=c!', 'RIVER-1234', 'castle.lan', 'old.lan', '5029', '192.0.2.25', 'phone.lan'):
            self.assertNotIn(secret, '\n'.join(files.values()))

    def test_log_tail(self):
        big = self.inst / 'logs' / 'totk.log'
        big.write_text('x' * 100 + '\n' + 'y' * (report.LOG_TAIL + 10) + '\nlast line\n')
        text = dict(report.collect(self.inst, self.redact))['logs/totk.log']
        self.assertTrue(text.startswith('[... the first'))
        self.assertTrue(text.rstrip().endswith('last line'))
        self.assertLessEqual(len(text), report.LOG_TAIL + 100)

    def test_tail_inside_password(self):
        log = self.inst / 'logs' / 'totk.log'
        log.write_text('TOTK_COOP_PASSWORD=tailsecret')
        self.assertNotIn('tailsecret', report._tail(log, 10))

    def test_without_install(self):
        files = dict(report.collect(None, self.redact))
        self.assertEqual(list(files), ['system.txt'])

    def test_write_unique(self):
        data = report.build(report.collect(self.inst, self.redact))
        out = Path(self.tmp.name) / 'out'
        a, b = report.write(data, out), report.write(data, out)
        self.assertNotEqual(a, b)
        self.assertTrue(zipfile.is_zipfile(a))


if __name__ == '__main__':
    unittest.main(verbosity=1)
