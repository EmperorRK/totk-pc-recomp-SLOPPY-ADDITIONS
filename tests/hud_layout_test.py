"""Menus and HUD on screens of another shape than 16:9 (tools/ultrawide_layout.py), and the start and end of
tools/make_romfs_patches.py: the command line, the names of the folders, and giving a finished folder its name.

    .venv-py314/Scripts/python tests/hud_layout_test.py

The game draws every layout on a canvas of 1920x1080 and stretches that over the screen. LANDS says for each pane where it
has to be on the screen then: at the edge it was at, still in the middle, with its own shape or over the full width. The
test puts together a layout archive with those panes, has it adapted, and works out from the panes and all that they hang
from where each one lands. The places in it are made up; only names and nesting are those of the game.

HUD_TEST_ROMFS=<folder with romfs.bin and index.json>: the same rules on the game's own archive as well.
"""
import itertools
import math
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

TOOLS = Path(__file__).resolve().parents[1] / 'tools'
sys.path.insert(0, str(TOOLS))
import make_romfs_patches as patches  # noqa: E402
import ultrawide_layout as ui  # noqa: E402

# layout(s), on a wide screen, on a tall screen, the pane it hangs from, where it is off the middle, panes
#   place: =  where it was         < >  as far from the left, right edge as it was    L R  the same, but of the HUD
#          ~  with the picture it lies on    ^ v  as far from the top, bottom edge    ?  a test of its own
#   off the middle: x y  that way   X  exactly at the left or right edge
#   shape: k  kept   s  stretched over the screen   S  at least that   w  its width or height is, its contents not
LANDS = '''
AppAlbum =k ^k - - RootPane
AppAlbum =s ^s RootPane - N_Open_01
AppAlbum =s =s N_Open_01 - N_PicLoad_01
AppAlbum =k ^k N_Open_01 - N_FadeInOut_00
AppMap =w =w RootPane - N_Cut_00
AppMap =w =w N_Cut_00 - N_Capture_00
AppMap =w =w N_Capture_00 - Black8_01
AppMap =w =k RootPane - N_Cut_01 N_Cut_02
AppMap =w =w N_Cut_01 - P_MapCapture_00
AppMap =s =s N_Cut_01 - N_BlurInOut_00 N_BlurInOut_01 N_BlurInOut_02 N_BlurInOut_03
AppMap =w =k N_Cut_02 - N_IconArea_00
AppMap =w =w N_Cut_02 - W_Shadow_00
AppMap <k =k N_Cut_02 - N_MiniMap_00
AppMap <k =w N_MiniMap_00 x P_TabBaseSh_00 P_TabBase_00 P_TabBaseOverlay_00
AppMap >k vk N_Cut_02 - N_AllMapTime_00
AppMenuOverlay =k =k RootPane - N_FadeInOut_00 N_FadeInOut_01 N_Icon_00
AppMenuOverlay =k ^k N_FadeInOut_00 y N_TitleTab_00
AppMenuOverlay =k ~k RootPane y N_TitleOne_01
AppMenuOverlay =k vk N_FadeInOut_01 xy A_Align_00 Pa_GuideLeft_00
AppMenuOverlay <k =s RootPane X P_FrameLCore_00 P_FrameLAlbNrm_00 P_FrameLLight_00 P_FrameLEdgeFast_00 P_FrameLEdgeSlow_00
AppMenuOverlay <k =s RootPane X P_FrameLEdgeFastGlow_00 P_FrameLEdgeSlowGlow_00
AppMenuOverlay >k =s RootPane X P_FrameRCore_00 P_FrameRDent_00 P_FrameRDent_01 P_FrameRAlbNrm_00 P_FrameRLight_00
AppMenuOverlay >k =s RootPane X P_FrameREdgeFast_00 P_FrameREdgeSlow_00 P_FrameREdgeFastGlow_00 P_FrameREdgeSlowGlow_00
AppMenuOverlay <k =s RootPane X P_FrameLDent_00 P_FrameLDent_01
AppOpenDemoWindow =s =s RootPane - P_BG_00
AttentionBalloon =k =k RootPane - C_Capture_00 N_InOut_00
AttentionLockOn =k =k RootPane - N_Offset_00
AutoBuilder =s =s RootPane - N_BG_00
CameraPointer =s =s RootPane - N_InOutScope_00 S_Scissor_00
CameraPointer =k =k S_Scissor_00 - N_Type_01
CameraPointer =s =s N_Type_01 - W_Shadow_01 Pa_CameraFocus_00
CameraSystemWindow =s =s RootPane - N_InOut_00
CameraSystemWindow =s =k N_InOut_00 - N_PictureBook_00
CameraSystemWindow =k =k N_PictureBook_00 y T_Text_00
CameraSystemWindow ~k =k N_PictureBook_00 xy Pa_BtnR_00 Pa_BtnL_00
CameraSystemWindow =k =k N_InOut_00 - N_AlbumCon_00
CameraSystemWindow =k ?k N_AlbumCon_00 y T_TextAlbum_00
CameraSystemWindow =k ?k N_AlbumCon_00 xy Pa_BtnL_01 Pa_BtnR_01
ChallengeLog =k ^k - - RootPane
ChallengeLog ?k ^k RootPane xy C_CaptureUp_00 C_CaptureUp_01
EnemyInfo =k =k RootPane - Pa_EnemyLife_00 Pa_EnemyNotice_00
GameOver =s =s RootPane - P_BG_00
LoadingFade =? =k RootPane - C_CaptureMap_00 C_CaptureMap_01
LoadingFade =k =? C_CaptureMap_00 - Pa_Map_00 Pa_LargeDungeonMap_00
LoadingFade =k =? C_CaptureMap_01 - Pa_Map_01 Pa_LargeDungeonMap_01
LoadingFade =k =s RootPane - N_Base_00
LoadingFade =s =S N_Base_00 - P_BG_00
LoadingFade ?k =s N_Base_00 x N_Map_00
LoadingFade ?? =s N_Map_00 - P_CaptureMap_00 P_CaptureMap_01
LoadingFade ?k =k N_Map_00 - Pa_IconPlayer_00
LoadingFade =s =s N_Base_00 - P_BG_01 P_Grid_00 P_Bar_00
LoadingFade >? =s N_Base_00 X W_SideBGDeco_00
LoadingFade >k ~s N_Base_00 Xy P_SideBGDeco_00
LoadingFade >k vk RootPane - N_Logo_00
LoadingFade <k vk RootPane y N_Tips_00
LoadingFade >k ^k RootPane - N_Status_00
LoadingFade >k vk N_Status_00 xy N_Sage_00
Location =k ^k RootPane y N_Large_00
Location Lk vk RootPane xy N_Small_00
MessageLog_01 =k vk - - RootPane
MessageLog_01 =s =s RootPane - P_Capture_00
ModorecoGauge =k =k RootPane - P_Smoke_00 P_Sh_00 P_BaseL_00 P_BaseR_00 P_GlowL_00 P_GlowR_00 P_MainL_00 P_MainR_00
ModorecoGauge =k =k RootPane - P_MainLightL_00 P_MainLightR_00 P_BandLightL_00 P_BandLightR_00
OwnedHorseList =s =s RootPane - N_BG_00
PaBalloonMessage ?? ?? RootPane xy C_CaptureBase_00 N_InOut_00
PaCommonBtnTitle ?k =k RootPane x B_Hit_00 N_Cursor_00
PaExtraStaminaGauge =k ^k RootPane - N_BasePattern_00 N_GaugeMainPattern_00
PaLargeDungeonMap =s =s RootPane - P_BG_00
PaMessageBtn ?k =k RootPane x B_Hit_00
PaRecipeCardList =s =s RootPane - P_BG_00
PauseMenuOverlay =k vk - - RootPane
PauseMenuOverlay =s vk RootPane y P_FooterBase_00 S_DecoScissor_00
PauseMenuOverlay <k vk S_DecoScissor_00 xy P_DecoL_00
PauseMenuOverlay >k vk S_DecoScissor_00 xy P_DecoR_00
PlayerStatus3D Lk =k RootPane xy N_ExtraStaminaTarget_01
PlayerStatus =k ^k - - RootPane
PlayerStatus Lk ^k RootPane xy N_HeartGaugeTargetLT_00 N_DevilDemoTargetLT_00 N_DevilDemoTargetC_00
PlayerStatus Lk ^k RootPane xy Pa_CompanionLife_00
PlayerStatus Lk ^k RootPane - N_HeartPos_00
Pointer =k =k RootPane - N_Arrow_00 N_WeaponThrow_00 N_App_00
Pouch =k ^k - - RootPane
Pouch =k =k RootPane x N_Info_00
Pouch =k =k RootPane x Pa_ExtraStamina_00
ShopMenu =k ^k - - RootPane
ShopMenu =s ^s RootPane - N_BG_00
ShopMenu =k =k RootPane y A_AlignGuide_00
StaffRoll =s =s RootPane - N_BG_00
SystemActionGuide =k ^k - - RootPane
SystemActionGuide =s =s RootPane - N_SystemBG_00
SystemActionGuide =s ^k RootPane y N_Header_00
SystemActionGuide <k ^k N_Header_00 xy P_DecoL_01
SystemActionGuide >k ^k N_Header_00 xy P_DecoL_02
SystemActionGuide =k ^k N_Header_00 y A_Title_00
SystemLoadList =k ^k - - RootPane
SystemLoadList =s =s RootPane - N_SystemBG_00
SystemLoadList =k =k RootPane xy Pa_Guide_00
SystemLoadList =s ^k RootPane y N_Header_00
SystemLoadList <k ^k N_Header_00 xy P_DecoL_00
SystemLoadList >k ^k N_Header_00 xy P_DecoR_00
SystemLoadList =k ^k N_Header_00 y A_Title_00
SystemOption =k ^k - - RootPane
SystemOption =s =s RootPane - N_SystemBG_00
SystemOption =k =k RootPane xy A_Guide_00
SystemOption =s ^k RootPane y N_Header_00
SystemOption <k ^k N_Header_00 xy P_DecoL_00
SystemOption >k ^k N_Header_00 xy P_DecoR_00
SystemOption =k ^k N_Header_00 y A_Title_00
SystemSaveLoad =k ^k - - RootPane
SystemSaveLoad =s =s RootPane - N_SystemBG_00
SystemSaveLoad =s ^k RootPane y N_Header_00
SystemSaveLoad <k ^k N_Header_00 xy P_DecoL_00
SystemSaveLoad >k ^k N_Header_00 xy P_DecoR_00
SystemSaveLoad =k ^k N_Header_00 y A_Title_00
AppPictureBook,Challenge,MiniGameTimer =k ^k - - RootPane
CtrlGuide,DoCommand,HorseGauge,MessageDialog,Time,TreasureFullShortCut =k vk - - RootPane
EnvironmentInfo Rk vk - - RootPane
EventSkip,InstantTipsAppMenu Rk =k - - RootPane
InstantTipsWithPict,InstantTips,NumDisplaySecond,NumDisplay,PickUpWin Rk ^k - - RootPane
SaveLoadIcon Lk vk - - RootPane
'''
WIDE = (3840, 1080), (3440, 1440), (2560, 1080)
TALL = (1280, 800), (1600, 1200), (1440, 1440)
CAPS = None, 21 / 9, 16 / 9
FIELDS = 'x', 'y', 'scale_x', 'scale_y', 'w', 'h'
OFFSETS = 44, 48, 68, 72, 76, 80
CUTS = [f'N_Cut_0{i}' for i in range(4)]
MAP = 'N_Cut_00', 'N_Capture_00', 'Black8_01', 'P_MapCapture_00', 'N_Cut_01', 'N_Cut_02', 'N_IconArea_00'
MOVE_X, MOVE_Y, WIDTH, HEIGHT = 0, 1, 8, 9          # what a curve of an animation moves; of a picture, 3 and 4 are its size


