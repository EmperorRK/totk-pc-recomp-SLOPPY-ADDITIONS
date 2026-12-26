"""The button prompts that tools/make_romfs_patches.py --prompts and tools/button_icons.py draw, on a RomFS made here
(tests/made_romfs.py) as 1.2.1 and 1.4.3 have it.

What the game would see with an overlay is taken apart into one flat dict: every glyph, image, letter, place, text and size,
and the bytes of all the rest. wanted() makes the same dict from the game's own by the rules of a prompt style, and both must
be equal, so a change nobody asked for shows as much as a missing one. The other tests are about bind_ lines, a mod's files,
what a run takes from an earlier one, two runs at once and files the tool does not know.

Run: .venv-py314\\Scripts\\python tests\\romfs_prompts_test.py
"""
import compression.zstd as zstd
import hashlib
import json
import os
import random
import shutil
import subprocess
import sys
import tempfile
import time
import unittest
import zlib
from concurrent.futures import ThreadPoolExecutor
from functools import cache
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'tests'), str(ROOT / 'tools')]
import button_icons as icons   # noqa: E402
import made_romfs as made   # noqa: E402

GAMES = {'v121': dict(common='110', newest='121', image=72, sizes='Nin_NX_NVN.rsizetable.zs'),
         'v143': dict(common='140', newest='143', image=108, sizes='rsizetable.zs')}
BUTTON_FONT = 'scft/External.bfotf'
FONT, KOREAN = 'Font/Font.Nin_NX_NVN.bfarc.zs', 'Font/Font_KRko.Nin_NX_NVN.bfarc.zs'
PROMPT, TITLE = 'blyt/DoCommand_00.bflyt', 'blyt/Title_00.bflyt'
TEXTURES = 'timg/__Combined.bntx'
TEXTS, OTHER_TEXTS = 'LayoutMsg/DoCommand_00.msbt', 'LayoutMsg/Other_00.msbt'

# ---- the styles
FACE = {'A': 0xE040, 'B': 0xE041, 'X': 0xE042, 'Y': 0xE043}
OTHER_OF_PAIR = dict(zip('ABXY', 'BAYX'))
# Which Switch buttons each pad layout has where a Switch has the other one of the pair (runtime/input_map.c). A letter on an
# Xbox pad is where a Switch has the other one too, so exactly the buttons that stay are named by the other letter.
TRADED = {'nintendo': '', 'xbox': 'ABXY', 'western': 'AB'}
STYLES = {'xbox': 'nintendo', 'xbox-label': 'xbox', 'xbox-western': 'western', 'playstation': 'nintendo',
          'playstation-xbox': 'xbox', 'playstation-western': 'western', 'pc': 'nintendo'}   # and the layout it is for
SHAPE = {'A': '○', 'B': '×', 'X': '△', 'Y': '□'}   # on the buttons of a PlayStation pad where a Switch has these
# The images of the button guide and the action prompt that each kind draws, and the button in the font that they show
IMAGES = {'xbox': {'L_00': 0xE044, 'ZL_00': 0xE046}}
IMAGES['playstation'] = {**IMAGES['xbox'], **{f'{b}_00': cp for b, cp in FACE.items()}}
IMAGES['pc'] = {**IMAGES['playstation'], 'LSt_00': 0xE052, 'LSt_01': 0xE05E}
KEYS = {'A': 'E', 'B': '↑', 'X': '▬', 'Y': 'L'}


def letters(style):
    """What stands for each face button in the prompt's diamond."""
    traded = TRADED[STYLES[style]]
    if style == 'pc':
        return KEYS
    if style.startswith('xbox'):
        return {b: b if b in traded else OTHER_OF_PAIR[b] for b in FACE}
    return {b: SHAPE[OTHER_OF_PAIR[b] if b in traded else b] for b in FACE}


# ---- the game's files
def button_glyph(i):   # each its own box and advance, so a glyph in another's place is seen
    return 600 + 4 * i, [(20 + 5 * i, 20, 300 + 5 * i, 400 + 3 * i)]


def letter_glyph(i, holes):
    return 560, [(60, 0, 300 + 8 * i, 700), *((120, 60 + 300 * h, 240, 260 + 300 * h) for h in range(holes))]


