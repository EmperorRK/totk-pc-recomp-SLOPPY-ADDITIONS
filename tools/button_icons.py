"""Clean-room Xbox, PlayStation, and PC button prompt generator for Tears of the Kingdom.

Called by ``tools/make_romfs_patches.py --prompts`` to rebuild the game's
private-use prompt font (``scft/External.bfotf`` inside ``Font/Font*.bfarc.zs``),
paint matching single-mip R8_UNORM HUD button guide icons inside
``timg/__Combined.bntx``, and update the matching ``ResourceSizeTable`` entries.

All outlines are generated procedurally on the player's machine using letter
contours extracted from the game's own text fonts; no game assets ship here.
"""
from __future__ import annotations

import io
import math
import re
import struct
import zlib

from fontTools.pens.basePen import BasePen
from fontTools.pens.boundsPen import BoundsPen
from fontTools.pens.recordingPen import RecordingPen
from fontTools.pens.reverseContourPen import ReverseContourPen
from fontTools.pens.t2CharStringPen import T2CharStringPen
from fontTools.pens.transformPen import TransformPen
from fontTools.ttLib import TTFont

FONT = 'scft/External.bfotf'
TEXT_ARCHIVE = 'Font/Font.Nin_NX_NVN.bfarc.zs'
TEXT_FONTS = (
    'scft/ninP_RodinNTLG-B_DH_003_subset.bfotf',
    'scft/nintendo_NTLG-DB_DH_002.bfotf',
)
HUD_TEXTURES = {'Nt_KeyTexL_00': 0xE044, 'Nt_KeyTexZL_00': 0xE046}

# Vertical span of prompt icons inside TotK's 1000-unit em space.
GLYPH_BOTTOM = 20.0
GLYPH_TOP = 585.0
GLYPH_CY = (GLYPH_BOTTOM + GLYPH_TOP) * 0.5
GLYPH_RADIUS = (GLYPH_TOP - GLYPH_BOTTOM) * 0.5
CIRCLE_KAPPA = 4.0 * (math.sqrt(2.0) - 1.0) / 3.0

R8_UNORM = 0x201
HUD_PAD_PX = 4
RASTER_SS = 4

# PlayStation face-button shapes for Nintendo vs Xbox physical button positions.
PS_FACE = {
    'nintendo': {'A': '○', 'B': '×', 'X': '△', 'Y': '□'},
    'xbox': {'A': '×', 'B': '○', 'X': '□', 'Y': '△'},
    'western': {'A': '×', 'B': '○', 'X': '△', 'Y': '□'},
}
PS_HUD_TEXTURES = {
    'Nt_KeyTexA_00': 0xE040,
    'Nt_KeyTexB_00': 0xE041,
    'Nt_KeyTexX_00': 0xE042,
    'Nt_KeyTexY_00': 0xE043,
    'Nt_KeyTexL_00': 0xE044,
    'Nt_KeyTexZL_00': 0xE046,
}

# Default PC keyboard/mouse bindings (mirrors runtime/input_map.c defaults).
PC_BINDS = {
    'A': 'e', 'B': 'lshift', 'X': 'space', 'Y': 'mouse_l',
    'L': 'q', 'R': 'r', 'ZL': 'mouse_r', 'ZR': 'f',
    'PLUS': 'tab', 'MINUS': 'm',
    'LEFT': '1', 'UP': '2', 'RIGHT': '3', 'DOWN': '4',
    'LCLICK': 'lctrl', 'RCLICK': 'c',
    'LSTICK_UP': 'w', 'LSTICK_LEFT': 'a', 'LSTICK_DOWN': 's', 'LSTICK_RIGHT': 'd',
    'SHAKE': 'g',
}
PC_LABELS = {
    'lshift': 'SHIFT', 'rshift': 'SHIFT', 'lctrl': 'CTRL', 'rctrl': 'CTRL',
    'lalt': 'ALT', 'tab': 'TAB', 'enter': 'ENT', 'backspace': 'BKSP',
    'capslock': 'CAPS', 'insert': 'INS', 'delete': 'DEL', 'home': 'HOME',
    'end': 'END', 'pageup': 'PGUP', 'pagedown': 'PGDN',
    'up': '↑', 'down': '↓', 'left': '←', 'right': '→',
    'num_add': '+', 'num_sub': '-', 'num_mul': '*', 'num_div': '/', 'num_decimal': '.',
    'minus': '-', 'equals': '=', 'lbracket': '[', 'rbracket': ']',
    'semicolon': ';', 'apostrophe': "'", 'comma': ',', 'period': '.',
    'slash': '/', 'backslash': '\\', 'grave': '`',
    'mouse_x1': 'M4', 'mouse_x2': 'M5',
}
PC_LETTER_LABELS = {
    'lshift': '↑', 'rshift': '↑', 'space': '▬',
    'mouse_l': 'L', 'mouse_r': 'R', 'mouse_m': 'M',
    'lctrl': 'C', 'rctrl': 'C', 'tab': 'T',
}
PC_HUD_TEXTURES = {
    'Nt_KeyTexA_00': 0xE040,
    'Nt_KeyTexB_00': 0xE041,
    'Nt_KeyTexX_00': 0xE042,
    'Nt_KeyTexY_00': 0xE043,
    'Nt_KeyTexL_00': 0xE044,
    'Nt_KeyTexZL_00': 0xE046,
    'Nt_KeyTexLSt_00': 0xE052,
    'Nt_KeyTexLSt_01': 0xE05E,
}
PC_MOUSE = ('mouse_l', 'mouse_r', 'mouse_m')
PC_TEXT_KEYS = {'Y': 't'}


