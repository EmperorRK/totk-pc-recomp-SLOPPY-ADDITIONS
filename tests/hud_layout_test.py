"""Synthetic HUD layout and generator CLI regressions, without game assets.

Run with .venv-py314/Scripts/python tests/hud_layout_test.py.
"""
import compression.zstd as zstd
import importlib.util
import json
import math
import os
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
TOOL = ROOT / 'tools/make_romfs_patches.py'
spec = importlib.util.spec_from_file_location('ultrawide_layout', ROOT / 'tools/ultrawide_layout.py')
ui = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ui)
spec = importlib.util.spec_from_file_location('make_romfs_patches', TOOL)
tool = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tool)


def _make_bflyt(panes: dict[str, dict[str, float]]) -> bytearray:
    blob = bytearray(20)
    blob[:4] = b'FLYT'
    struct.pack_into('<H', blob, 6, 20)
    struct.pack_into('<H', blob, 16, len(panes))
    for pane, fields in panes.items():
        section = bytearray(84)
        section[:4] = b'pan1'
        struct.pack_into('<I', section, 4, 84)
        section[12:12 + len(pane)] = pane.encode('utf-8')
        struct.pack_into('<2f', section, 68, 1.0, 1.0)
        for field, value in fields.items():
            struct.pack_into('<f', section, ui.FIELD_OFFSET[field], value)
        blob += section
    return blob


def _make_bflan(entries: list[tuple[str, list[tuple[bytes, list[tuple[int, list[tuple[float, float, float]]]]]]]]) -> bytearray:
    """Build a minimal valid little-endian BFLAN with one pai1 section."""
    entry_blobs = []
    for pane, tags in entries:
        eb = bytearray(32 + 4 * len(tags))
        raw_name = pane.encode('utf-8')[:27]
        eb[:len(raw_name)] = raw_name
        eb[28] = len(tags)
        for ti, (tag, groups) in enumerate(tags):
            struct.pack_into('<I', eb, 32 + 4 * ti, len(eb))
            tb = bytearray(8 + 4 * len(groups))
            tb[:4] = tag
            tb[4] = len(groups)
            for gi, (target, keys) in enumerate(groups):
                struct.pack_into('<I', tb, 8 + 4 * gi, len(tb))
                gb = bytearray(12 + 12 * len(keys))
                gb[1] = target
                gb[2] = 2  # hermite
                struct.pack_into('<H', gb, 4, len(keys))
                struct.pack_into('<I', gb, 8, 12)
                for ki, (fr, val, slp) in enumerate(keys):
                    struct.pack_into('<3f', gb, 12 + 12 * ki, fr, val, slp)
                tb += gb
            eb += tb
        entry_blobs.append(eb)

    pai1 = bytearray(20 + 4 * len(entry_blobs))
    pai1[:4] = b'pai1'
    struct.pack_into('<H', pai1, 14, len(entry_blobs))
    struct.pack_into('<I', pai1, 16, 20)
    for i, eb in enumerate(entry_blobs):
        struct.pack_into('<I', pai1, 20 + 4 * i, len(pai1))
        pai1 += eb
    struct.pack_into('<I', pai1, 4, len(pai1))

    hdr = bytearray(20)
    hdr[:4] = b'FLAN'
    struct.pack_into('<H', hdr, 6, 20)
    struct.pack_into('<H', hdr, 16, 1)
    return hdr + pai1


