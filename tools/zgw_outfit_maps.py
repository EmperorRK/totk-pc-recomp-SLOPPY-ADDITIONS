"""Material marks and maps for ZGW's outfits: cloth, leather, silk, metal, and fur per piece and per texel.

The renderer's material layer (runtime/vk_matlayer.c, runtime/matl_list.c) reads:
- material-maps/*.marks: "<16-digit hex id> <kind> <gloss>" for uniform-material textures (uses no GPU map slots).
- material-maps/*.maps:  "<16-digit hex id> <file.tga>" for mixed-material textures whose material varies across the UV.

This tool scans the player's own ZGW TexToGo folder (no ZGW pixels are stored in the repo), classifies each Armor_*_Alb
texture (and all its dye variants) by part/set name, and whenever a 2-channel _Spm texture carries a partial metalness
mask (buckles, clasps, plates, chains), writes a small 512x512 TGA material map combining the base material, any
hand-labelled regions, and the _Spm metal mask.

    python tools/zgw_outfit_maps.py --tex <ZGW/romfs/TexToGo> --out <folder>
    (writes zgw-outfits.marks, zgw-outfits.maps, and outfit-*.tga)
"""
from __future__ import annotations

import argparse
import heapq
import re
import sys
from collections import defaultdict
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import matl_index  # noqa: E402
import txtg  # noqa: E402

MAP_N = 512

KIND_ID = {
    'keep': 0,
    'cloth': 1,
    'leather': 2,
    'silk': 3,
    'metal': 4,
    'fur': 5,
    'skin': 6,
    'thin': 7,
    'rubber': 8,
    'latex': 9,
    'plastic': 10,
    'gem': 11,
    'glass': 12,
    'scales': 13,
    'wet': 14,
    'stone': 15,
    'bone': 16,
    'emissive': 17,
}

# Textures under Armor_* that are not outfit fabrics/armour (skin, hair, makeup).
SKIP_RE = re.compile(
    r'(?:^|_)(?:Hair|Makeup|BodyPaint|WombTattoo|Face|FaceSticker|Ovary|Womb|Organ)(?:$|_)',
    re.IGNORECASE,
)

# Order matters: more specific part names win before broad set names.
EMISSIVE_RE = re.compile(r'(?:^|_)(?:.*emm)(?:$|_)', re.IGNORECASE)
GLASS_RE = re.compile(r'(?:^|_)(?:Glasses|Goggles)(?:$|_)', re.IGNORECASE)
GEM_RE = re.compile(
    r'(?:^|_)(?:Jewels?|GoldJewel|Gems|BigPearls|Pearl|SecretStone)(?:$|_)',
    re.IGNORECASE,
)
PLASTIC_RE = re.compile(r'(?:^|_)(?:1096_Head)(?:$|_)', re.IGNORECASE)
LATEX_RE = re.compile(r'(?:^|_)(?:BunnyBondage|.*Bikini|.*Swimsuit)(?:$|_)', re.IGNORECASE)
RUBBER_RE = re.compile(r'(?:^|_)(?:046|1046)(?:$|_)', re.IGNORECASE)
SCALES_RE = re.compile(r'(?:^|_)(?:Scale\w*|Mermaid)(?:$|_)', re.IGNORECASE)
WET_RE = re.compile(r'(?:^|_)(?:SlimeGirl_Heart|Octorok_Skin)(?:$|_)', re.IGNORECASE)
BONE_RE = re.compile(r'(?:^|_)(?:Horn(?:Base)?|Bone|048_Head|180_(?:Head|Lower|Upper))(?:$|_)', re.IGNORECASE)
STONE_RE = re.compile(r'(?:^|_)(?:Stones|1091|18[1-4]_Head|172_Head|176_Head|N64Zelda)(?:$|_)', re.IGNORECASE)
METAL_RE = re.compile(
    r'(?:^|_)(?:Metal|Gold(?:Alpha|Bracing\w*|Cloth|Leaf|Metal)?|SkyGold|Chain|Coins|Ring|Bracelet|Brace|'
    r'Anklet|ArmBand|Earring|Necklace|LegBandArmor|ArmorEye|Pipe|Robot\w*|'
    r'006_(?:Head|Lower|Upper)|020_(?:Head|Lower|Upper)|026_Head|027_Head|056_Armor|115_Head|178_Head|'
    r'225_Upper|PyraNrm_Head)(?:$|_)',
    re.IGNORECASE,
)
LEATHER_RE = re.compile(
    r'(?:^|_)(?:Belt(?:_[A-Z])?|Shoes|Boots|Rope|BossBokoSkin|030|171_(?:Head|Lower|Upper)|225_Lower|'
    r'PyraNrm_(?:Lower|Upper))(?:$|_)',
    re.IGNORECASE,
)
SILK_RE = re.compile(
    r'(?:^|_)(?:SatinNightie|Ribbon|Lace\w*|Veil|Silk|Fishnet|SexyGown|Pantsu|'
    r'1061_(?:Head|Lower|Upper)|1066_(?:Head|Lower|Upper)|1071_(?:Head|Lower|Upper))(?:$|_)',
    re.IGNORECASE,
)
FUR_RE = re.compile(
    r'(?:^|_)(?:Fur|CatEars|CatTail|CatSuit|056_Head|Doggy|ArmPuff)(?:$|_)',
    re.IGNORECASE,
)