# ---- BFOTF container codec (8-byte header + cyclic 4-byte XOR over size + CFF OTF) ----

def _xor4(payload: bytes, key4: bytes) -> bytes:
    if len(key4) != 4:
        raise ValueError('BFOTF XOR key must be 4 bytes')
    n = len(payload)
    repeated = (key4 * ((n + 3) // 4))[:n]
    return (int.from_bytes(payload, 'little') ^ int.from_bytes(repeated, 'little')).to_bytes(n, 'little')


def bfotf_decode(blob: bytes) -> tuple[bytes, bytes]:
    """Decode a ``.bfotf`` blob into ``(otf_bytes, key4)``."""
    if len(blob) < 12:
        raise ValueError('BFOTF blob too short')
    expected_len = struct.pack('>I', len(blob) - 8)
    key = _xor4(blob[4:8], expected_len)
    otf = _xor4(blob[8:], key)
    if otf[:4] != b'OTTO':
        raise AssertionError('not a CFF OpenType font')
    return otf, key


def bfotf_encode(otf: bytes, key: bytes, original_header: bytes) -> bytes:
    """Re-encode a CFF OpenType font into ``.bfotf`` using ``original_header[:4]`` and ``key``."""
    if len(otf) % 4 != 0:
        raise AssertionError(f'OTF length {len(otf)} is not 4-byte aligned')
    return original_header[:4] + _xor4(struct.pack('>I', len(otf)) + otf, key)


# ---- Game text-font letter extractor ----

class FontCutouts:
    """Extracts vector letter contours from TotK text fonts and replays them as reversed holes."""

    def __init__(self, fonts: list[TTFont]):
        self._fonts = fonts

    def outline(self, ch: str):
        code = ord(ch)
        for font in self._fonts:
            cmap = font.getBestCmap()
            if code in cmap:
                gset = font.getGlyphSet()
                glyph = gset[cmap[code]]
                rec = RecordingPen()
                glyph.draw(rec)
                bounds = BoundsPen(gset)
                glyph.draw(bounds)
                return rec, bounds.bounds, font['head'].unitsPerEm, glyph.width
        raise KeyError(f'character {ch!r} absent from game text fonts')

    def cut_text(self, pen, text: str, cx: float, cy: float, max_h: float, max_w: float) -> None:
        items = []
        cursor_x = 0.0
        min_x = min_y = float('inf')
        max_x = max_y = float('-inf')
        for ch in text:
            rec, box, upm, adv = self.outline(ch)
            norm = 1000.0 / upm
            items.append((rec, norm, cursor_x))
            min_x = min(min_x, cursor_x + box[0] * norm)
            min_y = min(min_y, box[1] * norm)
            max_x = max(max_x, cursor_x + box[2] * norm)
            max_y = max(max_y, box[3] * norm)
            cursor_x += adv * norm * 0.95
        tw, th = max_x - min_x, max_y - min_y
        scale = min(max_h / th, max_w / tw)
        tx = cx - (min_x + tw * 0.5) * scale
        ty = cy - (min_y + th * 0.5) * scale
        rev = ReverseContourPen(pen)
        for rec, norm, off_x in items:
            rec.replay(TransformPen(rev, (scale * norm, 0, 0, scale * norm, tx + off_x * scale, ty)))


def text_glyphs(blobs) -> FontCutouts:
    """Build a ``FontCutouts`` reader over an iterable of ``.bfotf`` byte blobs."""
    return FontCutouts([TTFont(io.BytesIO(bfotf_decode(b)[0])) for b in blobs])


# ---- Procedural vector primitives (CCW outer contours, CW holes) ----

def _draw_circle(pen, cx: float, cy: float, radius: float) -> None:
    c = CIRCLE_KAPPA * radius
    pen.moveTo((cx + radius, cy))
    pen.curveTo((cx + radius, cy + c), (cx + c, cy + radius), (cx, cy + radius))
    pen.curveTo((cx - c, cy + radius), (cx - radius, cy + c), (cx - radius, cy))
    pen.curveTo((cx - radius, cy - c), (cx - c, cy - radius), (cx, cy - radius))
    pen.curveTo((cx + c, cy - radius), (cx + radius, cy - c), (cx + radius, cy))
    pen.closePath()


def _draw_round_rect(pen, x0: float, y0: float, x1: float, y1: float, rb: float, rt: float | None = None) -> None:
    if rt is None:
        rt = rb
    cb, ct = CIRCLE_KAPPA * rb, CIRCLE_KAPPA * rt
    pen.moveTo((x0 + rb, y0))
    pen.lineTo((x1 - rb, y0))
    pen.curveTo((x1 - rb + cb, y0), (x1, y0 + rb - cb), (x1, y0 + rb))
    pen.lineTo((x1, y1 - rt))
    pen.curveTo((x1, y1 - rt + ct), (x1 - rt + ct, y1), (x1 - rt, y1))
    pen.lineTo((x0 + rt, y1))
    pen.curveTo((x0 + rt - ct, y1), (x0, y1 - rt + ct), (x0, y1 - rt))
    pen.lineTo((x0, y0 + rb))
    pen.curveTo((x0, y0 + rb - cb), (x0 + rb - cb, y0), (x0 + rb, y0))
    pen.closePath()


def _draw_poly(pen, pts: list[tuple[float, float]]) -> None:
    pen.moveTo(pts[0])
    for pt in pts[1:]:
        pen.lineTo(pt)
    pen.closePath()


def _shoulder_badge(cutouts: FontCutouts, text: str, advance: int = 820):
    def draw(pen) -> None:
        _draw_round_rect(pen, 40.0, GLYPH_BOTTOM + 72.0, advance - 40.0, GLYPH_TOP - 72.0, 68.0, 148.0)
        cutouts.cut_text(pen, text, advance * 0.5, GLYPH_CY, 228.0, advance - 200.0)
    return advance, draw


def _trigger_badge(cutouts: FontCutouts, text: str, advance: int = 760):
    def draw(pen) -> None:
        _draw_round_rect(pen, 62.0, GLYPH_BOTTOM, advance - 62.0, GLYPH_TOP, 60.0, 224.0)
        cutouts.cut_text(pen, text, advance * 0.5, GLYPH_CY - 18.0, 228.0, advance - 220.0)
    return advance, draw


def _hamburger_badge(advance: int = 640):
    def draw(pen) -> None:
        cx = advance * 0.5
        _draw_circle(pen, cx, GLYPH_CY, GLYPH_RADIUS)
        hole = ReverseContourPen(pen)
        for dy in (-112.0, 0.0, 112.0):
            _draw_round_rect(hole, cx - 148.0, GLYPH_CY + dy - 36.0, cx + 148.0, GLYPH_CY + dy + 36.0, 36.0)
    return advance, draw


def _view_badge(advance: int = 640):
    def draw(pen) -> None:
        cx = advance * 0.5
        _draw_circle(pen, cx, GLYPH_CY, GLYPH_RADIUS)
        hole = ReverseContourPen(pen)
        box = 148.0
        _draw_round_rect(hole, cx - box - 14.0, GLYPH_CY + 14.0, cx - 14.0, GLYPH_CY + box + 14.0, 16.0)
        _draw_round_rect(hole, cx + 14.0, GLYPH_CY - box - 14.0, cx + box + 14.0, GLYPH_CY - 14.0, 16.0)
    return advance, draw


def _share_badge(advance: int = 640):
    def draw(pen) -> None:
        cx = advance * 0.5
        _draw_circle(pen, cx, GLYPH_CY, GLYPH_RADIUS)
        hole = ReverseContourPen(pen)
        _draw_round_rect(hole, cx - 146.0, GLYPH_CY - 146.0, cx + 56.0, GLYPH_CY + 40.0, 20.0)
        _draw_poly(hole, [(cx - 16.0, GLYPH_CY + 10.0), (cx + 16.0, GLYPH_CY + 10.0),
                          (cx + 16.0, GLYPH_CY + 136.0), (cx - 16.0, GLYPH_CY + 136.0)])
        _draw_poly(hole, [(cx, GLYPH_CY + 204.0), (cx + 72.0, GLYPH_CY + 120.0), (cx - 72.0, GLYPH_CY + 120.0)])
    return advance, draw


def _dpad_badge(*active_dirs: str, advance: int = 640):
    def draw(pen) -> None:
        cx = advance * 0.5
        r = GLYPH_RADIUS
        arm = r * 0.40
        _draw_poly(pen, [
            (cx + r, GLYPH_CY - arm), (cx + r, GLYPH_CY + arm),
            (cx + arm, GLYPH_CY + arm), (cx + arm, GLYPH_CY + r),
            (cx - arm, GLYPH_CY + r), (cx - arm, GLYPH_CY + arm),
            (cx - r, GLYPH_CY + arm), (cx - r, GLYPH_CY - arm),
            (cx - arm, GLYPH_CY - arm), (cx - arm, GLYPH_CY - r),
            (cx + arm, GLYPH_CY - r), (cx + arm, GLYPH_CY - arm),
        ])
        mid = (r + arm) * 0.5
        hw = arm * 0.72
        hh = arm * 0.40
        # Clockwise triangles cut arrowheads out of the cross arms.
        arrows = {
            'up': [(cx - hw, GLYPH_CY + mid - hh), (cx, GLYPH_CY + mid + hh), (cx + hw, GLYPH_CY + mid - hh)],
            'down': [(cx + hw, GLYPH_CY - mid + hh), (cx, GLYPH_CY - mid - hh), (cx - hw, GLYPH_CY - mid + hh)],
            'left': [(cx - mid + hh, GLYPH_CY - hw), (cx - mid - hh, GLYPH_CY), (cx - mid + hh, GLYPH_CY + hw)],
            'right': [(cx + mid - hh, GLYPH_CY + hw), (cx + mid + hh, GLYPH_CY), (cx + mid - hh, GLYPH_CY - hw)],
        }
        for d in active_dirs:
            _draw_poly(pen, arrows[d])
    return advance, draw


def _ps_symbol_draw(symbol: str, advance: int):
    cx, cy = advance * 0.5, GLYPH_CY
    if symbol == '○':
        def draw(pen) -> None:
            _draw_circle(pen, cx, cy, GLYPH_RADIUS)
            _draw_circle(ReverseContourPen(pen), cx, cy, GLYPH_RADIUS * 0.80)
        return draw
    if symbol == '×':
        def draw(pen) -> None:
            arm, t = 268.0, 56.0
            _draw_poly(pen, [
                (cx - arm, cy - arm + t), (cx - arm + t, cy - arm),
                (cx, cy - t), (cx + arm - t, cy - arm),
                (cx + arm, cy - arm + t), (cx + t, cy),
                (cx + arm, cy + arm - t), (cx + arm - t, cy + arm),
                (cx, cy + t), (cx - arm + t, cy + arm),
                (cx - arm, cy + arm - t), (cx - t, cy),
            ])
        return draw
    if symbol == '△':
        def draw(pen) -> None:
            _draw_poly(pen, [(cx - 276.0, cy - 266.0), (cx + 276.0, cy - 266.0), (cx, cy + 266.0)])
            _draw_poly(ReverseContourPen(pen), [(cx - 212.0, cy - 202.0), (cx + 212.0, cy - 202.0), (cx, cy + 202.0)])
        return draw
    if symbol == '□':
        def draw(pen) -> None:
            o, i = 268.0, 214.0
            _draw_poly(pen, [(cx - o, cy - o), (cx + o, cy - o), (cx + o, cy + o), (cx - o, cy + o)])
            _draw_poly(ReverseContourPen(pen), [(cx - i, cy - i), (cx + i, cy - i), (cx + i, cy + i), (cx - i, cy + i)])
        return draw
    raise ValueError(f'unsupported PlayStation face shape {symbol!r}')


# ---- Public icon tables ----

def xbox_icons(g: FontCutouts) -> dict[int, tuple[int, object]]:
    """Build Xbox shoulder, trigger, Menu/View, and D-pad glyph recipes."""
    return {
        0xE044: _shoulder_badge(g, 'LB'),
        0xE045: _shoulder_badge(g, 'RB'),
        0xE046: _trigger_badge(g, 'LT'),
        0xE047: _trigger_badge(g, 'RT'),
        0xE04B: _hamburger_badge(),
        0xE04C: _view_badge(),
        0xE049: _dpad_badge('up', 'down', 'left', 'right'),
        0xE060: _dpad_badge('up'),
        0xE061: _dpad_badge('down'),
        0xE062: _dpad_badge('left'),
        0xE063: _dpad_badge('right'),
        0xE064: _dpad_badge('up', 'down'),
        0xE065: _dpad_badge('left', 'right'),
    }


def playstation_icons(g: FontCutouts, adv: dict[int, int], layout: str = 'nintendo') -> dict[int, tuple[int, object]]:
    """Build PlayStation face-shape, L1/R1/L2/R2, Options/Share, and D-pad glyph recipes."""
    face = PS_FACE[layout]
    out: dict[int, tuple[int, object]] = {
        cp: (adv[cp], _ps_symbol_draw(face[btn], adv[cp]))
        for btn, cp in (('A', 0xE040), ('B', 0xE041), ('X', 0xE042), ('Y', 0xE043))
    }
    out.update({
        0xE044: _shoulder_badge(g, 'L1', adv[0xE044]),
        0xE045: _shoulder_badge(g, 'R1', adv[0xE045]),
        0xE046: _trigger_badge(g, 'L2', adv[0xE046]),
        0xE047: _trigger_badge(g, 'R2', adv[0xE047]),
        0xE04B: _hamburger_badge(adv[0xE04B]),
        0xE04C: _share_badge(adv[0xE04C]),
        0xE049: _dpad_badge('up', 'down', 'left', 'right', advance=adv[0xE049]),
        0xE060: _dpad_badge('up', advance=adv[0xE060]),
        0xE061: _dpad_badge('down', advance=adv[0xE061]),
        0xE062: _dpad_badge('left', advance=adv[0xE062]),
        0xE063: _dpad_badge('right', advance=adv[0xE063]),
        0xE064: _dpad_badge('up', 'down', advance=adv[0xE064]),
        0xE065: _dpad_badge('left', 'right', advance=adv[0xE065]),
    })
    return out


def _ini_keys(ini_text: str) -> dict[str, list[str]]:
    """The keyboard and mouse keys each ``bind_`` line of a settings file names, by button.

    The last line of a button that says anything counts.
    """
    found: dict[str, list[str]] = {}
    for line in ini_text.lstrip('\ufeff').splitlines():
        setting, _, value = line.partition('=')
        button = setting.strip().upper().removeprefix('TOTK_')
        value = value.strip()
        if value[:1] == value[-1:] == '"' and len(value) > 1:
            value = value[1:-1]
        if not button.startswith('BIND_') or not value:
            continue
        inputs = [part.strip().lower() for part in value.split(',')]
        keys = [part.removeprefix('key:').strip() for part in inputs if part.startswith('key:')]
        found[button.removeprefix('BIND_')] = [key for key in keys if key not in ('', 'default')]
    return found


def pc_binds(ini_text: str | None = None, text: bool = False) -> dict[str, str]:
    """The one key to show for each button: the player's first, else the usual one.

    ``text`` asks for the prompts inside sentences. There a button of PC_TEXT_KEYS shows a
    keyboard key when it has one, also if a mouse button comes first.
    """
    typed = PC_TEXT_KEYS if text else {}
    shown = {**PC_BINDS, **typed}
    for button, keys in _ini_keys(ini_text or '').items():
        if button in typed:
            keys = sorted(keys, key=lambda name: name.startswith('mouse_'))
        if button in shown and keys:
            shown[button] = keys[0]
    return shown


def font_advances(blob: bytes) -> dict[int, int]:
    """Return ``{code_point: advance_width}`` for a ``.bfotf`` font blob."""
    tt = TTFont(io.BytesIO(bfotf_decode(blob)[0]))
    hmtx = tt['hmtx']
    return {cp: hmtx[name][0] for cp, name in tt.getBestCmap().items()}


def _cap_text(key: str) -> str:
    """What is printed on the cap of ``key``."""
    return PC_LABELS.get(key) or key.upper()


def pc_letter(key: str) -> str:
    """The one character that stands for ``key`` inside the action-prompt diamond."""
    return PC_LETTER_LABELS.get(key) or _cap_text(key)[0]


def _space_picture(pen, g: FontCutouts, x: float, y: float, w: float, h: float) -> None:
    """The bracket of a space bar, cut out of the cap at (x, y) of size w by h."""
    left, right = x + w * 0.22, x + w - w * 0.22
    low, high = y + h * 0.36, y + h * 0.60
    line = h * 0.09
    _draw_poly(ReverseContourPen(pen), [
        (left, low), (right, low), (right, high), (right - line, high),
        (right - line, low + line), (left + line, low + line), (left + line, high), (left, high),
    ])


def _shift_picture(pen, g: FontCutouts, x: float, y: float, w: float, h: float) -> None:
    """An arrow up with the word SHIFT below it, cut out of the cap at (x, y) of size w by h."""
    middle, foot = x + w * 0.5, y + h * 0.46
    head, stem, wing = foot + h * 0.18, w * 0.09, w * 0.20
    _draw_poly(ReverseContourPen(pen), [
        (middle - stem, foot), (middle + stem, foot), (middle + stem, head),
        (middle + wing, head), (middle, y + h * 0.86), (middle - wing, head), (middle - stem, head),
    ])
    g.cut_text(pen, 'SHIFT', middle, y + h * 0.25, h * 0.21, w * 0.84)


# Keys that show a picture instead of their name.
PC_PICTURES = {'space': _space_picture, 'lshift': _shift_picture, 'rshift': _shift_picture}
# Height of the name on a cap, as a part of the cap, by the number of letters; longer ones get the last.
PC_NAME_HEIGHTS = (0.52, 0.36, 0.26)

# The arrows beside the mouse: how the arrow that points up is turned (its new x and y axes),
# and where it stands, in steps to the side of the mouse and in units of height.
MOUSE_ARROW = ((-1.0, -0.6), (1.0, -0.6), (0.0, 0.8))
MOUSE_ARROWS = {
    'up': ((1, 0), (0, 1), 1, 110.0),
    'down': ((-1, 0), (0, -1), 1, -110.0),
    'left': ((0, 1), (-1, 0), -1, 0.0),
    'right': ((0, -1), (1, 0), 1, 0.0),
}


def pc_icons(g: FontCutouts, adv: dict[int, int], binds: dict[str, str] = PC_BINDS) -> dict[int, tuple[int, object]]:
    """Build keyboard-key and mouse glyph recipes preserving each glyph's original advance."""

    def draw_mouse(pen, cx: float, y0: float, y1: float, active: str | None = None) -> None:
        h = y1 - y0
        rx = h * 0.33
        wall = h * 0.07
        seam = h * 0.035
        x0, x1, split_y = cx - rx, cx + rx, y0 + h * 0.52
        _draw_round_rect(pen, x0, y0, x1, y1, rx * 0.90, rx)
        hole = ReverseContourPen(pen)
        ri = rx - wall
        if active in ('l', 'r'):
            sx0, sx1 = (x0 + wall, cx - seam) if active == 'l' else (cx + seam, x1 - wall)
            _draw_poly(hole, [(sx0, split_y - seam), (sx1, split_y - seam),
                              (sx1, split_y + seam), (sx0, split_y + seam)])
            _draw_poly(hole, [(cx - seam, split_y + seam), (cx + seam, split_y + seam),
                              (cx + seam, y1 - wall), (cx - seam, y1 - wall)])
        if active != 'l':
            ix0, ix1 = x0 + wall, cx - seam
            hole.moveTo((ix1, split_y + seam))
            hole.lineTo((ix1, y1 - wall))
            hole.lineTo((ix0 + ri, y1 - wall))
            hole.curveTo((ix0 + ri - CIRCLE_KAPPA * ri, y1 - wall),
                         (ix0, y1 - wall - ri + CIRCLE_KAPPA * ri),
                         (ix0, y1 - wall - ri))
            hole.lineTo((ix0, split_y + seam))
            hole.closePath()
        if active != 'r':
            ix0, ix1 = cx + seam, x1 - wall
            hole.moveTo((ix0, split_y + seam))
            hole.lineTo((ix1, split_y + seam))
            hole.lineTo((ix1, y1 - wall - ri))
            hole.curveTo((ix1, y1 - wall - ri + CIRCLE_KAPPA * ri),
                         (ix1 - ri + CIRCLE_KAPPA * ri, y1 - wall),
                         (ix1 - ri, y1 - wall))
            hole.lineTo((ix0, y1 - wall))
            hole.closePath()
        if active == 'm':
            _draw_round_rect(pen, cx - h * 0.06, split_y + h * 0.12,
                             cx + h * 0.06, split_y + h * 0.36, h * 0.06)

    def draw_keycap(pen, x0: float, y0: float, x1: float, y1: float, key: str) -> None:
        wide, high = x1 - x0, y1 - y0
        middle = (x0 + x1) * 0.5, (y0 + y1) * 0.5
        if key in PC_MOUSE:
            draw_mouse(pen, middle[0], y0, y1, key.removeprefix('mouse_'))
        else:
            _draw_round_rect(pen, x0, y0, x1, y1, min(wide, high) * 0.18)
            if key in PC_PICTURES:
                PC_PICTURES[key](pen, g, x0, y0, wide, high)
            else:
                name = _cap_text(key)
                size = PC_NAME_HEIGHTS[min(len(name), len(PC_NAME_HEIGHTS)) - 1]
                g.cut_text(pen, name, *middle, high * size, wide * 0.74)

    def single_key(key: str, advance: int):
        def draw(pen) -> None:
            side = min(advance - 80.0, GLYPH_TOP - GLYPH_BOTTOM)
            draw_keycap(pen, (advance - side) * 0.5, GLYPH_BOTTOM, (advance + side) * 0.5, GLYPH_TOP, key)
        return advance, draw

    def key_cluster(cells: list[tuple[str, int, int]], advance: int):
        def draw(pen) -> None:
            cols = max(c for _, c, _ in cells) + 1
            rows = max(r for _, _, r in cells) + 1
            gap = 24.0
            cell = min((advance - 60.0 - gap * (cols - 1)) / cols,
                       (GLYPH_TOP - GLYPH_BOTTOM - gap * (rows - 1)) / rows)
            left = (advance - cols * cell - gap * (cols - 1)) * 0.5
            top = GLYPH_CY + (rows * cell + gap * (rows - 1)) * 0.5
            for key, col, row in cells:
                x = left + col * (cell + gap)
                y = top - (row + 1) * cell - row * gap
                draw_keycap(pen, x, y, x + cell, y + cell, key)
        return advance, draw

    def mouse_motion(advance: int, *dirs: str):
        middle, size = advance * 0.5, 52.0
        low, high = GLYPH_BOTTOM + 30.0, GLYPH_TOP - 30.0
        beside = (high - low) * 0.33 + 70.0

        def draw(pen) -> None:
            draw_mouse(pen, middle, low, high)
            for way in dirs:
                (xx, xy), (yx, yy), side, up = MOUSE_ARROWS[way]
                _draw_poly(pen, [(middle + side * beside + (x * xx + y * yx) * size,
                                  GLYPH_CY + up + (x * xy + y * yy) * size) for x, y in MOUSE_ARROW])
        return advance, draw

    lu, ll, ld, lr = binds['LSTICK_UP'], binds['LSTICK_LEFT'], binds['LSTICK_DOWN'], binds['LSTICK_RIGHT']
    du, dl, dd, dr = binds['UP'], binds['LEFT'], binds['DOWN'], binds['RIGHT']
    out = {
        cp: single_key(binds[name], adv[cp])
        for cp, name in (
            (0xE040, 'A'), (0xE041, 'B'), (0xE042, 'X'), (0xE043, 'Y'),
            (0xE044, 'L'), (0xE045, 'R'), (0xE046, 'ZL'), (0xE047, 'ZR'),
            (0xE04B, 'PLUS'), (0xE04C, 'MINUS'), (0xE056, 'LCLICK'), (0xE057, 'RCLICK'),
        )
    }
    out.update({
        0xE049: key_cluster([(du, 1, 0), (dl, 0, 1), (dd, 1, 1), (dr, 2, 1)], adv[0xE049]),
        0xE060: single_key(du, adv[0xE060]),
        0xE061: single_key(dd, adv[0xE061]),
        0xE062: single_key(dl, adv[0xE062]),
        0xE063: single_key(dr, adv[0xE063]),
        0xE064: key_cluster([(du, 0, 0), (dd, 0, 1)], adv[0xE064]),
        0xE065: key_cluster([(dl, 0, 0), (dr, 1, 0)], adv[0xE065]),
        0xE05E: key_cluster([(lu, 1, 0), (ll, 0, 1), (ld, 1, 1), (lr, 2, 1)], adv[0xE05E]),
        0xE052: single_key(lu, adv[0xE052]),
        0xE050: single_key(ld, adv[0xE050]),
        0xE05A: single_key(ll, adv[0xE05A]),
        0xE058: single_key(lr, adv[0xE058]),
        0xE05C: key_cluster([(lu, 0, 0), (ld, 0, 1)], adv[0xE05C]),
        0xE054: key_cluster([(ll, 0, 0), (lr, 1, 0)], adv[0xE054]),
        0xE05F: mouse_motion(adv[0xE05F]),
        0xE053: mouse_motion(adv[0xE053], 'up'),
        0xE051: mouse_motion(adv[0xE051], 'down'),
        0xE05B: mouse_motion(adv[0xE05B], 'left'),
        0xE059: mouse_motion(adv[0xE059], 'right'),
        0xE05D: mouse_motion(adv[0xE05D], 'up', 'down'),
        0xE055: mouse_motion(adv[0xE055], 'left', 'right'),
        0xE068: single_key(binds['SHAKE'], adv[0xE068]),
    })
    return out


# ---- CFF OpenType rewriting ----

def redraw_font(otf: bytes, icons: dict[int, tuple[int, object]], swaps=()) -> bytes:
    """The font with the glyph pairs in ``swaps`` exchanged and then ``icons`` drawn over theirs."""
    font = TTFont(io.BytesIO(otf), recalcTimestamp=False)
    if (em := font['head'].unitsPerEm) != 1000:
        raise AssertionError(f'expected 1000-unit em, found {em}')
    outlines = font['CFF '].cff
    face = outlines.topDictIndex[0]
    if hasattr(face, 'ROS'):
        raise AssertionError('CID-keyed CFF fonts are not supported')
    names = font.getBestCmap()
    tables = face.CharStrings, font['hmtx']   # what a glyph consists of: its outline, its width and left edge

    for pair in swaps:
        one, other = (names[code] for code in pair)
        for table in tables:
            table[one], table[other] = table[other], table[one]

    # An outline holds its width as the difference from the font's usual one.
    usual_width = getattr(face.Private, 'nominalWidthX', 0)
    for code, (width, draw) in icons.items():
        pen = T2CharStringPen(width - usual_width, None)
        draw(pen)
        outline = pen.getCharString(face.Private, outlines.GlobalSubrs)
        left_edge = round(outline.calcBounds(None)[0])
        for table, value in zip(tables, (outline, (width, left_edge))):
            table[names[code]] = value

    done = io.BytesIO()
    font.save(done)
    return done.getvalue()


# ---- Tegra X1 block-linear R8_UNORM HUD icon rasterizer & BNTX patcher ----

def gob_offset(x: int, y: int, width_gobs: int, block_height: int) -> int:
    """Compute byte offset of ``(x, y)`` inside a 1-bpp Tegra block-linear surface."""
    gob_bytes = 512
    block_rows = 8 * block_height
    block_row = y // block_rows
    block_col = x >> 6
    in_block_gob = (y % block_rows) >> 3
    # Intra-GOB address (64B x 8 rows = 512B): [x5][y2..y1][x4][y0][x3..x0]
    in_gob = (((x & 32) << 3) | ((y & 6) << 5) | ((x & 16) << 1) | ((y & 1) << 4) | (x & 15))
    return ((block_row * width_gobs + block_col) * block_height + in_block_gob) * gob_bytes + in_gob


class _FlattenPen(BasePen):
    """Flatten cubic and quadratic Bezier contours into closed polylines."""

    def __init__(self, steps: int = 16):
        super().__init__(None)
        self.steps = steps
        self.contours: list[list[tuple[float, float]]] = []

    def _moveTo(self, pt) -> None:
        self.contours.append([pt])

    def _lineTo(self, pt) -> None:
        self.contours[-1].append(pt)

    def _curveToOne(self, p1, p2, p3) -> None:
        p0 = self.contours[-1][-1]
        n = self.steps
        for i in range(1, n + 1):
            t = i / n
            u = 1.0 - t
            x = u * u * u * p0[0] + 3.0 * u * u * t * p1[0] + 3.0 * u * t * t * p2[0] + t * t * t * p3[0]
            y = u * u * u * p0[1] + 3.0 * u * u * t * p1[1] + 3.0 * u * t * t * p2[1] + t * t * t * p3[1]
            self.contours[-1].append((x, y))

    def _qCurveToOne(self, p1, p2) -> None:
        p0 = self.contours[-1][-1]
        n = self.steps
        for i in range(1, n + 1):
            t = i / n
            u = 1.0 - t
            x = u * u * p0[0] + 2.0 * u * t * p1[0] + t * t * p2[0]
            y = u * u * p0[1] + 2.0 * u * t * p1[1] + t * t * p2[1]
            self.contours[-1].append((x, y))


def rasterize(draw_fn, size: int) -> bytes:
    """Rasterize a vector icon into a top-down ``size x size`` 8-bit coverage mask."""
    rec = RecordingPen()
    draw_fn(rec)
    bounds = BoundsPen(None)
    rec.replay(bounds)
    x0, y0, x1, y1 = bounds.bounds
    inner = size - 2 * HUD_PAD_PX
    scale = inner / max(x1 - x0, y1 - y0)
    ox = HUD_PAD_PX + (inner - (x1 - x0) * scale) * 0.5 - x0 * scale
    oy = HUD_PAD_PX + (inner - (y1 - y0) * scale) * 0.5 - y0 * scale

    flat = _FlattenPen()
    rec.replay(TransformPen(flat, (scale, 0, 0, -scale, ox, size - oy)))
    segments = [
        (a, b)
        for poly in flat.contours
        for a, b in zip(poly, poly[1:] + poly[:1])
        if a[1] != b[1]
    ]

    grid = size * RASTER_SS
    hits = [0] * (size * size)
    for sy in range(grid):
        y = (sy + 0.5) / RASTER_SS
        row_base = (sy // RASTER_SS) * size
        crossings = sorted(
            (a[0] + (y - a[1]) * (b[0] - a[0]) / (b[1] - a[1]), 1 if b[1] > a[1] else -1)
            for a, b in segments
            if min(a[1], b[1]) <= y < max(a[1], b[1])
        )
        wind = 0
        span_start = 0.0
        for x, delta in crossings:
            if wind == 0:
                span_start = x
            wind += delta
            if wind == 0:
                c0 = max(0, round(span_start * RASTER_SS))
                c1 = min(grid, round(x * RASTER_SS))
                for sx in range(c0, c1):
                    hits[row_base + sx // RASTER_SS] += 1

    denom = RASTER_SS * RASTER_SS
    return bytes(min(255, h * 255 // denom) for h in hits)


def bntx_redraw(data: bytearray, base: int, textures: dict[str, int], icons: dict[int, tuple[int, object]]) -> list[str]:
    """Paint replacement R8_UNORM masks into matching ``BRTI`` entries inside a ``BNTX``."""
    if data[base:base + 4] != b'BNTX' or data[base + 0x20:base + 0x24] != b'NX  ':
        raise AssertionError('not an NX BNTX container')
    count, ptr_table = struct.unpack_from('<IQ', data, base + 0x24)
    painted: list[str] = []
    for idx in range(count):
        brti = base + struct.unpack_from('<Q', data, base + ptr_table + 8 * idx)[0]
        if data[brti:brti + 4] != b'BRTI':
            raise AssertionError(f'BNTX entry {idx} is not BRTI')
        name_off = base + struct.unpack_from('<Q', data, brti + 0x60)[0]
        name_len = struct.unpack_from('<H', data, name_off)[0]
        tex_name = data[name_off + 2:name_off + 2 + name_len].decode('utf-8').split('^', 1)[0]
        if tex_name not in textures:
            continue
        mips = struct.unpack_from('<H', data, brti + 0x16)[0]
        fmt = struct.unpack_from('<I', data, brti + 0x1c)[0]
        w, h = struct.unpack_from('<II', data, brti + 0x24)
        blk_log2 = struct.unpack_from('<I', data, brti + 0x34)[0] & 7
        if fmt != R8_UNORM or w != h or mips != 1:
            raise AssertionError(f'{tex_name}: format {fmt:#x}, {w}x{h}, {mips} mips')
        mip_table = base + struct.unpack_from('<Q', data, brti + 0x70)[0]
        img_start = base + struct.unpack_from('<Q', data, mip_table)[0]
        img_size = struct.unpack_from('<I', data, brti + 0x50)[0]
        block_h = 1 << blk_log2
        width_gobs = (w + 63) // 64
        mask = rasterize(icons[textures[tex_name]][1], w)
        for y in range(h):
            row_off = y * w
            for x in range(w):
                dst = gob_offset(x, y, width_gobs, block_h)
                if dst >= img_size:
                    raise AssertionError(f'{tex_name}: pixel ({x}, {y}) exceeds image size {img_size}')
                data[img_start + dst] = mask[row_off + x]
        painted.append(tex_name)
    missing = sorted(set(textures) - set(painted))
    if missing:
        raise AssertionError(f'missing HUD textures in BNTX: {", ".join(missing)}')
    return painted


# ---- ResourceSizeTable (RESTBL) entry growth ----

def restbl_offsets(table: bytes) -> dict[int, int]:
    """Map CRC32 hash -> byte offset of the 32-bit size field inside a ``RESTBL``."""
    if table[:6] != b'RESTBL':
        raise AssertionError('not a RESTBL file')
    count = struct.unpack_from('<I', table, 14)[0]
    return {struct.unpack_from('<I', table, 22 + 8 * i)[0]: 26 + 8 * i for i in range(count)}


def grow_restbl(table: bytes, growth: dict[str, int]) -> bytes:
    """Return a copy of ``table`` with each RomFS path's size raised by ``growth[path]``."""
    offsets = restbl_offsets(table)
    out = bytearray(table)
    for path, delta in growth.items():
        crc = zlib.crc32(path.removesuffix('.zs').encode('utf-8'))
        if crc not in offsets:
            raise AssertionError(f'{path} has no entry in the resource size table')
        pos = offsets[crc]
        struct.pack_into('<I', out, pos, struct.unpack_from('<I', out, pos)[0] + delta)
    return bytes(out)
