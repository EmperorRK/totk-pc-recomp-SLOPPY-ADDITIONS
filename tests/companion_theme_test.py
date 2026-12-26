"""installer/companion/theme.py: the companion's colours are those of the game's menu themes and can be read, and
saves.picture: the picture of a save slot. Synthetic files only.

Run: python tests/companion_theme_test.py
"""
import re
import struct
import sys
import tempfile
import threading
import unittest
import urllib.error
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(ROOT), str(ROOT / 'tests')]
from companion_saves_test import UID, make_profile  # noqa: E402
from installer.companion import play, saves, server, theme  # noqa: E402

JPEG = b'\xff\xd8\xff\xe0' + bytes(40) + b'\xff\xd9'
CAPTION = bytes(60) + struct.pack('<I', len(JPEG)) + JPEG + bytes(30)


def menu_colors():
    """{theme: {ImGui colour: rrggbb}} of runtime/ui/menu.cpp style_init."""
    text = (ROOT / 'runtime/ui/menu.cpp').read_text(encoding='utf-8')
    body = text[text.index('static void style_init('):]
    out = {}
    for block in body[:body.index('\n}\n')].split('case MENU_THEME_')[1:]:
        named = {}

        def color(value):
            """pal_col(0xRRGGBB), a named colour, or red, green and blue as numbers or as name.x, name.y, name.z."""
            if m := re.search(r'0x(\w{6})', value):
                return m[1].lower()
            if m := re.search(r'(\w+)\.x', value):
                return named.get(m[1])
            if value in named:
                return named[value]
            rgb = re.findall(r'\d*\.?\d+(?=f|,|\))', value.replace('ImVec4', ''))[:3]
            return ''.join(f'{int(float(x) * 255 + .5):02x}' for x in rgb)
        for m in re.finditer(r'(\w+) = (pal_col\(0x\w{6}\))|(\w+)(\(\d\.\d+f, [^)]*\))[,;]', block):
            named[m[1] or m[3]] = color(m[2] or m[4])
        out[re.match(r'\w+', block)[0].lower()] = {m[1]: color(m[2])
                                                  for m in re.finditer(r'ImGuiCol_(\w+)\] = (.+?);', block)}
    return out


class ThemeTest(unittest.TestCase):
    def test_colors_are_the_menus(self):
        menu = menu_colors()
        for name, mine in theme.THEMES.items():
            want = [menu[name][k] for k in ('WindowBg', 'Button', 'ButtonHovered', 'TabSelected', 'Text', 'TextDisabled',
                                            'TabSelectedOverline', 'NavCursor')]
            for got, there in zip(mine, want):
                self.assertTrue(all(abs(a - b) <= 1 for a, b in zip(theme._rgb(got), theme._rgb(there))), (name, mine, want))
        cfg = (ROOT / 'runtime/cfg_table.c').read_text(encoding='utf-8')
        offered = re.search(r'"MENU_THEME", "default", "([^"]+)"', cfg)[1].split('|')
        self.assertEqual(set(offered), set(theme.THEMES) | {'custom'})

    def check_readable(self, install):
        c = theme.colors(install)
        for ground in ('bg', 'panel', 'panel2'):
            for name in ('dim', 'warn', 'bad', 'good', 'accent'):
                self.assertGreaterEqual(theme.contrast(c[name], c[ground]), 4.5, (name, ground, c))
        for front, ground in (('text', 'bg'), ('text', 'panel'), ('on-act', 'act'), ('on-play', 'play'), ('on-panel2', 'panel2'), ('on-panel2', 'hover'),
                              ('text', 'field'), ('text', 'side'), ('dim', 'side')):
            self.assertGreaterEqual(theme.contrast(c[front], c[ground]), 4.4, (front, ground, c))

    def test_every_theme_can_be_read(self):
        with tempfile.TemporaryDirectory() as t:
            self.assertEqual(theme.colors(Path(t))['bg'], theme.THEMES['default'][0])   # no totk.ini
            for name in theme.THEMES:
                (Path(t) / 'totk.ini').write_text(f'[display]\nmenu_theme = {name}\n')
                self.assertEqual(theme.colors(t)['bg'], theme.THEMES[name][0])
                self.check_readable(t)

    def test_own_palette(self):
        with tempfile.TemporaryDirectory() as t:
            ini = Path(t) / 'totk.ini'
            own = '#101010,#202020,303030,#404040,#505050,#151515,#121212,#ff00aa,#777777,#FFCC00,'
            ini.write_text(f'[display]\nmenu_theme = custom\nmenu_colors = {own}\n')
            c = theme.colors(t)
            self.assertEqual((c['bg'], c['panel2'], c['play']), ('101010', '202020', 'ff00aa'))
            self.check_readable(t)   # its text is nearly its background
            for bad in ('', '#101010,#202020', own.replace('#ff00aa', 'red;}')):
                ini.write_text(f'[display]\nmenu_theme = custom\nmenu_colors = {bad}\n')
                self.assertEqual(theme.colors(t)['bg'], theme.THEMES['default'][0])
                self.assertNotIn('red', theme.css(t))


class PictureTest(unittest.TestCase):
    def test_picture_of_a_slot(self):
        with tempfile.TemporaryDirectory() as t:
            slot = Path(t)
            self.assertIsNone(saves.picture(slot))
            for data, want in ((CAPTION, JPEG), (b'c' * 64, None), (JPEG, None), (CAPTION[:80], None),
                               (CAPTION.replace(b'\xff\xd9', b'\0\0'), None)):
                (slot / 'caption.sav').write_bytes(data)
                self.assertEqual(saves.picture(slot), want)

    def test_routes(self):
        with tempfile.TemporaryDirectory() as t:
            inst = Path(t) / 'game'
            slot = make_profile(inst / 'profile') / 'save' / UID / 'slot_00'
            play.exe_of(inst).write_bytes(b'')
            (inst / 'totk.ini').write_text('[display]\nmenu_theme = light\n')
            app = server.App(Path(t) / 'state', install=inst)
            app.serve()
            threading.Thread(target=app.httpd.serve_forever, daemon=True).start()

            def ask(path, token=app.token):
                try:
                    with urllib.request.urlopen(f'http://127.0.0.1:{app.port}{path}{"&" if "?" in path else "?"}t={token}') as r:
                        return r.status, r.headers['Content-Type'], r.read()
                except urllib.error.HTTPError as e:
                    with e:
                        return e.code, '', e.read()
            try:
                here = '/api/play/picture?id=main', f'/api/saves/picture?user={UID}&slot=slot_00'
                self.assertEqual([ask(p)[0] for p in here], [404, 404])
                self.assertFalse(play.view(inst)['profiles'][0]['picture'])
                (slot / 'caption.sav').write_bytes(CAPTION)
                for p in here:
                    self.assertEqual(ask(p), (200, 'image/jpeg', JPEG))
                    self.assertEqual(ask(p, 'wrong')[0], 403)
                self.assertTrue(play.view(inst)['profiles'][0]['picture'])
                for bad in ('user=..&slot=slot_00', f'user={UID}&slot=../slot_00', f'user={UID}&slot=slot_07'):
                    self.assertEqual(ask('/api/saves/picture?' + bad)[0], 404)
                status, ctype, css = ask('/theme.css')
                self.assertEqual((status, ctype), (200, 'text/css; charset=utf-8'))
                self.assertIn(b'color-scheme: light', css)
            finally:
                app.httpd.shutdown()
                app.httpd.server_close()


if __name__ == '__main__':
    unittest.main()