def rules():
    for line in LANDS.split('\n')[1:-1]:
        layouts, wide, tall, parent, off, *panes = line.split()
        for layout, pane in itertools.product(layouts.split(','), panes):
            yield layout if layout[-3:] == '_01' else layout + '_00', pane, wide, tall, parent, off


# ---- an archive ----

def section(tag, body):
    return tag + struct.pack('<I', 8 + len(body)) + body


def file(magic, sections):
    return struct.pack('<4s2xH8xH2x', magic, 20, len(sections)) + b''.join(sections)


def pane_section(name, x=0, y=0, w=640, h=400):
    body = bytearray(76)
    struct.pack_into('24s', body, 4, name.encode())
    for at, value in zip(OFFSETS, (x, y, 1, 1, w, h)):
        struct.pack_into('<f', body, at - 8, value)
    return section(b'pan1', bytes(body))


def layout_file(panes):
    """panes: {name: (parent, places)}"""
    def under(parent):
        for name, (above, places) in panes.items():
            if above == parent:
                yield pane_section(name, **places)
                if below := list(under(name)):
                    yield from (section(b'pas1', b''), *below, section(b'pae1', b''))
    # A second pane with the name of an earlier one counts for nothing
    return file(b'FLYT', [*under('-'), *(pane_section(name) for name in panes if name == 'P_BG_00')])


