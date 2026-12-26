"""Checks for tools/txtg.py, tools/imgops.py, tools/zgw_skin.py and the installer's ZgwSkin step helpers, on
synthetic data only (no game or ZGW files).

    python tests/zgw_skin_check.py
"""
import os
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
sys.path.insert(0, str(ROOT))

import imgops  # noqa: E402
import txtg  # noqa: E402


def header(width, height, code, mips=1):
    h = bytearray(0x50)
    h[0:8] = struct.pack('<HH4s', 0x50, 0x11, b'6PK0')
    struct.pack_into('<HHHB', h, 8, width, height, 1, mips)
    struct.pack_into('<H', h, 0x3C, code)
    struct.pack_into('<I', h, 0x44, 0x7F33)
    return h


class Layout(unittest.TestCase):
    def test_swizzle_is_a_bijection(self):
        rng = np.random.default_rng(1)
        for w, h, base in ((2048, 2048, 2048), (512, 512, 512), (256, 64, 256), (16, 16, 2048), (4, 4, 2048),
                           (1, 1, 2048), (100, 36, 36)):
            blk = txtg.Block(4, 4, 16)
            n = -(-w // 4) * -(-h // 4) * 16
            lin = rng.integers(0, 256, n, dtype=np.uint8).tobytes()
            sw = txtg.swizzle(lin, w, h, base, blk)
            self.assertEqual(txtg.deswizzle(sw, w, h, base, blk), lin, (w, h, base))

    def test_written_texture_parses_back(self):
        img = np.clip(imgops.gaussian(np.random.default_rng(4).random((64, 64)) * 600, 4), 0, 255).astype(np.uint8)
        # a one-level BC4 texture built here, then given a full mip chain
        levels = [img]
        while levels[-1].shape[0] > 1:
            levels.append(np.clip(imgops.half(levels[-1]) + 0.5, 0, 255).astype(np.uint8))
        data = [txtg.bc4_encode(lv) for lv in levels]
        frame = txtg._zstd_compress(txtg.swizzle(data[0], 64, 64, 64, txtg.Block(4, 4, 8)), 3)
        raw = bytes(header(64, 64, 0x0602)) + struct.pack('<I', 0) + struct.pack('<II', len(frame), 0) + frame
        t = txtg.Txtg.parse(raw)
        t.replace(data)
        again = txtg.Txtg.parse(t.serialize(3))
        self.assertEqual(again.mips, len(levels))
        for m, lv in enumerate(levels):
            got = txtg.decode(again, m).astype(int)
            self.assertLessEqual(np.abs(got - lv.astype(int)).max(), 20, m)

    def test_bc7_header_switch(self):
        t = txtg.Txtg(bytearray(header(8, 8, 0x0901)), [])
        self.assertEqual(t.kind[0], 'bc7')
        t.set_astc_4x4()
        self.assertEqual(t.kind, ('astc', txtg.Block(4, 4, 16)))


class Codecs(unittest.TestCase):
    def test_bc4_round_trip(self):
        rng = np.random.default_rng(2)
        smooth = imgops.gaussian(rng.random((64, 64)) * 255, 3)
        img = np.clip(smooth / smooth.max() * 255, 0, 255).astype(np.uint8)
        got = txtg.bc4_decode(txtg.bc4_encode(img), 64, 64).astype(int)
        self.assertLessEqual(np.abs(got - img).max(), 12)

    def test_bc4_pads_small_levels(self):
        img = np.array([[10, 200], [90, 30]], np.uint8)
        got = txtg.bc4_decode(txtg.bc4_encode(img), 2, 2)
        self.assertEqual(got.shape, (2, 2))
        self.assertLessEqual(np.abs(got.astype(int) - img).max(), 12)

    def test_bc5_two_channels(self):
        img = np.dstack([np.full((8, 8), 40, np.uint8), np.full((8, 8), 220, np.uint8)])
        got = txtg.bc5_decode(txtg.bc5_encode(img), 8, 8)
        self.assertTrue(np.array_equal(got, img))


class FindAstcenc(unittest.TestCase):
    """Which astcenc txtg.find_astcenc picks, with programs that start, fail or cannot be started."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.folder = Path(tmp.name) / 'astcenc'
        self.folder.mkdir()
        self.exe = '.exe' if os.name == 'nt' else ''
        self.result, self.tried = {}, []
        for p in (mock.patch.object(txtg, '__file__', str(Path(tmp.name) / 'txtg.py')),
                  mock.patch.object(txtg.shutil, 'which', lambda name: None),
                  mock.patch.object(txtg.subprocess, 'run', self.start),
                  mock.patch.dict(os.environ)):
            p.start()
            self.addCleanup(p.stop)
        os.environ.pop('ASTCENC', None)

    def start(self, command, **kw):
        name = Path(command[0]).name
        self.tried.append(name)
        if isinstance(self.result[name], OSError):
            raise self.result[name]
        return subprocess.CompletedProcess(command, self.result[name])

    def add(self, name, result):
        (self.folder / name).write_bytes(b'')
        self.result[name] = result
        return str(self.folder / name)

    def test_avx2_first_then_sse2(self):
        avx2, sse2 = self.add('astcenc-avx2' + self.exe, 0), self.add('astcenc-sse2' + self.exe, 0)
        self.assertEqual(txtg.find_astcenc(), avx2)
        self.result['astcenc-avx2' + self.exe] = 1   # a CPU without AVX2
        self.assertEqual(txtg.find_astcenc(), sse2)

    def test_a_program_that_cannot_be_started_is_skipped(self):
        self.add('astcenc-avx2' + self.exe, PermissionError(13, 'Permission denied'))
        sse2 = self.add('astcenc-sse2' + self.exe, 0)
        self.assertEqual(txtg.find_astcenc(), sse2)
        self.assertEqual(txtg.find_astcenc(self.add('own', OSError(8, 'Exec format error'))), sse2)
        self.result['astcenc-sse2' + self.exe] = PermissionError(13, 'Permission denied')
        with self.assertRaises(FileNotFoundError):
            txtg.find_astcenc()

    def test_only_this_systems_programs_are_tried(self):
        for name in ('astcenc-avx2', 'astcenc-sse2'):
            self.add(name + ('' if self.exe else '.exe'), 0)
        with self.assertRaises(FileNotFoundError):
            txtg.find_astcenc()
        self.assertEqual(self.tried, [])


class ImageOps(unittest.TestCase):
    def test_gaussian_keeps_the_mean(self):
        a = np.random.default_rng(3).random((128, 96)).astype(np.float32)
        self.assertAlmostEqual(float(imgops.gaussian(a, 5).mean()), float(a.mean()), places=2)

    def test_dilate_and_erode(self):
        m = np.zeros((41, 41), np.uint8)
        m[20, 20] = 1
        self.assertEqual(int(imgops.dilate_disk(m, 5).sum()), int((np.hypot(*np.mgrid[-5:6, -5:6]) ** 2 <= 30).sum()))
        sq = np.zeros((20, 20), np.uint8)
        sq[5:15, 5:15] = 1
        self.assertEqual(int(imgops.erode_box(sq, 3).sum()), 64)

    def test_label_counts_8_connected(self):
        m = np.zeros((10, 10), np.uint8)
        m[1, 1] = m[2, 2] = 1      # diagonal: one component
        m[6:8, 6:8] = 1
        lab, n = imgops.label(m)
        self.assertEqual(n, 2)
        self.assertEqual(lab[1, 1], lab[2, 2])

    def test_median_removes_a_thin_line(self):
        a = np.full((60, 60), 150, np.uint8)
        a[30, :] = 40
        self.assertTrue((imgops.median(a, 25) == 150).all())

    def test_resize_and_half(self):
        a = np.full((8, 8), 7.0, np.float32)
        self.assertTrue(np.allclose(imgops.resize_up(a, 32, 32), 7.0, atol=1e-4))
        self.assertTrue(np.allclose(imgops.resize_up(a, 32, 32, 'lanczos'), 7.0, atol=1e-4))
        self.assertEqual(imgops.half(np.ones((1, 4))).shape, (1, 2))

    def test_upscale_crisp_sharpens_hard_edges_and_leaves_soft_ones(self):
        a = np.full((32, 32, 3), 200, np.uint8)
        a[:, 16:] = 60                               # a hard edge
        a[20:, :, :] = np.linspace(60, 200, 32)[None, :, None].astype(np.uint8)   # a soft ramp below it
        lan = imgops.resize_up(a.astype(np.float32), 128, 128, 'lanczos')
        out = imgops.upscale_crisp(a, 4)
        self.assertEqual(out.shape, (128, 128, 3))
        width = lambda row: int(((row[:, 0] > 70) & (row[:, 0] < 190)).sum())
        self.assertLessEqual(width(out[20, 40:88]), 2)
        self.assertGreater(width(lan[20, 40:88]), width(out[20, 40:88]))
        self.assertTrue(np.allclose(out[100:, 8:120], lan[100:, 8:120], atol=1.0))   # the ramp stays Lanczos
        self.assertGreaterEqual(out.min(), 60 - 0.5)                                 # no ringing past the range
        self.assertLessEqual(out.max(), 200 + 0.5)

    def test_upscale_crisp_keeps_a_thin_stroke_one_smooth_line(self):
        a = np.full((40, 64), 255, np.uint8)       # a one-texel crease arc, like the eyelid creases in Head_AO
        a[16:, 40:] = 0                            # and a hard-edged shape beside it
        xs = np.arange(4, 36)
        a[(12 - 0.012 * (xs - 20) ** 2).round().astype(int), xs] = 130
        out = imgops.upscale_crisp(a, 4, strokes=True)[..., 0]
        lan = imgops.resize_up(a[..., None].astype(np.float32), 256, 160, 'lanczos')[..., 0]
        # the stroke: Lanczos (within the source 3x3 range clamp); the crisp pass alone is off by over 100
        self.assertLess(float(np.abs(out[:, 24:136] - np.clip(lan[:, 24:136], 130, 255)).max()), 8.0)
        for x in range(24, 136):                   # one unbroken dark run in every column of the stroke
            dark = out[:, x] < 200
            self.assertEqual(int(np.count_nonzero(np.diff(dark.astype(np.int8)) == 1)), 1, x)
        width = lambda row: int(((row > 20) & (row < 235)).sum())
        self.assertLessEqual(width(out[100, 140:200]), 2)                    # the shape's edge stays crisp


class Strokes(unittest.TestCase):
    def test_finds_and_fills_a_painted_rib_line(self):
        import zgw_skin
        skin = np.zeros((2048, 2048, 4), np.uint8)
        skin[..., :3] = (160, 120, 95)
        skin[..., 3] = 255
        for x0 in (900, 1100):   # group 4's box, one stroke on each half
            for x in range(x0, x0 + 50):
                skin[505 + (x - x0) // 10, x, :3] = (110, 75, 60)
        found = zgw_skin.find_strokes(skin, [4, 6])
        self.assertEqual(found[4][1], 2)
        self.assertEqual(found[6][1], 0)
        area = imgops.dilate_disk(found[4][0], 11).astype(np.float32)
        out = zgw_skin.fill(skin[..., :3].astype(np.float32), area)
        self.assertLess(np.abs(out[490:530, 880:1170] - (160, 120, 95)).max(), 3)

    def test_finds_and_removes_a_painted_highlight(self):
        import zgw_skin
        skin = np.full((2048, 2048, 3), (160, 120, 95), np.float32)
        y, x = np.mgrid[:2048, :2048]
        for cx in (910, 1137):   # group 10's boxes, an oval on each breast
            skin[((x - cx) / 16.0) ** 2 + ((y - 312) / 21.0) ** 2 <= 1] += 12
        m, hits = zgw_skin.find_paint(skin, 10)
        self.assertEqual(hits, 2)
        self.assertEqual(zgw_skin.find_paint(skin, 12)[1], 0)   # nothing under the breasts
        out = zgw_skin.fill(skin, m)
        self.assertLess(np.abs(out[280:345, 880:1170] - (160, 120, 95)).max(), 3)

    def test_navel_moves_into_its_hollow(self):
        import zgw_skin
        y, x = np.mgrid[:2048, :2048]
        for tone in ((157, 121, 93), (67, 78, 78)):
            skin = np.full((2048, 2048, 3), tone, np.float32)
            skin[((x - 1024) / 8.0) ** 2 + ((y - 641) / 6.5) ** 2 <= 1] += 6            # the pale patch
            skin[((x - 1024) / 4.5) ** 2 + ((y - 636) / 6.0) ** 2 <= 1] = np.array(tone) * 0.66   # the dot
            m, hits = zgw_skin.find_paint(skin, 20)
            self.assertEqual(hits, 1)
            clean = zgw_skin.fill(skin, m)
            self.assertLess(np.abs(clean[600:670, 990:1060] - tone).max(), 3)
            out = zgw_skin.shade_navel(clean)
            lum = out[600:670, 990:1060].mean(2)
            row, col = np.unravel_index(lum.argmin(), lum.shape)
            self.assertLessEqual(abs(row + 600 - 627), 1)     # deepest where the mesh and the normal map are
            self.assertLessEqual(abs(col + 990 - 1024), 1)
            self.assertEqual(int(out[627, 1024].argmax()), int(np.argmax(tone)))        # the tone keeps its hue
            self.assertLess(np.abs(out[641:670, 990:1060] - clean[641:670, 990:1060]).max(), 1)   # nothing below it
            self.assertLess(np.abs(np.diff(lum, axis=0)).max(), 0.2 * np.mean(tone))    # a soft edge

    def test_fill_stays_on_the_island(self):
        import zgw_skin
        img = np.zeros((128, 128, 3), np.float32)
        img[:, 40:] = (160, 120, 95)                   # an island on ZGW's black background
        skin = (img.mean(2) > 20).astype(np.float32)
        img[50:70, 42:60] = (120, 90, 70)               # a stroke right at the island's edge
        area = np.zeros((128, 128), np.float32)
        area[46:74, 38:64] = 1                          # its fill area reaches past the edge
        out = zgw_skin.fill(img, area, sigma=6, skin=skin)
        self.assertTrue((out[:, :40] == 0).all())                               # the background stays black
        self.assertLess(np.abs(out[50:70, 40:60] - (160, 120, 95)).max(), 3)    # no black pulled into the skin

    def test_a_pattern_keeps_its_edge_under_a_stroke(self):
        import zgw_skin
        skin = np.zeros((400, 400), np.float32)
        skin[20:380, 20:380] = 1
        area = np.zeros((400, 400), np.float32)
        area[150:250, 60:340] = 1   # strokes found on the plain tone, lying across the pattern's edge
        plain = np.full((400, 400, 3), 120, np.float32) * skin[..., None]
        plain[195:203, 80:320] -= 8
        got, patterned = zgw_skin.clean_colour(plain, area, [], skin)
        self.assertFalse(patterned)
        self.assertTrue(np.array_equal(got, zgw_skin.fill(plain, area, skin=skin)))

        clean = np.full((400, 400, 3), 200, np.float32)
        clean[:, 200:] = 32
        clean[:, 199:201] = (150, 150, 150), (80, 80, 80)   # the soft edge as drawn
        clean *= skin[..., None]
        drawn = clean.copy()
        drawn[195:203, 80:320] -= 8
        got, patterned = zgw_skin.clean_colour(drawn, area, [], skin)
        self.assertTrue(patterned)
        self.assertTrue(np.array_equal(got[:, 198:202], drawn[:, 198:202]))   # the edge is untouched
        away = np.ones((400, 400), bool)
        away[:, 196:204] = False
        self.assertLess(np.abs(got - clean)[away].max(), 1)                   # and the stroke is gone on both colours

    def test_finds_the_blush_hatching(self):
        import zgw_skin
        face = np.full((512, 512, 4), 255, np.uint8)
        face[360:405, 40:200, :3] = 170   # the blush band
        for k in range(5):                # five diagonal strokes across it
            for t in range(18):
                face[368 + t, 62 + 22 * k + t:64 + 22 * k + t, :3] = 120
        m, hits = zgw_skin.find_blush(face)
        self.assertEqual(hits, 5)
        out = zgw_skin.fill(face[..., :3].astype(np.float32), m, sigma=4)
        self.assertLess(np.abs(out[370:385, 70:170] - 170).max(), 6)

    def test_normal_mips_stay_unit_length(self):
        import zgw_skin
        xy = np.full((16, 16, 2), 128, np.uint8)
        levels = zgw_skin.mips_normal(xy)
        self.assertEqual(levels[-1].shape[:2], (1, 1))
        self.assertTrue(all(np.abs(lv.astype(int) - 128).max() <= 1 for lv in levels))


def synthetic_eye(slit=False):
    """A 128x128 eye map as ZGW draws them: grey background, an iris disk with a radial gradient, a dark pupil (a circle
    or an upright ellipse), every edge anti-aliased over one texel by 8x8 supersampling."""
    n = 8
    ys, xs = np.mgrid[0:128 * n, 0:128 * n]
    x, y = (xs + 0.5) / n - 0.5, (ys + 0.5) / n - 0.5
    r = np.hypot(x - 64.3, y - 63.6)
    img = np.empty(x.shape + (3,), np.float32)
    img[:] = (168, 168, 168)
    iris = r < 33.4
    img[iris] = np.stack([20 + r * 2, 90 + r * 3, 120 + r * 2], -1)[iris]
    pupil = ((x - 64.3) / 6.5) ** 2 + ((y - 63.6) / 17) ** 2 < 1 if slit else r < 17.9
    img[pupil] = (5, 12, 12)
    img = img.reshape(128, n, 128, n, 3).mean((1, 3))
    return np.dstack([np.clip(img + 0.5, 0, 255).astype(np.uint8), np.full((128, 128), 255, np.uint8)])


class Creases(unittest.TestCase):
    """The eyelid creases in Head_AO are redrawn so the game's three-bit reading of the map keeps them one line."""

    @staticmethod
    def face_ao(notch: bool) -> np.ndarray:
        """A 1024 Head_AO stand-in: white, with a left crease lighter and thinner toward its outer end, and the right
        one its mirror, with a notch in its upper edge when `notch`."""
        img = np.full((1024, 1024), 255.0, np.float32)
        for x in range(352, 508):
            u = (x - 352) / 155
            y = 236 + 18 * (2 * u - 1) ** 2
            w = 1 + 4 * u
            grey = 150 - 33 * u
            ys = np.arange(1024)
            cov = np.clip(w / 2 + 0.5 - np.abs(ys + 0.5 - y), 0, 1)
            img[:, x] = np.minimum(img[:, x], 255 - cov * (255 - grey))
        img[:, 512:] = img[:, :512][:, ::-1]
        if notch:
            img[226:232, 560:566] = 117
        return np.clip(img + 0.5, 0, 255).astype(np.uint8)

    def test_creases_are_one_line_at_one_step_and_mirrored(self):
        import zgw_skin
        levels = zgw_skin.face_ao_levels(self.face_ao(notch=True))
        box, axis, grey = zgw_skin.CREASE
        for lv in levels[:3]:
            s = lv.shape[0] / 256
            x0, y0, x1, y1 = (int(round(v * s)) for v in box)
            step = np.minimum((lv.astype(int) & 224) / 112, 1)   # char_ao as cel_off.frag decodes it
            left = step[y0:y1, x0:x1] < 1
            cols = np.nonzero(left.any(0))[0]
            self.assertTrue(left[:, cols[0]:cols[-1] + 1].any(0).all(), f'{lv.shape[0]}: a gap along the crease')
            steps = set(np.unique(step[y0:y1, x0:x1][left]))
            self.assertLessEqual(len(steps), 1 if s <= 1 else 2, f'{lv.shape[0]}: crease crosses steps {steps}')
            self.assertTrue(np.array_equal(lv[:, :lv.shape[1] // 2], lv[:, lv.shape[1] // 2:][:, ::-1]),
                            f'{lv.shape[0]}: right crease is not the left one mirrored (notch kept?)')
        self.assertEqual(int(levels[0].min()), int(grey))

    def test_only_the_crease_boxes_change(self):
        import zgw_skin
        img = self.face_ao(notch=False)
        img[100:120, 100:140] = 60   # lips, brows and the rest stay as they are
        out = zgw_skin.face_ao_levels(img)[0]
        changed = np.nonzero(out != img)
        self.assertTrue(((changed[0] >= 200) & (changed[0] < 288)).all())
        self.assertTrue(np.array_equal(out[100:120, 100:140], img[100:120, 100:140]))

    def test_colour_crease_is_filled_and_brows_stay(self):
        import zgw_skin
        img = np.zeros((512, 512, 4), np.uint8)
        img[..., :3] = (156, 121, 93)
        img[..., 3] = 255
        img[60:80, 260:420, :3] = (90, 70, 30)          # brow, far darker: stays
        x0, y0, x1, y1 = zgw_skin.ALB_CREASE
        img[104:109, 290:380, :3] = (140, 108, 82)      # the crease, a few levels darker than the skin
        out = zgw_skin.erase_alb_crease(img)
        self.assertLessEqual(np.abs(out[100:113, 290:380, :3].astype(int) - (156, 121, 93)).max(), 2)
        self.assertTrue(np.array_equal(out[60:80, 260:420], img[60:80, 260:420]))
        outside = np.ones((512, 512), bool)
        outside[y0 - 24:y1 + 24, x0 - 24:x1 + 24] = False
        self.assertTrue(np.array_equal(out[outside], img[outside]))


class Teeth(unittest.TestCase):
    def head(self, skin, tooth):
        img = np.zeros((512, 512, 4), np.uint8)
        img[..., :3] = skin
        img[..., 3] = 255
        img[290:330, 0:92, :3] = (96, 40, 24)          # mouth
        img[300:320, 0:80, :3] = tooth                 # teeth
        img[300:305, 0:80, :3] = int(tooth * 0.86)     # darker upper strip
        return img

    def test_teeth_are_found_and_painted_white(self):
        import zgw_skin
        h0 = self.head((156, 121, 93), 112)
        alpha, shade = zgw_skin.teeth_mask(h0)
        self.assertGreater(alpha[310, 40], 0.99)
        self.assertEqual(alpha[295, 40], 0)
        self.assertAlmostEqual(float(shade[310, 40]), 1.0, places=2)
        self.assertLess(float(shade[302, 40]), 0.9)
        white = np.array([166, 166, 166], np.float32)
        dark = self.head((95, 61, 25), 24)             # a dark tone: ZGW tints the teeth with it
        out = zgw_skin.paint_teeth(dark, alpha, shade, white)
        self.assertTrue((out[310, 40, :3] == 166).all())
        self.assertTrue((out[295, 40] == dark[295, 40]).all())
        shadow = self.head((31, 33, 29), 24)          # near-black skins are left alone
        self.assertTrue((zgw_skin.paint_teeth(shadow, alpha, shade, white) == shadow).all())


class Nails(unittest.TestCase):
    def nail(self):
        """A 32-texel nail on a flat map: a sharp rim step on its left edge, then lengthwise grooves."""
        xy = np.full((64, 64, 2), 128, np.uint8)
        x = np.arange(64)
        xy[16:48, 16:48, 0] = (128 + 70 * np.sin(x[16:48] * 2 * np.pi / 5)).astype(np.uint8)[None, :]
        xy[16:48, 16:18, 0] = 200
        return xy

    def test_grooves_keep_a_third(self):
        import zgw_skin
        xy = self.nail()
        out = zgw_skin.soften_nails(xy).astype(np.float32)
        before = np.ptp(xy[30, 22:42, 0].astype(np.float32))
        after = np.ptp(out[30, 22:42, 0])
        self.assertLess(after, before * 0.45)
        self.assertGreater(after, before * 0.15)

    def test_the_flat_and_the_outline_stay(self):
        import zgw_skin
        xy = self.nail()
        out = zgw_skin.soften_nails(xy)
        outside = zgw_skin.nail_islands(xy) == 0
        self.assertTrue(outside[:, :15].all() and outside[:15].all())
        self.assertTrue((out[outside] == xy[outside]).all())       # nothing leaks past the nail
        self.assertTrue((np.abs(out[20:44, 16, 0].astype(int) - 200) <= 1).all())  # the rim step on the straight outline stays


class Eyes(unittest.TestCase):
    def edge_at(self, row, c0, c1):
        """The column where row crosses half-way between its values at c0 and c1 (sub-pixel), and the columns the
        10%..90% transition takes."""
        v = row[c0:c1].astype(np.float32)
        lo, hi = v[0], v[-1]
        t = (v - lo) / (hi - lo)
        k = int(np.argmax(t > 0.5))
        mid = c0 + k - 1 + (0.5 - t[k - 1]) / (t[k] - t[k - 1])
        width = int(np.argmax(t > 0.9)) - int(np.argmax(t > 0.1))
        return mid, width

    def test_circles_are_redrawn_where_they_are_and_sharp(self):
        import zgw_eyes
        out, did = zgw_eyes.redraw(synthetic_eye())
        self.assertEqual(out.shape, (512, 512, 4))
        self.assertIn('iris r=33.4', did)
        self.assertIn('pupil r=17.9', did)
        g = out[int(round((63.6 + 0.5) * 4 - 0.5)), :, 1]   # the green channel along the centre row
        # pupil edge on the right: from dark (pupil) to the iris, at 64.3 + 17.9 texels
        mid, width = self.edge_at(g, int((64.3 + 15) * 4), int((64.3 + 20) * 4))
        self.assertAlmostEqual((mid + 0.5) / 4 - 0.5, 64.3 + 17.9, delta=0.15)
        self.assertLessEqual(width, 2)   # a one-pixel edge at 512, where an upscale smears it over about 4

    def test_a_slit_pupil_becomes_an_ellipse(self):
        import zgw_eyes
        out, did = zgw_eyes.redraw(synthetic_eye(slit=True))
        self.assertIn('pupil ellipse', did)
        col = out[:, int(round((64.3 + 0.5) * 4 - 0.5)), 1]   # down the centre column: the slit's top end
        mid, width = self.edge_at(col[::-1], 512 - int((63.6 - 14) * 4), 512 - int((63.6 - 20) * 4))
        top = 511 - mid
        self.assertAlmostEqual((top + 0.5) / 4 - 0.5, 63.6 - 17, delta=0.3)


def face_bfres(name='ZGW_Face_test', bend=True):
    """A minimal BFRES with one shape: a 9x9 grid on a sphere cap (radius 0.1, mirrored in x) whose stored normals
    are flattened toward +z as ZGW's are; u1 is a mirrored layout with one vertex on the +x side 0.005 off (mended)
    and one 0.05 off (another island, left); the vertex at (0, 0) points inward (left). Returns (raw, p, n, u1)."""
    xs = np.linspace(-0.05, 0.05, 9)
    p = np.array([(x, y, np.sqrt(0.01 - x * x - y * y)) for y in xs for x in xs])
    g = p / np.linalg.norm(p, axis=1, keepdims=True)
    n = g * [0.3, 0.3, 1] if bend else g.copy()
    n /= np.linalg.norm(n, axis=1, keepdims=True)
    n[40] = -n[40]
    t = np.cross([0, 1, 0], n)
    t /= np.linalg.norm(t, axis=1, keepdims=True)
    b = np.cross(n, t)
    u1 = np.stack([0.5 + p[:, 0] * 4, 0.5 - p[:, 1] * 4], 1)
    u1[7 * 9 + 6, 1] += 0.005    # x > 0: mended
    u1[2 * 9 + 8, 1] += 0.05     # x > 0: too far, left
    tris = []
    for r in range(8):
        for c in range(8):
            i = r * 9 + c
            tris += [(i, i + 1, i + 10), (i, i + 10, i + 9)]
    idx = np.array(tris, '<u2').tobytes()
    vb = np.hstack([p, n, t, b, u1]).astype('<f4').tobytes()
    pool, vb_off = 0x1000, 0x400
    raw = bytearray(pool + vb_off + len(vb))
    raw[0:4] = b'FRES'
    struct.pack_into('<Q', raw, 0xB0, 0x100)
    struct.pack_into('<IIQ', raw, 0x100, 0, len(raw) - pool, pool)
    names = {}
    at = 0x800
    for s in [name, '_p0', '_n0', '_t0', '_b0', '_u1']:
        struct.pack_into('<H', raw, at, len(s))
        raw[at + 2:at + 2 + len(s)] = s.encode()
        names[s] = at
        at += 2 + len(s) + 6
    raw[0x200:0x204] = b'FSHP'
    struct.pack_into('<QQQ', raw, 0x208, names[name], 0x400, 0x500)
    raw[0x400:0x404] = b'FVTX'
    struct.pack_into('<Q', raw, 0x408, 0x600)
    struct.pack_into('<Q', raw, 0x438, 0x700)
    struct.pack_into('<IBBHI', raw, 0x448, vb_off, 5, 1, 0, len(p))
    struct.pack_into('<I', raw, 0x700, 56)
    for i, (s, fmt, off) in enumerate([('_p0', 0x1805, 0), ('_n0', 0x1805, 12), ('_t0', 0x1805, 24),
                                       ('_b0', 0x1805, 36), ('_u1', 0x1705, 48)]):
        struct.pack_into('<QHHHH', raw, 0x600 + 0x10 * i, names[s], fmt, 0, off, 0)
    struct.pack_into('<IIIII', raw, 0x520, 0, 3, 1, len(idx) // 2, 0)
    raw[pool:pool + len(idx)] = idx
    raw[pool + vb_off:] = vb
    return bytes(raw), p, n, u1


class FaceModels(unittest.TestCase):
    def setUp(self):
        import zgw_face
        self.z = zgw_face

    def refit(self, raw, share):
        new, notes = self.z.patch_model(self.z.mc_compress(raw), share)
        self.assertIsNotNone(new, notes)
        out = self.z.mc_decompress(new)
        self.assertEqual(len(out), len(raw))
        face = self.z.Face(self.z.Bfres(out), 0x200)
        self.assertEqual(out[:face.base], raw[:face.base])   # only the vertex buffer changes
        return face.v, notes

    def test_mc_container_round_trip(self):
        raw = bytes(range(256)) * 300
        mc = self.z.mc_compress(raw)
        self.assertEqual(mc[:8], b'MCPK\x01\x01\x00\x00')
        flags = struct.unpack_from('<I', mc, 8)[0]
        self.assertEqual((flags >> 5) << (flags & 15), 0x13000)   # rounded up to 4 KiB
        self.assertEqual(self.z.mc_decompress(mc), raw)

    def test_normals_turn_toward_the_mesh_and_keep_their_frame(self):
        raw, p, n, _ = face_bfres()
        g = p / np.linalg.norm(p, axis=1, keepdims=True)
        inner = [r * 9 + c for r in range(2, 7) for c in range(2, 7) if r * 9 + c != 40]
        ang = lambda a: np.degrees(np.arccos(np.clip((a[inner] * g[inner]).sum(1), -1, 1))).mean()
        v1, _ = self.refit(raw, 1.0)
        v5, _ = self.refit(raw, 0.5)
        self.assertGreater(ang(n), 8)
        self.assertLess(ang(v1[:, 3:6]), 2)
        self.assertLess(abs(ang(v5[:, 3:6]) - ang(n) / 2), 2)
        np.testing.assert_allclose(v1[40, 3:6], n[40], atol=1e-6)   # points inward: left
        for v in (v1, v5):
            nn, t, b = v[:, 3:6], v[:, 6:9], v[:, 9:12]
            self.assertLess(np.abs((nn * t).sum(1)).max(), 1e-5)
            self.assertTrue(((np.cross(nn, t) * b).sum(1) > 0.99).all())

    def test_left_side_layout_takes_the_mirror(self):
        raw, p, n, u1 = face_bfres()
        v, notes = self.refit(raw, 0.0)
        i, far = 7 * 9 + 6, 2 * 9 + 8
        np.testing.assert_allclose(v[i, 12:14], [1 - u1[7 * 9 + 2, 0], u1[7 * 9 + 2, 1]], atol=1e-6)
        self.assertAlmostEqual(v[far, 13], u1[far, 1], places=6)
        np.testing.assert_allclose(v[:, 3:6], n, atol=1e-6)      # share 0: normals as they were
        self.assertIn('1 crease UVs mended', notes[0])

    def test_models_without_a_zgw_face_are_not_written(self):
        raw, _, _, _ = face_bfres(name='Hair_Mt_Hair')
        new, notes = self.z.patch_model(self.z.mc_compress(raw), 0.65)
        self.assertIsNone(new)
        self.assertEqual(notes, [])


class MaterialMaps(unittest.TestCase):
    def test_hylian_clasp_buckles_and_gloves(self):
        import zgw_outfit_maps as outfits
        cases = {
            # Metal fittings and adjacent fabric or leather on the same UV sheet.
            'Armor_1152_Mant_Alb': (1, [(267, 25), (300, 85), (480, 40), (480, 95)], [(400, 180)]),
            'Armor_001_Belt_A_Alb': (2, [(201, 140), (400, 240)], [(140, 180), (245, 280)]),
            'Armor_001_Belt_B_Alb': (2, [(323, 135), (450, 66), (384, 60), (403, 100)], [(85, 250), (460, 250), (268, 180), (300, 228)]),
            'Armor_001_Belt_C_Alb': (2, [(248, 145), (264, 320), (435, 460), (430, 490)], [(180, 268)]),
            'Armor_001_Upper_Alb': (2, [(103, 375), (141, 369), (125, 342)], [(120, 375), (183, 395), (388, 461)]),
        }
        for base, (kind, fittings, backing) in cases.items():
            px = outfits.hylian_map(base)
            for x, y in fittings + backing:
                self.assertEqual(px[y, x, 0], round(kind * 255 / 31), (base, x, y))
                self.assertEqual(px[y, x, 3], 0 if (x, y) in fittings else 255, (base, x, y))

    def test_hylian_cutouts_ship_with_matching_metal_marks(self):
        from tests.matl_index_check import texture
        import zgw_outfit_maps as outfits
        with tempfile.TemporaryDirectory() as folder:
            src = Path(folder)
            out = src / 'maps'
            for i, base in enumerate(outfits.HYLIAN_HARDWARE):
                for dye in range(2):
                    data = texture(32, 16, 1, [(0, 0, bytes([2*i + dye + 1]) * 512)])
                    (src / f'{base}.{dye}.txtg').write_bytes(data)
            stats = outfits.make([src], out)
            self.assertEqual(stats['map_ids'], 2 * len(outfits.HYLIAN_HARDWARE))
            ids = {line.split()[0] for line in (out / 'zgw-outfits.maps').read_text().splitlines()[1:]}
            marks = set((out / 'zgw-outfits.marks').read_text().splitlines()[1:])
            self.assertEqual(marks, {f'{cid} metal 4' for cid in ids})

    def test_gerudo_trim_and_shoes(self):
        import zgw_outfit_maps as outfits
        alb = np.full((512, 512, 3), [25, 23, 25], dtype=np.float32)
        alb[10, 10] = alb[460, 480] = [121, 92, 25]
        alb[12, 12] = [32, 45, 80]
        cloth = outfits.gerudo_map('Armor_115_Cloth_Alb', alb)
        accs = outfits.gerudo_map('Armor_115_Accs_Alb', alb)
        for px in (cloth, accs):
            self.assertEqual(px[10, 10, 3], 0)  # gold selects the metal mark
            self.assertEqual(px[10, 11, 3], 255)
            self.assertEqual(px[10, 10, 0], px[10, 11, 0])  # filtering cannot invent silk at the border
            self.assertEqual(px[12, 12, 0], round(1 * 255 / 31))  # blue inlay
            self.assertEqual(px[50, 50, 0], round(1 * 255 / 31))  # fabric
        self.assertEqual(cloth[460, 10, 0], round(2 * 255 / 31))  # shoe
        self.assertEqual(cloth[460, 480, 0], round(2 * 255 / 31))  # heel
        self.assertEqual(cloth[460, 480, 3], 255)
        self.assertEqual(accs[460, 480, 3], 0)  # separate accessory sheet
        self.assertTrue((cloth[399:401, 330:370, 3] == 0).all())  # continuous inner seam

    def test_gerudo_rubies_are_gem(self):
        import zgw_outfit_maps as outfits
        gem = round(outfits.KIND_ID['gem'] * 255 / 31)
        alb = np.full((512, 512, 3), [25, 23, 25], dtype=np.float32)
        alb[90:111, 90:111] = [121, 92, 22]       # gold frame
        alb[95:106, 95:101] = [111, 51, 62]       # lit facet
        alb[95:106, 101:106] = [47, 15, 18]       # shaded facet
        alb[400:410, 400:410] = [170, 90, 100]    # pink fabric
        px = outfits.gerudo_map('Armor_115_Accs_Alb', alb)
        self.assertTrue((px[95:106, 95:106, 0] == gem).all())
        self.assertTrue((px[95:106, 95:106, 3] == 255).all())
        # Under the gold next to the stone the mark is gem too, so the filtered rim never passes through cloth.
        self.assertEqual(px[93, 100, 0], gem)
        self.assertEqual(px[93, 100, 3], 0)
        self.assertEqual(px[90, 100, 0], round(1 * 255 / 31))
        self.assertEqual(px[405, 405, 0], round(1 * 255 / 31))

    def test_gerudo_inlays_are_polished_stone_and_insole_is_leather(self):
        import zgw_outfit_maps as outfits
        code = lambda name: round(outfits.KIND_ID[name] * 255 / 31)
        alb = np.full((512, 512, 3), [121, 92, 22], dtype=np.float32)
        alb[260:380, 5:45] = [32, 45, 80]
        px = outfits.gerudo_map('Armor_115_Accs_Alb', alb)
        self.assertEqual(px[300, 20].tolist(), [code('stone'), round(6 * 255 / 7), 0, 255])
        self.assertEqual(px[300, 46].tolist(), [code('stone'), round(6 * 255 / 7), 0, 0])  # under the gold rim
        self.assertEqual(px[300, 49, 3], 0)
        alb[14:74, 256:319] = [84, 26, 22]
        px = outfits.gerudo_map('Armor_115_Cloth_Alb', alb)
        self.assertTrue((px[21:32, 286:291, 0] == code('leather')).all())
        self.assertEqual(px[40, 300, 0], code('gem'))
        self.assertEqual(px[116, 218].tolist(), [code('stone'), round(6 * 255 / 7), 0, 255])  # painted highlight

    def test_hylian_hood_chain_is_metal(self):
        import zgw_outfit_maps as outfits
        px = outfits.build_map('cloth', outfits.OUTFIT_REGIONS['Armor_001_Hood_Alb'], None)
        self.assertEqual(px[40, 167, 0], round(outfits.KIND_ID['metal'] * 255 / 31))
        self.assertEqual(px[200, 100, 0], round(outfits.KIND_ID['cloth'] * 255 / 31))

    def test_setup_writes_outfits_and_prefers_patch_textures(self):
        import matl_index
        import zgw_skin
        from tests.matl_index_check import texture

        with tempfile.TemporaryDirectory() as folder:
            src, patch, maps = (Path(folder) / name for name in ('src', 'patch', 'material-maps'))
            src.mkdir()
            patch.mkdir()

            def put(directory, name, value):
                data = texture(32, 16, 1, [(0, 0, bytes([value]) * 512)])
                (directory / name).write_bytes(data)
                return f'{matl_index.content_id(data)[0]:016x}'

            old = put(src, 'Armor_Test_Alb.0.txtg', 1)
            flat = put(patch, 'Armor_Test_Alb.0.txtg', 2)
            mixed = put(src, 'Armor_225_Upper_Alb.0.txtg', 3)
            skin = put(src, 'ZeldaV3_Head_Alb.1.txtg', 4)
            zgw_skin.write_material_maps(src, patch, maps)
            marks = (maps / 'zgw-outfits.marks').read_text()
            self.assertIn(f'{flat} cloth 0', marks)
            self.assertNotIn(old, marks)
            self.assertIn(f'{mixed} outfit-Armor_225_Upper.tga', (maps / 'zgw-outfits.maps').read_text())
            self.assertTrue((maps / 'outfit-Armor_225_Upper.tga').is_file())
            self.assertIn(f'{skin} zgw-face.tga', (maps / 'zgw-skin.maps').read_text())

    def test_fill_takes_texel_centres_and_cuts_holes(self):
        import zgw_matmaps
        square = [10, 10, 20, 10, 20, 20, 10, 20]
        m = zgw_matmaps.fill([square], 32)
        self.assertEqual(int(m.sum()), 100)
        self.assertTrue(m[10, 10] and m[19, 19] and not m[20, 20] and not m[9, 10])
        hole = [12, 12, 14, 12, 14, 14, 12, 14]
        m = zgw_matmaps.fill([square, hole], 32)
        self.assertEqual(int(m.sum()), 96)
        self.assertFalse(m[12, 12] or m[13, 13])

    def test_maps_mark_skin_and_thin_skin(self):
        import zgw_matmaps
        face, body = zgw_matmaps.face_map(), zgw_matmaps.body_map(None)
        for px in (face, body):
            self.assertEqual(px.shape, (1024, 1024, 4))
            self.assertEqual(set(np.unique(px[..., 0]).tolist()), {round(6 * 255 / 31), round(7 * 255 / 31)})
            self.assertEqual(set(np.unique(px[..., 2:]).tolist()), {255})        # blue: green is in fine steps
            rough = 0.73 - 0.39 * px[..., 1].astype(np.float32) / 255
            self.assertAlmostEqual(float(np.median(rough)), 0.62, delta=0.03)    # skin
            self.assertGreater(float(rough.max() - rough.min()), 0.04)
        self.assertGreater(int((face[..., 0] == round(7 * 255 / 31)).sum()), 1000)   # ears and nose wings

    def test_areas_blend_across_a_cut_in_the_texture(self):
        """Two islands far apart in the texture that meet on the body read one value where they meet, though each is
        an area of its own; and a hand without a model keeps its value."""
        import zgw_matmaps as m
        n = m.N
        p = np.array([[.1, 0, 0], [.2, 0, 0], [.2, .1, 0], [.1, .1, 0], [.2, .2, 0], [.1, .2, 0]])
        uv = np.array([[100, 100], [400, 100], [400, 400], [100, 400],      # the lower square, its top edge at v 400
                       [600, 600], [900, 600], [900, 900], [600, 900]], float)   # the upper one, that edge at v 600
        place = p[[0, 1, 2, 3, 3, 2, 4, 5]]
        on, at, area = np.zeros((n, n), bool), np.zeros((n, n, 3), np.float32), np.zeros((n, n), np.float32)
        m.draw_places(place, uv, np.array([[0, 1, 2], [0, 2, 3], [4, 5, 6], [4, 6, 7]]), on, at, area)
        self.assertEqual(int(on.sum()), 2 * 300 * 300)
        self.assertAlmostEqual(float(area.sum()), 0.02, places=5)
        square = lambda x, y, w: [x, y, x + w, y, x + w, y + w, x, y + w]
        regions = {1: [square(100, 100, 297)], 2: [square(600, 603, 297)], 3: [square(100, 700, 100)]}   # short of the cut
        gloss = {1: 10.0, 2: 14.0, 3: 18.0}
        g = m.gloss_of(regions, gloss, [((), 0.008, 12.0)], m.Surface(on, at, area))
        np.testing.assert_allclose(g[399, 110:390], g[600, 610:890], atol=0.1)
        self.assertAlmostEqual(float(g[399, 250]), 12.0, delta=0.2)      # half way between the areas
        self.assertAlmostEqual(float(g[150, 250]), 10.0, delta=0.05)
        self.assertAlmostEqual(float(g[850, 750]), 14.0, delta=0.05)
        self.assertLess(float(np.abs(np.diff(g[100:400, 250])).max()), 0.1)
        self.assertAlmostEqual(float(g[750, 150]), 18.0, delta=0.01)
        flat = m.gloss_of(regions, gloss, [((), 0.008, 12.0)], None)     # without the models: the step stays
        self.assertGreater(abs(float(flat[399, 250] - flat[600, 750])), 3)


class InstallerStep(unittest.TestCase):
    def setUp(self):
        from installer import steps
        self.steps = steps
        self.tmp = tempfile.TemporaryDirectory()
        self.dest = Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def ini(self, text):
        (self.dest / 'totk.ini').write_text(text, encoding='utf-8')

    def test_setting_is_on_unless_switched_off(self):
        s = self.steps.zgw_skin_setting
        self.assertEqual(s(self.dest), 2048)   # no totk.ini yet: a first install
        for text, want in (('zgw_clean_skin = 1\n', 2048), ('[mods]\nZGW_CLEAN_SKIN=4096\n', 4096),
                           ('zgw_clean_skin = 0\n', None), ('# zgw_clean_skin = 0\n', 2048),
                           ('zgw_clean_skin = 1\nzgw_clean_skin = off\n', None)):
            self.ini(text)
            self.assertEqual(s(self.dest), want, text)
        self.ini('zgw_clean_skin = 0\n')
        self.assertEqual(s(self.dest, 'on'), 2048)
        self.ini('zgw_clean_skin = 4096\n')
        self.assertEqual(s(self.dest, 'on'), 4096)
        self.assertIsNone(s(self.dest, 'off'))

    def test_the_setup_switch_is_kept_in_totk_ini(self):
        save = self.steps.zgw_skin_save_choice
        self.ini('[graphics]\ncel_shading = 0\n')
        save(self.dest, 'off')
        self.assertIsNone(self.steps.zgw_skin_setting(self.dest))
        save(self.dest, 'on')
        self.assertEqual(self.steps.zgw_skin_setting(self.dest), 2048)
        self.ini('zgw_clean_skin = 4096\n')
        save(self.dest, 'on')
        self.assertEqual(self.steps.zgw_skin_setting(self.dest), 4096)
        save(self.dest, None)
        self.assertEqual(self.steps.zgw_skin_setting(self.dest), 4096)

    def test_outfit_inputs_and_missing_lists_invalidate_setup(self):
        from types import SimpleNamespace
        step = self.steps.ZgwSkin()
        ctx = SimpleNamespace(dest=self.dest, layout=SimpleNamespace(tools=ROOT / 'tools'), keys={})
        tex = self.dest / 'mods' / 'ZGW' / 'romfs' / 'TexToGo'
        tex.mkdir(parents=True)
        (tex / self.steps.ZGW_SKIN_FILE).write_bytes(b'x')
        before = step.key(ctx)
        (tex / 'Armor_Test_Alb.txtg').write_bytes(b'x')
        after = step.key(ctx)
        self.assertNotEqual(before, after)
        (tex / 'Armor_Test_Spm.txtg').write_bytes(b'x')
        ctx.keys[step.id] = step.key(ctx)
        self.assertNotEqual(after, ctx.keys[step.id])
        out = self.dest / 'mod-patches' / self.steps.ZGW_SKIN_PATCH
        maps = out / 'material-maps'
        maps.mkdir(parents=True)
        (out / self.steps.ZGW_SKIN_STAMP).touch()
        (out / 'patch.txt').touch()
        for name in ('zgw-outfits.maps', 'zgw-outfits.marks'):
            self.assertFalse(step.current(ctx, {}))
            (maps / name).touch()
        self.assertTrue(step.current(ctx, {}))

    def test_source_needs_an_enabled_zgw_folder(self):
        tex = self.dest / 'mods' / 'ZGW' / 'romfs' / 'TexToGo'
        tex.mkdir(parents=True)
        self.assertIsNone(self.steps.zgw_skin_source(self.dest))
        (tex / self.steps.ZGW_SKIN_FILE).write_bytes(b'x')
        self.assertEqual(self.steps.zgw_skin_source(self.dest), ('ZGW', self.dest / 'mods' / 'ZGW'))
        self.ini('[mods]\nmods_disabled = ZGW\n')
        self.assertIsNone(self.steps.zgw_skin_source(self.dest))

    def test_source_reads_a_tkcl_through_its_prepared_merge(self):
        from installer import merge
        (self.dest / 'mods').mkdir()
        (self.dest / 'mods' / 'ZGW-1.0.8.tkcl').write_bytes(b'tkcl')
        (self.dest / 'romfs').mkdir()
        (self.dest / 'romfs' / 'romfs.bin').write_bytes(b'game')
        pid = '0123456789abcdef'
        folder = merge.prepared_dir(self.dest, pid)
        (folder / 'romfs' / 'TexToGo').mkdir(parents=True)
        (folder / merge.INDEX_NAME).write_text('')
        (folder / merge.PREPARE_STAMP).write_text(f'game={merge.game_key(self.dest)}\n')
        stamp = merge.stamp_path(self.dest)
        stamp.parent.mkdir(parents=True, exist_ok=True)
        stamp.write_text(f'format=3\nprepared=ZGW-1.0.8.tkcl\t{pid}\n')
        self.assertIsNone(self.steps.zgw_skin_source(self.dest))   # an archive without ZGW's skin
        (folder / 'romfs' / 'TexToGo' / self.steps.ZGW_SKIN_FILE).write_bytes(b'x')
        self.assertEqual(self.steps.zgw_skin_source(self.dest), ('ZGW-1.0.8.tkcl', folder))
        self.ini('[mods]\nmods_disabled = ZGW-1.0.8.tkcl\n')
        self.assertIsNone(self.steps.zgw_skin_source(self.dest))

    def test_patch_text_lists_the_files_it_replaces(self):
        import hashlib
        src, made = self.dest / 'mods' / 'ZGW', self.dest / 'made'
        (src / 'romfs' / 'TexToGo').mkdir(parents=True)
        (made / 'romfs' / 'TexToGo').mkdir(parents=True)
        (src / 'romfs' / 'TexToGo' / 'a.txtg').write_bytes(b'abc')
        (made / 'romfs' / 'TexToGo' / 'a.txtg').write_bytes(b'new')
        (made / 'romfs' / 'TexToGo' / 'b.txtg').write_bytes(b'added')
        text = self.steps.mod_patch_text('ZGW', self.steps.ZGW_SKIN_LABEL, made, src)
        lines = [ln for ln in text.splitlines() if not ln.startswith('#')]
        self.assertEqual(lines, ['target=ZGW', f'label={self.steps.ZGW_SKIN_LABEL}',
                                 'source=TexToGo/a.txtg\t3\t' + hashlib.sha256(b'abc').hexdigest()])
        text = self.steps.mod_patch_text('ZGW', 'x', made, src, when='cel_off')
        self.assertEqual([ln for ln in text.splitlines() if not ln.startswith('#')][:3],
                         ['target=ZGW', 'label=x', 'when=cel_off'])
        text = self.steps.mod_patch_text('ZGW', 'x', made, src, desc='What it does', order=2, default_off=True)
        self.assertEqual([ln for ln in text.splitlines() if not ln.startswith('#')][:5],
                         ['target=ZGW', 'label=x', 'desc=What it does', 'order=2', 'default=off'])

    def test_remove_output_takes_only_what_the_setup_wrote(self):
        old = self.dest / 'mods' / self.steps.ZGW_SKIN_MOD
        old.mkdir(parents=True)
        (old / self.steps.ZGW_SKIN_STAMP).write_text('k')
        patch = self.dest / 'mod-patches' / self.steps.ZGW_SKIN_PATCH
        patch.mkdir(parents=True)
        self.ini(f'[mods]\nmods_order = {self.steps.ZGW_SKIN_MOD}|ZGW\n')
        ctx = type('Ctx', (), {'dest': self.dest})()
        self.steps.ZgwSkin().remove_output(ctx)
        from installer import merge
        self.assertFalse(old.exists())
        self.assertEqual(merge.read_ini_mods(self.dest)[0], ['ZGW'])
        self.assertTrue(patch.exists())   # no stamp: the player's folder
        (patch / self.steps.ZGW_SKIN_STAMP).write_text('k')
        self.steps.ZgwSkin().remove_output(ctx)
        self.assertFalse(patch.exists())

    def test_order_is_written_in_the_mods_section(self):
        self.ini('[graphics]\ncel_shading = 0\n')
        self.steps.zgw_skin_set_order(self.dest, ['ZGW Clean Skin', 'ZGW'])
        from installer import merge
        order, _, _ = merge.read_ini_mods(self.dest)
        self.assertEqual(order, ['ZGW Clean Skin', 'ZGW'])


if __name__ == '__main__':
    unittest.main()