# Per-texture normalized UV polygons (list of (x, y) in 0..1, top-left origin) -> material kind, refined from the
# user's outfit reviews. Applied before the _Spm metal mask so buckles/clasps stay metal.
OUTFIT_REGIONS: dict[str, list[tuple[list[tuple[float, float]], str]]] = {
    # Hylian (Armor_001): Lower = cloth trousers (top) + leather boots (bottom); Upper = chainmail (top-left, diagonal
    # seam against tunic), dark teal ribbed cloth (middle-left and right-middle), curved leather shoulder pad & straps
    # (bottom-left/middle), and silver clasp (bottom-right).
    # The chain links of the hood's cape clasp (HoodCapeAccs). The _Spm mask leaves them cloth (user, 2026-12-25).
    'Armor_001_Hood_Alb': [
        ([(0.285, 0.035), (0.369, 0.035), (0.369, 0.121), (0.285, 0.121)], 'metal!'),
    ],
    'Armor_001_Lower_Alb': [
        ([(0.0, 0.50), (1.0, 0.50), (1.0, 1.0), (0.0, 1.0)], 'leather'),
    ],
    'Armor_001_Upper_Alb': [
        ([(0.0, 0.0), (0.40, 0.0), (0.40, 0.11), (0.425, 0.22), (0.425, 0.30),
          (0.205, 0.30), (0.195, 0.325), (0.0, 0.325)], 'metal'),
        ([(0.0, 0.44), (0.09, 0.43), (0.17, 0.435), (0.20, 0.50), (0.22, 0.545),
          (0.60, 0.545), (0.60, 0.52), (0.685, 0.52), (0.685, 0.74), (1.0, 0.74),
          (1.0, 0.81), (0.785, 0.81), (0.785, 1.0), (0.0, 1.0)], 'leather'),
        ([(0.785, 0.81), (1.0, 0.81), (1.0, 1.0), (0.785, 1.0)], 'metal'),
    ],
    # Kunoichi (Armor_Kunoichi, which draws its upper body, legs and kunai from Armor_012_Upper_Alb): the shoulder
    # pad (Pauld) and the kunai blades and handles are metal (user, 2026-12-20). Hulls of each UV island of those
    # shapes, read from the model; the wrist wrap and the hand patch of the Kunai shape stay cloth.
    'Armor_012_Upper_Alb': [
        ([(0.227, 0.593), (0.227, 0.588), (0.228, 0.585), (0.231, 0.584), (0.235, 0.584), (0.237, 0.584), (0.239, 0.584), (0.242, 0.585), (0.243, 0.588), (0.243, 0.593), (0.243, 0.597), (0.24, 0.598), (0.235, 0.598), (0.23, 0.598), (0.227, 0.597)], 'metal'),  # Pauld
        ([(0.302, 0.684), (0.306, 0.651), (0.333, 0.646), (0.357, 0.642), (0.381, 0.638), (0.429, 0.646), (0.456, 0.652), (0.46, 0.684), (0.459, 0.725), (0.453, 0.752), (0.425, 0.76), (0.381, 0.764), (0.359, 0.762), (0.337, 0.759), (0.309, 0.752), (0.303, 0.724)], 'metal'),  # Pauld
        ([(0.816, 0.73), (0.996, 0.73), (0.996, 0.898), (0.816, 0.898)], 'metal'),  # Pauld
        ([(0.081, 0.914), (0.082, 0.907), (0.091, 0.905), (0.1, 0.905), (0.109, 0.905), (0.119, 0.907), (0.119, 0.914), (0.119, 0.921), (0.114, 0.922), (0.086, 0.922), (0.082, 0.921)], 'metal'),  # Pauld
        ([(0.481, 0.664), (0.602, 0.664), (0.602, 0.68), (0.601, 0.696), (0.482, 0.696), (0.481, 0.68)], 'metal'),  # Pauld
        ([(0.582, 0.793), (0.591, 0.792), (0.602, 0.793), (0.602, 0.828), (0.591, 0.829), (0.582, 0.828)], 'metal'),  # Pauld
        ([(0.559, 0.771), (0.571, 0.76), (0.614, 0.76), (0.627, 0.771), (0.627, 0.854), (0.614, 0.864), (0.571, 0.864), (0.559, 0.854)], 'metal'),  # Pauld
        ([(0.361, 0.591), (0.456, 0.591), (0.456, 0.62), (0.439, 0.623), (0.408, 0.624), (0.378, 0.623), (0.361, 0.62)], 'metal'),  # Pauld
        ([(0.311, 0.8), (0.321, 0.791), (0.463, 0.791), (0.473, 0.8), (0.473, 0.855), (0.463, 0.865), (0.321, 0.865), (0.311, 0.855)], 'metal'),  # Pauld
        ([(0.019, 0.053), (0.027, 0.034), (0.046, 0.026), (0.065, 0.034), (0.073, 0.053), (0.065, 0.072), (0.046, 0.08), (0.027, 0.072)], 'metal'),  # Pauld
        ([(0.534, 0.637), (0.534, 0.636), (0.536, 0.636), (0.536, 0.637), (0.536, 0.639), (0.534, 0.639)], 'metal'),  # KunaiHandle
        ([(0.53, 0.637), (0.53, 0.636), (0.531, 0.636), (0.533, 0.636), (0.533, 0.639), (0.53, 0.639)], 'metal'),  # KunaiHandle
        ([(0.537, 0.636), (0.539, 0.636), (0.539, 0.636), (0.539, 0.639), (0.539, 0.639), (0.537, 0.639), (0.537, 0.639)], 'metal'),  # KunaiHandle
        ([(0.911, 0.547), (0.913, 0.547), (0.913, 0.548), (0.911, 0.548)], 'metal'),  # Kunai
        ([(0.282, 0.909), (0.301, 0.906), (0.301, 0.913)], 'metal'),  # Kunai
        ([(0.313, 0.905), (0.33, 0.908), (0.314, 0.913)], 'metal'),  # Kunai
        ([(0.419, 0.871), (0.544, 0.871), (0.544, 0.975), (0.527, 0.975), (0.419, 0.974)], 'metal'),  # Kunai
        ([(0.028, 0.905), (0.037, 0.902), (0.058, 0.9), (0.061, 0.909), (0.062, 0.917), (0.061, 0.926), (0.059, 0.935), (0.038, 0.933), (0.029, 0.93)], 'metal'),  # Kunai
    ],
    # Fierce Deity (Armor_225), user 2026-12-20: plates metal (the set's base), the tunic sleeves and skirt cloth, the
    # collar and belts leather; the boots leather (Lower's base) with cloth underwear. Hulls of each UV island of those
    # shapes, read from the model. A kind ending in '!' is painted after the _Spm metal mask, so it wins over it.
    'Armor_225_Upper_Alb': [
        # the teal fabric panels as a whole (sleeves and skirt; some of their islands are thin strips)
        ([(0.0, 0.0), (0.385, 0.0), (0.385, 0.36), (0.0, 0.36)], 'cloth!'),
        ([(0.0, 0.36), (0.125, 0.36), (0.125, 0.68), (0.0, 0.68)], 'cloth!'),
        ([(0.004, 0.403), (0.019, 0.353), (0.123, 0.363), (0.124, 0.426), (0.119, 0.674), (0.118, 0.683), (0.015, 0.667), (0.01, 0.588)], 'cloth!'),  # Tunic
        ([(0.007, 0.226), (0.008, 0.186), (0.025, 0.178), (0.031, 0.189), (0.031, 0.189), (0.036, 0.2), (0.032, 0.228), (0.024, 0.233), (0.021, 0.232), (0.007, 0.227)], 'cloth!'),  # Tunic
        ([(0.007, 0.154), (0.008, 0.051), (0.008, 0.023), (0.009, 0.004), (0.192, 0.004), (0.192, 0.144), (0.162, 0.153), (0.132, 0.155), (0.085, 0.156)], 'cloth!'),  # Skirt
        ([(0.189, 0.173), (0.306, 0.172), (0.337, 0.171), (0.372, 0.173), (0.37, 0.329), (0.189, 0.337)], 'cloth!'),  # Skirt
        ([(0.238, 0.953), (0.285, 0.953), (0.285, 0.965), (0.238, 0.965)], 'leather!'),  # Collar
        ([(0.357, 0.533), (0.477, 0.533), (0.477, 0.55), (0.357, 0.55)], 'leather!'),  # Collar
        ([(0.357, 0.558), (0.477, 0.558), (0.477, 0.575), (0.357, 0.575)], 'leather!'),  # Collar
        ([(0.158, 0.606), (0.158, 0.604), (0.16, 0.602), (0.163, 0.602), (0.165, 0.602), (0.167, 0.604), (0.168, 0.606), (0.167, 0.609), (0.165, 0.611), (0.163, 0.611), (0.16, 0.611), (0.158, 0.609)], 'leather!'),  # Collar
        ([(0.761, 0.649), (0.764, 0.638), (0.772, 0.631), (0.782, 0.628), (0.793, 0.631), (0.801, 0.638), (0.804, 0.649), (0.801, 0.66), (0.793, 0.668), (0.782, 0.671), (0.772, 0.668), (0.764, 0.66)], 'leather!'),  # Collar
        ([(0.22, 0.951), (0.22, 0.935), (0.303, 0.935), (0.303, 0.951), (0.303, 0.965), (0.286, 0.989), (0.237, 0.989), (0.22, 0.965)], 'leather!'),  # ChestBelt
        ([(0.295, 0.782), (0.317, 0.782), (0.317, 0.832), (0.295, 0.833)], 'leather!'),  # ChestBelt
        ([(0.146, 0.596), (0.146, 0.586), (0.168, 0.586), (0.168, 0.596), (0.156, 0.596)], 'leather!'),  # ChestBelt
        ([(0.005, 0.772), (0.024, 0.765), (0.033, 0.764), (0.033, 0.99), (0.024, 0.991), (0.005, 0.983)], 'leather!'),  # ChestBelt
        ([(0.145, 0.61), (0.145, 0.603), (0.153, 0.603), (0.153, 0.61), (0.149, 0.61)], 'leather!'),  # ChestBelt
        ([(0.617, 0.945), (0.617, 0.92), (0.902, 0.92), (0.91, 0.929), (0.907, 0.987), (0.906, 0.994), (0.617, 0.994), (0.617, 0.97)], 'leather!'),  # WaistBelt
    ],
    'Armor_225_Lower_Alb': [
        ([(0.636, 0.116), (0.641, 0.114), (0.644, 0.113), (0.647, 0.112), (0.65, 0.111), (0.655, 0.109), (0.661, 0.108), (0.667, 0.106), (0.673, 0.105), (0.699, 0.101), (0.7, 0.103), (0.7, 0.105), (0.657, 0.144), (0.653, 0.146), (0.65, 0.141), (0.645, 0.133), (0.644, 0.13), (0.641, 0.124), (0.639, 0.121), (0.638, 0.119)], 'cloth!'),  # Pantsu
        ([(0.662, 0.14), (0.68, 0.124), (0.682, 0.122), (0.683, 0.12), (0.685, 0.119), (0.687, 0.117), (0.689, 0.116), (0.691, 0.114), (0.693, 0.113), (0.694, 0.115), (0.668, 0.139), (0.666, 0.141), (0.664, 0.142)], 'cloth!'),  # Pantsu
        ([(0.612, 0.146), (0.612, 0.102), (0.639, 0.096), (0.642, 0.096), (0.648, 0.095), (0.65, 0.095), (0.653, 0.094), (0.656, 0.094), (0.659, 0.094), (0.662, 0.094), (0.662, 0.096), (0.662, 0.098), (0.662, 0.1), (0.619, 0.146)], 'cloth!'),  # Pantsu
        ([(0.665, 0.145), (0.667, 0.143), (0.669, 0.141), (0.671, 0.139), (0.673, 0.137), (0.675, 0.135), (0.677, 0.133), (0.695, 0.117), (0.697, 0.118), (0.696, 0.119), (0.694, 0.12), (0.693, 0.122), (0.692, 0.123), (0.69, 0.125), (0.686, 0.129), (0.684, 0.131), (0.681, 0.133), (0.668, 0.144), (0.666, 0.146)], 'cloth!'),  # Pantsu
    ],
    # Archaic (Armor_1043): Lower = cloth wraps (top) + leather sandals (bottom).
    'Armor_1043_Lower_Alb': [
        ([(0.0, 0.56), (1.0, 0.56), (1.0, 1.0), (0.0, 1.0)], 'leather'),
    ],
    # Royal Guard (Armor_179): Lower = cloth trousers (left/bottom) + leather boots (top-right).
    'Armor_179_Lower_Alb': [
        ([(0.0, 0.0), (0.58, 0.0), (0.58, 0.45), (0.0, 0.45)], 'leather'),
    ],
}


