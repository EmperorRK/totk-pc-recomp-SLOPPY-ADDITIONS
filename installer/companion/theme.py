"""The companion's colours: those of the game's F1 menu, so the two windows look like one program.

totk.ini's menu_theme names the theme and menu_colors holds the player's own palette. THEMES repeats the colours of
runtime/ui/menu.cpp style_init (tests/companion_theme_test.py compares them); css() turns them into the custom
properties web/app.css uses. A text colour too faint for its background, which a player's own palette can hold, is
moved towards the main text colour until it can be read.
"""
import re
from pathlib import Path

from . import startset

# name: (background, control, control under the mouse, selected, text, muted text, accent, focus ring)
THEMES = {
    'default': ('1a2048', '302f31', '3c3c3e', '2c55a5', 'eef0f4', '9a9899', 'd4b678', '497bd2'),
    'zonai': ('0f141a', '1c2e33', '1a6b57', '1f8063', 'edf5f0', '94ada8', 'ebc757', 'f0cc5c'),
    'sheikah': ('0a1221', '172642', '1a577a', '1f6b94', 'ebf5ff', '94adc7', '3dd6f5', 'faad38'),
    'blood_moon': ('120a0d', '2e171a', '6b2126', '8a262e', 'f7edde', 'ad948f', 'f0574d', 'f56b57'),
    'light': ('f2ebd9', 'dbd1b8', 'ccbd9c', 'bda880', '1f1c17', '665c4d', '945714', 'a35c0f'),
    'rk': ('0c0d0b', '55311c', '6e4429', '2c8b7a', 'ffffff', 'cd8962', '3ad4b8', '3ad4b8'),
}
WARN, BAD, GOOD = 'f0a35c', 'f08c7c', '8fd19a'
WARNS = {'rk': 'e4bea9'}   # runtime/ui/option_rows.cpp row_warn_col
READABLE = 4.5   # contrast of small text (WCAG AA)


def _rgb(color):
    return tuple(int(color[i:i + 2], 16) for i in (0, 2, 4))


def mix(a, b, share):
    """a with a share (0 to 1) of b."""
    return ''.join(f'{round(x + (y - x) * share):02x}' for x, y in zip(_rgb(a), _rgb(b)))


def _light(color):
    parts = [c / 255 for c in _rgb(color)]
    r, g, b = (c / 12.92 if c <= .04045 else ((c + .055) / 1.055) ** 2.4 for c in parts)
    return .2126 * r + .7152 * g + .0722 * b


def contrast(a, b):
    hi, lo = sorted((_light(a), _light(b)), reverse=True)
    return (hi + .05) / (lo + .05)


def on(color):
    """Black or white, whichever reads better on color."""
    return max(('ffffff', '10110f'), key=lambda c: contrast(c, color))


def readable(color, *grounds):
    """color, moved towards black or white until it reads on every ground."""
    end = on(grounds[0])
    for step in range(21):
        out = mix(color, end, step / 20)
        if all(contrast(out, g) >= READABLE for g in grounds):
            return out
    return end


def own_palette(text):
    """menu_colors as a THEMES row, None unless it holds all ten colours (runtime/menu_palette.c)."""
    colors = [c.strip().lstrip('#').lower() for c in text.strip().rstrip(',').split(',')]
    if len(colors) != 10 or not all(re.fullmatch('[0-9a-f]{6}', c) for c in colors):
        return None
    ground, panel, hover, active, _, body, muted, accent, _, warn = colors
    return (ground, panel, hover, active, body, muted, accent, accent), warn


def pick(install):
    """(the THEMES row, warning colour) of the menu theme in totk.ini."""
    try:
        now = startset.values((Path(install) / 'totk.ini').read_text(encoding='utf-8-sig', errors='replace'),
                              ('menu_theme', 'menu_colors')) if install else {}
    except OSError:
        now = {}
    if now.get('menu_theme') == 'custom':
        own = own_palette(now['menu_colors'])
        if own:
            return own
    name = now.get('menu_theme')
    return THEMES.get(name, THEMES['default']), WARNS.get(name, WARN)


def colors(install):
    """{custom property: rrggbb}; 'scheme' says light or dark for the browser's own controls."""
    (ground, control, hover, active, body, muted, accent, focus), warn = pick(install)
    dark = _light(ground) < .3
    panel = mix(ground, 'ffffff', .07 if dark else .45)
    body = readable(body, ground, panel)
    text_on = {name: readable(c, panel, ground, control) for name, c in
               (('dim', muted), ('warn', warn), ('bad', BAD), ('good', GOOD), ('accent', accent), ('play-text', accent))}
    return dict(text_on, scheme='dark' if dark else 'light', bg=ground, side=mix(ground, '000000', .28 if dark else .06),
                panel=panel, field=mix(ground, '000000' if dark else 'ffffff', .4 if dark else .7),
                panel2=control, hover=hover, act=active, text=body, focus=focus, play=accent,
                **{'on-panel2': readable(body, control, hover), 'on-act': on(active), 'on-play': on(accent)})


def css(install):
    c = colors(install)
    scheme = c.pop('scheme')
    return f':root {{ color-scheme: {scheme}; ' + ' '.join(f'--{k}: #{v};' for k, v in c.items()) + ' }\n'
