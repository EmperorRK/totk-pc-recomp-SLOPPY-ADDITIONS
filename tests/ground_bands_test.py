"""tools/ground_bands.py and the installer's GroundBands step, on made-up ground tiles.
Needs numpy (the setup's Python has it); the whole-file test also needs astcenc and is skipped without one.
Run: python tests/ground_bands_test.py"""
import json
import shutil
import struct
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace

import numpy as np

ROOT = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(ROOT), str(ROOT / 'tools')]
import ground_bands as gb  # noqa: E402
import txtg  # noqa: E402


def tile(side, seed=1):
    """A ground tile: smooth noise around a grey-white, alpha with values of its own."""
    rng = np.random.default_rng(seed)
    small = rng.integers(150, 200, (side // 8, side // 8, 4))
    return small.repeat(8, 0).repeat(8, 1).astype(np.uint8)


def banded(img, levels=6):
    out = img.astype(np.int16)
    out[:max(1, round(len(img) * 0.15)), :, 1] -= levels
    return out.astype(np.uint8)


def texture(layers, blk=(8, 8)):
    """A Txtg of square ASTC layers with a full mip chain, encoded with astcenc."""
    side, n = layers[0].shape[0], len(layers)
    mips = side.bit_length()
    header = bytearray(0x50)
    struct.pack_into('<HH4s', header, 0, 0x50, txtg.VERSION, txtg.MAGIC)
    struct.pack_into('<HHHB', header, 8, side, side, n, mips)
    struct.pack_into('<H', header, 0x3C, 0x0101)
    struct.pack_into('<I', header, 0x44, 0x7F00 | (blk[0] - 1) << 4 | (blk[1] - 1))
    t = txtg.Txtg(header)
    for layer, img in enumerate(layers):
        a = img.astype(np.float32)
        for mip in range(mips):
            data = txtg.astc_encode(np.rint(a).astype(np.uint8), t.kind[1], srgb=False, quality='-fast')
            t.surfaces.append(txtg.Surface(layer, mip, layer | mip << 16, 6,
                                           txtg.swizzle(data, *t.mip_size(mip), side, t.kind[1])))
            if mip + 1 < mips:
                a = gb.halve(a)
    return t


class Pixels(unittest.TestCase):
    def test_band_is_measured_and_removed_with_detail_and_alpha_kept(self):
        game = tile(128)
        ref = gb.enlarge(game, 256)
        detail = np.random.default_rng(2).integers(-3, 4, (256, 256, 1))
        sharp = (ref.astype(np.int16) + detail * [1, 1, 1, 0]).astype(np.uint8)
        pack = banded(sharp)
        self.assertGreater(gb.band_level(pack, ref), 5)
        out = gb.correct(pack, ref)
        self.assertLess(abs(gb.band_level(out, ref)), 0.2)
        np.testing.assert_array_equal(out[..., 3], pack[..., 3])
        self.assertLess(np.abs(out - sharp).mean(), 0.6)

    def test_an_even_colour_change_stays(self):
        ref = tile(128)
        warm = ref.copy()
        warm[..., 0] += 20
        self.assertAlmostEqual(gb.band_level(warm, ref), 0, places=3)
        np.testing.assert_allclose(gb.correct(warm, ref), warm, atol=0.01)

    def test_most_tiles_must_have_the_band(self):
        self.assertTrue(gb.is_banded([4, 4, 4, 0]))
        self.assertFalse(gb.is_banded([4, 0, 0, 0]))
        self.assertFalse(gb.is_banded([]))

    def test_halve_reaches_one_pixel(self):
        a = np.full((8, 8, 4), 7, np.float32)
        for side in (4, 2, 1):
            a = gb.halve(a)
            self.assertEqual(a.shape, (side, side, 4))
        self.assertEqual(a[0, 0, 0], 7)

    def test_game_file_reads_the_index(self):
        with tempfile.TemporaryDirectory() as d:
            (Path(d) / 'romfs.bin').write_bytes(b'..abc..')
            (Path(d) / 'index.json').write_text(json.dumps({'files': [{'path': gb.GAME_FILE, 'offset': 2, 'size': 3}]}))
            self.assertEqual(gb.game_file(Path(d), gb.GAME_FILE), b'abc')
            with self.assertRaises(ValueError):
                gb.game_file(Path(d), 'other')


class WholeFile(unittest.TestCase):
    def setUp(self):
        try:
            self.astcenc = txtg.find_astcenc()
        except FileNotFoundError as e:
            self.skipTest(str(e))

    def test_a_banded_pack_is_corrected_in_its_own_format(self):
        tiles = [tile(128, i) for i in range(3)]
        game = texture(tiles)
        pack = texture([banded(gb.enlarge(t, 256)) for t in tiles], blk=(10, 8))
        self.assertFalse(gb.run(game, texture([gb.enlarge(t, 256) for t in tiles]), self.astcenc, 4, lambda s: None))
        sizes = [len(s.swizzled) for s in pack.surfaces]
        self.assertTrue(gb.run(game, pack, self.astcenc, 4, lambda s: None))
        again = txtg.Txtg.parse(pack.serialize(3))
        self.assertEqual([len(s.swizzled) for s in again.surfaces], sizes)
        self.assertEqual((again.width, again.layers, again.mips, again.kind[1].w), (256, 3, 9, 10))
        self.assertFalse(gb.run(game, again, self.astcenc, 4, lambda s: None))   # nothing left to correct

    def test_other_ground_files_are_left(self):
        two, three = texture([tile(16)] * 2), texture([tile(16)] * 3)
        self.assertFalse(gb.run(two, three, self.astcenc, 2, lambda s: None))


class SetupStep(unittest.TestCase):
    def setUp(self):
        from installer.core import buildparts, modparts
        from installer.core.engine import Engine
        self.modparts, self.Engine = modparts, Engine
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.dest = Path(self.tmp.name) / 'game'
        self.runs, self.code = [], 0
        self.kit = buildparts.Kit(ROOT)

        def fake_tool(job, script, *args, line=None):
            self.runs.append(args[3])
            if not self.code:
                out_file = Path(args[5])
                out_file.parent.mkdir(parents=True, exist_ok=True)
                out_file.write_bytes(b'fixed')
            return self.code, ['failed'] if self.code else []

        self.kit.tool = fake_tool
        class _Ground(modparts.Ground):
            needs = after = ()
        self.part_cls = _Ground

    def add(self, name, data=b'pack', root='romfs'):
        f = self.dest / 'mods' / name / root / 'TexToGo' / 'MaterialAlb.txtg'
        f.parent.mkdir(parents=True, exist_ok=True)
        f.write_bytes(data)
        return f

    def go(self):
        part = self.part_cls(self.kit, '1.4.3', 'en-US', self.dest)
        return part, self.Engine(self.dest, [part]).run()

    def test_no_pack_no_work(self):
        part, warnings = self.go()
        self.assertIsNone(part.key())
        self.assertEqual((warnings, self.runs), ({}, []))
        self.assertTrue(part.ready(self.dest))

    def test_pack_and_its_copy_get_a_patch_each(self):
        self.add('HDPacks 4K', root='RomFS')
        self.add('HDPacks 4K (1440p)', b'small')
        part, warnings = self.go()
        self.assertEqual(warnings, {})
        patches = sorted(p.name for p in (self.dest / 'mod-patches').iterdir())
        self.assertEqual(len(patches), 2)
        self.assertTrue(part.ready(self.dest))
        texts = [(self.dest / 'mod-patches' / p / 'patch.txt').read_text(encoding='utf-8') for p in patches]
        self.assertEqual(sorted(ln for t in texts for ln in t.splitlines() if ln.startswith('target=')),
                         ['target=HDPacks 4K', 'target=HDPacks 4K (1440p)'])
        for t in texts:
            self.assertEqual(t.count('source=TexToGo/MaterialAlb.txtg\t'), 1)
            self.assertNotIn('when=', t)
        self.assertLess(max(map(len, patches)), 64)   # runtime/mods.h patch_id
        shutil.rmtree(self.dest / 'mod-patches' / patches[0])
        self.assertFalse(part.ready(self.dest))

    def test_a_removed_pack_takes_its_patch_along(self):
        self.add('Pack')
        self.go()
        shutil.rmtree(self.dest / 'mods' / 'Pack')
        _, warnings = self.go()
        self.assertEqual(warnings, {})
        self.assertEqual(list((self.dest / 'mod-patches').iterdir()), [])

    def test_a_mod_without_the_bands_gets_none(self):
        self.add('Repaint')
        self.code = 3
        _, warnings = self.go()
        self.assertEqual(warnings, {})
        self.assertFalse((self.dest / 'mod-patches').exists())

    def test_a_failure_warns_and_is_tried_again(self):
        self.add('Pack')
        self.code = 1
        part, warnings = self.go()
        self.assertIn('ground', warnings)
        self.assertEqual(warnings['ground'].reason, 'ground')

    def test_a_players_own_folder_stays(self):
        self.add('Pack')
        part = self.part_cls(self.kit, '1.4.3', 'en-US', self.dest)
        mine = self.dest / part.place('Pack')
        mine.mkdir(parents=True)
        (mine / 'mine.txt').write_text('x')
        _, warnings = self.go()
        self.assertTrue((mine / 'mine.txt').is_file())
        self.assertEqual(warnings, {})

    def test_texts_in_every_language(self):
        for path in sorted((ROOT / 'installer' / 'core' / 'text').glob('*.json')):
            text = json.loads(path.read_text(encoding='utf-8'))
            self.assertIn('part_ground', text, path.name)
            self.assertIn('bad_ground', text, path.name)


if __name__ == '__main__':
    unittest.main()