BUTTONS = {0xE040 + i: button_glyph(i) for i in range(41)}
HOLES = {'L': 0, 'B': 2, 'R': 1, 'T': 0, **dict.fromkeys('○×△□', 0)}
LETTERS = {ord(c): letter_glyph(i, HOLES.get(c, 1)) for i, c in enumerate('LBRTACDEFGHIMQSW1234○×△□')}


def prompt_panes():
    """The action prompt's diamond: letters, buttons with bars, flashes, texts, and the pictures under them."""
    kinds = {f'T_{b}_00': ('txt1', b) for b in FACE}
    kinds['T_Name_00'] = 'txt1', 'A'   # looks like a letter and is none
    kinds.update((n, ('pan1', None)) for n in ('N_BtnA_00', 'N_BtnA_01', 'N_CompanionBtnA_00', 'N_BtnB_00', 'N_BtnX_00', 'N_BtnY_00', 'N_LoopA_03'))
    kinds.update((f'P_Capture{b}_{n:02}', ('pan1', None)) for b in FACE for n in (1, 2, 3))
    for b in 'XY':
        kinds.update((n.format(b), ('pan1', None)) for n in ('P_Capture{}_00', 'N_Capture{}_00', 'P_CaptureKey{}_00', 'W_Base{}_00'))
        kinds.update((n.format(b), ('txt1', 'G')) for n in ('T_Guide{}_00', 'T_Guide{}_TW', 'T_CaptureGuide{}_00', 'T_CaptureGuide{}_TW'))
    kinds.update((n, ('pic1', None)) for n in ('P_BaseA_00', 'P_BaseA_01', 'P_BaseB_00', 'P_BaseX_00', 'P_BaseY_00'))
    panes = {}
    for i, (name, (kind, text)) in enumerate(kinds.items()):   # no two alike in anything
        panes[name] = dict(kind=kind, origin=i, xy=(3.0 * i, -2.0 * i), z=i / 2, turn=(0.0, 1.0 * i, 10.0 * i), scale=(1.0 + i, -1.0 - i))
        if kind == 'txt1':
            panes[name].update(text=text, align=100 + i)
        if kind == 'pic1':
            panes[name]['texture'] = f'Nt_KeyBtnSubBase{i}'
    return panes


SHOWN_LATER = [(0.0, 0), (1.0, 1)]


