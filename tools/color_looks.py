"""Writes the eight colour looks that come with the game: a 33^3 3D LUT per look in <dest>/color-luts/<look>.cube and
a preset that selects it in <dest>/color-presets/<Name>.ini, so they show in F1 > Colour's preset list. Setup runs it
(installer/core/buildparts.py Looks); a look is plain math on display sRGB, written here, not taken from the game.

Each look works in OkLab (Bjorn Ottosson's perceptual space): a tone curve on lightness, split toning (a colour for
shadows and one for highlights), hue-selective hue, chroma and lightness shifts, a global chroma scale and a soft gamut
clip. The cube's file order has red fastest over a 0..1 domain, which runtime/vk_color_grade.c's .cube loader reads.

A file this tool wrote starts with MARKER. Setup rewrites only such files and files that are missing, so a look or
preset the player changed and saved from the menu (which writes no marker) is kept.

Usage: python tools/color_looks.py --dest <install folder> [--force]
"""
import argparse
import sys
from pathlib import Path

import numpy as np

MARKER = '# Colour look made by Setup (tools/color_looks.py). Save it under another name to keep your own changes.'


# ---- sRGB and OkLab

def lin_to_srgb(c):
    a = np.maximum(c, 0)
    return np.where(a <= 0.0031308, a * 12.92, 1.055 * np.power(a, 1 / 2.4) - 0.055)


def srgb_to_lin(c):
    a = np.maximum(c, 0)
    return np.where(a <= 0.04045, a / 12.92, np.power((a + 0.055) / 1.055, 2.4))


# linear sRGB <-> OkLab (Ottosson, "A perceptual color space for image processing", 2020)
M1 = np.array([[0.4122214708, 0.5363325363, 0.0514459929], [0.2119034982, 0.6806995451, 0.1073969566],
               [0.0883024619, 0.2817188376, 0.6299787005]], np.float32)
M2 = np.array([[0.2104542553, 0.7936177850, -0.0040720468], [1.9779984951, -2.4285922050, 0.4505937099],
               [0.0259040371, 0.7827717662, -0.8086757660]], np.float32)
M2i = np.array([[1, 0.3963377774, 0.2158037573], [1, -0.1055613458, -0.0638541728],
                [1, -0.0894841775, -1.2914855480]], np.float32)
M1i = np.array([[4.0767416621, -3.3077115913, 0.2309699292], [-1.2684380046, 2.6097574011, -0.3413193965],
                [-0.0041960863, -0.7034186147, 1.7076147010]], np.float32)


def to_oklab(c):
    return np.cbrt(c @ M1.T) @ M2.T


def from_oklab(lab):
    return ((lab @ M2i.T) ** 3) @ M1i.T


# ---- the looks

def smooth(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0, 1)
    return t * t * (3 - 2 * t)


def tone(L, contrast=1.0, pivot=0.55, toe=0.0, shoulder=0.0, lift=0.0, gain=1.0):
    """OkLab lightness curve: contrast around pivot via a logistic-ish S that keeps 0 and 1 fixed, a toe that holds
    the deepest shadows (toe > 0 lifts them back), a shoulder that rolls highlights off, a lift (matte) and gain."""
    x = np.clip(L, 0, 1.2)
    if contrast != 1.0:
        # power S-curve around pivot, continuous at pivot, endpoints fixed
        lo = pivot * np.power(np.clip(x / pivot, 0, 1), contrast)
        hi = 1 - (1 - pivot) * np.power(np.clip((1 - x) / (1 - pivot), 0, 1), contrast)
        y = np.where(x < pivot, lo, hi)
        y = np.where(x > 1, x, y)
    else:
        y = x
    if toe:
        y = y + toe * (x - y) * (1 - smooth(0.0, 0.35, x))      # give back shadow detail the S took
    if shoulder:
        y = y - shoulder * smooth(0.6, 1.0, y) * (y - 0.6) * 0.5
    y = lift + y * (gain - lift)
    return y


def hue_w(h, centre, width):
    d = np.angle(np.exp(1j * (h - np.radians(centre))))
    return np.exp(-0.5 * (d / np.radians(width)) ** 2)


def soft_gamut(lin):
    """Pull out-of-gamut colours toward their grey at the same OkLab lightness instead of clipping per channel."""
    lab = to_oklab(lin)
    for _ in range(6):
        bad = ~(np.all(lin >= -1e-4, -1) & np.all(lin <= 1.0001, -1))
        if not bad.any():
            break
        lab[..., 1:] = np.where(bad[..., None], lab[..., 1:] * 0.85, lab[..., 1:])
        lin = from_oklab(lab)
    return np.clip(lin, 0, 1)