def base_kind_of(base: str) -> str | None:
    """Return the default material kind for an Armor_*_Alb base name, or None to leave it untouched."""
    if not base.startswith('Armor_') or not base.endswith('_Alb'):
        return None
    inner = base[len('Armor_'):-len('_Alb')]
    if SKIP_RE.search(inner):
        return None
    if EMISSIVE_RE.search(inner):
        return 'emissive'
    if GLASS_RE.search(inner):
        return 'glass'
    if GEM_RE.search(inner):
        return 'gem'
    if PLASTIC_RE.search(inner):
        return 'plastic'
    if LATEX_RE.search(inner):
        return 'latex'
    if METAL_RE.search(inner):
        return 'metal'
    if BONE_RE.search(inner):
        return 'bone'
    if STONE_RE.search(inner):
        return 'stone'
    if FUR_RE.search(inner):
        return 'fur'
    if SILK_RE.search(inner):
        return 'silk'
    if LEATHER_RE.search(inner):
        return 'leather'
    if RUBBER_RE.search(inner):
        return 'rubber'
    if WET_RE.search(inner):
        return 'wet'
    if SCALES_RE.search(inner):
        return 'scales'
    return 'cloth'


def write_tga(path: Path, rgba: np.ndarray) -> None:
    h, w, _ = rgba.shape
    hdr = bytearray(18)
    hdr[2] = 2
    hdr[12], hdr[13] = w & 255, w >> 8
    hdr[14], hdr[15] = h & 255, h >> 8
    hdr[16] = 32
    hdr[17] = 0x28  # 8-bit alpha, top-left origin
    bgra = rgba[..., [2, 1, 0, 3]]
    path.write_bytes(bytes(hdr) + bgra.tobytes())