class Romfs:
    """A RomFS as make_romfs_patches.py reads it: romfs.bin and index.json in folder."""

    def __init__(self, folder, version, text_fonts=True, without_size=None, l_format=made.R8_UNORM):
        game, rnd = GAMES[version], random.Random(version)
        self.folder, self.version = folder, version
        self.common = f'UI/LayoutArchive/Common.Product.{game["common"]}.Nin_NX_NVN.blarc.zs'
        self.texts = [f'Mals/{language}.Product.{game["newest"]}.sarc.zs' for language in ('EUen', 'USen')]
        self.sizes = f'System/Resource/ResourceSizeTable.Product.{game["newest"]}.{game["sizes"]}'
        old_texts, old_sizes = 'Mals/USen.Product.110.sarc.zs', self.sizes.replace(game['newest'], '100')   # of older versions
        images = {f'Nt_KeyTex{n}': (made.R8_UNORM, game['image'], rnd.randbytes(made.IMAGE))
                  for n in ('A_00', 'B_00', 'X_00', 'Y_00', 'L_00^z', 'ZL_00', 'LSt_00', 'LSt_01')}
        images['Nt_KeyTexL_00^z'] = l_format, *images['Nt_KeyTexL_00^z'][1:]
        # Letters are looked up in the first text font, then in the second
        half = {cp: g for cp, g in LETTERS.items() if chr(cp) in 'LBR'}, {cp: g for cp, g in LETTERS.items() if chr(cp) not in 'LBR'}
        self.text_fonts = [made.write_bfotf(made.write_font(f'Text{i}', g), 0x01020304 << i) for i, g in enumerate(half)]
        buttons = made.write_font('External', BUTTONS)
        texts = made.write_sarc({TEXTS: made.write_msbt({**{f'T_{b}_00': b for b in FACE}, 'T_Name_00': 'A', 'Greeting': 'Hello'}),
                                 OTHER_TEXTS: made.write_msbt({'T_A_00': 'A'})})
        title = dict(prompt_panes()['T_A_00'], text='Z')
        self.plain = {
            self.common: made.write_sarc({
                'anim/ShortCutBG_00_In.bflan': made.write_flan({n: SHOWN_LATER for n in ('C_CaptureBG_00', 'C_CaptureClearBG_00', 'P_CaptureClearBG_00', 'N_Other_00')}),
                'anim/AutoBuilder_00_In.bflan': made.write_flan({'C_CaptureBG_00': SHOWN_LATER}),
                PROMPT: made.write_flyt(prompt_panes()), TITLE: made.write_flyt({'T_Title_00': title}), TEXTURES: made.write_bntx(images)}),
            FONT: made.write_sarc({BUTTON_FONT: made.write_bfotf(buttons, 0x5a17c3e9), 'fnt/rest.bin': rnd.randbytes(700),
                                   **(dict(zip(icons.TEXT_FONTS, self.text_fonts)) if text_fonts else {})}),
            KOREAN: made.write_sarc({BUTTON_FONT: made.write_bfotf(buttons, 0x77777777), 'fnt/rest.bin': rnd.randbytes(500)}),   # the same font, another key
            **{path: texts for path in (*self.texts, old_texts)}}
        entries = {path: len(data) + 256 for path, data in self.plain.items() if path != without_size}
        self.plain[self.sizes] = made.write_restbl({**entries, **{f'Other/{i}.bin': 1000 + i for i in range(20)}})
        self.plain[old_sizes] = made.write_restbl({FONT: 1})
        samples = [b' '.join(rnd.choice((b'Layout', b'Pane', b'Font', b'Text', b'Group')) + b'%d' % rnd.randrange(999) for _ in range(50)) for _ in range(300)]
        self.dictionary = zstd.train_dict(samples, 4096)
        self.stored = {'Pack/ZsDic.pack.zs': zstd.compress(made.write_sarc({'zs.zsdic': self.dictionary.dict_content})), 'Other/file.bin': rnd.randbytes(100)}
        for path, data in self.plain.items():   # the Korean font and the size tables do without the dictionary
            self.stored[path] = zstd.compress(data, zstd_dict=None if path in (KOREAN, self.sizes, old_sizes) else self.dictionary)
        image, index = made.Out(), []
        for path, data in self.stored.items():
            index.append(dict(path=path, offset=image.even(16), size=len(data)))
            image += data
        folder.mkdir(parents=True)
        (folder / 'romfs.bin').write_bytes(image)
        (folder / 'index.json').write_text(json.dumps(dict(status='pass', files=index)))

    def command(self, out, *options):
        return [sys.executable, '-I', str(ROOT / 'tools/make_romfs_patches.py'), '--version', self.version, '--romfs', str(self.folder), '--out', str(out),
                '--ai-turn-fix', '0', '--shutter-fix', '0', '--fast-quick-menu', '0', *map(str, options)]

    def unpack(self, data):
        return zstd.decompress(data, zstd_dict=self.dictionary if zstd.get_frame_info(data).dictionary_id else None)

    def file(self, path, out=None):
        """What the game reads for path: the overlay's in out, else its own."""
        return self.unpack((out / path).read_bytes()) if out and (out / path).exists() else self.plain[path]


def answer(command):
    """(the tool's last line, None) or (None, what it says as it fails)"""
    done = subprocess.run(command, capture_output=True, text=True, encoding='utf-8')
    return (None, done.stderr) if done.returncode else (json.loads(done.stdout.strip().splitlines()[-1]), None)


def manifest(out):
    rows = (line.split('\t') for line in (out / 'manifest.tsv').read_text().splitlines() if line[0] != '#')
    return {path: fields for path, *fields in rows}


def sha(data):
    return hashlib.sha256(data).hexdigest()