def with_offsets(head, count_at, parts):
    """A block that starts with where each of its parts is."""
    head, at = bytearray(head), len(head) + 4 * len(parts)
    struct.pack_into('B' if count_at[1] == 1 else '<H', head, count_at[0], len(parts))
    for part in parts:
        head += struct.pack('<I', at)
        at += len(part)
    return bytes(head) + b''.join(parts)


def animation_file(panes, kind=2):
    """panes: {name: {(tag, what it moves): [(time, value, slope), ...]}}"""
    entries = []
    for name, curves in panes.items():
        tags = [with_offsets(tag + bytes(4), (4, 1), [struct.pack('<4BHxxI', 0, target, kind, 0, len(keys), 12)
                             + b''.join(struct.pack('<3f', *key) for key in keys)])
                for (tag, target), keys in curves.items()]
        entries.append(with_offsets(struct.pack('28s4x', name.encode()), (28, 1), tags))
    # The offsets count from the start of the section, 8 bytes before its body
    body = with_offsets(struct.pack('<4sI6xHI', b'pai1', 0, 0, 20), (14, 2), entries)
    return file(b'FLAN', [body[:4] + struct.pack('<I', len(body)) + body[8:]])


def animations():
    line = lambda a, b, slope=0: [(0, a, slope), (1, b, 0)]
    minimap = {}
    for pane in dict.fromkeys((*CUTS, *MAP)):
        curves = minimap[pane] = {}
        if pane in CUTS:
            curves[b'FLPA', MOVE_X], curves[b'FLPA', MOVE_Y] = line(0, 700, 700), line(0, -300, -300)
        if pane in MAP:
            curves[b'FLPA', WIDTH] = line(2250, 250)
        if pane in MAP[:4]:
            curves[b'FLPA', HEIGHT] = line(1080, 250)
    return {'AppMap_00_MiniMap': minimap,
            'PaMapIconDragonTears_00_Zoom': {'P_Geoglyph_00': {(b'FLTS', 3): line(1.5, 2), (b'FLTS', 4): line(1.25, 3)}},
            'LoadingFade_00_BarIn': {'N_Map_00': {(b'FLPA', MOVE_X): line(-210, -230)}},
            'LoadingFade_00_BarOut': {'N_Map_00': {(b'FLPA', MOVE_X): line(-230, -260)}},
            'Location_00_IsDiscovery': {'N_Large_00': {(b'FLPA', MOVE_Y): [(0, 290, 0), (1, 290, 0), (1, 280, 0)]}}}


