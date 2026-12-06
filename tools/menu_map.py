#!/usr/bin/env python3
"""Render the in-game settings menu as text: docs/settings-menu.md.

The menu is a live Dear ImGui UI, so a picture of it would be a screenshot of the game's interface. This writes the same
thing as text instead, read from the source that builds it:

  runtime/ui/menu.cpp   the tab rail (kTabNames) and each tab's rows, in the order they appear
  runtime/ui_text.c     the English label of every row (the first table in the file)
  totk.ini.example      the documented default of each key, where it records one

Usage: python tools/menu_map.py --write docs/settings-menu.md
       python tools/menu_map.py --check     exit 1 when the committed page is out of date
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
MENU = ROOT / 'runtime/ui/menu.cpp'
TEXT = ROOT / 'runtime/ui_text.c'
INI = ROOT / 'totk.ini.example'

# The rail's own grouping; a tab in no group is listed under "Other".
RAIL = [
    ('Graphics', ['SCREEN', 'LIGHTING', 'AA', 'COLOR']),
    ('Camera', ['CAMERA', 'FREECAM']),
    ('System', ['CONTROLS', 'SOUND', 'GENERAL', 'ADVANCED']),
    ('Extras', ['AMIIBO', 'MODS', 'CHEATS', 'QOL']),
]

CONTROL = {
    'opt_toggle': 'on/off', 'opt_choice': 'choice', 'opt_choice_list': 'choice', 'opt_combo': 'choice',
    'opt_slider': 'slider', 'opt_text_row': 'action', 'opt_input': 'text', 'opt_color': 'colour',
}
ROWS = r'(opt_[a-z_]+)\s*\(\s*"(TOTK_[A-Z0-9_]+)"\s*,\s*(UI_MENU_[A-Z0-9_]+)'
GROUP = r'opt_group\(\s*(UI_MENU_[A-Z0-9_]+)\s*\)'
HELPER_CALL = r'\b(row_[a-z0-9_]+)\(\)'
HELPER_DEF = r'static void (row_[a-z0-9_]+)\s*\('


def body(src, start):
    """The text of the function whose '{' is the first one after `start`."""
    i = src.find('{', start)
    if i < 0:
        return ''
    depth = 0
    for j in range(i, len(src)):
        if src[j] == '{':
            depth += 1
        elif src[j] == '}':
            depth -= 1
            if depth == 0:
                return src[i:j]
    return src[i:]


def english_labels():
    """[UI_MENU_X] = "Label" for the first table in ui_text.c, per id."""
    src = TEXT.read_text(encoding='utf-8')
    labels = {}
    for m in re.finditer(r'\[(UI_MENU_[A-Z0-9_]+)\]\s*=\s*"((?:[^"\\]|\\.)*)"', src):
        labels.setdefault(m.group(1), m.group(2).replace('\\"', '"'))
    return labels


def defaults():
    """key -> default from totk.ini.example, where the example records one (keys there are lower case, no TOTK_)."""
    out = {}
    if not INI.exists():
        return out
    for line in INI.read_text(encoding='utf-8').splitlines():
        m = re.match(r'\s*#?\s*([a-z0-9_]+)\s*=\s*([^#\n]+?)\s*$', line)
        if m:
            out.setdefault(m.group(1), m.group(2))
    return out


def helpers(src):
    """row_* helper name -> (TOTK key, display name, control).

    These rows are built by hand rather than by the opt_* helpers, and the ids they use are mixed with choice values and
    notes, so the row is named after the function that builds it (`row_gpu` -> "GPU"), which is always right, instead of
    guessing which id is its title.
    """
    named = {
        'row_window_size': 'Window size', 'row_output_res': 'Output resolution', 'row_gpu': 'Graphics card',
        'row_render_scale': 'Render scale', 'row_hud_width': 'HUD width', 'row_present_mode': 'Presentation',
        'row_resolution': 'Resolution', 'row_shadow_res': 'Shadow resolution', 'row_monitor': 'Monitor',
    }
    out = {}
    for m in re.finditer(HELPER_DEF, src):
        b = body(src, m.end())
        # The key the row writes: the one whose name matches the builder's (row_hud_width writes TOTK_HUD_WIDTH), and
        # otherwise the one the body mentions most, since a guard above the row often names another key first
        # (row_window_size tests TOTK_FULLSCREEN before it offers TOTK_WINDOW_SIZE).
        keys = re.findall(r'"(TOTK_[A-Z0-9_]+)"', b)
        want = set(m.group(1).replace('row_', '').split('_'))
        k = None
        for cand in keys:
            if want & set(cand.replace('TOTK_', '').lower().split('_')):
                k = cand
                break
        if k is None:
            for cand in keys:
                if k is None or keys.count(cand) > keys.count(k):
                    k = cand
        ctl = 'slider' if 'opt_slider' in b else 'choice' if ('opt_choice' in b) else 'row'
        name = named.get(m.group(1)) or m.group(1).replace('row_', '').replace('_', ' ').capitalize()
        if k:
            out[m.group(1)] = (k, name, ctl)
    return out

def tabs(src):
    """[(tab label id, items)] in source order; an item is ('group', label id) or ('row', key, label id, control)."""
    m = re.search(r'kTabNames\[TAB_COUNT\]\s*=\s*\{(.*?)\};', src, re.S)
    order = re.findall(r'(UI_MENU_[A-Z0-9_]+)', m.group(1)) if m else []
    helper = helpers(src)
    out = []
    for tab_id in order:
        short = tab_id.replace('UI_MENU_TAB_', '').lower()
        decl = re.search(r'static void tab_' + short + r'\s*\(', src)
        items = []
        if decl:
            b = body(src, decl.end())
            found = []
            for r in re.finditer(ROWS, b):
                found.append((r.start(), ('row', r.group(2), r.group(3), CONTROL.get(r.group(1), 'row'))))
            for g in re.finditer(GROUP, b):
                found.append((g.start(), ('group', g.group(1))))
            for h in re.finditer(HELPER_CALL, b):
                if h.group(1) in helper:
                    found.append((h.start(), ('row',) + helper[h.group(1)]))
            for _, item in sorted(found, key=lambda x: x[0]):
                items.append(item)
        out.append((tab_id, items))
    return out


def render():
    src = MENU.read_text(encoding='utf-8')
    labels = english_labels()
    defs = defaults()
    tab_rows = tabs(src)

    def label(tid):
        return labels.get(tid, tid.replace('UI_MENU_', '').replace('_', ' ').title())

    total = sum(1 for _, items in tab_rows for it in items if it[0] == 'row')
    L = []
    a = L.append
    a('# The settings menu, as text')
    a('')
    a('The port\'s settings live in an in-game menu (**F1**). This page is that menu written out: the same tabs, the same')
    a('rows in the same order, and the ini key each row writes. It is generated from the source that builds the menu —')
    a('`runtime/ui/menu.cpp` for the order, `runtime/ui_text.c` for the labels, `totk.ini.example` for the recorded')
    a('defaults — by `tools/menu_map.py`. The only pictures of it are [`images/menu-lighting.png`](images/menu-lighting.png)')
    a('and [`images/menu-cheats.png`](images/menu-cheats.png): the overlay alone, shot with `menu_test` before the game')
    a('drew its first frame, so no game picture is in them.')
    a('')
    a('A row changes nothing until the menu closes; some rows only take effect after a restart, which the row itself says.')
    a('Every key is documented in [`settings.md`](settings.md), including the ones this menu does not show.')
    a('')
    a('## The window')
    a('')
    a('```')
    a('+--------------------------------------------------------------------------------------+')
    a('|  Settings                                                       [ language v ]        |')
    a('|                                                                                      |')
    a('|  +--------------------+  +-----------------------------------------+  +-----------+  |')
    a('|  | Graphics           |  | Installed mods                          |  | The row   |  |')
    a('|  |  Screen            |  |  <mod name>                     On/Off  |  | under the |  |')
    a('|  |  Lighting          |  |  Rebuild the game now                   |  | cursor,   |  |')
    a('|  |  Anti-aliasing     |  |  Open mods folder                       |  | in full.  |  |')
    a('|  |  Color             |  |                                         |  |           |  |')
    a('|  | Camera             |  | Built into the port                     |  |           |  |')
    a('|  |  Camera            |  |  60 FPS patch                     60 FPS |  |           |  |')
    a('|  |  Free camera       |  |  Resolution patch             1920x1080 |  |           |  |')
    a('|  | System             |  |  ...                                    |  |           |  |')
    a('|  |  Controls          |  +-----------------------------------------+  +-----------+  |')
    a('|  |  Sound             |                                                              |')
    a('|  |  General           |                                                              |')
    a('|  |  Advanced          |                                                              |')
    a('|  | Extras             |                                                              |')
    a('|  |  Amiibo            |                                                              |')
    a('|  |  Mods              |                                                              |')
    a('|  |  Cheats            |                                                              |')
    a('|  |  Quality of life   |                                     [ Quit game ] [ Continue ]|')
    a('|  +--------------------+                                                             |')
    a('+--------------------------------------------------------------------------------------+')
    a('```')
    a('')
    a('The left rail is the tab list, the middle the tab\'s rows, the right pane the description of the row under the')
    a('cursor. `L`/`R` or `Q`/`E` change tab, the arrows and the stick move between rows, left/right steps a value, hold to')
    a('speed up, `Esc` or `F1` closes.')
    a('')
    a('## Tabs')
    a('')
    a('| Group | Tabs |')
    a('|---|---|')
    known = {t for t, _ in tab_rows}
    for group, members in RAIL:
        names = [label('UI_MENU_TAB_' + t) for t in members if 'UI_MENU_TAB_' + t in known]
        if names:
            a('| %s | %s |' % (group, ' · '.join(names)))
    rest = [label(t) for t, _ in tab_rows if not any('UI_MENU_TAB_' + m == t for _, ms in RAIL for m in ms)]
    if rest:
        a('| Other | %s |' % ' · '.join(rest))
    a('')
    a('%d tabs, %d setting rows. The Cheats tab shows the cheats of the installed cheat file and the Mods tab the installed' % (len(tab_rows), total))
    a('mods, so both depend on what is installed rather than on the source.')
    a('')
    for tab_id, items in tab_rows:
        a('## %s' % label(tab_id))
        a('')
        if not items:
            a('_This tab\'s rows are built at run time (a list of mods or cheats), so there are none in the source._')
            a('')
            continue
        a('| Row | ini key | Control | Default |')
        a('|---|---|---|---|')
        for it in items:
            if it[0] == 'group':
                a('| **%s** | | | |' % label(it[1]))
                continue
            _, key, lbl, ctl = it
            short = key.replace('TOTK_', '').lower()
            a('| %s | `%s` | %s | %s |' % (label(lbl), short, ctl, defs.get(short, '')))
        a('')
    a('---')
    a('')
    a('Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails if this page is stale.')
    return '\n'.join(L).rstrip() + '\n'


def main():
    page = render()
    if '--check' in sys.argv:
        out = ROOT / 'docs/settings-menu.md'
        current = out.read_text(encoding='utf-8') if out.exists() else ''
        if current.strip() != page.strip():
            print('docs/settings-menu.md is out of date: run python tools/menu_map.py --write docs/settings-menu.md')
            return 1
        print('docs/settings-menu.md matches the sources')
        return 0
    if '--write' in sys.argv:
        target = Path(sys.argv[sys.argv.index('--write') + 1])
        target.write_text(page, encoding='utf-8')
        print('wrote %s (%d lines)' % (target, page.count('\n')))
        return 0
    sys.stdout.write(page)
    return 0


if __name__ == '__main__':
    sys.exit(main())