# ---- everything the game sees, and what it should be
def seen(romfs, out=None):
    all_, members = {}, {}
    for path in romfs.plain:
        data = romfs.file(path, out)
        if path.endswith('rsizetable.zs'):
            all_.update((('size', path, crc), size) for crc, size in made.read_restbl(data).items())
            continue
        members[path] = made.read_sarc(data)
        all_['members', path] = list(members[path])
        for name, body in members[path].items():
            if name.endswith('.bflyt'):
                panes, all_['rest', path, name] = made.read_flyt(body)
                all_.update(((pane, field), value) for pane, fields in panes.items() for field, value in fields.items())
            elif name == TEXTURES:
                images, all_['rest', path, name] = made.read_bntx(body)
                all_.update((('image', n.split('^')[0]), image) for n, image in images.items())
            elif name.endswith('.bflan'):
                all_.update((('shown', name, pane), keys) for pane, keys in made.read_flan(body).items())
            elif name.endswith('.msbt'):
                all_.update((('message', path, name, label), text) for label, text in made.read_msbt(body).items())
            elif name == BUTTON_FONT:
                font, all_['key', path] = made.read_bfotf(body)
                all_.update((('glyph', path, cp), glyph) for cp, glyph in made.read_font(font).items())
            else:
                all_['rest', path, name] = body
    return all_


def lay_out(game, now, traded):
    """The diamond when the buttons traded lie where a Switch has the other one of their pair: each piece takes the other's."""
    def take(name, like, *fields):
        now.update({(name, f): game[like, f] for f in fields})
    corner = {'A': (39.0, 1.0), 'B': (2.0, -39.0), 'X': (1.0, 39.0), 'Y': (-38.0, 0.0)}
    for b in traded:
        other = OTHER_OF_PAIR[b]
        now[f'T_{b}_00', 'xy'] = corner[other]
        for name in (f'N_Btn{b}_00', *(('N_BtnA_01', 'N_CompanionBtnA_00') if b == 'A' else ())):
            take(name, f'N_Btn{other}_00', 'xy')
        for n in (1, 2, 3):
            take(f'P_Capture{b}_{n:02}', f'P_Capture{other}_{n:02}', 'xy')
        for name in (f'P_Base{b}_00', *(('P_BaseA_01',) if b == 'A' else ())):
            take(name, f'P_Base{other}_00', 'turn', 'scale', 'texture')
        if b in 'XY':   # their bars reach to opposite sides, so all of the place goes over
            for name in ('P_Capture{}_00', 'N_Capture{}_00', 'P_CaptureKey{}_00', 'W_Base{}_00'):
                take(name.format(b), name.format(other), *made.PLACE)
            for name in ('T_Guide{}_00', 'T_Guide{}_TW', 'T_CaptureGuide{}_00', 'T_CaptureGuide{}_TW'):
                take(name.format(b), name.format(other), *made.PLACE, 'align')
    if traded:   # what flashes while A is held goes as far as what flashes when it is pressed
        a, b, held = (game[n, 'xy'] for n in ('P_CaptureA_01', 'P_CaptureB_01', 'N_LoopA_03'))
        now['N_LoopA_03', 'xy'] = held[0] + b[0] - a[0], held[1] + b[1] - a[1]


@cache
def picture(name, version, layout=None, binds=None):
    """(the icons of a kind of prompts for text, those for images) of a version's fonts"""
    romfs = Prompts.romfs[version]
    text = icons.text_glyphs(romfs.text_fonts)
    advance = {cp: g[0] for cp, g in BUTTONS.items()}
    if name == 'xbox':
        return (icons.xbox_icons(text),) * 2
    if name == 'playstation':
        return (icons.playstation_icons(text, advance, layout),) * 2
    return tuple(icons.pc_icons(text, advance, icons.pc_binds(binds, text=t)) for t in (True, False))


@cache
def drawn_glyphs(*of):
    return made.read_font(icons.redraw_font(made.write_font('External', BUTTONS), picture(*of)[0]))


@cache
def drawn_image(cp, size, *of):
    return icons.rasterize(picture(*of)[1][cp][1], size)