def archive(change=lambda layouts, moves: None):
    """(contents, {name: (start, end)}). change() may alter the layouts and animations before they are packed."""
    layouts, moves = {f'{name}_00': {'RootPane': ('-', {})} for name in ('EventFade', 'NothingToDo')}, animations()
    for number, (layout, pane, wide, _, parent, off) in enumerate(rules()):
        panes = layouts.setdefault(layout, {})
        if pane != 'RootPane' and parent == 'RootPane':
            panes.setdefault('RootPane', ('-', {}))
        places = {axis: 100 + 37 * number % 300 for axis in off if axis in 'xy'}
        if 'X' in off:
            places['x'] = -960 if wide[0] == '<' else 960
        panes[pane] = parent, places
    for name in ui.FULLSCREEN_LAYOUTS | ui.PROJECTED_MARKER_LAYOUTS.keys():
        layouts.setdefault(name, {}).setdefault('RootPane', ('-', {}))
    for pane, (_, places) in layouts['AppMap_00'].items():
        places.update(w=2250, h=1080)
    loading = layouts['LoadingFade_00']
    loading['N_Map_00'][1]['x'] = -200
    for i, pane in itertools.product('01', ('C_CaptureMap_0', 'P_CaptureMap_0')):
        loading[pane + i][1].update(w=1400, h=1100)
    layouts['CameraSystemWindow_00']['P_Album_00'] = 'N_InOut_00', dict(h=600)
    change(layouts, moves)
    files = {f'blyt/{name}.bflyt': layout_file(panes) for name, panes in layouts.items()}
    files |= {f'anim/{name}.bflan': panes if isinstance(panes, bytes) else animation_file(panes) for name, panes in moves.items()}
    data, spans = bytearray(), {}
    for name, contents in files.items():
        spans[name] = len(data), len(data) + len(contents)
        data += contents
    return data, spans


# ---- what is in an archive ----

class Look:
    """An archive as a screen of this shape shows it, in units of which a 16:9 screen has 1920x1080."""

    def __init__(self, data, spans, stretch_x=1, stretch_y=1):
        self.data, self.spans, self.stretch, self.layouts = data, spans, (stretch_x, stretch_y), {}

    def panes(self, layout):
        """{pane: (parent, {field: value})}; of two with one name, the first."""
        if layout not in self.layouts:
            data, (at, end) = self.data, self.spans[f'blyt/{layout}.bflyt']
            found, above, last = {}, [None], None
            at += struct.unpack_from('<H', data, at + 6)[0]
            while at < end:
                tag, size = struct.unpack_from('<4sI', data, at)
                if tag == b'pas1':
                    above.append(last)
                elif tag == b'pae1':
                    above.pop()
                elif tag in (b'pan1', b'pic1', b'txt1', b'wnd1', b'bnd1', b'prt1', b'ali1', b'scr1'):
                    last = bytes(data[at + 12:at + 36]).split(b'\0')[0].decode()
                    found.setdefault(last, (above[-1], {f: struct.unpack_from('<f', data, at + o)[0] for f, o in zip(FIELDS, OFFSETS)}))
                at += size
            self.layouts[layout] = found
        return self.layouts[layout]

    def at(self, layout, pane, axis):
        """(place, scale, size on the screen) of a pane, x or y."""
        panes = self.panes(layout)
        place, scale, stretch = 0, 1, self.stretch[axis == 'y']
        size = panes[pane][1]['w' if axis == 'x' else 'h']
        while pane:
            pane, own = panes[pane]
            place = own[axis] + own['scale_' + axis] * place
            scale *= own['scale_' + axis]
        return place * stretch, scale * stretch, abs(size * scale * stretch)

    def keys(self, name, pane, tag, target):
        """[(time, value, slope)] of one curve of an animation."""
        data, base = self.data, self.spans[f'anim/{name}.bflan'][0]
        word = lambda at: struct.unpack_from('<I', data, at)[0]
        half = lambda at: struct.unpack_from('<H', data, at)[0]
        base += half(base + 6)
        while data[base:base + 4] != b'pai1':
            base += word(base + 4)
        for i in range(half(base + 14)):
            entry = base + word(base + word(base + 16) + 4 * i)
            if data[entry:entry + 28].split(b'\0')[0].decode() == pane:
                for t in range(data[entry + 28]):
                    part = entry + word(entry + 32 + 4 * t)
                    for g in range(data[part + 4]):
                        curve = part + word(part + 8 + 4 * g)
                        if data[part:part + 4] == tag and data[curve + 1] == target:
                            first = curve + word(curve + 8)
                            return [struct.unpack_from('<3f', data, first + 12 * k) for k in range(half(curve + 4))]
        raise KeyError((name, pane, tag, target))


def adapted(data, spans, width, height, cap=None, skipped=None):
    """(before, after, names of the files that ui.apply says it changed)"""
    after = bytearray(data)
    names = ui.apply(after, spans, width, height, cap, skipped)
    shape = width / height / (16 / 9)
    return Look(data, spans), Look(after, spans, max(shape, 1), max(1 / shape, 1)), names