def archive():
    """Build synthetic BFLYT + BFLAN layouts matching the structural contract; no game assets."""
    layouts: dict[str, dict[str, dict[str, float]]] = {
        name: {'RootPane': {}} for name in (ui.FULLSCREEN_LAYOUTS | ui.PROJECTED_MARKER_LAYOUTS.keys())
    }
    for name, panes in ui.PROJECTED_MARKER_LAYOUTS.items():
        for pane in panes:
            layouts[name][pane] = {}

    def add(layout: str, pane: str, **fields: float) -> None:
        layouts.setdefault(layout, {'RootPane': {}}).setdefault(pane, {}).update(fields)

    add('AppAlbum_00', 'N_FadeInOut_00')
    add('AppAlbum_00', 'N_Open_01')
    add('AppAlbum_00', 'N_PicLoad_01')
    for i in range(4):
        add('AppMap_00', f'N_BlurInOut_0{i}')
    add('AppMap_00', 'N_MiniMap_00')
    add('AppMap_00', 'N_AllMapTime_00')
    for p in ui.MAP_CLIP_WIDE_PANES:
        add('AppMap_00', p, w=2250.0, h=1080.0)
    for p in ('P_TabBaseSh_00', 'P_TabBase_00', 'P_TabBaseOverlay_00'):
        add('AppMap_00', p, h=1080.0)
    for p in ('N_FadeInOut_00', 'N_FadeInOut_01', 'N_Icon_00', 'N_TitleOne_01',
              'A_Align_00', 'Pa_GuideLeft_00', 'N_TitleTab_00', *ui.PURAH_FRAME_PARTS):
        add('AppMenuOverlay_00', p)
    for layout in ('AppOpenDemoWindow_00', 'GameOver_00', 'PaLargeDungeonMap_00', 'PaRecipeCardList_00'):
        add(layout, 'P_BG_00')
    for layout in ('AutoBuilder_00', 'OwnedHorseList_00', 'ShopMenu_00', 'StaffRoll_00'):
        add(layout, 'N_BG_00')
    add('ShopMenu_00', 'A_AlignGuide_00', y=-477.0)
    for p in ('N_InOutScope_00', 'N_Type_01', 'Pa_CameraFocus_00', 'S_Scissor_00', 'W_Shadow_01'):
        add('CameraPointer_00', p)
    for p in ('N_AlbumCon_00', 'N_InOut_00', 'N_PictureBook_00', 'Pa_BtnL_00', 'Pa_BtnR_00', 'T_Text_00'):
        add('CameraSystemWindow_00', p)
    add('CameraSystemWindow_00', 'P_Album_00', h=639.0)
    add('CameraSystemWindow_00', 'T_TextAlbum_00', y=380.0)
    add('CameraSystemWindow_00', 'Pa_BtnL_01', y=-396.0)
    add('CameraSystemWindow_00', 'Pa_BtnR_01', y=-396.0)
    for p in ('C_CaptureUp_00', 'C_CaptureUp_01'):
        add('ChallengeLog_00', p)
    for p in ('N_Logo_00', 'N_Status_00', 'N_Tips_00', 'N_Base_00', 'P_BG_00', 'P_BG_01', 'P_Grid_00', 'P_Bar_00',
              'Pa_IconPlayer_00', 'Pa_LargeDungeonMap_00', 'Pa_LargeDungeonMap_01', 'Pa_Map_00', 'Pa_Map_01'):
        add('LoadingFade_00', p)
    add('LoadingFade_00', 'N_Sage_00', y=-477.0)
    for p in ('C_CaptureMap_00', 'C_CaptureMap_01', 'P_CaptureMap_00', 'P_CaptureMap_01'):
        add('LoadingFade_00', p, w=1470.0)
    add('LoadingFade_00', 'N_Map_00', x=-248.0)
    add('LoadingFade_00', 'W_SideBGDeco_00', x=960.0, w=710.0)
    add('LoadingFade_00', 'P_SideBGDeco_00', x=960.0)
    add('MessageLog_01', 'P_Capture_00')
    add('PaCommonBtnTitle_00', 'B_Hit_00')
    add('PaCommonBtnTitle_00', 'N_Cursor_00')
    add('PaMessageBtn_00', 'B_Hit_00')
    add('PaBalloonMessage_00', 'C_CaptureBase_00', x=226.0, y=20.0)
    add('PaBalloonMessage_00', 'N_InOut_00', x=30.0, y=-10.0)
    add('PaExtraStaminaGauge_00', 'N_BasePattern_00')
    add('PaExtraStaminaGauge_00', 'N_GaugeMainPattern_00')
    add('Pouch_00', 'N_Info_00')
    add('Pouch_00', 'Pa_ExtraStamina_00')
    add('PauseMenuOverlay_00', 'P_DecoL_00', x=-675.0)
    add('PauseMenuOverlay_00', 'P_DecoR_00', x=737.0)
    add('PauseMenuOverlay_00', 'P_FooterBase_00')
    add('PauseMenuOverlay_00', 'S_DecoScissor_00')
    for layout in ui.SYSTEM_SCREEN_LAYOUTS:
        add(layout, 'P_DecoL_00', x=-675.0)
        add(layout, 'P_DecoR_00', x=737.0)
        for p in ('A_Title_00', 'N_Header_00', 'N_SystemBG_00'):
            add(layout, p)
    add('SystemLoadList_00', 'Pa_Guide_00', y=-474.0)
    add('SystemOption_00', 'A_Guide_00', y=-474.0)
    add('SystemActionGuide_00', 'P_DecoL_01', x=-675.0)
    add('SystemActionGuide_00', 'P_DecoL_02', x=675.0)
    for p in ('A_Title_00', 'N_Header_00', 'N_SystemBG_00'):
        add('SystemActionGuide_00', p)
    for layout in (
        'SaveLoadIcon_00', 'EnvironmentInfo_00', 'EventSkip_00', 'InstantTipsAppMenu_00',
        'InstantTipsWithPict_00', 'InstantTips_00', 'NumDisplaySecond_00', 'NumDisplay_00',
        'PickUpWin_00', 'AppPictureBook_00', 'Challenge_00', 'MiniGameTimer_00',
        'CtrlGuide_00', 'DoCommand_00', 'HorseGauge_00', 'MessageDialog_00',
        'TreasureFullShortCut_00', 'Time_00',
    ):
        add(layout, 'RootPane')
    add('Location_00', 'N_Large_00', y=270.0)
    add('Location_00', 'N_Small_00', x=-388.0, y=-395.0)
    add('PlayerStatus3D_00', 'N_ExtraStaminaTarget_01', x=-745.0)
    add('PlayerStatus_00', 'N_DevilDemoTargetC_00', x=-284.0)
    add('PlayerStatus_00', 'N_DevilDemoTargetLT_00', x=-576.0)
    add('PlayerStatus_00', 'N_HeartGaugeTargetLT_00', x=-576.0)
    add('PlayerStatus_00', 'N_HeartPos_00', x=0.0)
    add('PlayerStatus_00', 'Pa_CompanionLife_00', x=-840.0)

    data, members = bytearray(), {}
    for name, panes in sorted(layouts.items()):
        blob = _make_bflyt(panes)
        members[f'blyt/{name}.bflyt'] = (len(data), len(data) + len(blob))
        data += blob

    # Build valid synthetic BFLAN files matching the real pai1 structure.
    minimap_entries = []
    for pane in ui.MAP_MINIMAP_CUT_PANES:
        groups = [
            (ui.FLPA_TRANS_X, [(0.0, 0.0, 765.0), (1.0, 765.0, 0.0)]),
            (ui.FLPA_TRANS_Y, [(0.0, 0.0, -360.0), (1.0, -360.0, 0.0)]),
        ]
        if pane in ui.MAP_ANIM_WIDE_PANES:
            groups.append((ui.FLPA_SIZE_X, [(0.0, 2250.0, 0.0), (1.0, 249.0, 0.0)]))
        if pane in ui.MAP_ANIM_TALL_PANES:
            groups.append((ui.FLPA_SIZE_Y, [(0.0, 1080.0, 0.0), (1.0, 249.0, 0.0)]))
        minimap_entries.append((pane, [(b'FLPA', groups)]))
    for pane in ui.MAP_ANIM_WIDE_PANES:
        if pane in ui.MAP_MINIMAP_CUT_PANES:
            continue
        groups = [(ui.FLPA_SIZE_X, [(0.0, 2250.0, 0.0), (1.0, 288.0, 0.0)])]
        if pane in ui.MAP_ANIM_TALL_PANES:
            groups.append((ui.FLPA_SIZE_Y, [(0.0, 1080.0, 0.0), (1.0, 288.0, 0.0)]))
        minimap_entries.append((pane, [(b'FLPA', groups)]))

    anims = {
        'AppMap_00_MiniMap': _make_bflan(minimap_entries),
        'PaMapIconDragonTears_00_Zoom': _make_bflan([(
            'P_Geoglyph_00',
            [(b'FLTS', [
                (ui.FLTS_SCALE_X, [(2.0, 1.08, 0.0), (3.0, 1.28, 0.0)]),
                (ui.FLTS_SCALE_Y, [(2.0, 1.08, 0.0), (3.0, 1.28, 0.0)]),
            ])],
        )]),
        'LoadingFade_00_BarIn': _make_bflan([(
            'N_Map_00', [(b'FLPA', [(ui.FLPA_TRANS_X, [(0.0, -278.0, 0.0), (12.0, -302.0, 0.0)])])],
        )]),
        'LoadingFade_00_BarOut': _make_bflan([(
            'N_Map_00', [(b'FLPA', [(ui.FLPA_TRANS_X, [(9.0, -302.0, 0.0), (21.0, -326.0, 0.0)])])],
        )]),
        'Location_00_IsDiscovery': _make_bflan([(
            'N_Large_00', [(b'FLPA', [(ui.FLPA_TRANS_Y, [(0.0, 285.0, 0.0), (1.0, 285.0, 0.0), (1.0, 260.0, 0.0)])])],
        )]),
    }
    for name, blob in sorted(anims.items()):
        members[f'anim/{name}.bflan'] = (len(data), len(data) + len(blob))
        data += blob
    return data, members