def _bilinear(a: np.ndarray, n: int) -> np.ndarray:
    """Resize a 2D uint8 array to n x n with bilinear interpolation so diagonal edges stay smooth."""
    h, w = a.shape
    if (h, w) == (n, n):
        return a
    ys = (np.arange(n, dtype=np.float32) + 0.5) * (h / n) - 0.5
    xs = (np.arange(n, dtype=np.float32) + 0.5) * (w / n) - 0.5
    y0 = np.clip(np.floor(ys).astype(np.int32), 0, h - 1)
    x0 = np.clip(np.floor(xs).astype(np.int32), 0, w - 1)
    y1 = np.clip(y0 + 1, 0, h - 1)
    x1 = np.clip(x0 + 1, 0, w - 1)
    wy = np.clip(ys - y0, 0.0, 1.0)[:, None]
    wx = np.clip(xs - x0, 0.0, 1.0)[None, :]
    af = a.astype(np.float32)
    out = (af[np.ix_(y0, x0)] * (1 - wy) * (1 - wx) +
           af[np.ix_(y0, x1)] * (1 - wy) * wx +
           af[np.ix_(y1, x0)] * wy * (1 - wx) +
           af[np.ix_(y1, x1)] * wy * wx)
    return np.rint(out).astype(np.uint8)