class Screens(unittest.TestCase):
    def check_places(self, before, after, axis, hud, loose=0.01):
        """All of LANDS. hud: how much further out than on 16:9 the HUD may go."""
        stretch = after.stretch[axis == 'y']
        room = (960 if axis == 'x' else 540) * (stretch - 1)
        out = {'=': 0, '<': -room, '>': room, 'L': -hud, 'R': hud, '^': room, 'v': -room}
        for layout, pane, wide, tall, *_ in rules():
            place, shape = wide if axis == 'x' else tall
            (x0, scale0, size0), (x1, scale1, size1) = (look.at(layout, pane, axis) for look in (before, after))
            with self.subTest(layout=layout, pane=pane, axis=axis, stretch=stretch, hud=hud):
                if place != '?':
                    self.assertAlmostEqual(x1, x0 * stretch if place == '~' else x0 + out[place], delta=loose)
                if shape == 'S':
                    self.assertGreaterEqual(scale1 / scale0, stretch - 1e-4)
                elif shape != '?':
                    self.assertAlmostEqual(scale1 / scale0, stretch if shape == 's' else 1, places=4)
                    if size0:
                        self.assertAlmostEqual(size1 / size0, 1 if shape == 'k' else stretch, places=3)

    def check_wide(self, before, after, room, hud):
        """The panes with a question mark on a wide screen, and the animations."""
        edge = 960 + room
        # Loading screen: the map starts at the left edge, never wider than there are tiles; the panel takes the rest
        shown, width = (after.at('LoadingFade_00', 'P_CaptureMap_00', 'x')[i] for i in (0, 2))
        self.assertLessEqual(shown - width / 2, -edge)
        self.assertLessEqual(width, 1661)
        panel = after.at('LoadingFade_00', 'W_SideBGDeco_00', 'x')
        self.assertAlmostEqual(panel[0], edge, delta=0.01)
        self.assertTrue(50 < shown + width / 2 - (edge - panel[2]) < 400, 'panel and map have to overlap a little')
        self.assertAlmostEqual(panel[1], 1, places=4)
        for pane in 'C_CaptureMap_00', 'C_CaptureMap_01', 'P_CaptureMap_01':
            self.assertAlmostEqual(after.at('LoadingFade_00', pane, 'x')[2], width, delta=0.01)
        self.assertAlmostEqual(after.at('LoadingFade_00', 'Pa_IconPlayer_00', 'x')[0], shown, delta=0.01)
        # Hidden panes that would come into view are put far outside
        for layout, pane in (('ChallengeLog_00', 'C_CaptureUp_00'), ('ChallengeLog_00', 'C_CaptureUp_01'),
                             ('PaCommonBtnTitle_00', 'B_Hit_00'), ('PaCommonBtnTitle_00', 'N_Cursor_00'), ('PaMessageBtn_00', 'B_Hit_00')):
            x, _, size = after.at(layout, pane, 'x')
            self.assertGreater(x - size / 2, edge)

        def keys(*curve):
            return zip(before.keys(*curve), after.keys(*curve), strict=True)
        for pane in CUTS:
            (_, k0), (end, k1) = keys('AppMap_00_MiniMap', pane, b'FLPA', MOVE_X)
            self.assertEqual(k0[:2], (0, 0))
            for value in k0[2], k1[1]:
                self.assertAlmostEqual(value, end[1] + hud, delta=0.01)
            self.assertEqual(k1[2], 0)
        self.check_map(keys, MAP, WIDTH, after.stretch[0])
        moved = after.panes('LoadingFade_00')['N_Map_00'][1]['x'] - before.panes('LoadingFade_00')['N_Map_00'][1]['x']
        for name in 'LoadingFade_00_BarIn', 'LoadingFade_00_BarOut':
            for old, new in keys(name, 'N_Map_00', b'FLPA', MOVE_X):
                self.assertAlmostEqual(new[1], old[1] + moved, delta=0.01)
        for old, new in keys('PaMapIconDragonTears_00_Zoom', 'P_Geoglyph_00', b'FLTS', 3):
            self.assertAlmostEqual(new[1], old[1] * after.stretch[0], places=4)

    def check_map(self, keys, panes, target, stretch):
        """The full map grows with the screen, the small one keeps its size."""
        for pane in panes:
            for old, new in keys('AppMap_00_MiniMap', pane, b'FLPA', target):
                full = old[1] > 1920 or old[1] == 1080 and target == HEIGHT
                self.assertAlmostEqual(new[1], old[1] * (stretch if full else 1), delta=0.01)
                self.assertEqual(new[::2], old[::2])

    def check_tall(self, before, after, room):
        def keys(*curve):
            return zip(before.keys(*curve), after.keys(*curve), strict=True)
        # The text and the buttons of a photo stay as far from its edges as they were
        photo = [look.at('CameraSystemWindow_00', 'P_Album_00', 'y')[2] / 2 for look in (before, after)]
        middle = [look.at('CameraSystemWindow_00', 'N_AlbumCon_00', 'y')[0] for look in (before, after)]
        for pane, side in ('T_TextAlbum_00', 1), ('Pa_BtnL_01', -1), ('Pa_BtnR_01', -1):
            gaps = [look.at('CameraSystemWindow_00', pane, 'y')[0] - m - side * p for look, m, p in zip((before, after), middle, photo)]
            self.assertAlmostEqual(*gaps, delta=0.01)
        # The map's marks are drawn into a picture that is stretched: flat there, right on the screen
        for i, pane in itertools.product('01', ('Pa_Map_0', 'Pa_LargeDungeonMap_0')):
            mark, picture = ([look.at('LoadingFade_00', p, 'y')[1] for look in (before, after)] for p in (pane + i, 'P_CaptureMap_0' + i))
            self.assertAlmostEqual(mark[1] / mark[0] * picture[1] / picture[0], 1, places=4)
        for pane in CUTS:
            (_, k0), (end, k1) = keys('AppMap_00_MiniMap', pane, b'FLPA', MOVE_Y)
            self.assertEqual((*k0[:2], k1[2]), (0, 0, 0))
            for value in k0[2], k1[1]:
                self.assertAlmostEqual(value, end[1] - room, delta=0.01)
        self.check_map(keys, MAP[:4], HEIGHT, after.stretch[1])
        for old, new in keys('Location_00_IsDiscovery', 'N_Large_00', b'FLPA', MOVE_Y):
            self.assertAlmostEqual(new[1], old[1] + room, delta=0.01)
        for old, new in keys('PaMapIconDragonTears_00_Zoom', 'P_Geoglyph_00', b'FLTS', 4):
            self.assertAlmostEqual(new[1], old[1] * after.stretch[1], places=4)

    def check_balloon(self, before, after, axis):
        """The game copies the two panes of a speech balloon without what they hang from."""
        for pane in 'C_CaptureBase_00', 'N_InOut_00':
            old, new = (look.panes('PaBalloonMessage_00')[pane][1] for look in (before, after))
            stretch = after.stretch[axis == 'y']
            self.assertAlmostEqual(new['scale_' + axis] * stretch, old['scale_' + axis], places=4)
            self.assertAlmostEqual(new[axis] * stretch, old[axis], delta=0.01)

    def check_rest(self, before, after, names, axis):
        """The other direction stays as it is, and the files named are those that changed."""
        differs = {name for name, (a, b) in before.spans.items() if before.data[a:b] != after.data[a:b]}
        self.assertEqual(names, sorted(names))
        self.assertLessEqual(differs, set(names))
        other = ('y', 'scale_y', 'h') if axis == 'x' else ('x', 'scale_x', 'w')
        for layout, pane in dict.fromkeys(rule[:2] for rule in rules()):
            if (layout, pane) == ('CameraPointer_00', 'N_InOutScope_00') and axis == 'x':
                continue            # the round view of the scope grows both ways
            old, new = (look.panes(layout)[pane][1] for look in (before, after))
            self.assertEqual([old[f] for f in other], [new[f] for f in other], (layout, pane))

    def check_archive(self, data, spans, loose=0.01):
        for (width, height), cap in itertools.product(WIDE, CAPS):
            aspect = width / height
            capped = cap and cap < aspect * 0.99
            before, after, names = adapted(data, spans, width, height, cap)
            room, hud = (540 * shape - 960 for shape in (aspect, cap if capped else aspect))
            self.check_places(before, after, 'x', hud, loose)
            with self.subTest(width=width, height=height, cap=cap):
                self.check_wide(before, after, room, hud)
                self.check_balloon(before, after, 'x')
                self.check_rest(before, after, names, 'x')
                scope = after.at('CameraPointer_00', 'N_InOutScope_00', 'y')[1] / before.at('CameraPointer_00', 'N_InOutScope_00', 'y')[1]
                self.assertAlmostEqual(scope, after.stretch[0], places=4)
        for width, height in TALL:
            before, after, names = adapted(data, spans, width, height)
            self.check_places(before, after, 'y', 0, loose)
            with self.subTest(width=width, height=height):
                self.check_tall(before, after, 960 * height / width - 540)
                self.check_balloon(before, after, 'y')
                self.check_rest(before, after, names, 'y')

    def test_everything_lands(self):
        self.check_archive(*archive())

    @unittest.skipUnless(os.environ.get('HUD_TEST_ROMFS'), 'HUD_TEST_ROMFS names no game data')
    def test_everything_lands_in_the_game(self):
        game = patches.Game(Path(os.environ['HUD_TEST_ROMFS']))
        (path,) = game.newest(r'UI/LayoutArchive/(Common)\.Product\.(\d+)\.Nin_NX_NVN\.blarc\.zs').values()
        data = game.open(path)
        self.check_archive(data, patches.Sarc(data, path).spans, loose=13)      # some lie a little off the middle of their picture

    def test_other_layouts(self):
        """One without a rule keeps its shape; the ones that cover the screen are left alone."""
        data, spans = archive()
        for size, axis in (((3840, 1080), 'x'), ((1440, 1440), 'y')):
            before, after, names = adapted(data, spans, *size)
            self.assertIn('blyt/NothingToDo_00.bflyt', names)
            self.assertAlmostEqual(after.at('NothingToDo_00', 'RootPane', axis)[1], 1)
            for name in ui.FULLSCREEN_LAYOUTS - {'AppMenuOverlay_00'}:
                self.assertNotIn(f'blyt/{name}.bflyt', names)
                self.assertEqual(before.panes(name), after.panes(name))

    def test_cap_that_does_nothing(self):
        data, spans = archive()
        whole = adapted(data, spans, 3440, 1440)[1].data
        for cap in 3440 / 1440, 3440 / 1440 * 0.995, 32 / 9:
            self.assertEqual(adapted(data, spans, 3440, 1440, cap)[1].data, whole)

    def test_sizes_that_make_no_sense(self):
        data, spans = archive()
        kept = bytes(data)
        for size in ((0, 1080), (3840, 0), (-3840, 1080), (math.inf, 1080), (3840, math.nan), (1920, 1080),
                     (3840, 1080, 1.5), (3840, 1080, math.nan), (3840, 1080, math.inf)):
            with self.subTest(size), self.assertRaises(ValueError):
                ui.apply(data, spans, *size)
            self.assertEqual(data, kept)