def wanted(romfs, style=None, binds=None, letter=None):
    """What seen() gives for a good overlay of this style; without one, of the 60 fps patch alone."""
    game = seen(romfs)
    now = dict(game)
    for name, pane in [('ShortCutBG', p) for p in ('C_CaptureBG_00', 'C_CaptureClearBG_00', 'P_CaptureClearBG_00')] + [('AutoBuilder', 'C_CaptureBG_00')]:
        now['shown', f'anim/{name}_00_In.bflan', pane] = [(0.0, 0), (0.0, 1)]
    if not style:
        return now
    kind, layout, says = style.split('-')[0], STYLES[style], letter or letters(style)
    of = kind, romfs.version, layout, binds
    lay_out(game, now, TRADED[layout])
    for b, cp in FACE.items():
        now[f'T_{b}_00', 'text'] = says[b]
        now.update({('message', path, TEXTS, f'T_{b}_00'): says[b] for path in romfs.texts})
        if kind == 'xbox':   # the letters are the game's own, on the buttons that an Xbox pad prints them on
            now['image', f'Nt_KeyTex{b}_00'] = game['image', f'Nt_KeyTex{says[b]}_00']
            now.update({('glyph', path, cp): game['glyph', path, FACE[says[b]]] for path in (FONT, KOREAN)})
    glyphs = drawn_glyphs(*of)
    for cp in picture(*of)[0]:
        now.update({('glyph', path, cp): glyphs[cp] for path in (FONT, KOREAN)})
    for name, cp in IMAGES[kind].items():
        form, size, _ = game['image', f'Nt_KeyTex{name}']
        now['image', f'Nt_KeyTex{name}'] = form, size, ('pixels', drawn_image(cp, size, *of))
    return now