def _fill_poly(pts_norm: list[tuple[float, float]], n: int = MAP_N) -> np.ndarray:
    """Scanline even-odd fill of a normalized polygon (0..1) on an n x n grid."""
    pts = np.asarray(pts_norm, np.float64) * n
    x0, y0 = pts[:, 0], pts[:, 1]
    x1, y1 = np.roll(x0, -1), np.roll(y0, -1)
    ys = np.arange(n) + 0.5
    cross = np.zeros((n, n + 1), np.int32)
    for ax, ay, bx, by in zip(x0, y0, x1, y1):
        if ay == by:
            continue
        lo, hi = min(ay, by), max(ay, by)
        rows = np.nonzero((ys >= lo) & (ys < hi))[0]
        if not len(rows):
            continue
        xs = ax + (ys[rows] - ay) * (bx - ax) / (by - ay)
        cols = np.clip(np.ceil(xs - 0.5), 0, n).astype(np.int64)
        np.add.at(cross, (rows, cols), 1)
    return (np.cumsum(cross, axis=1)[:, :n] & 1).astype(bool)


def read_spm2(path: Path, n: int = MAP_N) -> tuple[np.ndarray, np.ndarray] | None:
    """Return (smoothness, metalness) uint8 arrays resized to n x n if path is a 2-channel _Spm, else None."""
    if not path.exists():
        return None
    try:
        t = txtg.Txtg.parse(path.read_bytes())
        mip = next((m for m in range(t.mips) if max(t.mip_size(m)) <= n), t.mips - 1)
        a = np.asarray(txtg.decode(t, mip))
    except Exception:
        return None
    if a.ndim != 3 or a.shape[-1] < 2:
        return None
    return _bilinear(a[..., 0], n), _bilinear(a[..., 1], n)


def _morph(mask: np.ndarray, r: int, op: str) -> np.ndarray:
    out = mask.copy()
    for _ in range(r):
        p = np.pad(out, 1, mode='edge')
        if op == 'erode':
            out = p[:-2, 1:-1] & p[2:, 1:-1] & p[1:-1, :-2] & p[1:-1, 2:] & out
        else:
            out = p[:-2, 1:-1] | p[2:, 1:-1] | p[1:-1, :-2] | p[1:-1, 2:] | out
    return out


def _read_alb(path: Path, n: int = MAP_N) -> np.ndarray | None:
    """Decode the albedo texture to an n x n float32 RGB array (0..255) for edge snapping."""
    try:
        t = txtg.Txtg.parse(path.read_bytes())
        mip = next((m for m in range(t.mips) if max(t.mip_size(m)) <= n), t.mips - 1)
        a = np.asarray(txtg.decode(t, mip))
    except Exception:
        return None
    if a.ndim == 2:
        a = np.stack([a, a, a], axis=-1)
    rgb = a[..., :3]
    if rgb.shape[:2] != (n, n):
        rgb = np.stack([_bilinear(rgb[..., c], n) for c in range(3)], axis=-1)
    return rgb.astype(np.float32)


