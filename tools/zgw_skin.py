"""Clean and upgrade ZGW's skin textures for Zelda from the player's own ZGW files.

ZGW paints anatomy strokes (neck tendons, collarbones, curves under the breasts, ribs, waist lines, the spine, marks
beside it and at the top of the buttock cleft, knee and elbow marks) into the colour of Zelda's skin,
ZeldaV3_RaulSkin_Alb.0..17 and _Red_Alb. With the port's lighting they read as dark pen lines
(docs/agents/symptoms.md). This tool reads the player's ZGW files and writes a small mod that loads above ZGW:

- colour: the chosen stroke groups are filled from the skin around them (a normalised Gaussian fill with a feathered
  edge, which also takes the light rim beside each stroke), the same mask in every variant (a patterned one is filled
  one colour at a time, so the pattern's edges stay sharp); then the painted light
  goes the same way (groups 10 to 12): the highlight ovals on the breasts, the light spots on the buttocks and what
  the stroke fill leaves at the collarbones and the breast fold are removed, and the shade painted under the breasts
  is halved, since the port's lighting, ambient occlusion and ray tracing light those shapes from the mesh;
- navel: ZGW draws it as a grey-brown dot over a pale patch, on the lower edge of the hollow the body mesh and the
  normal map have, so smooth lighting shows two marks; group 20 fills both and shades the hollow itself, in each skin
  tone's own hue;
- normal map, ambient occlusion and specular: scaled to the colour's size with a Lanczos filter, which keeps their
  edges sharp (no smoothing on top); --shape N also draws the removed strokes into the normal map as soft grooves
  and ridges (off by default);
- face: the blush mask (ZeldaV3_Head_Red_Alb) has five dark hatching strokes across its cheek band, which the game
  draws as striped blush; group 13 fills them from the band around them, so the blush stays and the stripes go;
- face: the face colour (ZeldaV3_Head_Alb.0..17, 512) is enlarged to 2048, the blush mask to 1024 and the face
  occlusion (Head_AO, 256) to 1024, with the hard edges of brows, lashes, lips and markings kept one pixel wide and the
  soft shading left soft (imgops.upscale_crisp); group 15. Its eyelid creases are redrawn at one grey, the right one
  as the left one mirrored, so the game's three-bit reading of the map keeps each one line (CREASE), and the crease
  painted in the face colour is filled from the skin around it, so the occlusion map alone draws it (ALB_CREASE);
- teeth: ZGW tints the whole face map for each skin tone, teeth included, so they are grey or near black; group 16
  paints them in ZGW's own eye white in every variant but the near-black shadow skins;
- eyes: each eye colour (ZeldaV3_Eyeball_L/R_Alb.0..20, 128x128) is redrawn at 512x512 with clean circles, ellipse
  and shape edges and ZGW's own iris colours inside them (tools/zgw_eyes.py); group 14;
- nails: the normal maps' deep grooves keep 30 % of their depth, faint lengthwise ridges as on a healthy nail;
  group 17;
- face shape (models): ZGW bends the face mesh's normals toward the viewer for cel shading, so without it the face
  looks flat; tools/zgw_face.py turns them part of the way (--face-share) toward the mesh's own shape in every model
  that carries Zelda's face, and mends the occlusion layout above her left eye, where the crease bent; group 18;
- material maps: how glossy each part of her skin is and which parts are thin (ears, nose wings, hands), for the
  renderer's material layer, written to <out>/material-maps with a list naming every skin tone's texture
  (tools/zgw_matmaps.py), plus outfit marks and maps (tools/zgw_outfit_maps.py); group 19;
- every texture gets a full mip chain (ZGW ships one level), as the game's own textures have; Zelda's other maps
  with one level (the red masks, the arm pattern, the nails) are written again unchanged
  with their mips, so they stop shimmering at a distance.

No ZGW pixels or vertices are stored here: the strokes are found in the player's file by the detector below, inside the group
boxes, which are coordinates on ZGW's 2048 UV layout. The mod is written to --out as <out>/romfs/TexToGo/ and
<out>/romfs/Model/, a folder
any loader takes (the port's mods folder, TKMM, an emulator) placed above ZGW.

    python tools/zgw_skin.py --zgw "<mods>/ZGW" --out "<mods>/ZGW Clean Skin" [--size 4096] [--groups 1,2,...]
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import imgops  # noqa: E402
import txtg  # noqa: E402
import zgw_eyes  # noqa: E402
import zgw_face  # noqa: E402
import zgw_matmaps  # noqa: E402
import zgw_outfit_maps  # noqa: E402

SKIN = "ZeldaV3_RaulSkin"
# The ZGW files the boxes were measured on (sha256 of ZeldaV3_RaulSkin_Alb.0.txtg). Another file still runs, with a
# warning, and each group must then find its strokes on both halves or it is left out.
KNOWN_ALB0 = {"29b39a7f913c97792352efaf87c1ae94094ba84c9014294b689714207292e8c3": "ZGW 2025 (measured)"}

# Stroke groups on the 2048 layout: boxes (x0, y0, x1, y1) a stroke's centroid must fall in, the smallest bounding
# side a stroke has (to leave nipples, navel and fingers out), the fill radius, and the shape the normal map gets
# back (+1 ridge, -1 groove, 0 none). The names say where each group's strokes lie on the body: the layout was mapped
# to the body mesh (bind pose) with ZGW's own UVs. The back is split at the spine, one half beside each side of the
# chest; the arms lie at the bottom centre and the legs along the left and right edges.
GROUPS = {
    1: ("neck tendons", [(975, 100, 1075, 192)], 40, 11, +1),
    2: ("collarbones", [(930, 195, 1115, 262)], 30, 15, +1),
    3: ("curves under the breasts", [(840, 360, 1210, 485)], 80, 11, -1),
    4: ("ribs below the chest", [(880, 490, 1170, 532)], 30, 11, -1),
    5: ("waist lines beside the belly", [(825, 625, 1222, 672)], 30, 11, -1),
    6: ("the line down the spine", [(465, 255, 660, 635), (1390, 255, 1585, 635)], 100, 11, -1),
    7: ("arcs beside the top of the spine", [(545, 300, 632, 345), (1415, 300, 1502, 345)], 40, 11, +1),
    8: ("marks at the top of the buttock cleft", [(480, 600, 632, 712), (1418, 600, 1572, 712)], 12, 9, 0),
    9: ("marks on the knees and behind the elbows",
        [(200, 1535, 500, 1645), (830, 1600, 1215, 1645), (1540, 1535, 1840, 1645)], 18, 9, 0),
}

# Painted light on the 2048 layout, found after the strokes are filled: boxes, what is taken (light: brighter than
# the skin around; any: any colour off it), the share of it removed (1 all, 0.5 half), the mask's growth in pixels.
PAINT = {
    10: ("highlights on the breasts and the buttocks",
         [(880, 278, 942, 347), (1106, 278, 1168, 347), (612, 734, 668, 790), (1380, 734, 1436, 790)], "light", 1.0, 4),
    11: ("stroke leftovers at the collarbones and the breast fold", [(935, 140, 1115, 240), (990, 446, 1058, 490)],
         "any", 1.0, 4),
    12: ("shade under the breasts", [(852, 404, 1018, 474), (1030, 404, 1196, 474)], "any", 0.5, 6),
    20: ("navel drawn below its hollow", [(1008, 622, 1040, 656)], "any", 1.0, 4),
}
# Group 20: ZGW draws the navel as a hard grey-brown dot (rows 630-641) over a pale patch (to row 647), for the cel look.
# The hollow itself, in the body mesh and in the normal map, is deepest at rows 626 to 628, so with smooth shading the dot
# lies on the hollow's lower edge, about 9 mm too low, and reads as a second mark. Both go (PAINT), and a soft shade
# goes where the hollow is: its centre (x, y), its half width and half height, how soft its edge is (texels), and how
# dark its middle gets. The shade keeps each skin tone's own hue and deepens it, as light that bounced off skin does.
NAVEL = (20, (1024.0, 627.0), (3.0, 4.5), 1.8, 0.62)


def find_strokes(rgb: np.ndarray, groups: list[int]) -> dict[int, tuple[np.ndarray, int]]:
    """Per group, (uint8 mask of its strokes on rgb, stroke count): dark thin lines against a 25-pixel median of the
    skin, away from the edges of the UV islands, whose centroid lies in one of the group's boxes. Works on a crop
    around each box (the median is too costly for the whole texture)."""
    lum = rgb[..., :3].astype(np.float32).mean(2)
    H, W = lum.shape
    out = {}
    for g in groups:
        _, boxes, min_side, _, _ = GROUPS[g]
        m = np.zeros((H, W), np.uint8)
        hits = 0
        for x0, y0, x1, y1 in boxes:
            # crop: the box, 48 px for strokes reaching out of it, 16 more for the filters' reach
            cx0, cy0, cx1, cy1 = max(0, x0 - 64), max(0, y0 - 64), min(W, x1 + 65), min(H, y1 + 65)
            L = lum[cy0:cy1, cx0:cx1]
            inner = imgops.erode_box(L > 20, 9)
            bg = imgops.median(L.astype(np.uint8), 25).astype(np.float32)
            cand = ((bg - L) > 3) & (inner > 0)
            ix0, iy0 = max(0, x0 - 48 - cx0), max(0, y0 - 48 - cy0)
            ix1, iy1 = min(cand.shape[1], x1 + 49 - cx0), min(cand.shape[0], y1 + 49 - cy0)
            sub = cand[iy0:iy1, ix0:ix1]
            lab, n = imgops.label(sub)
            for i in range(1, n + 1):
                ys, xs = np.nonzero(lab == i)
                w, h = np.ptp(xs) + 1, np.ptp(ys) + 1
                if len(xs) < 20 or max(w, h) < max(14, min_side):
                    continue
                gx, gy = xs.mean() + ix0 + cx0, ys.mean() + iy0 + cy0
                if x0 <= gx <= x1 and y0 <= gy <= y1:
                    m[ys + iy0 + cy0, xs + ix0 + cx0] = 1
                    hits += 1
        out[g] = (m, hits)
    return out


# Group 13: hatching in the face's blush mask, on its 512 layout (x0, y0, x1, y1).
BLUSH = (13, "blush hatching on the cheeks", "ZeldaV3_Head_Red_Alb.txtg", (55, 362, 182, 402))
EYES = (14, "eyes redrawn at 4x")
# Group 15: the face colour (ZeldaV3_Head_Alb.*, 512) enlarged 4x and its blush mask (Head_Red_Alb) 2x, with the hard
# edges of brows, lashes, lips and markings kept crisp (imgops.upscale_crisp); the soft painted shading stays soft.
FACE = (15, "face colour at 4x, blush mask at 2x, occlusion at 4x, crisp edges", 512, 4, 2)
FACE_AO = ("ZeldaV3_Head_AO.txtg", 256, 4)   # hard shapes (lips, brows, ear swirls, island edges): 256 -> 1024
# The eyelid creases in Head_AO (256 layout): the left crease's box, the face's mirror axis, and the one grey the
# redrawn creases take. The game keeps only the top three bits of this map (the G-buffer's normal.z; cel_off.frag main
# reads them as char_ao), so ZGW's creases, painted 117..150 and lighter toward their thin ends, cross a step along
# their length and show as dashes. Redrawn at one grey inside a step (80: 64..95 by the top bits, 73..109 as 224ths)
# they stay one line, thinning by width alone. The right crease is the left one mirrored: ZGW's own right crease has a
# notch in its upper edge, and the face map is symmetric about x = 128 (measured: mean mirror error 0.8 levels).
# The grey is 80 (step 2 of the three bits, 64..95), one step darker than ZGW's: the crease painted in the face colour
# goes (ALB_CREASE), and step 2 darkens about as much as that colour crease and a step-3 occlusion crease together.
CREASE = ((85, 50, 128, 72), 128.0, 80.0)
# The eyelid crease painted in the face colour (Head_Alb.*, 512 layout): its box (x0, y0, x1, y1). Both eyes read one
# half-face colour map, but ZGW's face mesh (ZGW_Face, measured in Armor_001_Head_A) maps a strip near the inner end of
# one eye's crease to colour texels up to 15 rows off the other eye's (measured by baking the colour map, through the
# mesh's first UV set, into the occlusion map's layout, its second set: mesh and second set are exactly symmetric).
# That eye's colour crease shows a bump and a second, wobbling line over the occlusion crease. The colour crease is
# filled from the skin around it, and Head_AO, which spans the whole face, draws both creases.
ALB_CREASE = (266, 88, 400, 126)


# Group 16: the teeth. ZGW makes its skin tones by tinting the whole face map, teeth included, so they are mid grey on
# the default tone (112 where the eye whites are 160) and near black on dark tones. The teeth shape is found in
# Head_Alb.0 inside TEETH's box (512 layout) as the neutral grey pixels, and painted in the eye white of the player's
# Eyeball_L_Alb.0 in every variant whose skin is not near black (those read as deliberate shadow skins), keeping the
# two shades of ZGW's drawing.
TEETH = (16, "teeth in the eye white on every skin tone", (0, 284, 100, 336))


def teeth_mask(head0: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """(alpha, shade) at head0's size (512 or an enlargement of it): alpha 0..1 over the teeth, shade the teeth's
    brightness relative to their main tone (1 for the main tone, below for the darker upper strip). Read from the
    enlarged map when the face is enlarged: its edges are smooth, ZGW's 512 texels carry compression noise."""
    k = head0.shape[0] // 512
    x0, y0, x1, y1 = (v * k for v in TEETH[2])
    rgb = head0[..., :3].astype(np.float32)
    lum = rgb.mean(2)
    chroma = rgb.max(2) - rgb.min(2)
    m = np.zeros(lum.shape, bool)
    m[y0:y1, x0:x1] = (chroma[y0:y1, x0:x1] < 14) & (lum[y0:y1, x0:x1] > 60)
    if m.sum() < 200 * k * k:
        return np.zeros(lum.shape, np.float32), np.ones(lum.shape, np.float32)
    vals, counts = np.unique(np.round(lum[m]), return_counts=True)
    main = float(vals[np.argmax(counts)])
    # coverage from ZGW's own anti-aliasing: the teeth are grey (no chroma) and what surrounds them is coloured, so an
    # edge texel's chroma against the surroundings' says how much of it is tooth
    ring = imgops.dilate_disk(m, 2 * k).astype(bool) & ~m
    ring[:y0] = ring[y1:] = False
    bg = float(np.median(chroma[ring])) if ring.any() else 40.0
    near = imgops.dilate_disk(m, k).astype(bool)
    alpha = np.where(near, np.clip(1 - chroma / max(bg, 8.0), 0, 1), 0).astype(np.float32)
    # shade: the brightness of the nearest whole tooth texels, so edge texels keep their tone without the dark mix
    w = imgops.gaussian(m.astype(np.float32), k)
    shade = imgops.gaussian(np.where(m, lum, 0).astype(np.float32), k) / np.maximum(w, 1e-3) / main
    shade = np.where(m, lum / main, shade)
    return alpha, np.clip(shade, 0.5, 1.0).astype(np.float32)