def put(layout, pane, **places):
    return lambda layouts, moves: layouts[layout][pane][1].update(places)


def curve(name, pane, key, keys):
    return lambda layouts, moves: moves[name][pane].__setitem__(key, keys)


class ModArchives(unittest.TestCase):
    """What a mod changed in a layout archive stays as the mod has it; in the game's own archive it is an error."""

    # what differs, on which screen, the words about it, the files that stay as they are (None: nothing to say about a mod,
    # nothing would be done to that layout)
    CHANGES = [
        (put('PlayerStatus_00', 'N_HeartPos_00', x=50), 'wide', ['PlayerStatus_00 N_HeartPos_00 x'], []),
        (put('Pouch_00', 'RootPane', y=9), 'tall', ['Pouch_00 RootPane y'], []),
        (lambda l, m: l['GameOver_00'].pop('P_BG_00'), 'both', ['GameOver_00', 'P_BG_00'], []),
        (lambda l, m: l.pop('GameOver_00'), 'both', ['GameOver_00'], []),
        (lambda l, m: l.pop('EventFade_00'), 'both', ['EventFade_00'], None),
        (lambda l, m: l.pop('AttentionLockOn_00'), 'both', ['AttentionLockOn_00'], None),
        (lambda l, m: l['EnemyInfo_00'].pop('Pa_EnemyNotice_00'), 'both', ['EnemyInfo_00', 'Pa_EnemyNotice_00'], ['blyt/EnemyInfo_00.bflyt']),
        (lambda l, m: m.pop('AppMap_00_MiniMap'), 'both', ['AppMap_00_MiniMap'], 'anim'),
        (lambda l, m: m.pop('PaMapIconDragonTears_00_Zoom'), 'both', ['PaMapIconDragonTears_00_Zoom'], 'anim'),
        (lambda l, m: m.pop('LoadingFade_00_BarOut'), 'wide', ['LoadingFade_00_BarOut'], 'anim'),
        (lambda l, m: m.pop('Location_00_IsDiscovery'), 'tall', ['Location_00_IsDiscovery'], 'anim'),
        (curve('AppMap_00_MiniMap', 'N_Cut_03', (b'FLPA', MOVE_X), [(0, 0, 9), (1, 700, 0)]), 'wide', ['N_Cut_03'], 'anim'),
        (curve('AppMap_00_MiniMap', 'N_Cut_01', (b'FLPA', MOVE_Y), [(0, 0, -300), (.5, 1, 0), (1, -300, 0)]), 'tall', ['N_Cut_01'], 'anim'),
        (curve('AppMap_00_MiniMap', 'N_IconArea_00', (b'FLPA', WIDTH), [(0, 900, 0)]), 'wide', ['AppMap_00_MiniMap'], 'anim'),
        (curve('AppMap_00_MiniMap', 'Black8_01', (b'FLPA', HEIGHT), [(0, 900, 0)]), 'tall', ['AppMap_00_MiniMap'], 'anim'),
        (curve('LoadingFade_00_BarIn', 'N_Map_00', (b'FLPA', MOVE_X), [(0, 1, 0)]), 'wide', ['LoadingFade_00_BarIn'], 'anim'),
        (lambda l, m: m.update(AppMap_00_MiniMap=animation_file(m['AppMap_00_MiniMap'], kind=1)), 'both', ['N_Cut_00'], 'anim'),
        (lambda l, m: m.update(AppMap_00_MiniMap=layout_file({})), 'both', ['BFLAN'], 'anim'),
    ]

    def test_changed_parts_stay(self):
        plain = {size: adapted(*archive(), *size) for size in ((3440, 1440), (1280, 800))}
        for number, (change, where, words, left) in enumerate(self.CHANGES):
            for size in plain:
                if where == ('tall' if size[0] == 3440 else 'wide'):
                    continue
                with self.subTest(number=number, size=size):
                    data, spans = archive(change)
                    with self.assertRaises(SystemExit) as stop:
                        adapted(data, spans, *size)
                    self.assertIn(words[0], str(stop.exception))
                    skipped = []
                    before, after, names = adapted(data, spans, *size, None, skipped)
                    self.assertEqual(any(all(word in line for word in words) for line in skipped), left is not None, skipped)
                    for name, (a, b) in spans.items():
                        if name in (left or ()) or name.startswith('anim') and left == 'anim':
                            self.assertEqual(before.data[a:b], after.data[a:b], name)
                            self.assertNotIn(name, names)
                    # Everything of which the mod changed nothing comes out as for the game
                    whole, (was, now, _) = Look(*archive()), plain[size]
                    for name in spans:
                        a, b = spans[name]
                        c, d = now.spans[name]
                        if name.startswith('blyt') and before.data[a:b] == whole.data[c:d]:
                            self.assertEqual(after.data[a:b], now.data[c:d], name)

    def test_a_changed_scale(self):
        """The builder has no scales, so the mod's is written into the finished archive."""
        for layout, pane, others in (('AttentionLockOn_00', 'N_Offset_00', ['RootPane']), ('Challenge_00', 'RootPane', []),
                                     ('GameOver_00', 'P_BG_00', [])):
            data, spans = archive()
            start, _ = spans[f'blyt/{layout}.bflyt']
            struct.pack_into('<2f', data, data.index(pane.encode(), start) - 12 + 68, 2, 2)
            for size in (3440, 1440), (1280, 800):
                with self.subTest(layout=layout, size=size):
                    with self.assertRaises(SystemExit):
                        adapted(data, spans, *size)
                    skipped = []
                    _, after, _ = adapted(data, spans, *size, None, skipped)
                    self.assertIn(f'{layout} {pane} scale', ' '.join(skipped))
                    self.assertEqual(after.panes(layout)[pane][1]['scale_x'], 2)
                    self.assertEqual(after.panes(layout)[pane][1]['scale_y'], 2)
                    for other in others:
                        self.assertEqual(after.panes(layout)[other][1]['scale_x'], 1)

    def test_unchanged_mod_archive(self):
        data, spans = archive()
        for size in (3440, 1440), (1280, 800):
            skipped = []
            self.assertEqual(adapted(data, spans, *size, None, skipped)[1].data, adapted(data, spans, *size)[1].data)
            self.assertEqual(skipped, [])