def _snap_metal(alb: np.ndarray, metal_u8: np.ndarray) -> np.ndarray:
    """Snap a low-res BC5 _Spm metalness mask onto the high-res albedo texture's own painted edges."""
    H, W = metal_u8.shape
    metal_raw = metal_u8.astype(np.float32) / 255.0
    raw_b = metal_raw > 0.5
    if not raw_b.any() or raw_b.all():
        return raw_b

    sure_c = ~_morph(raw_b, 18, 'dilate')
    base_m = _morph(metal_raw > 0.85, 6, 'erode')
    ring = _morph(raw_b, 22, 'dilate') & ~_morph(raw_b, 12, 'dilate')
    if ring.any() and base_m.any():
        bg_col = np.median(alb[ring], axis=0)
        bg_dist = np.linalg.norm(alb - bg_col, axis=-1)
        filtered = base_m & (bg_dist > 14.0)
        # Only drop background-colored seeds when metal is clearly distinct in color from the surrounding material;
        # otherwise (e.g. brass buckle next to brown leather) keep the interior _Spm seed intact.
        sure_m = filtered if filtered.sum() >= 0.40 * base_m.sum() else base_m
    else:
        sure_m = base_m
    if not sure_m.any():
        sure_m = _morph(metal_raw > 0.85, 2, 'erode')
    if not sure_m.any() or not sure_c.any():
        return raw_b

    band = ~(sure_m | sure_c)
    seed = np.where(sure_m, 1, np.where(sure_c, 0, -1)).astype(np.int8)
    label = seed.copy()
    dist = np.full((H, W), np.inf, np.float32)
    pq: list[tuple[float, int, int, int]] = []
    ys, xs = np.nonzero(band)
    for y, x in zip(ys.tolist(), xs.tolist()):
        for dy, dx in ((-1, 0), (1, 0), (0, -1), (0, 1)):
            ny, nx = y + dy, x + dx
            if 0 <= ny < H and 0 <= nx < W and seed[ny, nx] >= 0:
                c = 0.02 + float(np.sum((alb[y, x] - alb[ny, nx]) ** 2))
                if c < dist[y, x]:
                    dist[y, x] = c
                    heapq.heappush(pq, (c, y, x, int(seed[ny, nx])))

    visited = np.zeros((H, W), bool)
    while pq:
        c, y, x, lbl = heapq.heappop(pq)
        if visited[y, x]:
            continue
        visited[y, x] = True
        label[y, x] = lbl
        for dy, dx in ((-1, 0), (1, 0), (0, -1), (0, 1)):
            ny, nx = y + dy, x + dx
            if 0 <= ny < H and 0 <= nx < W and band[ny, nx] and not visited[ny, nx]:
                nc = c + 0.02 + float(np.sum((alb[ny, nx] - alb[y, x]) ** 2))
                if nc < dist[ny, nx]:
                    dist[ny, nx] = nc
                    heapq.heappush(pq, (nc, ny, nx, lbl))
    return label == 1


def build_map(base_kind: str, regions: list[tuple[list[tuple[float, float]], str]],
              spm2: tuple[np.ndarray, np.ndarray] | None,
              alb: np.ndarray | None = None) -> np.ndarray:
    """Build an RGBA8 MAP_N x MAP_N material map (R = kind*255/31, G = gloss*255/7, A = 255)."""
    kind = np.full((MAP_N, MAP_N), KIND_ID[base_kind], np.uint8)
    gloss = np.zeros((MAP_N, MAP_N), np.uint8)

    for poly, rkind in regions:
        if not rkind.endswith('!'):
            kind[_fill_poly(poly, MAP_N)] = KIND_ID[rkind]

    if spm2 is not None:
        smooth, metal = spm2
        is_metal = _snap_metal(alb, metal) if alb is not None else (metal > 128)
        kind[is_metal] = KIND_ID['metal']
        # Map metal smoothness gently to gloss 4..7 (3-bit gloss) so brushed vs polished metal keeps its look.
        mg = np.rint(4.0 + (smooth.astype(np.float32) / 255.0) * 3.0).astype(np.uint8)
        gloss[is_metal] = np.clip(mg[is_metal], 4, 7)

    # Regions marked with '!' override the _Spm metal mask (a part the mask calls metal that is cloth or leather).
    for poly, rkind in regions:
        if rkind.endswith('!'):
            m = _fill_poly(poly, MAP_N)
            kind[m] = KIND_ID[rkind[:-1]]
            gloss[m] = 0

    px = np.zeros((MAP_N, MAP_N, 4), np.uint8)
    px[..., 0] = np.rint(kind.astype(np.float32) * (255.0 / 31.0)).astype(np.uint8)
    px[..., 1] = np.rint(gloss.astype(np.float32) * (255.0 / 7.0)).astype(np.uint8)
    px[..., 3] = 255
    return px


# Hardware islands in the 512-square UV layout. Each box includes the bevel and the
# back faces, which the painted specular masks often omit. Coordinates are x0, y0, x1, y1.
HYLIAN_HARDWARE = {
    # CapeBTie (both ends and the twisted centre), both cape tips, and their side faces.
    'Armor_1152_Mant_Alb': [(248, 0, 353, 100), (449, 16, 509, 122)],
    # Waist buckle and tongue. BeltC shares the sheet below the buckle.
    'Armor_001_Belt_A_Alb': [(180, 0, 225, 170), (230, 0, 506, 250)],
    # Chest harness buckle with its right side edge (up to x 389), rivets and the whole pin. The T-shaped piece
    # below the buckle is the strap's leather loop.
    'Armor_001_Belt_B_Alb': [(251, 0, 391, 165), (386, 0, 500, 101), (391, 88, 416, 158)],
    # Lower belt buckle, twin pins and side fittings, down to the fitting's thin end strip.
    'Armor_001_Belt_C_Alb': [(242, 0, 512, 377), (351, 381, 512, 505)],
    # Cuff rims and fasteners. The glove and the straps crossing each cuff are leather.
    'Armor_001_Upper_Alb': [(96, 334, 148, 417)],
}