def value(data, members, name, pane, field):
    lo, hi = members[f'blyt/{name}.bflyt']
    return struct.unpack_from('<f', data, ui.read_panes(data, lo, hi)[pane] + ui.FIELD_OFFSET[field])[0]


class HudLayoutTest(unittest.TestCase):
    def test_caps_move_panes_and_animation_together(self):
        for cap, extension in ((None, 960), (21 / 9, 300), (16 / 9, 0)):
            with self.subTest(cap=cap):
                data, members = archive()
                ui.apply(data, members, 3840, 1080, cap)
                self.assertAlmostEqual(value(data, members, 'PlayerStatus_00', 'N_HeartPos_00', 'x'), -extension)
                self.assertAlmostEqual(value(data, members, 'EnvironmentInfo_00', 'RootPane', 'x'), extension / 2)
                lo, _ = members['anim/AppMap_00_MiniMap.bflan']
                for pane in ui.MAP_MINIMAP_CUT_PANES:
                    k0, k1 = ui.find_anim_curves(data, lo, pane, b'FLPA', ui.FLPA_TRANS_X)[0]
                    self.assertAlmostEqual(struct.unpack_from('<f', data, k0 + 8)[0], 765 + extension)
                    self.assertAlmostEqual(struct.unpack_from('<f', data, k1 + 4)[0], 765 + extension)
                self.assertAlmostEqual(value(data, members, 'SaveLoadIcon_00', 'RootPane', 'x'), -extension / 2)
                self.assertEqual(value(data, members, 'GameOver_00', 'P_BG_00', 'scale_x'), 2)
                self.assertEqual(value(data, members, 'AttentionLockOn_00', 'RootPane', 'scale_x'), 1)
                self.assertEqual(value(data, members, 'AttentionLockOn_00', 'N_Offset_00', 'scale_x'), 0.5)

    def test_tall_aspect_adjusts_roots_and_animations(self):
        data, members = archive()
        ui.apply(data, members, 1280, 800)
        k = (1280 / 800) / (16 / 9)
        ext = 540 * (1 / k - 1)
        self.assertAlmostEqual(value(data, members, 'Pouch_00', 'RootPane', 'scale_y'), k, places=5)
        self.assertAlmostEqual(value(data, members, 'Pouch_00', 'RootPane', 'y'), 540 * (1 - k), places=4)
        self.assertAlmostEqual(value(data, members, 'Time_00', 'RootPane', 'y'), -540 * (1 - k), places=4)
        lo, _ = members['anim/Location_00_IsDiscovery.bflan']
        keys = ui.find_anim_curves(data, lo, 'N_Large_00', b'FLPA', ui.FLPA_TRANS_Y)[0]
        self.assertAlmostEqual(struct.unpack_from('<f', data, keys[0] + 4)[0], 285 + ext, places=4)

    def test_unnecessary_caps_equal_full(self):
        full, members = archive()
        ui.apply(full, members, 3440, 1440)
        for cap in (3440 / 1440, 4, 3440 / 1440 * 0.995):
            data, members = archive()
            ui.apply(data, members, 3440, 1440, cap)
            self.assertEqual(data, full)

    def test_invalid_parameters_do_not_mutate(self):
        for width, height, cap in ((0, 1080, None), (3840, 0, None), (3840, 1080, 1), (3840, 1080, math.nan)):
            data, members = archive()
            before = bytes(data)
            with self.assertRaises(ValueError):
                ui.apply(data, members, width, height, cap)
            self.assertEqual(data, before)

    def test_cli_rejects_invalid_before_output(self):
        with tempfile.TemporaryDirectory() as folder:
            out = Path(folder) / 'output'
            for arguments in (['--aspect', 'bad'], ['--aspect', '0x1440'], ['--aspect', '1920x1080'],
                              ['--hud', '16:9'], ['--aspect', '1280x800', '--hud', '16:9']):
                result = subprocess.run([sys.executable, str(TOOL), '--out', str(out), *arguments], capture_output=True, text=True)
                self.assertEqual(result.returncode, 2, result.stderr)
                self.assertIn('error:', result.stderr)
                self.assertNotIn('Traceback', result.stderr)
                self.assertFalse(out.exists())

    def test_mod_archive_keeps_changed_parts(self):
        full, members = archive()
        ui.apply(full, members, 3440, 1440)
        data, members = archive()
        lo, hi = members['blyt/PlayerStatus_00.bflyt']
        heart = ui.read_panes(data, lo, hi)['N_HeartPos_00'] + ui.FIELD_OFFSET['x']
        struct.pack_into('<f', data, heart, 123.0)
        lo, hi = members['blyt/AttentionLockOn_00.bflyt']
        marker = ui.read_panes(data, lo, hi)['N_Offset_00'] + ui.FIELD_OFFSET['scale_x']
        struct.pack_into('<f', data, marker, 2.0)
        strict = bytearray(data)
        with self.assertRaises(SystemExit):
            ui.apply(strict, members, 3440, 1440)
        skipped = []
        changed = ui.apply(data, members, 3440, 1440, None, skipped)
        self.assertEqual(len(skipped), 2, skipped)
        self.assertTrue(any('PlayerStatus_00 N_HeartPos_00 x' in s for s in skipped), skipped)
        self.assertTrue(any('AttentionLockOn_00 N_Offset_00' in s for s in skipped), skipped)
        self.assertEqual(struct.unpack_from('<f', data, heart)[0], 123.0)
        self.assertEqual(struct.unpack_from('<f', data, marker)[0], 2.0)
        self.assertNotIn('blyt/AttentionLockOn_00.bflyt', changed)
        for name, pane, field in (('EnvironmentInfo_00', 'RootPane', 'x'), ('SaveLoadIcon_00', 'RootPane', 'x'),
                                  ('GameOver_00', 'P_BG_00', 'scale_x'), ('PlayerStatus_00', 'RootPane', 'scale_x')):
            self.assertEqual(value(data, members, name, pane, field), value(full, members, name, pane, field))

    def test_mod_archive_matching_game_equals_game(self):
        full, members = archive()
        ui.apply(full, members, 3440, 1440)
        data, members = archive()
        skipped = []
        ui.apply(data, members, 3440, 1440, None, skipped)
        self.assertEqual(skipped, [])
        self.assertEqual(data, full)

    def test_cli_archive_rejects_missing_file(self):
        # --archive with --prompts is allowed: the prompts go on the mod's copy (runtime/romfs.c prompts_mod_files).
        with tempfile.TemporaryDirectory() as folder:
            out = Path(folder) / 'output'
            result = subprocess.run([sys.executable, str(TOOL), '--out', str(out), '--archive', str(Path(folder) / 'none')],
                                    capture_output=True, text=True)
            self.assertEqual(result.returncode, 2, result.stderr)
            self.assertIn('--archive', result.stderr)
            self.assertFalse(out.exists())

    def test_default_names_and_explicit_output(self):
        for style in (None, 'xbox', 'xbox-label', 'pc'):
            for hud in ('full', '21:9', '16:9'):
                argv = ['--aspect', '3840X1080', '--hud', hud, *(['--prompts', style] if style else [])]
                expected = 'romfs-patches' + (f'-{style}' if style else '') + '-3840x1080'
                if hud != 'full':
                    expected += '-hud' + hud.replace(':', 'x')
                self.assertEqual(tool.arguments(argv).out.name, expected)
                self.assertEqual(tool.arguments([*argv, '--out', 'chosen']).out, Path('chosen'))

    def test_folder_held_for_a_moment_still_gets_its_name(self):
        # Windows refuses to rename a folder while a virus scanner reads a file in it.
        with tempfile.TemporaryDirectory() as folder:
            work, out, rename, tries = Path(folder) / 'work', Path(folder) / 'out', Path.rename, []

            def held(path, target):
                tries.append(path)
                if len(tries) < 3:
                    raise PermissionError(5, 'held')
                return rename(path, target)
            work.mkdir()
            (work / 'file').write_bytes(b'1234')
            with mock.patch.object(Path, 'rename', held), mock.patch.object(tool.time, 'sleep') as slept:
                self.assertTrue(tool.put(work, out, {'file': 4}, False))
            self.assertEqual((len(tries), slept.call_count), (3, 2))
            self.assertEqual((out / 'file').read_bytes(), b'1234')