def look(rgb, *, curve=None, chroma=1.0, shadow_tint=(0, 0), high_tint=(0, 0), split_mid=0.5,
         hues=(), mono=None, chroma_by_L=None, final_warm=0.0, haze=0.0):
    lin = srgb_to_lin(rgb)
    lab = to_oklab(lin)
    L, a, b = lab[..., 0], lab[..., 1], lab[..., 2]
    C = np.hypot(a, b)
    h = np.arctan2(b, a)
    if mono is not None:  # coloured-filter black and white: weight the channels, then tone
        L = to_oklab(np.repeat((lin @ np.array(mono, np.float32))[..., None], 3, -1))[..., 0]
        C = np.zeros_like(C)
    # hue-selective: (centre deg, width deg, hue shift deg, chroma mult, lightness add)
    for centre, width, dh, cm, dl in hues:
        w = hue_w(h, centre, width) * smooth(0.01, 0.05, C)
        h = h + np.radians(dh) * w
        C = C * (1 + (cm - 1) * w)
        L = L + dl * w * smooth(0.02, 0.08, C)
    # haze: the game's distant air is a pale yellow-green (OkLab hue ~135, chroma < 0.07, light); turn it toward a
    # sky blue and deepen it a little, which reads as clearer air. Saturated greens (grass) are left alone.
    wz = haze * (1 - smooth(0.04, 0.09, C)) * smooth(0.55, 0.8, L) * (1 - smooth(0.86, 0.95, L)) * hue_w(h, 140, 22)
    if haze:
        a0, b0 = C * np.cos(h) + 0.012 * wz, C * np.sin(h) - 0.075 * wz
        C, h = np.hypot(a0, b0), np.arctan2(b0, a0)
        L = L - 0.05 * wz
    if curve:
        L = tone(L, **curve)
    C = C * chroma
    if chroma_by_L:  # less chroma in deep shadows / near white, more in mids
        lo, hi = chroma_by_L
        C = C * (1 - lo * (1 - smooth(0.05, 0.4, L))) * (1 - hi * smooth(0.75, 1.0, L))
    a, b = C * np.cos(h), C * np.sin(h)
    ws = 1 - smooth(0.05, split_mid + 0.15, L)
    wh = smooth(split_mid - 0.15, 0.95, L)
    a = a + shadow_tint[0] * ws + high_tint[0] * wh
    b = b + shadow_tint[1] * ws + high_tint[1] * wh
    out = from_oklab(np.stack([L, a, b], -1))
    return lin_to_srgb(soft_gamut(out))


# OkLab hue angles (deg): red ~25, orange ~55, yellow ~100, yellow-green ~120, green ~140, cyan ~200, blue ~260,
# purple ~310.  Tints are (a, b) offsets: teal (-0.02,-0.012), orange (0.012, 0.025), blue (-0.005,-0.03).
GRASS = (118, 16, 14, 0.92, -0.045)   # TotK grass sits at hue 108-130: toward true green, less neon, deeper
WATER = (220, 30, 10, 1.35, -0.03)    # water ~219: bluer, richer, deeper
WARM = (65, 22, 0, 1.12, 0.0)         # roofs, rock in torchlight, skin: kept, a little richer
LOOKS = {
    'hyrule-vivid': dict(
        curve=dict(contrast=1.3, pivot=0.55, toe=0.7, shoulder=0.35), haze=1.0,
        chroma=1.25, chroma_by_L=(0.2, 0.3), hues=[GRASS, WATER, WARM], high_tint=(0.003, 0.006)),
    'cinematic': dict(
        curve=dict(contrast=1.38, pivot=0.52, toe=0.6, shoulder=0.45), haze=0.8,
        chroma=1.12, chroma_by_L=(0.2, 0.35),
        hues=[(118, 18, 22, 0.80, -0.06), (220, 35, -10, 1.15, -0.03), (60, 28, -4, 1.25, 0.0)],
        shadow_tint=(-0.02, -0.013), high_tint=(0.011, 0.02), split_mid=0.5),
    'golden-hour': dict(
        curve=dict(contrast=1.25, pivot=0.5, toe=0.6, shoulder=0.4), haze=0.4,
        chroma=1.18, chroma_by_L=(0.15, 0.2),
        hues=[(118, 18, 8, 0.85, -0.05), WATER, (65, 25, -3, 1.2, 0.0)],
        shadow_tint=(-0.004, -0.014), high_tint=(0.014, 0.026), split_mid=0.45),
    'nordic-matte': dict(
        curve=dict(contrast=1.25, pivot=0.55, toe=0.4, shoulder=0.3, lift=0.07, gain=0.97), haze=1.0,
        chroma=0.8, hues=[(118, 20, 20, 0.7, -0.05), (65, 30, 0, 0.85, 0.0), (220, 40, 5, 1.15, 0.0)],
        shadow_tint=(-0.008, -0.018), high_tint=(-0.002, -0.004)),
    'storybook': dict(
        curve=dict(contrast=1.1, pivot=0.5, toe=0.3, shoulder=0.3, lift=0.04), haze=1.2,
        chroma=1.22, chroma_by_L=(0.0, 0.1),
        hues=[(118, 16, 16, 0.95, -0.02), (220, 35, 8, 1.3, 0.02), (60, 25, 5, 1.1, 0.02)],
        shadow_tint=(-0.004, -0.02), high_tint=(0.006, 0.012)),
    'bleach-bypass': dict(
        curve=dict(contrast=1.55, pivot=0.5, toe=0.45, shoulder=0.2), haze=0.6,
        chroma=0.55, chroma_by_L=(0.3, 0.0), shadow_tint=(-0.006, -0.006), high_tint=(0.003, 0.006)),
    'twilight': dict(
        curve=dict(contrast=1.3, pivot=0.58, toe=0.55, shoulder=0.3, gain=0.95), haze=1.0,
        chroma=1.05, hues=[(118, 20, 28, 0.7, -0.06), (65, 25, 0, 1.2, 0.0)],
        shadow_tint=(0.002, -0.035), high_tint=(0.008, -0.006), split_mid=0.6),
    'noir': dict(
        curve=dict(contrast=1.55, pivot=0.45, toe=0.35, shoulder=0.3, gain=0.97), mono=(0.75, 0.25, 0.0)),
}