def hylian_map(base: str) -> np.ndarray:
    # Preserve the tunic's chainmail and the original cloth/leather boundaries. The
    # specular texture marks most of the wrist as metal, so use the model layout here.
    px = build_map(base_kind_of(base), OUTFIT_REGIONS.get(base, []), None)
    metal = px[..., 0] == round(KIND_ID['metal'] * 255 / 31)
    for x0, y0, x1, y1 in HYLIAN_HARDWARE[base]:
        metal[y0:y1, x0:x1] = True
    if base == 'Armor_001_Upper_Alb':
        # Recessed leather panel inside the raised rim of both wrist guards.
        inset = [(114, 345), (124, 345), (136, 347), (134, 361), (133, 376),
                 (135, 388), (137, 403), (125, 406), (115, 405), (108, 389),
                 (105, 376), (108, 360)]
        metal[_fill_poly([(x / 512, y / 512) for x, y in inset])] = False

    # As in gerudo_map, alpha selects a flat metal mark. Interpolating kind IDs
    # directly would produce a thin silk band between leather and the buckle.
    # Use the surrounding material under the cutout too, including the leather
    # beneath the wrist hardware, so filtering keeps the visible strap leather.
    backing = 'cloth' if base == 'Armor_1152_Mant_Alb' else 'leather'
    px[..., 0][metal] = round(KIND_ID[backing] * 255 / 31)
    px[..., 3] = np.where(metal, 0, 255)
    return px


# The undyed Gerudo textures separate gold from the dark fabric and coloured inlays.
# Reuse that mask across dyes, so yellow dye cannot turn a skirt into metal.
GERUDO_TRIM = {'Armor_115_Cloth_Alb', 'Armor_115_Accs_Alb'}

# Polished natural stone set in the gold, as x0, y0, x1, y1 in the 512-square layout: whatever is not gold inside.
GERUDO_STONES = {
    # The peacock inlay shared by the sash pendants and the shoes, the earring's inlays and its blue drop.
    'Armor_115_Accs_Alb': [(0, 244, 52, 390), (186, 262, 276, 388), (304, 285, 336, 332)],
    # The blue drop on the crown.
    'Armor_115_Cloth_Alb': [(376, 484, 398, 512)],
}
STONE_GLOSS = 6  # the plain stone kind is dry rock; this gloss gives a polished one


def gerudo_map(base: str, alb: np.ndarray) -> np.ndarray:
    r, g, b = alb.transpose(2, 0, 1)
    gold = (r > 45) & (g > r * 0.39) & (g < r * 0.9) & (b < g * 0.65)
    kind = np.full(r.shape, KIND_ID['cloth'], np.uint8)
    if base == 'Armor_115_Cloth_Alb':
        # Shoes use the lower left below the belt. The gold-coloured heels have their own UVs at lower right.
        y, x = np.indices(r.shape)
        shoes = (x < 0.34 * r.shape[1]) & (y >= 0.755 * r.shape[0])
        heels = (x > 0.82 * r.shape[1]) & (y > 0.86 * r.shape[0])
        kind[shoes | heels] = KIND_ID['leather']
        gold[heels] = False
        # The inner side faces of the top collapse onto lines in the 512-square UV layout.
        # Cover the gold-facing edges by two texels so filtering cannot stripe the rim.
        rim = [(362, 349), (361, 363), (362, 375), (365, 387), (367, 396), (370, 400),
               (330, 400), (323, 402), (323, 406), (325, 410), (330, 414), (339, 425),
               (345, 431), (355, 438), (340, 446), (331, 453), (321, 457)]
        for (u, v), (end_u, end_v) in zip(rim, rim[1:]):
            dx, dy = end_u - u, end_v - v
            left, right = min(u, end_u) - 3, max(u, end_u) + 3
            top, bottom = min(v, end_v) - 3, max(v, end_v) + 3
            patch = gold[top:bottom, left:right]
            iy, ix = np.indices(patch.shape)
            a, b = ix + left + 0.5 - u, iy + top + 0.5 - v
            t = np.clip((a * dx + b * dy) / (dx * dx + dy * dy), 0, 1)
            patch |= (a - t * dx)**2 + (b - t * dy)**2 <= 4
    # Red stones (the chest stone, the hip and crown emblems) are gem. The pink flag stays cloth.
    red = (r > 40) & (g < r * 0.5) & (alb[..., 2] < r * 0.75)   # b is reused by the rim loop above
    stone = np.zeros(r.shape, bool)
    for x0, y0, x1, y1 in GERUDO_STONES.get(base, []):
        stone[y0:y1, x0:x1] = ~gold[y0:y1, x0:x1]
    if base == 'Armor_115_Cloth_Alb':
        # The skirt pendant's red cabochon, with the highlight painted on it in gold.
        y, x = np.indices(r.shape)
        stone |= ((x + 0.5 - 218.4) / 5.2)**2 + ((y + 0.5 - 118.6) / 6.4)**2 <= 1
        # The shoes' insole takes its colour from a few texels inside the crown's emblem.
        insole = np.zeros(r.shape, bool)
        insole[20:33, 285:292] = True
        kind[insole] = KIND_ID['leather']
        gold[insole] = red[insole] = False
    red &= ~stone
    gold &= ~(red | stone)
    gloss = np.zeros(r.shape, np.uint8)
    for mask, name, shine in ((red, 'gem', 0), (stone, 'stone', STONE_GLOSS)):
        # The mark also runs two texels under the surrounding gold, where alpha shows metal, so filtering at the
        # gold rim never blends cloth into the stone.
        near = mask.copy()
        for _ in range(2):
            grow = near.copy()
            grow[1:] |= near[:-1]; grow[:-1] |= near[1:]; grow[:, 1:] |= near[:, :-1]; grow[:, :-1] |= near[:, 1:]
            near = grow
        near = mask | (near & gold)
        kind[near], gloss[near] = KIND_ID[name], shine
    # The game filters the map. A red transition from cloth (1) to metal (4) would
    # decode as leather (2) and silk (3). Alpha selects the flat metal mark instead.
    px = np.zeros((*r.shape, 4), np.uint8)
    px[..., 0] = np.rint(kind.astype(np.float32) * (255.0 / 31.0)).astype(np.uint8)
    px[..., 1] = np.rint(gloss.astype(np.float32) * (255.0 / 7.0)).astype(np.uint8)
    px[..., 3] = np.where(gold, 0, 255)
    return px