@unittest.skipUnless(os.environ.get('HUD_TEST_ROMFS'), 'set HUD_TEST_ROMFS for local archive comparisons')
class RealArchiveTest(unittest.TestCase):
    def test_full_and_caps_on_real_archive(self):
        folder = Path(os.environ['HUD_TEST_ROMFS'])
        index = json.loads((folder / 'index.json').read_text())
        files = {entry['path']: entry for entry in index['files']}
        sarc = lambda data: tool.Sarc(data).spans
        with (folder / 'romfs.bin').open('rb') as image:
            def read(path):
                entry = files[path]
                image.seek(entry['offset'])
                return image.read(entry['size'])
            pack = zstd.decompress(read('Pack/ZsDic.pack.zs'))
            dictionaries = {}
            for lo, hi in sarc(pack).values():
                dictionary = zstd.ZstdDict(pack[lo:hi])
                dictionaries[dictionary.dict_id] = dictionary
            path = max(path for path in files if path.startswith('UI/LayoutArchive/Common.Product.') and path.endswith('.blarc.zs'))
            raw = read(path)
        original = zstd.decompress(raw, zstd_dict=dictionaries[zstd.get_frame_info(raw).dictionary_id])
        members = sarc(original)
        for width, height in ((3840, 1080), (3440, 1440), (1280, 800), (1600, 1200)):
            buf = bytearray(original)
            changed = ui.apply(buf, members, width, height)
            self.assertGreater(len(changed), 300)
        for cap, extension in ((16 / 9, 0), (21 / 9, 300)):
            data = bytearray(original)
            ui.apply(data, members, 3840, 1080, cap)
            self.assertAlmostEqual(value(data, members, 'PlayerStatus_00', 'N_HeartPos_00', 'x'), -extension)
            self.assertAlmostEqual(value(data, members, 'SaveLoadIcon_00', 'RootPane', 'x'), -extension / 2)
            for name in ui.FULLSCREEN_LAYOUTS:
                if name == 'AppMenuOverlay_00':
                    continue
                lo, hi = members[f'blyt/{name}.bflyt']
                self.assertEqual(data[lo:hi], original[lo:hi])


if __name__ == '__main__':
    unittest.main()