# The presets: the game's own curve and grade, every slider at its default, the look's LUT at full strength with
# tetrahedral interpolation, and a light clarity. File name -> look.
PRESETS = {
    'Hyrule Vivid': 'hyrule-vivid', 'Cinematic': 'cinematic', 'Golden Hour': 'golden-hour',
    'Nordic Matte': 'nordic-matte', 'Storybook': 'storybook', 'Bleach Bypass': 'bleach-bypass',
    'Twilight': 'twilight', 'Noir': 'noir',
}
PRESET = """COLOR_CURVE = game
COLOR_GAME_GRADE = 1
COLOR_SDR_EXPOSURE = 0
COLOR_SDR_SCENE_TEMP = 0
COLOR_SDR_SCENE_TINT = 0
COLOR_SDR_BLACK = 0
COLOR_SDR_WHITE = 100
COLOR_SDR_CONTRAST = 100
COLOR_SDR_PIVOT = 0.50
COLOR_SDR_SHADOWS = 0
COLOR_SDR_HIGHLIGHTS = 0
COLOR_SDR_SCURVE = 0
COLOR_SDR_GAMMA = 1.00
COLOR_SDR_BRIGHTNESS = 0
COLOR_SDR_SATURATION = 100
COLOR_SDR_VIBRANCE = 0
COLOR_SDR_CHROMA = 100
COLOR_SDR_HUE = 0
COLOR_SDR_TEMP = 0
COLOR_SDR_TINT = 0
COLOR_SDR_GAIN_R = 1.00
COLOR_SDR_GAIN_G = 1.00
COLOR_SDR_GAIN_B = 1.00
COLOR_SDR_MONO = 0
COLOR_LUT = {lut}
COLOR_LUT_STRENGTH = 100
COLOR_LUT_INTERP = tetrahedral
COLOR_CLARITY = 20
COLOR_CLARITY_RADIUS = 6.0
COLOR_CLARITY_THRESH = 5
COLOR_CLARITY_LIMIT = 18
COLOR_AUTO_BLACK = 0
COLOR_AUTO_WHITE = 0
COLOR_AUTO_MID = 0
COLOR_AUTO_TIME = 0.5
COLOR_BLOOM = 0
COLOR_BLOOM_THRESHOLD = 33
COLOR_BLOOM_WIDTH = 30
"""


def cube_text(name, n=33):
    g = np.linspace(0, 1, n, dtype=np.float32)
    b, gg, r = np.meshgrid(g, g, g, indexing='ij')       # red fastest in file order
    out = look(np.stack([r, gg, b], -1).reshape(-1, 3), **LOOKS[name])
    return (f'{MARKER}\nTITLE "{name}"\nLUT_3D_SIZE {n}\nDOMAIN_MIN 0 0 0\nDOMAIN_MAX 1 1 1\n'
            + ''.join(f'{x:.6f} {y:.6f} {z:.6f}\n' for x, y, z in out))


def ours(path):
    """Missing, or written by this tool (first line MARKER): safe to (re)write."""
    try:
        with open(path, encoding='utf-8', errors='replace') as f:
            return f.readline().rstrip('\n') == MARKER
    except FileNotFoundError:
        return True


def write(path, text, force):
    if not force and not ours(path):
        return 'kept'
    tmp = path.with_name(path.name + '.part')
    tmp.write_text(text, encoding='utf-8', newline='\n')
    tmp.replace(path)
    return 'wrote'


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('--dest', type=Path, required=True, help='install folder (the folder of totk.exe)')
    ap.add_argument('--force', action='store_true', help='also overwrite looks and presets the player changed')
    args = ap.parse_args(argv)
    luts, presets = args.dest / 'color-luts', args.dest / 'color-presets'
    luts.mkdir(parents=True, exist_ok=True)
    presets.mkdir(parents=True, exist_ok=True)
    for title, name in PRESETS.items():
        a = write(luts / f'{name}.cube', cube_text(name), args.force)
        b = write(presets / f'{title}.ini', f'{MARKER}\n' + PRESET.format(lut=f'{name}.cube'), args.force)
        print(f'color_looks: {name}.cube {a}, {title}.ini {b}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