def make(tex_dirs: list[Path], out: Path) -> dict[str, int]:
    """Generate zgw-outfits.marks, zgw-outfits.maps, and outfit-*.tga in out."""
    out.mkdir(parents=True, exist_ok=True)
    # Later dirs in tex_dirs override earlier ones (e.g. patch over ZGW).
    by_name: dict[str, Path] = {}
    for d in tex_dirs:
        if not d.is_dir():
            continue
        for f in d.glob('Armor_*.txtg'):
            by_name[f.name] = f

    groups: dict[str, list[Path]] = defaultdict(list)
    for name, path in sorted(by_name.items()):
        if '_Alb' not in name:
            continue
        stem = name[:-5]
        base = stem.rsplit('.', 1)[0] if '.' in stem else stem
        if base.endswith('_Alb'):
            groups[base].append(path)

    mark_lines = ['# ZGW outfit flat material marks (generated by tools/zgw_outfit_maps.py)']
    map_lines = ['# ZGW outfit material maps (generated by tools/zgw_outfit_maps.py)']
    stats = defaultdict(int)

    for base, files in sorted(groups.items()):
        bkind = base_kind_of(base)
        if bkind is None:
            stats['skipped'] += 1
            continue

        spm_path = by_name.get(base[:-4] + '_Spm.txtg')
        spm2 = read_spm2(spm_path) if spm_path and base not in HYLIAN_HARDWARE else None
        regions = OUTFIT_REGIONS.get(base, [])

        undyed = by_name.get(base + '.0.txtg') if base in GERUDO_TRIM else None
        trim = _read_alb(undyed, MAP_N) if undyed else None
        use_map = bool(regions) or trim is not None or base in HYLIAN_HARDWARE
        if spm2 is not None:
            metal_frac = float((spm2[1] > 128).mean())
            if metal_frac >= 0.95:
                bkind = 'metal'
                spm2 = None
            elif metal_frac >= 0.005:
                use_map = True

        # Resolve content ids for all dye variants of this base texture.
        ids: list[str] = []
        for f in files:
            try:
                res = matl_index.content_id(f.read_bytes())
            except Exception:
                continue
            if res and res[0]:
                ids.append(f'{res[0]:016x}')
        ids = sorted(set(ids))
        if not ids:
            continue

        if use_map:
            tga_name = f'outfit-{base[:-4]}.tga'
            if base in HYLIAN_HARDWARE:
                pixels = hylian_map(base)
                # A brushed finish keeps the small buckles readable in shadow.
                mark_lines.extend(f'{cid} metal 4' for cid in ids)
            elif trim is not None:
                pixels = gerudo_map(base, trim)
                mark_lines.extend(f'{cid} metal 0' for cid in ids)
            else:
                alb = _read_alb(files[0], MAP_N) if spm2 is not None else None
                pixels = build_map(bkind, regions, spm2, alb)
            write_tga(out / tga_name, pixels)
            for cid in ids:
                map_lines.append(f'{cid} {tga_name}')
            stats['maps'] += 1
            stats['map_ids'] += len(ids)
        else:
            for cid in ids:
                mark_lines.append(f'{cid} {bkind} 0')
            stats['flat_bases'] += 1
            stats[f'kind_{bkind}'] += 1
            stats['mark_ids'] += len(ids)

    (out / 'zgw-outfits.marks').write_text('\n'.join(mark_lines) + '\n', encoding='utf-8')
    (out / 'zgw-outfits.maps').write_text('\n'.join(map_lines) + '\n', encoding='utf-8')
    return dict(stats)


def main() -> int:
    ap = argparse.ArgumentParser(description='Generate ZGW outfit material marks and maps.')
    ap.add_argument('--tex', type=Path, action='append', required=True, help='TexToGo folder(s), later overrides earlier')
    ap.add_argument('--out', type=Path, required=True, help='Output material-maps folder')
    args = ap.parse_args()
    stats = make(args.tex, args.out)
    print('zgw_outfit_maps:', stats)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