def eye_white(src: Path) -> np.ndarray:
    """The most common bright neutral colour of Eyeball_L_Alb.0 (ZGW's eye white), or a light grey without one."""
    p = src / "ZeldaV3_Eyeball_L_Alb.0.txtg"
    if p.is_file():
        rgb = txtg.decode(txtg.Txtg.parse(p.read_bytes()))[..., :3].reshape(-1, 3).astype(np.int32)
        ok = (rgb.max(1) - rgb.min(1) < 14) & (rgb.mean(1) > 110)
        if ok.sum() > 50:
            vals, counts = np.unique(rgb[ok] // 4 * 4, axis=0, return_counts=True)
            return vals[np.argmax(counts)].astype(np.float32) + 2
    return np.array([160, 160, 160], np.float32)


def paint_teeth(img: np.ndarray, alpha: np.ndarray, shade: np.ndarray, white: np.ndarray) -> np.ndarray:
    k = img.shape[0] // 512
    skin = img[200 * k:320 * k, 160 * k:352 * k, :3].reshape(-1, 3).astype(np.float32).mean(0)
    if skin.mean() < 45:
        return img
    rgb = img[..., :3].astype(np.float32)
    teeth = white[None, None, :] * shade[..., None]
    rgb = rgb + alpha[..., None] * (teeth - rgb)
    return np.dstack([np.clip(rgb + 0.5, 0, 255).astype(np.uint8), img[..., 3:]])


# Group 17: the nails' normal maps (ZeldaV3_RaulSkinNailUpper/Lower_Nrm, 256) cover every nail in deep, evenly spaced
# grooves, which read as damaged nails. A healthy nail is mostly smooth with faint lengthwise ridges, and game nails
# carry them as a weak detail layer: the grooves (detail finer than a Gaussian of NAILS[2] texels) keep NAILS[3] of
# their depth. Each nail stays contained: the flat map around the nails is left exactly as ZGW has it, the blur only
# averages texels of the same nail, and within NAILS[4] texels of a nail's outline the rim's slope across the outline
# is kept whole, so the outline stays as sharp as ZGW drew it while the groove ends there soften too.
FACE_SHAPE = (18, "face shading from the mesh's shape, crease above the left eye mended")
MATERIAL_MAPS = (19, "material maps: gloss per skin region, thin ears, nose wings and hands")
NAILS = (17, "nail grooves softened to faint ridges, outlines kept", 3.0, 0.3, 2.0)


def nail_islands(xy: np.ndarray) -> np.ndarray:
    """The nails on a nail normal map: texels away from the map's flat value, with the gaps between groove ends
    closed and the holes filled (1 = nail)."""
    v = xy.astype(np.float32)
    flat = np.median(v.reshape(-1, 2), 0)
    on = (np.abs(v - flat).max(-1) > 6).astype(np.uint8)
    on = imgops.erode_box(imgops.dilate_disk(on, 2), 5) | on
    lab, _ = imgops.label(1 - on)
    outside = set(np.unique(np.r_[lab[0], lab[-1], lab[:, 0], lab[:, -1]]).tolist()) - {0}
    return (~np.isin(lab, list(outside))).astype(np.uint8)


def soften_nails(xy: np.ndarray) -> np.ndarray:
    m = nail_islands(xy)
    mf = m.astype(np.float32)[..., None]
    v = xy.astype(np.float32) / 127.5 - 1
    # the blur weighted by the nail mask: no flat map is averaged into a nail's edge
    low = imgops.gaussian(v * mf, NAILS[2]) / np.maximum(imgops.gaussian(mf, NAILS[2]), 1e-3)
    soft = low + NAILS[3] * (v - low)
    # texels from the outline inward (1 on the outline), and the outline's direction
    depth = np.zeros(m.shape, np.float32)
    cur = m
    while cur.any():
        depth += cur
        cur = imgops.erode_box(cur, 3) & cur
    inner = np.clip((depth - NAILS[4]) / 2, 0, 1)[..., None]
    gm = imgops.gaussian(mf[..., 0], 1.5)
    g = np.dstack([np.gradient(gm, axis=1), np.gradient(gm, axis=0)])
    across = g / np.maximum(np.linalg.norm(g, axis=-1, keepdims=True), 1e-6)
    rim = ((v - soft) * across).sum(-1, keepdims=True) * across
    v = np.where(mf > 0, soft + (1 - inner) * rim, v)
    return np.clip((v + 1) * 127.5 + 0.5, 0, 255).astype(np.uint8)


def face_up(img: np.ndarray, scale: int, strokes: bool = False) -> np.ndarray:
    return np.clip(imgops.upscale_crisp(img, scale, strokes=strokes) + 0.5, 0, 255).astype(np.uint8)


def crease_edges(img: np.ndarray, box: tuple[int, int, int, int]) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """The crease in `box` (256 layout) of a Head_AO of any size, as (x, top, bottom) in 256-layout units: per texel
    column, the rows where the stroke is half its darkest in that column (sub-texel), smoothed along the crease with a
    Gaussian of 2 units so the edges are even curves. Columns lighter than 30 levels below white hold no stroke."""
    s = img.shape[0] / 256
    x0, y0, x1, y1 = (int(round(v * s)) for v in box)
    r = 255.0 - img[y0:y1, x0:x1].astype(np.float64)
    xs, tops, bots = [], [], []
    for i in range(x1 - x0):
        c = r[:, i]
        k = int(c.argmax())
        if c[k] < 30:
            continue
        h = c[k] / 2
        a = b = k
        while a > 0 and c[a - 1] >= h:
            a -= 1
        while b < len(c) - 1 and c[b + 1] >= h:
            b += 1
        ta = a - (c[a] - h) / (c[a] - c[a - 1]) if a > 0 else a - 0.5
        tb = b + (c[b] - h) / (c[b] - c[b + 1]) if b < len(c) - 1 else b + 0.5
        xs.append((x0 + i + 0.5) / s)
        tops.append((y0 + ta + 0.5) / s)
        bots.append((y0 + tb + 0.5) / s)
    x = np.array(xs)
    w = np.exp(-((x[:, None] - x[None, :]) ** 2) / (2 * 2.0 ** 2))
    w /= w.sum(1, keepdims=True)
    return x, w @ np.array(tops), w @ np.array(bots)


def draw_creases(img: np.ndarray, edges: tuple[np.ndarray, np.ndarray, np.ndarray]) -> np.ndarray:
    """`img` (a Head_AO level, uint8) with both crease boxes cleared to white and the crease drawn at CREASE's grey in
    the left box and mirrored about CREASE's axis in the right one: coverage from four samples across each texel
    column and the exact span down it. The last 5 units at each end narrow to a point, but never below 2 texels at
    this size: some texel of every column is then fully inside and reaches the crease's step (a softer texel, under
    93% coverage, lands on the next step up and is lost). At 256 and less a texel is either in the crease or not, and
    1.1 texels is enough."""
    box, axis, grey = CREASE
    s = img.shape[0] / 256
    out = img.astype(np.float32)
    x0, y0, x1, y1 = (int(round(v * s)) for v in box)
    out[y0:y1, x0:x1] = 255
    out[y0:y1, int(round((2 * axis - box[2]) * s)):int(round((2 * axis - box[0]) * s))] = 255
    x, top, bot = edges
    ys = np.arange(img.shape[0], dtype=np.float32) + 0.5
    for mirror in (False, True):
        cx = 2 * axis - x[::-1] if mirror else x
        ct, cb = (top[::-1], bot[::-1]) if mirror else (top, bot)
        for col in range(int(np.floor(cx[0] * s)), int(np.ceil(cx[-1] * s))):
            cov = np.zeros_like(ys)
            for f in (0.125, 0.375, 0.625, 0.875):
                xu = (col + f) / s
                if xu < cx[0] or xu > cx[-1]:
                    continue
                t, b = np.interp(xu, cx, ct) * s, np.interp(xu, cx, cb) * s
                taper = np.clip(min(xu - cx[0], cx[-1] - xu) / 5.0, 0, 1)
                mid, half = (t + b) / 2, max((b - t) / 2 * np.sqrt(taper), 0.55 if s <= 1 else 1.0)
                cov += np.clip(np.minimum(ys - (mid - half) + 0.5, (mid + half) - ys + 0.5), 0, 1) / 4
            if s <= 1:
                cov = (cov >= 0.5).astype(np.float32)
            out[:, col] = np.minimum(out[:, col], 255 - cov * (255 - grey))
    return np.clip(out + 0.5, 0, 255).astype(np.uint8)


def erase_alb_crease(img: np.ndarray) -> np.ndarray:
    """img (a Head_Alb variant, 512, RGBA uint8) with the crease in ALB_CREASE's box filled from the skin around it:
    the pixels there more than 2.5 levels darker than a 31-pixel median of the luminance (the brows and lashes, far
    darker, are left), grown by 2 pixels."""
    x0, y0, x1, y1 = ALB_CREASE
    pad = 24
    c = img[y0 - pad:y1 + pad, x0 - pad:x1 + pad, :3].astype(np.float32).mean(2)
    d = imgops.median(np.clip(c, 0, 255).astype(np.uint8), 31).astype(np.float32) - c
    found = (d > 2.5) & (d < 60)
    found[:pad], found[-pad:], found[:, :pad], found[:, -pad:] = False, False, False, False
    if not found.any():
        return img
    m = np.zeros(img.shape[:2], np.uint8)
    m[y0 - pad:y1 + pad, x0 - pad:x1 + pad] = found
    rgb = fill(img[..., :3].astype(np.float32), imgops.dilate_disk(m, 2).astype(np.float32), sigma=6)
    return np.dstack([np.clip(rgb + 0.5, 0, 255).astype(np.uint8), img[..., 3]])


def face_ao_levels(up: np.ndarray) -> list[np.ndarray]:
    """Head_AO's mip chain with the creases redrawn (draw_creases) on every level of 256 and more; the smaller levels
    are halved from the 256 one, where the crease is about a texel and its steps no longer show."""
    edges = crease_edges(up, CREASE[0])
    levels = [draw_creases(up, edges)]
    while levels[-1].shape[0] > 256:
        levels.append(draw_creases(np.clip(_half(levels[-1].astype(np.float32)) + 0.5, 0, 255).astype(np.uint8), edges))
    return levels[:-1] + mips_plain(levels[-1])


def find_blush(img: np.ndarray) -> tuple[np.ndarray, int]:
    """(float mask, stroke count) of the dark strokes in the blush band: darker than a 15-pixel median of the band
    by more than 4 levels, at least 20 pixels each, inside BLUSH's box (which leaves the island edges out)."""
    x0, y0, x1, y1 = BLUSH[3]
    H, W = img.shape[:2]
    cx0, cy0, cx1, cy1 = max(0, x0 - 16), max(0, y0 - 16), min(W, x1 + 16), min(H, y1 + 16)
    L = img[cy0:cy1, cx0:cx1, :3].astype(np.float32).mean(2)
    cand = (imgops.median(np.clip(L, 0, 255).astype(np.uint8), 15).astype(np.float32) - L) > 4
    box = np.zeros_like(cand)
    box[y0 - cy0:y1 - cy0, x0 - cx0:x1 - cx0] = True
    lab, n = imgops.label(cand & box)
    m = np.zeros((H, W), np.uint8)
    hits = 0
    for i in range(1, n + 1):
        ys, xs = np.nonzero(lab == i)
        if len(xs) >= 20:
            m[ys + cy0, xs + cx0] = 1
            hits += 1
    return (imgops.dilate_disk(m, 2) if hits else m).astype(np.float32), hits


def find_paint(rgb: np.ndarray, g: int) -> tuple[np.ndarray, int]:
    """(float mask, boxes with a find) of group g's painted light on rgb (the stroke-filled colour): pixels in a box
    whose colour is more than 3 levels off the skin around them, that skin being a median over 124 pixels taken on a
    quarter-size crop (the patches are wider than the stroke median sees)."""
    _, boxes, kind, _, grow = PAINT[g]
    H, W = rgb.shape[:2]
    m = np.zeros((H, W), np.uint8)
    hits = 0
    for x0, y0, x1, y1 in boxes:
        cx0, cy0, cx1, cy1 = max(0, x0 - 96), max(0, y0 - 96), min(W, x1 + 96), min(H, y1 + 96)
        cx1, cy1 = cx0 + (cx1 - cx0) // 4 * 4, cy0 + (cy1 - cy0) // 4 * 4
        c = rgb[cy0:cy1, cx0:cx1, :3].astype(np.float32)
        h, w = c.shape[:2]
        bg = np.dstack([imgops.resize_up(imgops.median(np.clip(c[..., k].reshape(h // 4, 4, w // 4, 4).mean((1, 3)),
                                                                0, 255).astype(np.uint8), 31).astype(np.float32),
                                         w, h) for k in range(3)])
        d = c - bg
        lum = d @ np.array([0.299, 0.587, 0.114], np.float32)
        off = lum > 2.5 if kind == "light" else np.sqrt((d * d).sum(2)) > 3
        inner = imgops.erode_box(c.mean(2) > 20, 9) > 0
        box = np.zeros((h, w), bool)
        box[y0 - cy0:y1 - cy0, x0 - cx0:x1 - cx0] = True
        found = off & inner & box
        if found.sum() >= 30:
            m[cy0:cy1, cx0:cx1] |= found.astype(np.uint8)
            hits += 1
    return (imgops.dilate_disk(m, grow) if m.any() else m).astype(np.float32), hits


def shade_navel(rgb: np.ndarray) -> np.ndarray:
    """rgb (2048 layout, the drawn navel filled) with NAVEL's shade in the hollow."""
    _, (cx, cy), (rx, ry), soft, dark = NAVEL
    r = int(np.ceil(max(rx, ry) + 4 * soft)) + 1
    x0, y0 = int(cx) - r, int(cy) - r
    ys, xs = np.mgrid[y0:y0 + 2 * r + 1, x0:x0 + 2 * r + 1].astype(np.float32) + 0.5
    # texels outside the ellipse, measured along its narrow side; a smooth fall-off from the rim both ways
    d = (np.hypot((xs - cx) / rx, (ys - cy) / ry) - 1) * rx
    w = (0.5 - 0.5 * np.tanh(d / soft))[..., None]
    out = rgb.copy()
    c = out[y0:y0 + 2 * r + 1, x0:x0 + 2 * r + 1]
    hue = np.sqrt(c / np.maximum(c.max(2, keepdims=True), 1))   # 1 for the tone's strongest channel, less for the rest
    c *= 1 + w * (dark * hue - 1)
    return out


def fill(img: np.ndarray, area: np.ndarray, sigma: float = 14, skin: np.ndarray | None = None) -> np.ndarray:
    """img with area (float, 1 inside) replaced by the Gaussian-weighted mean of the pixels around it (wider
    kernels where the first finds too few), blended in over a feathered edge. With skin (float, 1 on the UV islands),
    the mean takes only island texels away from the island edges and nothing outside the islands changes, so the
    background around the islands is never averaged into a stroke near an edge."""
    keep = 1 - area
    if skin is not None:
        keep = keep * imgops.erode_box((skin > 0.5).astype(np.uint8), 5)
    src = img * keep[..., None]
    num = imgops.gaussian(src, sigma)
    den = imgops.gaussian(keep, sigma)[..., None]
    for s in (sigma * 2, sigma * 4):
        thin = den < 0.05
        if not thin.any():
            break
        num = np.where(thin, imgops.gaussian(src, s), num)
        den = np.where(thin, imgops.gaussian(keep, s)[..., None], den)
    soft = np.clip(imgops.gaussian(area, 3)[..., None] * 1.6, 0, 1) * (den > 1e-4)   # nothing near to fill from: left
    if skin is not None:
        soft = soft * skin[..., None]
    return img * (1 - soft) + num / np.maximum(den, 1e-4) * soft


# A skin tone is patterned when a plain fill would move more than this many of its texels (2048 layout) by more than
# PATTERN_STEP levels: the fill then mixes two colours of a pattern. ZGW's two-coloured skin has about 5900 such texels,
# its plain ones at most 260 (the navel and the darkest strokes).
PATTERN_STEP, PATTERN_TEXELS = 40, 1500


def clean_colour(rgb: np.ndarray, area: np.ndarray | None, paint: list[tuple[np.ndarray, float]],
                 skin: np.ndarray) -> tuple[np.ndarray, bool]:
    """(rgb with the strokes in area filled and each of paint's (mask, share) blended out, whether it is patterned).
    The strokes are found on tone 0 and lie across a patterned tone's pattern; filled in one go they smear its edges
    into grey spots (down the spine, under the breasts, at the collarbones). So such a tone's light and dark parts are
    filled apart, without the two texels along the edge between them: each stroke takes the colour it lies on and the
    edges stay as ZGW drew them."""
    def run(img, part):
        if area is not None:
            img = fill(img, area, skin=part)
        for m, share in paint:
            img = img + share * (fill(img, m, skin=part) - img)
        return img

    plain = run(rgb, skin)
    if (np.abs(plain - rgb).max(2) > PATTERN_STEP).sum() < PATTERN_TEXELS:
        return plain, False
    # the split between the two colours: the level that parts the skin's brightness best (Otsu)
    lum = rgb.mean(2)
    on = skin > 0.5
    hist = np.bincount(np.clip(lum[on], 0, 255).astype(np.uint8), minlength=256).astype(np.float64)
    n = np.cumsum(hist)
    total = np.cumsum(hist * np.arange(256))
    with np.errstate(divide="ignore", invalid="ignore"):
        between = (total[-1] * n - total * n[-1]) ** 2 / (n * (n[-1] - n))
    light = lum >= int(np.argmax(np.nan_to_num(between, posinf=0))) + 1
    for part in (light, ~light):
        rgb = run(rgb, (on & ~(imgops.dilate_disk((on & ~part).astype(np.uint8), 2) > 0)).astype(np.float32))
    return rgb, True


# ---- mips and colour space -------------------------------------------------------------------------------------

def _srgb_to_linear(c):
    c = c / 255.0
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


def _linear_to_srgb(c):
    c = np.clip(c, 0, 1)
    return np.where(c <= 0.0031308, c * 12.92, 1.055 * c ** (1 / 2.4) - 0.055) * 255.0


_half = imgops.half


def mips_rgba(img: np.ndarray) -> list[np.ndarray]:
    """sRGB colour halved in linear light, alpha halved as it is, down to 1x1."""
    lin = np.concatenate([_srgb_to_linear(img[..., :3].astype(np.float32)), img[..., 3:4].astype(np.float32)], 2)
    out = [img]
    while lin.shape[0] > 1 or lin.shape[1] > 1:
        lin = _half(lin)
        if lin.ndim == 2:
            lin = lin[..., None]
        rgb = _linear_to_srgb(lin[..., :3])
        out.append(np.clip(np.concatenate([rgb, lin[..., 3:4]], 2) + 0.5, 0, 255).astype(np.uint8))
    return out


def mips_plain(img: np.ndarray) -> list[np.ndarray]:
    a = img.astype(np.float32)
    out = [img]
    while a.shape[0] > 1 or a.shape[1] > 1:
        a = _half(a)
        out.append(np.clip(a + 0.5, 0, 255).astype(np.uint8))
    return out


def mips_normal(xy: np.ndarray) -> list[np.ndarray]:
    """Two-channel normals halved as vectors and made unit length again."""
    v = xy.astype(np.float32) / 127.5 - 1
    z = np.sqrt(np.clip(1 - (v ** 2).sum(2), 0, 1))
    n = np.dstack([v, z])
    out = [xy]
    while n.shape[0] > 1 or n.shape[1] > 1:
        n = _half(n)
        n = n.reshape(max(1, n.shape[0]), max(1, n.shape[1]), 3)
        n /= np.maximum(np.linalg.norm(n, axis=2, keepdims=True), 1e-6)
        out.append(np.clip((n[..., :2] + 1) * 127.5 + 0.5, 0, 255).astype(np.uint8))
    return out


# ---- textures ----------------------------------------------------------------------------------------------------

def write(t: txtg.Txtg, levels: list[np.ndarray], path: Path, quality: str) -> None:
    kind = t.kind[0]
    if kind in ("bc1", "bc3", "bc7"):
        t.set_astc_4x4()   # astcenc writes ASTC; BC7 and ASTC 4x4 share block size and layout
    h, w = levels[0].shape[:2]
    data = [txtg.encode(t, lv, quality=quality) for lv in levels] if t.kind[0] == "astc" else \
        [txtg.encode(t, lv) for lv in levels]
    t.replace(data, w, h)
    path.write_bytes(t.serialize())


def upscale(a: np.ndarray, size: int) -> np.ndarray:
    return a.astype(np.float32) if a.shape[0] == size else imgops.resize_up(a, size, size, "lanczos")


def normal_map(t: txtg.Txtg, size: int, shapes: list[tuple[np.ndarray, int]], strength: float) -> np.ndarray:
    """ZGW's normals at size, with the stroke shapes added: each stroke a soft groove or ridge of height
    strength, turned into slopes and combined with the base by adding the slopes (whiteout blend). The game's
    normal maps are green-up: x = -dh/dcolumn, y = +dh/drow (measured on vanilla maps)."""
    base = txtg.decode(t).astype(np.float32) / 127.5 - 1
    v = np.clip(np.dstack([upscale(base[..., 0], size), upscale(base[..., 1], size)]), -1, 1)
    z = np.sqrt(np.clip(1 - (v ** 2).sum(2), 1e-4, 1))
    height = np.zeros((size, size), np.float32)
    for mask, sign in shapes:
        if not sign:
            continue
        m = imgops.resize_up(mask.astype(np.float32), size, size) if size != mask.shape[0] else mask.astype(np.float32)
        height += sign * imgops.gaussian(m, 5 * size / 2048)
    height = imgops.gaussian(height, 2 * size / 2048) * strength * (2048 / size)
    gy, gx = np.gradient(height)
    nx, ny = v[..., 0] / z - gx, v[..., 1] / z + gy
    n = np.dstack([nx, ny, np.ones_like(nx)])
    n /= np.linalg.norm(n, axis=2, keepdims=True)
    return np.clip((n[..., :2] + 1) * 127.5 + 0.5, 0, 255).astype(np.uint8)


def write_material_maps(src: Path, patch: Path, maps: Path) -> None:
    # Skin takes the first match, outfits take the last. Both must identify the texture the patch serves.
    n = zgw_matmaps.make([patch, src], maps)
    stats = zgw_outfit_maps.make([src, patch], maps)
    print(f"  {MATERIAL_MAPS[0]} {MATERIAL_MAPS[1]}: {n} skin textures, "
          f"{stats.get('mark_ids', 0)} outfit marks, {stats.get('map_ids', 0)} mapped outfit textures")


TEXTURE_INDEX = ".zgw-textures.json"
MATMAPS_INDEX = ".zgw-matmaps.json"


def _file_sha256(path: Path) -> str:
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def material_maps_key(src: Path, out: Path) -> str:
    tools = [_file_sha256(p) for p in (zgw_matmaps.__file__, zgw_outfit_maps.__file__,
                                       txtg.__file__, imgops.__file__, zgw_face.__file__,
                                       Path(zgw_matmaps.__file__).with_name("matl_index.py"))]
    skin_src = [[p.name, _file_sha256(p)] for p in sorted(src.glob("ZeldaV3_*.txtg"))]
    skin_out = [[p.name, _file_sha256(p)] for p in sorted(out.glob("ZeldaV3_*.txtg"))]
    armors = [[p.name, _file_sha256(p)]
              for p in sorted(src.glob("Armor_*.txtg"))
              if "_Alb" in p.name or p.name.endswith("_Spm.txtg")]
    models = [[p.name, _file_sha256(p)] for names in (zgw_matmaps.FACE_MODELS, zgw_matmaps.BODY_MODELS)
              for p in zgw_matmaps.models([out, src], names)]
    payload = json.dumps([tools, skin_src, skin_out, armors, models, np.__version__, sys.version]).encode()
    return hashlib.sha256(payload).hexdigest()


def reuse_material_maps(previous: Path, maps_out: Path, key: str) -> int:
    try:
        saved = json.loads((previous / MATMAPS_INDEX).read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return 0
    if not isinstance(saved, dict) or saved.get("key") != key or not isinstance(saved.get("files"), dict):
        return 0
    files = saved["files"]
    if not files:
        return 0
    prev_dir = previous / "material-maps"
    blobs = {}
    for name, want in files.items():
        if "/" in name or "\\" in name or ".." in name:
            return 0
        try:
            data = (prev_dir / name).read_bytes()
        except OSError:
            return 0
        if hashlib.sha256(data).hexdigest() != want:
            return 0
        blobs[name] = data
    maps_out.mkdir(parents=True, exist_ok=True)
    for name, data in blobs.items():
        (maps_out / name).write_bytes(data)
    return len(blobs)


def save_material_maps_index(patch: Path, maps_out: Path, key: str) -> None:
    files = {p.name: _file_sha256(p) for p in sorted(maps_out.iterdir()) if p.is_file()}
    (patch / MATMAPS_INDEX).write_text(json.dumps({"key": key, "files": files}, sort_keys=True), encoding="utf-8")


def texture_keys(src, size, groups, shape, quality, encoder):
    """The skin colours and normals share masks from the first albedo. Every face can use the
    first head and the left eye (teeth_mask and eye_white). Include those three even on a
    single-file rebuild so that changing a reference cannot leave stale colours behind."""
    def digest(path):
        return hashlib.sha256(Path(path).read_bytes()).hexdigest()

    inputs = {p.name: digest(p) for p in src.glob("ZeldaV3_*.txtg")}
    shared = [inputs.get(name) for name in (f"{SKIN}_Alb.0.txtg", "ZeldaV3_Head_Alb.0.txtg",
                                            "ZeldaV3_Eyeball_L_Alb.0.txtg")]
    tools = [digest(p) for p in (__file__, txtg.__file__, imgops.__file__, zgw_eyes.__file__, encoder)]
    recipe = json.dumps([size, groups, shape, quality, tools, shared, np.__version__, sys.version]).encode()
    return {name: hashlib.sha256(recipe + value.encode()).hexdigest() for name, value in inputs.items()}


def reuse_textures(previous, out, keys):
    """Copy verified outputs into the fresh patch. Only source filenames can name a file to read or write."""
    try:
        index = json.loads((previous / TEXTURE_INDEX).read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return set()
    reused = set()
    if isinstance(index, dict):
        for name, key in keys.items():
            entry = index.get(name)
            if not isinstance(entry, list) or len(entry) != 2 or entry[0] != key:
                continue
            try:
                data = (previous / "romfs" / "TexToGo" / name).read_bytes()
            except OSError:
                continue
            if hashlib.sha256(data).hexdigest() == entry[1]:
                (out / name).write_bytes(data)
                reused.add(name)
    return reused


def save_texture_index(patch, out, keys):
    index = {name: [key, hashlib.sha256((out / name).read_bytes()).hexdigest()]
             for name, key in keys.items() if (out / name).is_file()}
    (patch / TEXTURE_INDEX).write_text(json.dumps(index, sort_keys=True), encoding="utf-8")


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--zgw", required=True, help="the ZGW mod folder (holding romfs/TexToGo)")
    ap.add_argument("--out", required=True, help="the mod folder to write")
    ap.add_argument("--previous", type=Path, help="reuse textures from the previous Setup patch")
    ap.add_argument("--groups", default="1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20",
                    help="what to do: 1-9 remove strokes, 10-12 painted light, 13 blush hatching; 14 redraw the eyes "
                         "at 4x, 18 the face models' shading, 19 the material maps, 20 the navel (default: all)")
    ap.add_argument("--size", type=int, default=2048, choices=[2048, 4096], help="texture size (default 2048)")
    ap.add_argument("--shape", type=float, default=0.0, help="draw the removed strokes into the normal map as grooves "
                    "and ridges of this height (default 0: left out; 6 is a soft shape)")
    ap.add_argument("--face-share", type=float, default=zgw_face.SHARE,
                    help=f"group 18: how far the face normals turn toward the mesh, 0 to 1 (default {zgw_face.SHARE})")
    ap.add_argument("--quality", default="-thorough", help="astcenc quality preset (default -thorough)")
    ap.add_argument("--astcenc", help="astcenc executable")
    ap.add_argument("--jobs", type=int, default=4)
    a = ap.parse_args(argv)
    if a.astcenc:
        os.environ["ASTCENC"] = a.astcenc
    encoder = txtg.find_astcenc()
    src = Path(a.zgw) / "romfs" / "TexToGo"
    alb0 = src / f"{SKIN}_Alb.0.txtg"
    if not alb0.is_file():
        print(f"no {alb0.name} in {src}: is --zgw the ZGW mod folder?")
        return 2
    digest = hashlib.sha256(alb0.read_bytes()).hexdigest()
    known = digest in KNOWN_ALB0
    print(f"ZGW skin: {KNOWN_ALB0.get(digest, 'a version this tool was not measured on; checking every group')}")

    groups = [int(g) for g in a.groups.split(",") if g.strip()]
    out = Path(a.out) / "romfs" / "TexToGo"
    out.mkdir(parents=True, exist_ok=True)

    reused = set()
    if a.previous is not None:
        keys = texture_keys(src, a.size, groups, a.shape, a.quality, encoder)
        reused = reuse_textures(a.previous, out, keys)
        print(f"  reused {len(reused)} encoded textures")

    albs = sorted(src.glob(f"{SKIN}_Alb.*.txtg")) + sorted(src.glob(f"{SKIN}_Red_Alb.txtg"))
    nrm = src / f"{SKIN}_Nrm.txtg"
    need_body_masks = any(p.name not in reused for p in albs) or (
        nrm.is_file() and nrm.name not in reused and a.shape > 0)
    skin = area = None
    masks, paint, navel = {}, [], False
    if need_body_masks:
        ref = txtg.decode(txtg.Txtg.parse(alb0.read_bytes()))
        if ref.shape[:2] != (2048, 2048):
            print(f"{alb0.name} is {ref.shape[1]}x{ref.shape[0]}, the boxes are for 2048x2048; nothing written")
            return 2
        # the UV islands: ZGW's background around them is black (find_strokes takes the same cut); every skin tone
        # shares this layout, so the lightest one decides
        skin = (ref[..., :3].astype(np.float32).mean(2) > 20).astype(np.float32)
        found = find_strokes(ref, [g for g in groups if g in GROUPS])
        for g in [g for g in groups if g in GROUPS]:
            m, hits = found[g]
            need = len(GROUPS[g][1]) if len(GROUPS[g][1]) > 1 else 2
            ok = hits >= need or (known and hits)
            print(f"  {g} {GROUPS[g][0]}: {hits} strokes{'' if ok else ', too few: left in'}")
            if ok:
                masks[g] = m

        # one fill area for all groups: each group's strokes grown by its radius
        for g, m in masks.items():
            d = imgops.dilate_disk(m, GROUPS[g][3])
            area = d if area is None else np.maximum(area, d)
        area = None if area is None else area.astype(np.float32)

        # painted light, found on the stroke-filled colour; removed (share 1) or partly blended out
        clean_ref = ref[..., :3].astype(np.float32)
        if area is not None:
            clean_ref = fill(clean_ref, area, skin=skin)
        for g in [g for g in groups if g in PAINT]:
            m, hits = find_paint(clean_ref, g)
            need = len(PAINT[g][1]) if known else 1
            ok = hits >= need
            print(f"  {g} {PAINT[g][0]}: {hits} of {len(PAINT[g][1])} areas{'' if ok else ', too few: left in'}")
            if ok:
                paint.append((m, PAINT[g][3]))
                navel = navel or g == NAVEL[0]

    def albedo(path: Path) -> str:
        t = txtg.Txtg.parse(path.read_bytes())
        img = txtg.decode(t)
        if img.shape[:2] != (2048, 2048):
            return f"{path.name}: {img.shape[1]}x{img.shape[0]}, left as ZGW has it"
        rgb = img[..., :3].astype(np.float32)
        rgb, patterned = clean_colour(rgb, area, paint, skin)
        if navel:
            rgb = shade_navel(rgb)
        new = np.dstack([np.clip(rgb + 0.5, 0, 255).astype(np.uint8), img[..., 3]])
        if a.size != 2048:
            new = np.clip(imgops.resize_up(new, a.size, a.size, "lanczos") + 0.5, 0, 255).astype(np.uint8)
        write(t, mips_rgba(new), out / path.name, a.quality)
        return path.name + (": patterned, each colour cleaned on its own" if patterned else "")

    with ThreadPoolExecutor(a.jobs) as ex:
        for r in ex.map(albedo, (p for p in albs if p.name not in reused)):
            print("  " + (r if ":" in r else "wrote " + r))

    if nrm.is_file() and nrm.name not in reused:
        t = txtg.Txtg.parse(nrm.read_bytes())
        shapes = [(masks[g], GROUPS[g][4]) for g in masks] if a.shape > 0 else []
        xy = normal_map(t, a.size, shapes, a.shape)
        write(t, mips_normal(xy), out / nrm.name, a.quality)
        print("  wrote", nrm.name)
    for name in (f"{SKIN}_AO.txtg", f"{SKIN}_Spm.txtg"):
        p = src / name
        if not p.is_file() or name in reused:
            continue
        t = txtg.Txtg.parse(p.read_bytes())
        if t.kind[0] != "bc4":
            print(f"  {name}: {t.kind[0]}, left as ZGW has it")
            continue
        img = txtg.decode(t)
        up = np.clip(upscale(img, a.size) + 0.5, 0, 255).astype(np.uint8)
        write(t, mips_plain(up), out / name, a.quality)
        print("  wrote", name)
    red = src / BLUSH[2]
    face_red = None   # the blush mask once its hatching is filled, for the face pass to enlarge
    if BLUSH[0] in groups and red.is_file() and red.name not in reused:
        t = txtg.Txtg.parse(red.read_bytes())
        img = txtg.decode(t)
        if img.shape[:2] == (512, 512) and img.ndim == 3:
            m, hits = find_blush(img)
            print(f"  {BLUSH[0]} {BLUSH[1]}: {hits} strokes{'' if hits >= 3 else ', too few: left in'}")
            if hits >= 3:
                rgb = fill(img[..., :3].astype(np.float32), m, sigma=4)
                # the fill leaves a faint ripple where the strokes were and a light notch where the last one runs out
                # of the band: a soft blur over the strokes' surroundings evens both out
                w = np.clip(imgops.gaussian(imgops.dilate_disk(m > 0, 6).astype(np.float32), 2), 0, 1)[..., None]
                rgb = rgb * (1 - w) + imgops.gaussian(rgb, 4) * w
                img = np.dstack([np.clip(rgb + 0.5, 0, 255).astype(np.uint8), img[..., 3]])
                face_red = img
                if FACE[0] not in groups:
                    write(t, mips_rgba(img), out / red.name, a.quality)
        else:
            print(f"  {red.name}: {img.shape[1]}x{img.shape[0]}, not the measured layout; left as ZGW has it")

    teeth = None
    head0 = src / "ZeldaV3_Head_Alb.0.txtg"
    heads_all = sorted(src.glob("ZeldaV3_Head_Alb.*.txtg"))
    if TEETH[0] in groups and head0.is_file() and any(p.name not in reused for p in heads_all):
        h0 = txtg.decode(txtg.Txtg.parse(head0.read_bytes()))
        if h0.ndim == 3 and h0.shape[:2] == (512, 512):
            alpha, shade = teeth_mask(face_up(h0, FACE[3]) if FACE[0] in groups else h0)
            white = eye_white(src)
            print(f"  {TEETH[0]} {TEETH[1]}: {int((alpha > 0.5).sum())} texels, white {white.astype(int).tolist()}")
            if alpha.max() > 0:
                teeth = (alpha, shade, white)

    if FACE[0] in groups or teeth is not None:
        def face(path: Path) -> str:
            t = txtg.Txtg.parse(path.read_bytes())
            img = face_red if path == red and face_red is not None else txtg.decode(t)
            if path.name == FACE_AO[0]:
                if img.ndim != 2 or img.shape != (FACE_AO[1], FACE_AO[1]):
                    return f"{path.name}: not the measured size; left to the mip pass"
                # the eyelid creases are one- to two-texel strokes: left smooth, not cut into blobs
                up = face_up(img, FACE_AO[2], strokes=True)[..., 0]
                write(t, face_ao_levels(up), out / path.name, a.quality)
                return f"{path.name} at {up.shape[1]}"
            if img.ndim != 3 or img.shape[:2] != (FACE[2], FACE[2]):
                return f"{path.name}: {img.shape[1]}x{img.shape[0]}, not the measured size; left to the mip pass"
            if FACE[0] not in groups:
                write(t, mips_rgba(paint_teeth(img, *teeth)), out / path.name, a.quality)
                return f"{path.name}: teeth"
            k = FACE[4] if path == red else FACE[3]
            up = face_up(img if path == red else erase_alb_crease(img), k)
            if teeth is not None and path != red:
                up = paint_teeth(up, *teeth)
            write(t, mips_rgba(up), out / path.name, a.quality)
            return f"{path.name} at {img.shape[1] * k}"

        heads = sorted(src.glob("ZeldaV3_Head_Alb.*.txtg"))
        if FACE[0] in groups:
            heads += [p for p in (red, src / FACE_AO[0]) if p.is_file()]
        print(f"  {FACE[0]} {FACE[1]}: {len(heads)} maps")
        with ThreadPoolExecutor(a.jobs) as ex:
            for r in ex.map(face, (p for p in heads if p.name not in reused)):
                print("    " + r)

    if EYES[0] in groups:
        def eye(path: Path) -> str:
            t = txtg.Txtg.parse(path.read_bytes())
            img = txtg.decode(t)
            if img.ndim != 3 or img.shape[:2] != (128, 128):
                return f"{path.name}: {img.shape[1]}x{img.shape[0]}, not the measured size; left to the mip pass"
            new, did = zgw_eyes.redraw(img)
            write(t, mips_rgba(new), out / path.name, a.quality)
            return f"redrew {path.name} ({did})"

        eyes = sorted(p for side in "LR" for p in src.glob(f"ZeldaV3_Eyeball_{side}_Alb.*.txtg"))
        print(f"  {EYES[0]} {EYES[1]}: {len(eyes)} maps")
        with ThreadPoolExecutor(a.jobs) as ex:
            for r in ex.map(eye, (p for p in eyes if p.name not in reused)):
                print("    " + r)

    if NAILS[0] in groups:
        for part in ("Upper", "Lower"):
            p = src / f"ZeldaV3_RaulSkinNail{part}_Nrm.txtg"
            if not p.is_file() or p.name in reused:
                continue
            t = txtg.Txtg.parse(p.read_bytes())
            if t.kind[0] != "bc5":
                print(f"  {p.name}: {t.kind[0]}, left as ZGW has it")
                continue
            write(t, mips_normal(soften_nails(txtg.decode(t))), out / p.name, a.quality)
            print(f"  {NAILS[0]} {NAILS[1]}: {p.name}")

    # Zelda's other single-level maps: the same pixels, with a mip chain
    def add_mips(path: Path) -> str:
        t = txtg.Txtg.parse(path.read_bytes())
        if t.mips > 1 or min(t.width, t.height) < 64:
            return ""
        kind = t.kind[0]
        if kind not in ("bc4", "bc5", "astc", "bc1", "bc3", "bc7"):
            return f"{path.name}: {kind}, left as ZGW has it"
        img = txtg.decode(t)
        if np.ptp(img) == 0:
            return ""   # one flat colour: nothing to shimmer
        if kind == "bc5":
            levels = mips_normal(img)
        elif kind == "bc4" or not any(k in path.name for k in ("_Alb", "_Emc")):
            levels = mips_plain(img)
        else:
            levels = mips_rgba(img)
        write(t, levels, out / path.name, a.quality)
        return "mips for " + path.name

    rest = [p for p in sorted(src.glob("ZeldaV3_*.txtg")) if not (out / p.name).exists()]
    with ThreadPoolExecutor(a.jobs) as ex:
        for r in ex.map(add_mips, rest):
            if r:
                print("  " + r)
    if a.previous is not None:
        save_texture_index(Path(a.out), out, keys)
    if FACE_SHAPE[0] in groups:
        n = zgw_face.write_faces(Path(a.zgw) / "romfs" / "Model", Path(a.out) / "romfs" / "Model", a.face_share,
                                 log=lambda line: print("  " + line), jobs=a.jobs, previous=a.previous)
        print(f"  {FACE_SHAPE[0]} {FACE_SHAPE[1]}: {n} models, share {a.face_share:g}")
    if MATERIAL_MAPS[0] in groups:
        maps_out = Path(a.out) / "material-maps"
        mkey = material_maps_key(src, out) if a.previous is not None else None
        reused_maps = reuse_material_maps(a.previous, maps_out, mkey) if a.previous is not None else 0
        if reused_maps:
            print(f"  {MATERIAL_MAPS[0]} {MATERIAL_MAPS[1]}: reused {reused_maps} material map files")
        else:
            write_material_maps(src, out, maps_out)
        if a.previous is not None:
            save_material_maps_index(Path(a.out), maps_out, mkey)
    (Path(a.out) / "README.txt").write_text(
        "Recomp no-cel-shading changes for ZGW's Zelda: Zelda's ZGW skin without the painted anatomy lines and\n"
        "highlights, a sharper face, eyes and nails, her face's models shaded by their real shape, and normal, ambient occlusion and specular maps at the colour's\n"
        "size with mipmaps, fitted to TotK Recomp's lighting with cel shading off. Made on this machine from your own\n"
        "ZGW files by tools/zgw_skin.py (TotK Recomp). It needs ZGW and must load above it.\n"
        "\n"
        "Zelda's model and textures are the work of the ZGW team; these changes start from them. Nothing from ZGW is\n"
        "shipped with TotK Recomp: share this folder only where ZGW's own terms allow it.\n", encoding="utf-8")
    print(f"done: {out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
