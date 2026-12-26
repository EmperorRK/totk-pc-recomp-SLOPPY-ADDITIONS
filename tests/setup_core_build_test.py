"""installer/core/buildparts.py: the language in totk.ini, the file hash, and texts for every part and reason.

    python tests/setup_core_build_test.py
"""
import hashlib
import inspect
import json
import os
import re
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
from installer.core import buildparts, finishparts, fontparts, gameparts, gamefiles, modparts, shapes, window  # noqa: E402
from installer.core.engine import Engine, Failed, Part  # noqa: E402

TEXT = json.loads((ROOT / 'installer/core/text/en.json').read_text(encoding='utf-8'))


class Given(Part):
    def __init__(self, name):
        self.name = name

    def key(self):
        return ''

    def make(self, job):
        pass


class BuildTest(unittest.TestCase):
    def test_language(self):
        example = (ROOT / 'totk.ini.example').read_text(encoding='utf-8')
        new = buildparts.with_language(example, 'ja')
        changed = [(a, b) for a, b in zip(example.splitlines(), new.splitlines()) if a != b]
        self.assertEqual(changed, [('# lang = en-US', 'lang = ja')])
        self.assertEqual(buildparts.with_language(new, 'ja'), new)
        self.assertEqual(buildparts.with_language('[a]\r\nlang = x\r\n[language]\r\nlang = de\r\nlang = fr\r\nz = 1\r\n', 'nl-NL'),
                         '[a]\r\nlang = x\r\n[language]\r\nlang = nl-NL\r\nz = 1\r\n')
        self.assertEqual(buildparts.with_language('a = 1', 'nl-NL'), 'a = 1\n[language]\nlang = nl-NL\n')

    def test_language_of_the_system(self):
        for text in ((ROOT / 'totk.ini.example').read_text(encoding='utf-8'), 'a = 1', '[language]\r\nmenu_lang = de\r\n'):
            self.assertEqual(buildparts.with_language(text, 'auto'), text)      # no line: the game refuses `lang = auto`
        self.assertEqual(buildparts.with_language('[a]\nlang = x\n[language]\n# lang = en-US\nlang = auto\nz = 1\n', 'auto'),
                         '[a]\nlang = x\n[language]\n# lang = en-US\nz = 1\n')

    def test_hash_follows_content_not_place(self):
        with tempfile.TemporaryDirectory() as tmp:
            for name, text in (('one', 'x'), ('two', 'x'), ('three', 'y')):
                folder = Path(tmp, name, 'kit')
                folder.mkdir(parents=True)
                (folder / 'a').write_text(text)
            one, two, three = (buildparts.digest(Path(tmp, name, 'kit')) for name in ('one', 'two', 'three'))
        self.assertEqual(one, two)
        self.assertNotEqual(one, three)

    def test_texts(self):
        parts = [*buildparts.ALL, shapes.Shapes, *modparts.ALL, gameparts.Code, gameparts.Data, finishparts.KitCopy, finishparts.Dlss, finishparts.Fsr,
                 finishparts.Verify, finishparts.Finish]
        self.assertEqual([p.name for p in parts if 'part_' + p.name not in TEXT], [])
        code = ''.join(p.read_text(encoding='utf-8') for p in (ROOT / 'installer/core').glob('*.py'))
        reasons = {*gamefiles.REASONS, *re.findall(r"Failed\('(\w+)'", code), *re.findall(r"'reason': '(\w+)'", code)}
        self.assertEqual([r for r in reasons if 'bad_' + r not in TEXT], [])

    def test_kit_keeps_the_time_of_unchanged_files(self):
        with tempfile.TemporaryDirectory() as tmp:
            source, game = Path(tmp, 'release'), Path(tmp, 'game')
            (source / 'tools').mkdir(parents=True)
            game.mkdir()
            for name, text in (('VERSION', '1'), ('tools/same.py', 'x'), ('tools/other.py', 'a')):
                (source / name).write_text(text)
            part = finishparts.KitCopy(source)
            Engine(game, [part]).run()
            old = {n: (game / 'build-kit' / n).stat().st_mtime_ns for n in ('tools/same.py', 'tools/other.py')}
            (source / 'VERSION').write_text('2')
            (source / 'tools/other.py').write_text('b')
            for name in old:
                os.utime(source / name, ns=(10 ** 18, 10 ** 18))
            buildparts.digest.cache_clear()
            Engine(game, [part]).run()
            new = {n: (game / 'build-kit' / n).stat().st_mtime_ns for n in old}
            self.assertEqual(new['tools/same.py'], old['tools/same.py'])
            self.assertEqual((new['tools/other.py'], (game / 'build-kit/tools/other.py').read_text()), (10 ** 18, 'b'))
            self.assertEqual(sorted(p.name for p in game.iterdir()), ['build-cache', 'build-kit'])

    def test_kit_leaves_out_what_an_older_release_left(self):
        with tempfile.TemporaryDirectory() as tmp:
            source, game = Path(tmp, 'release'), Path(tmp, 'game')
            (source / 'runtime').mkdir(parents=True)
            game.mkdir()
            for name in ('VERSION', 'runtime/new.c', 'runtime/old.c'):
                (source / name).write_text('1')
            (source / 'release-files.json').write_text(json.dumps({'files': {'VERSION': {}, 'runtime/new.c': {}}}))
            Engine(game, [finishparts.KitCopy(source)]).run()
            kit = game / 'build-kit'
            self.assertEqual(sorted(p.relative_to(kit).as_posix() for p in kit.rglob('*') if p.is_file()),
                             ['VERSION', 'release-files.json', 'runtime/new.c'])

    def test_shaders_stay_when_only_the_program_changes(self):
        with tempfile.TemporaryDirectory() as tmp:
            kit, game = Path(tmp, 'kit'), Path(tmp, 'game')
            for name in ('runtime/shader-abi.sha256', 'runtime/menu.c', 'data/shader_list.tsv', 'bin/' + buildparts.XLATE[0], 'VERSION'):
                (kit / name).parent.mkdir(parents=True, exist_ok=True)
                (kit / name).write_text('1')
            part = buildparts.Shaders(buildparts.Kit(kit), '1.2.1', 'en-US')
            self.assertNotIn('compile', part.needs)
            self.assertIn('compile', part.after)
            keys = []
            for name in ('', 'runtime/menu.c', 'runtime/shader-abi.sha256', 'bin/' + buildparts.XLATE[0], 'data/shader_list.tsv'):
                if name:
                    (kit / name).write_text('2')
                buildparts.digest.cache_clear()
                keys.append(part.key())
            self.assertEqual(keys[0], keys[1])
            self.assertEqual(len(set(keys)), 4)

    def test_a_new_version_alone_links_the_program_again(self):
        with tempfile.TemporaryDirectory() as tmp:
            kit = Path(tmp)
            (kit / 'runtime').mkdir()
            part = buildparts.Compile(buildparts.Kit(kit), '1.2.1', 'en-US', kit)
            keys = []
            for version in '12':
                (kit / 'VERSION').write_text(version)
                buildparts.digest.cache_clear()
                keys.append(part.key())
            self.assertNotEqual(*keys)

    def test_a_patch_folder_of_the_player_stays(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            skin = folder / 'mods/ZGW/romfs/TexToGo/ZeldaV3_RaulSkin_Alb.0.txtg'
            skin.parent.mkdir(parents=True)
            skin.write_bytes(b'x')
            own = folder / modparts.Zgw.target / 'own.txt'
            own.parent.mkdir(parents=True)
            own.write_text('mine')
            part = modparts.Zgw(buildparts.Kit(ROOT), '1.2.1', 'en-US', folder)
            self.assertEqual(Engine(folder, [Given('data'), part]).run(), {})
            self.assertEqual([p.name for p in own.parent.iterdir()], ['own.txt'])
            (own.parent / part.MARK).write_text('')     # Setup's own goes when the mod does
            skin.unlink()
            self.assertEqual(Engine(folder, [Given('data'), part]).run(), {})
            self.assertFalse(own.parent.exists())

    def test_a_removed_ground_patch_is_missed(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            part = modparts.Ground(buildparts.Kit(ROOT), '1.2.1', 'en-US', folder)
            file = folder / 'mods/Pack/romfs' / part.FILE
            file.parent.mkdir(parents=True)
            file.write_bytes(b'x')
            (folder / part.CHECKED).parent.mkdir()
            (folder / part.CHECKED).write_text(json.dumps({'Pack': {'from': [], 'made': True}}))
            self.assertFalse(part.ready(folder))
            made = folder / part.place('Pack')
            made.mkdir(parents=True)
            for name in ('patch.txt', part.MARK):
                (made / name).write_text('')
            self.assertTrue(part.ready(folder))

    def coop(self, zgw=True):
        """A game folder and a kit whose tool writes a mod instead of making one from game files."""
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        kit, folder, runs = Path(tmp.name, 'kit'), Path(tmp.name, 'game'), []
        for name in ('tools/coop/build_mod.py', 'tools/coop/online', 'bin/' + modparts.Coop.SERVER):
            (kit / name).parent.mkdir(parents=True, exist_ok=True)
            (kit / name).write_text('x')
        (folder / 'romfs').mkdir(parents=True)
        (folder / 'totk.ini').write_text('[mods]\nmods_order = ZGW|Other\n[online]\n# online_tab = 0\n')
        for mod, file in (('ZGW', 'TexToGo/ZeldaV3_RaulSkin_Alb.0.txtg'), ('ZGW', 'RSDB/ActorInfo.Product.141.rstbl.byml.zs'),
                          ('Other', 'Model/a.bfres')):
            if zgw or mod != 'ZGW':
                path = folder / 'mods' / mod / 'romfs' / file
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text('x')

        def tool(job, script, *arguments, line=None):
            runs.append(arguments)
            if self.code:
                return self.code, ['no memory']
            (arguments[-1] / 'romfs').mkdir(parents=True)
            (arguments[-1] / 'romfs/made').write_text(str(len(runs)))
            return 0, []
        self.code = 0
        tools = buildparts.Kit(kit)
        tools.tool = tool
        part = modparts.Coop(tools, '1.4.3', 'en-US', folder)
        merged = mock.patch.object(modparts.Merge, 'make', autospec=True)
        self.merges = merged.start()
        self.addCleanup(merged.stop)
        return kit, folder, runs, part, lambda: Engine(folder, [Given('data'), part]).run()

    def test_coop_only_in_its_own_setup(self):
        kit, folder, *_ = self.coop()
        found = {'version': '1.4.3', 'keys': None}

        def names(version):
            setup = mock.Mock(kit=kit, dest=folder, language='en-US', firmware=None, extras={}, found={**found, 'version': version})
            with mock.patch.object(window.gameparts, 'Code', lambda _: Given('code-files')), \
                    mock.patch.object(window.gameparts, 'Data', lambda _: Given('data')):
                return [p.name for p in window.parts_for(setup)]
        with_it = names('1.4.3')
        self.assertIn('coop', with_it)
        self.assertNotIn('coop', names('1.2.1'))
        (kit / modparts.Coop.MARKER).unlink()
        self.assertEqual(names('1.4.3'), [n for n in with_it if n != 'coop'])

    def test_coop_makes_the_mod_once(self):
        kit, folder, runs, part, run = self.coop()
        self.assertEqual(run(), {})
        self.assertEqual(runs[0][:3], ('--over', folder / 'mods/ZGW/romfs', folder / 'romfs'))
        self.assertTrue((folder / part.SERVER).is_file())
        self.assertEqual((folder / 'mods/CoopPeer/romfs/made').read_text(), '1')
        text = (folder / 'totk.ini').read_text()
        self.assertIn('mods_order = CoopPeer|ZGW|Other\n', text)
        self.assertIn('\nonline_tab = 1\n', text)
        self.assertEqual(self.merges.call_count, 1)
        run()
        self.assertEqual(len(runs), 1)
        (folder / 'totk.ini').write_text('[mods]\nmods_order = Other|CoopPeer|ZGW\nmods_disabled = ZGW\n[online]\nonline_tab = 0\n')
        run()                                   # without ZGW it is another mod; what the player set stays
        self.assertEqual(runs[1][0], folder / 'romfs')
        self.assertEqual((folder / 'mods/CoopPeer/romfs/made').read_text(), '2')
        self.assertIn('mods_order = Other|CoopPeer|ZGW\n', (folder / 'totk.ini').read_text())
        self.assertIn('online_tab = 0', (folder / 'totk.ini').read_text())
        for gone in (folder / 'mods/CoopPeer/romfs', folder / 'mods/CoopPeer'):
            for path in sorted(gone.rglob('*'), reverse=True):
                path.unlink() if path.is_file() else path.rmdir()
            gone.rmdir()
        run()
        self.assertEqual(len(runs), 3)

    def test_coop_failure_is_a_warning(self):
        kit, folder, runs, part, run = self.coop(zgw=False)
        run()
        (kit / part.TOOL).write_text('newer')
        buildparts.digest.cache_clear()         # another run of Setup
        self.code = 1
        self.assertEqual(run()['coop'].reason, 'coop')
        self.assertEqual((folder / 'mods/CoopPeer/romfs/made').read_text(), '1')      # the last good one stays
        self.code = 0
        self.assertEqual(run(), {})
        self.assertEqual((folder / 'mods/CoopPeer/romfs/made').read_text(), '3')

    def test_coop_leaves_a_folder_of_the_player(self):
        kit, folder, runs, part, run = self.coop()
        (folder / 'mods/CoopPeer').mkdir()
        (folder / 'mods/CoopPeer/own.txt').write_text('mine')
        self.assertEqual(run()['coop'].reason, 'coop')
        self.assertEqual((runs, [p.name for p in (folder / 'mods/CoopPeer').iterdir()]), ([], ['own.txt']))

    def test_parts_call_methods_they_have(self):
        """Some steps run only with certain mods: a wrong name in them shows here, not after an hour."""
        for module in (buildparts, modparts, finishparts, gameparts):
            for name, kind in vars(module).items():
                if isinstance(kind, type) and issubclass(kind, Part) and not name.startswith('_'):
                    text = ''.join(inspect.getsource(k) for k in kind.__mro__[:-1])
                    for called in set(re.findall(r'self\.(\w+)\(', text)):
                        self.assertTrue(hasattr(kind, called), f'{name}.{called}')

    def test_a_failed_patch_folder_gets_a_second_try(self):
        class Kit:
            def __init__(self, fails):
                self.fails, self.runs = fails, []

            def tool(self, job, script, *arguments):
                self.runs.append(arguments[arguments.index('--out') + 1].name)
                return (1, ['MemoryError']) if self.runs.count(self.runs[-1]) <= self.fails else (0, [])

        class Job:
            folder = Path('game')

            def check(self):
                pass

            def progress(self, *_):
                pass
        kit = Kit(1)
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        Job.folder = Path(tmp.name)
        (Job.folder / 'build-cache').mkdir()
        buildparts.Prompts(kit, '1.4.3').make(Job())
        self.assertEqual(sorted(kit.runs), sorted(2 * buildparts.Prompts.outputs))
        with self.assertRaises(Failed):
            buildparts.Patches(Kit(2), '1.4.3').make(Job())

    def test_game_files_of_an_earlier_setup_stay(self):
        image, code = b'x' * 5000, b'code'
        want = {'romfs': {'size': len(image), 'sha256': hashlib.sha256(image).hexdigest()},
                'exefs_sha256': {'main': hashlib.sha256(code).hexdigest(), 'main.npdm': '-'}}
        with tempfile.TemporaryDirectory() as tmp, mock.patch.object(gameparts, 'expected', lambda version: want):
            game, source = Path(tmp), {'version': '1.2.1', 'keys': None}
            for name, data in (('exefs/main', code), ('exefs/main.npdm', b''), ('romfs/romfs.bin', image)):
                (game / name).parent.mkdir(exist_ok=True)
                (game / name).write_bytes(data)
            (game / 'romfs/index.json').write_text(json.dumps({'romfs_sha256': want['romfs']['sha256']}))
            with mock.patch.object(gameparts.Code, 'outputs', ('exefs/main',)):
                parts = [gameparts.Code(source), gameparts.Data(source)]
                self.assertEqual(Engine(game, parts).run(), {})
                self.assertEqual(Engine(game, parts).missing(), [])
            (game / 'build-cache/parts.json').unlink()
            (game / 'romfs/romfs.bin').write_bytes(b'y' * 5000)
            with self.assertRaises(Failed) as caught:
                Engine(game, [gameparts.Data(source)]).run()
            self.assertEqual(caught.exception.reason, 'files_needed')

    def test_fonts(self):
        def font(start=0x00010000, mask=0x12345678, more=0):
            words = (0x7F9A0218, 8, start, 5)
            return b''.join((word ^ mask).to_bytes(4, 'big') for word in words) + bytes(more)
        self.assertTrue(fontparts.is_font(font()) and fontparts.is_font(font(0x4F54544F, 7)))
        self.assertFalse(fontparts.is_font(font(5)) or fontparts.is_font(font(more=1)) or fontparts.is_font(b''))
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            part, engine = fontparts.Fonts(None, None), lambda part: Engine(tmp, [part]).run()
            self.assertEqual(engine(part)['fonts'].reason, 'fonts_needed')
            (tmp / 'prod.keys').write_text('header_key = ' + '00' * 32)
            (tmp / 'firmware').mkdir()
            (tmp / 'firmware' / 'a.nca').write_bytes(bytes(0xC00))
            self.assertEqual(engine(fontparts.Fonts(tmp / 'firmware', tmp / 'prod.keys'))['fonts'].reason, 'firmware_keys')
            for name in part.outputs:
                (tmp / name).parent.mkdir(exist_ok=True)
                (tmp / name).write_bytes(font())
            self.assertEqual(engine(part), {})          # an earlier Setup's stay
            (tmp / part.outputs[2]).write_bytes(b'broken')
            self.assertTrue(fontparts.there(tmp))

    def test_own_keys_draw_the_prompts_again(self):
        with tempfile.TemporaryDirectory() as tmp:
            game, part = Path(tmp), buildparts.Prompts(None, '1.2.1')
            (game / 'build-cache').mkdir()
            (game / 'totk.ini').write_text('[controls]\nbind_a = K\n')
            self.assertFalse(part.ready(game))
            (game / part.drawn).write_text(buildparts.own_keys(game))
            self.assertTrue(part.ready(game))
            (game / 'totk.ini').write_text('[controls]\nbind_a = L\n')
            self.assertFalse(part.ready(game))

    def test_shapes_of_screens(self):
        for size, name in (((3440, 1440), (3440, 1440)), ((5120, 2160), (2560, 1080)), ((1280, 800), (1280, 800)),
                           ((2560, 1440), None), ((1080, 1920), None), ((2000, 1000), (2000, 1000)), ((800, 800), None)):
            self.assertEqual(shapes.folder_size(*size), name, size)
        self.assertEqual(shapes.wanted([(3840, 2160)], None), [])
        self.assertEqual(shapes.wanted([(800, 1280)], None), [(1280, 800)])                 # a Steam Deck
        self.assertEqual(shapes.wanted([(3440, 1440)], None), [(2560, 1080), (3440, 1440)])  # its own and what the game takes
        self.assertEqual(shapes.wanted([(2000, 1000)], None), [])          # not in the game's list: 16:9 until it is chosen
        self.assertEqual(shapes.wanted([], '2000x1000'), [(2000, 1000)])

    def test_shape_folders(self):
        def one(part, job, folder, *arguments):
            (job.folder / folder).mkdir()
            (job.folder / folder / 'manifest.tsv').write_text(' '.join(map(str, arguments)))
        with tempfile.TemporaryDirectory() as tmp, mock.patch.object(shapes, 'screens', lambda: self.screens), \
                mock.patch.object(shapes.Shapes, 'one', one), mock.patch.object(buildparts._Patches, 'key', lambda part: 1):
            game = Path(tmp)
            engine = Engine(game, [Given('data'), shapes.Shapes(None, '1.2.1', 'en-US', game)])
            for name in ('romfs-patches', 'romfs-patches-xbox', 'romfs-patches-mine', 'romfs-patches-xbox-1280x800'):
                (game / name).mkdir()
            self.screens = [(5120, 1440)]
            (game / 'totk.ini').write_text('prompts = pc\nhud_width = "21:9"\nbind_a = K\n')
            self.assertEqual(engine.run(), {})
            kept = {'romfs-patches', 'romfs-patches-xbox', 'romfs-patches-mine'}
            size = '3840x1080'
            self.assertEqual({p.name for p in game.glob('romfs-patches*')} - kept, {
                f'romfs-patches-{size}', f'romfs-patches-{size}-hud21x9', f'romfs-patches-pc-{size}', f'romfs-patches-pc-{size}-hud21x9'})
            self.assertEqual(engine.missing(), [])
            (game / 'totk.ini').write_text('prompts = pc\nhud_width = "21:9"\nbind_a = L\n')
            self.assertEqual(engine.missing(), ['shapes'])
            self.screens = [(1920, 1080)]
            self.assertEqual(engine.run(), {})
            self.assertEqual({p.name for p in game.glob('romfs-patches*')}, kept)

    def test_downloads(self):
        with tempfile.TemporaryDirectory() as tmp:
            site, game = Path(tmp, 'site'), Path(tmp, 'game')
            site.mkdir()
            game.mkdir()
            (site / 'a.dll').write_bytes(b'good')
            class One(finishparts.Dlss):
                site = Path(tmp, 'site').as_uri() + '/'
                files = (('a.dll', 4, hashlib.sha256(b'good').hexdigest()),)
            self.assertEqual(Engine(game, [One()]).run(), {})
            (game / 'a.dll').write_bytes(b'the player has a newer one')
            (game / 'build-cache/parts.json').unlink()
            self.assertEqual(Engine(game, [One()]).run(), {})
            self.assertEqual((game / 'a.dll').read_bytes()[:3], b'the')
            (game / 'a.dll').unlink()
            (site / 'a.dll').write_bytes(b'evil')
            self.assertEqual(Engine(game, [One()]).run()['dlss'].reason, 'download_other')
            (site / 'a.dll').unlink()
            self.assertEqual(Engine(game, [One()]).run()['dlss'].reason, 'download')
            self.assertEqual([p.name for p in game.iterdir() if p.suffix], [])

    def test_changed_data_is_made_again(self):
        with tempfile.TemporaryDirectory() as tmp:
            game = Path(tmp)
            class Data(Part):
                name, outputs = 'data', ('romfs/romfs.bin',)
                def make(self, job):
                    (game / 'romfs').mkdir(exist_ok=True)
                    (game / 'romfs/romfs.bin').write_bytes(b'data')
            parts = lambda: [Data(), finishparts.Verify({'size': 4, 'sha256': hashlib.sha256(b'data').hexdigest()})]
            Engine(game, parts()).run()
            (game / 'romfs/romfs.bin').write_bytes(b'dota')
            record = json.loads((game / 'build-cache/parts.json').read_text())
            del record['verify']
            (game / 'build-cache/parts.json').write_text(json.dumps(record))
            with self.assertRaises(Failed):
                Engine(game, parts()).run()
            Engine(game, parts()).run()
            self.assertEqual((game / 'romfs/romfs.bin').read_bytes(), b'data')

    def test_this_pc_has_a_level(self):
        self.assertIn(buildparts.cpu_level(), ('v2', 'v3'))


if __name__ == '__main__':
    unittest.main()