class Prompts(unittest.TestCase):
    romfs, made = {}, {}

    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory(prefix='totk-prompts-')
        cls.addClassCleanup(temp.cleanup)
        cls.base = Path(temp.name)
        cls.romfs.update((v, Romfs(cls.base / v / 'romfs', v)) for v in GAMES)
        runs = {(v, style): cls.base / v / (style or 'none') for v in GAMES for style in (None, *STYLES)}
        with ThreadPoolExecutor(4) as pool:
            answers = pool.map(lambda r: answer(cls.romfs[r[0][0]].command(r[1], *(('--prompts', r[0][1]) if r[0][1] else ()))), runs.items())
            for (run, out), (said, wrong) in zip(runs.items(), answers):
                assert said, wrong
                cls.made[run] = out, said

    def good(self, romfs, out, *options):
        said, wrong = answer(romfs.command(out, *options))
        self.assertIsNone(wrong)
        return said

    def same(self, got, want):
        got = dict(got)
        for key, value in want.items():   # drawn images are compared by their pixels; what lies beside them is not seen
            if isinstance(value, tuple) and isinstance(value[-1], tuple) and value[-1][:1] == ('pixels',):
                self.assertEqual(len(got[key][2]), made.IMAGE)
                got[key] = *got[key][:2], ('pixels', made.pixels(got[key][2], got[key][1]))
        wrong = [k for k in {**got, **want} if got.get(k) != want.get(k)]
        first = wrong[0] if wrong else None
        self.assertFalse(wrong, f'{len(wrong)} differ, {wrong[:12]}; the first is {str(got.get(first))[:300]} and not {str(want.get(first))[:300]}')

    def test_the_game_sees_the_style_and_nothing_else_changed(self):
        for (version, style), (out, said) in self.made.items():
            with self.subTest(version=version, style=style):
                romfs, rows = self.romfs[version], manifest(out)
                paths = {romfs.common}
                if style:
                    paths |= {FONT, KOREAN, romfs.sizes, *(romfs.texts if style != 'xbox-label' else ())}   # its letters stay
                self.assertEqual(set(rows), paths)
                self.assertEqual({p.relative_to(out).as_posix() for p in out.rglob('*') if p.is_file()}, paths | {'manifest.tsv'})
                for path, row in rows.items():
                    data = (out / path).read_bytes()
                    self.assertEqual(row, [str(len(data)), sha(data), sha(romfs.stored[path])], path)
                    self.assertEqual(zstd.get_frame_info(data).dictionary_id, zstd.get_frame_info(romfs.stored[path]).dictionary_id, path)
                # A file that grew needs that much more memory
                more = {path: len(romfs.file(path, out)) - len(romfs.plain[path]) for path in paths - {romfs.sizes}}
                want = wanted(romfs, style)
                for path, n in more.items():
                    want['size', romfs.sizes, zlib.crc32(path.removesuffix('.zs').encode())] += max(n, 0)
                self.same(seen(romfs, out), want)
                self.assertEqual(said['prompts'] and said['prompts']['grown'], {p: n for p, n in more.items() if n > 0} if style else None)
                self.assertTrue(not style or more[FONT] > 0 and more[KOREAN] > 0)

    def test_the_icons_are_the_shapes_they_should_be(self):
        # Contours: a badge is one, a letter in it is a hole with its own counters (B two, R one, L and T none here)
        self.assertEqual({cp: made.contours(g) for cp, g in drawn_glyphs('xbox', 'v121', 'nintendo', None).items() if cp in (0xE044, 0xE045, 0xE046, 0xE047, 0xE060)},
                         {0xE044: 5, 0xE045: 6, 0xE046: 3, 0xE047: 4, 0xE060: 2})
        advances = {cp: g[0] for cp, g in drawn_glyphs('xbox', 'v121', 'nintendo', None).items() if g[0] != BUTTONS[cp][0]}
        self.assertEqual(advances, {**dict.fromkeys((0xE044, 0xE045), 820), **dict.fromkeys((0xE046, 0xE047), 760),
                                    **dict.fromkeys((0xE049, 0xE04B, 0xE04C, *range(0xE060, 0xE066)), 640)})
        for layout, crossed in ('nintendo', 'B'), ('xbox', 'A'), ('western', 'A'):   # a ring, a triangle, a square, and the cross
            glyphs = drawn_glyphs('playstation', 'v121', layout, None)
            self.assertEqual({b: made.contours(glyphs[cp]) for b, cp in FACE.items()}, {b: 1 if b == crossed else 2 for b in FACE})
        pc = drawn_glyphs('pc', 'v121', 'nintendo', None)
        self.assertEqual(made.contours(pc[0xE040]), 3)   # a key, E, and its counter
        self.assertEqual([g[0] for g in pc.values()], [g[0] for g in BUTTONS.values()])
        for of in ('xbox', 'nintendo'), ('playstation', 'nintendo'), ('pc', 'nintendo'):
            changed = {cp for cp, g in drawn_glyphs(of[0], 'v121', of[1], None).items() if g[1] != made.read_font(made.write_font('External', BUTTONS))[cp][1]}
            self.assertEqual(changed, set(picture(of[0], 'v121', of[1], None)[0]))
            self.assertTrue({*range(0xE044, 0xE048), 0xE049, 0xE04B, 0xE04C, *range(0xE060, 0xE066)} <= changed, of)
        self.assertIn(0xE05E, picture('pc', 'v121', 'nintendo', None)[0])   # the left stick is W A S D
        for size in (72, 108):   # white on nothing, with a margin
            image = drawn_image(0xE044, size, 'xbox', 'v121', 'nintendo', None)
            edge = image[:size * 4] + image[-size * 4:] + b''.join(image[y * size:y * size + 4] + image[y * size + size - 4:y * size + size] for y in range(size))
            self.assertEqual((max(image), max(edge)), (255, 0))
            triangle = drawn_image(FACE['X'], size, 'playstation', 'v121', 'nintendo', None)   # stands on its long side
            rows = [sum(v > 127 for v in triangle[y * size:y * size + size]) for y in range(size)]
            self.assertGreater(max(rows[size // 2:]), 2 * max(rows[:size // 2]))

    # ---- keys of the player's own
    def test_bind_lines_are_read_as_the_game_reads_them(self):
        cases = [   # lines, a button, its key in images, its key in text
            ('', 'Y', 'mouse_l', 't'), ('bind_Y = pad:north, key:mouse_l, key:h', 'Y', 'mouse_l', 'h'), ('bind_Y = key:g, key:mouse_l', 'Y', 'g', 'g'),
            ('bind_Y = key:mouse_l', 'Y', 'mouse_l', 'mouse_l'), ('bind_Y = key:default', 'Y', 'mouse_l', 't'), ('bind_Y = key:h, key:mouse_l', 'Y', 'h', 'h'),
            ('# bind_A = key:q\nbind_A = pad:east, key:F', 'A', 'f', 'f'), ('bind_A = pad:south', 'A', 'e', 'e'), ('bind_A = "key:f"', 'A', 'f', 'f'),
            ('TOTK_BIND_A = key:f', 'A', 'f', 'f'), ('\ufeffbind_A = key:f', 'A', 'f', 'f'), ('  ToTk_BiNd_A = "pad:east, key:F"  ', 'A', 'f', 'f'),
            ('bind_A = key:q\nTOTK_BIND_A = "key:f"\nbind_A =\nbind_A = ""', 'A', 'f', 'f'), ('bind_A = key:f\nTOTK_BIND_A = key:default', 'A', 'e', 'e')]
        for lines, button, image, text in cases:
            with self.subTest(lines=lines):
                now = icons.pc_binds(lines), icons.pc_binds(lines, text=True)
                self.assertEqual([n.pop(button) for n in now], [image, text])
                for n, usual in zip(now, (icons.pc_binds(), icons.pc_binds(text=True))):   # and no other button's
                    self.assertEqual(n, {b: k for b, k in usual.items() if b != button})

    def test_pc_prompts_show_the_players_keys(self):
        romfs, base, sums = self.romfs['v143'], self.base / 'binds', []
        base.mkdir()
        for i, lines in enumerate(('[input]\n# bind_A = key:q\nbind_A = pad:east, key:F\nbind_X = key:default\n', '\ufeffTOTK_BIND_A = "key:f"\n')):
            ini, out = base / f'{i}.ini', base / f'out{i}'
            ini.write_text(lines, encoding='utf-8')
            self.good(romfs, out, '--prompts', 'pc', '--binds', ini)
            got, want = seen(romfs, out), wanted(romfs, 'pc', lines, {**KEYS, 'A': 'F'})
            self.same(*({k: v for k, v in s.items() if k[0] != 'size'} for s in (got, want)))
            sums.append((out / 'manifest.tsv').read_bytes())
        self.assertEqual(*sums)

    # ---- a mod's archives in place of the game's (runtime/rom_patches.c prompts_on_mods)
    def test_a_mods_files_take_the_prompts_and_keep_what_is_theirs(self):
        romfs, folder, out = self.romfs['v121'], self.base / 'mod', self.base / 'mod-out'
        folder.mkdir()
        own = {romfs.common: ('blyt/Mod_00.bflyt', made.write_flyt({'N_Mod_00': prompt_panes()['N_BtnA_00']})), romfs.texts[1]: ('LayoutMsg/Mod_00.msbt', made.write_msbt({'T_Mod': 'Q'}))}
        files = {}
        for path, (name, body) in own.items():
            files[path] = folder / Path(path).name
            # a mod may store its files without the game's dictionary
            files[path].write_bytes(zstd.compress(made.write_sarc({**made.read_sarc(romfs.plain[path]), name: body}), zstd_dict=None if path == romfs.common else romfs.dictionary))
        game = self.made['v121', 'xbox'][0]
        said = self.good(romfs, out, '--prompts', 'xbox', '--archive', files[romfs.common], '--mals', files[romfs.texts[1]], '--reuse', game)
        self.assertEqual(said['skipped'], [])
        for path, (name, body) in own.items():
            self.assertEqual(made.read_sarc(romfs.file(path, out)), {**made.read_sarc(romfs.file(path, game)), name: body})
        self.assertEqual({p: row[2] for p, row in manifest(out).items() if p in (romfs.common, *romfs.texts)},
                         {**{p: sha(f.read_bytes()) for p, f in files.items()}, romfs.texts[0]: sha(romfs.stored[romfs.texts[0]])})
        # Texts that the prompts are not in, and texts without prompts, are refused
        other = folder / 'Other.Product.121.sarc.zs'
        shutil.copy(files[romfs.texts[1]], other)
        for options in ('--prompts', 'xbox', '--mals', other), ('--mals', files[romfs.texts[1]]):
            self.assertIsNone(answer(romfs.command(self.base / 'mod-bad', *options))[0])
        self.assertFalse((self.base / 'mod-bad').exists())

    # ---- a run and the ones before it
    def test_the_same_input_gives_the_same_files(self):
        romfs, want = self.romfs['v121'], (self.made['v121', 'xbox'][0] / 'manifest.tsv').read_bytes()
        for i, options in enumerate((('--prompts', 'xbox'), ('--xbox-prompts',))):   # the second is what older setups say
            self.good(romfs, self.base / f'again{i}', *options)
            self.assertEqual((self.base / f'again{i}/manifest.tsv').read_bytes(), want)

    def test_a_run_takes_what_fits_from_another_folder(self):
        romfs, base = self.romfs['v143'], self.base / 'reuse'
        pc, xbox = (self.made['v143', style][0] for style in ('pc', 'xbox'))
        want, rows = (pc / 'manifest.tsv').read_bytes(), manifest(pc)
        self.assertEqual(self.made['v143', 'pc'][1]['reused'], [])
        source = base / 'source'
        shutil.copytree(pc, source)
        for i, (folder, fits) in enumerate(((source, set(rows)), (xbox, {p for p, row in rows.items() if manifest(xbox).get(p) == row}))):
            said = self.good(romfs, base / f'{i}', '--prompts', 'pc', '--reuse', folder)
            self.assertEqual(set(said['reused']), fits)
            self.assertEqual((base / f'{i}/manifest.tsv').read_bytes(), want)
        # The files may be links, so a new run into the folder they came from must not write through them
        (base / 'totk.ini').write_text('bind_A = key:F\n')
        self.good(romfs, source, '--prompts', 'pc', '--binds', base / 'totk.ini')
        self.assertNotEqual((source / 'manifest.tsv').read_bytes(), want)
        self.assertEqual({p: sha((base / '0' / p).read_bytes()) for p in rows}, {p: row[1] for p, row in rows.items()})

    def test_a_folder_appears_whole_whoever_makes_it(self):
        # The game starts --background runs for a folder that it misses (runtime/rom_folders.c romfs_folders_prepare), so two can meet
        romfs, base = self.romfs['v121'], self.base / 'publish'
        out, want = base / 'folder', (self.made['v121', 'xbox'][0] / 'manifest.tsv').read_bytes()
        base.mkdir()
        background = romfs.command(out, '--prompts', 'xbox', '--background')

        def whole(*beside):
            self.assertEqual((out / 'manifest.tsv').read_bytes(), want)
            self.assertEqual({p: sha((out / p).read_bytes()) for p in manifest(out)}, {p: row[1] for p, row in manifest(out).items()})
            self.assertEqual({p.relative_to(out).as_posix() for p in out.rglob('*') if p.is_file()}, {*manifest(out), 'manifest.tsv'})
            self.assertEqual({p.name for p in base.iterdir()}, {'folder', *beside})
        with ThreadPoolExecutor(2) as pool:
            both = list(pool.map(answer, [background] * 2))
        self.assertEqual([wrong for _, wrong in both], [None, None])
        self.assertEqual(sorted('kept' in said for said, _ in both), [False, True])
        whole()
        before = (out / 'manifest.tsv').stat().st_mtime_ns   # a game may be reading it by now
        self.assertEqual(answer(background)[0], {'status': 'pass', 'kept': str(out)})
        self.assertEqual((out / 'manifest.tsv').stat().st_mtime_ns, before)
        # A folder without a manifest is a stopped run's of an older tool. A .part folder counts as stopped after an hour
        (out / 'manifest.tsv').unlink()
        (out / 'half.zs').write_bytes(b'half')
        for name, age in ('folder.part-1', 3700), ('folder.part-2', 0):
            (base / name).mkdir()
            (base / name / 'x').write_bytes(b'x')
            for path in (base / name / 'x', base / name):
                os.utime(path, (time.time() - age,) * 2)
        self.assertNotIn('kept', answer(background)[0])
        whole('folder.part-2')
        # In the foreground, as the setup runs it, the folder is made anew
        (out / 'old.zs').write_bytes(b'old')
        self.good(romfs, out, '--prompts', 'xbox')
        whole('folder.part-2')

    def test_files_it_does_not_know_stop_it_before_it_writes(self):
        cases = [(dict(text_fonts=False), icons.TEXT_FONTS[0]), (dict(without_size=KOREAN), 'has no entry in the resource size table'),
                 (dict(l_format=made.BC1), 'Nt_KeyTexL_00: format')]
        for i, (options, message) in enumerate(cases):
            with self.subTest(message):
                folder = self.base / f'bad{i}'
                romfs = Romfs(folder / 'romfs', 'v121', **options)
                self.assertIn(message, answer(romfs.command(folder / 'out', '--prompts', 'xbox-label'))[1] or '')
                self.assertEqual([p.name for p in folder.iterdir()], ['romfs'])


if __name__ == '__main__':
    unittest.main()