class Generator(unittest.TestCase):
    def test_refuses_before_it_writes(self):
        with tempfile.TemporaryDirectory() as folder:
            folder = Path(folder)

            def run(options):
                return options, subprocess.run([sys.executable, str(TOOLS / 'make_romfs_patches.py'), '--out', str(folder / 'made'), *options],
                                               capture_output=True, text=True)
            for options, done in map(run, (
                    ['--aspect', 'wide'], ['--aspect', '0x1440'], ['--aspect', '3440x'], ['--aspect', '2560x1440'], ['--hud', '21:9'],
                    ['--aspect', '1280x800', '--hud', '16:9'], ['--aspect', '3440x1440', '--hud', '4:3'],
                    ['--archive', str(folder / 'missing')])):
                with self.subTest(options):
                    self.assertEqual((done.returncode, done.stdout), (2, ''))
                    self.assertIn(f'error: argument {options[-2]}' if '4:3' in options else 'error: --', done.stderr)
                    self.assertNotIn('Traceback', done.stderr)
                    self.assertEqual(list(folder.iterdir()), [])

    def test_names_of_the_folders(self):
        """The game looks for these (runtime/romfs.c)."""
        for options, name in {
                '': 'romfs-patches', '--aspect 3840x1080': 'romfs-patches-3840x1080', '--aspect 03840X1080': 'romfs-patches-3840x1080',
                '--prompts pc': 'romfs-patches-pc', '--xbox-prompts --aspect 1280x800': 'romfs-patches-xbox-1280x800',
                '--aspect 3840x1080 --hud full': 'romfs-patches-3840x1080',
                '--aspect 3840x1080 --hud 21:9': 'romfs-patches-3840x1080-hud21x9',
                '--prompts xbox-label --aspect 3440x1440 --hud 16:9': 'romfs-patches-xbox-label-3440x1440-hud16x9'}.items():
            with self.subTest(options):
                self.assertEqual(patches.arguments(options.split()).out.name, name)
                self.assertEqual(patches.arguments([*options.split(), '--out', 'mine']).out, Path('mine'))

    def test_a_file_that_changed_since(self):
        with tempfile.TemporaryDirectory() as folder:
            work, out = Path(folder, 'work'), Path(folder, 'out')
            work.mkdir()
            (work / 'a.zs').write_bytes(b'new')
            for sizes in {'a.zs': 4}, {'a.zs': 3, 'b.zs': 1}:
                with self.assertRaises(SystemExit):
                    patches.put(work, out, sizes, False)
                self.assertFalse(out.exists())

    def test_a_folder_that_is_held(self):
        """A virus scanner that reads a new file keeps Windows from renaming its folder for a moment."""
        rename = Path.rename
        for refusals in 2, 99:
            with self.subTest(refusals), tempfile.TemporaryDirectory() as folder:
                work, out = Path(folder, 'work'), Path(folder, 'out')
                work.mkdir()
                (work / 'a.zs').write_bytes(b'new')
                answers = iter([PermissionError(5, 'held')] * refusals)

                def held(path, target):
                    for refusal in answers:
                        raise refusal
                    return rename(path, target)
                with mock.patch.object(Path, 'rename', held), mock.patch.object(patches.time, 'sleep') as slept:
                    if refusals == 2:
                        self.assertTrue(patches.put(work, out, {'a.zs': 3}, False))
                        self.assertEqual(slept.call_count, 2)
                        self.assertEqual((out / 'a.zs').read_bytes(), b'new')
                        self.assertFalse(work.exists())
                    else:
                        with self.assertRaises(PermissionError):
                            patches.put(work, out, {'a.zs': 3}, False)
                        self.assertLess(slept.call_count, 20)


if __name__ == '__main__':
    unittest.main()
