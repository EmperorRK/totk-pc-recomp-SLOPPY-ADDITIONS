#!/usr/bin/env python3
"""Render the in-game settings menu as text: docs/settings-menu.md and one page per tab.

The menu is a live Dear ImGui UI, so a picture of it would be a screenshot of the game's interface. This writes the same
thing as text instead, read from the source that builds it:

  runtime/ui/menu.cpp   the tab rail (kTabNames) and each tab's rows, in the order they appear
  runtime/ui_text.c     the English label of every row (the first table in the file)
  totk.ini.example      the documented default and comment of each key, where it records one
  docs/settings.md      the full explanation each ini key links to

The overview lists the tabs and the window; docs/settings-menu/<slug>.md holds one tab's rows in menu order. A row
shows the first sentence of its key's comment in totk.ini.example and links the key to its `####` block in settings.md
when it has one, to the section its settings.md table row sits under (GitHub cannot anchor a table row), or else to
the key's line in totk.ini.example.

Usage: python tools/menu_map.py --write docs/settings-menu.md
       python tools/menu_map.py --check     exit 1 when the committed pages are out of date
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DOCS = ROOT / 'docs'
MENU = ROOT / 'runtime/ui/menu.cpp'
TEXT = ROOT / 'runtime/ui_text.c'
INI = ROOT / 'totk.ini.example'
SETTINGS = DOCS / 'settings.md'
OVERVIEW = DOCS / 'settings-menu.md'

sys.path.insert(0, str(Path(__file__).resolve().parent))
from check_links import slugs as markdown_anchors  # the anchor rule the link checker uses

# The rail's own grouping; a tab in no group is listed under "Other".
RAIL = [
    ('Graphics', ['SCREEN', 'LIGHTING', 'AA', 'COLOR']),
    ('Camera', ['CAMERA', 'FREECAM']),
    ('System', ['CONTROLS', 'KEYBINDS', 'SOUND', 'GENERAL', 'ADVANCED']),
    ('Extras', ['AMIIBO', 'MODS', 'CHEATS', 'QOL']),
]

CONTROL = {
    'opt_toggle': 'on/off', 'opt_choice': 'choice', 'opt_choice_list': 'choice', 'opt_combo': 'choice',
    'opt_slider': 'slider', 'opt_text_row': 'action', 'opt_input': 'text', 'opt_color': 'colour',
}
INI_ENTRY = re.compile(r'^\s*#?\s*([a-z][a-z0-9_]*)\s*=\s*(.*)$')
INI_CONTINUATION = re.compile(r'^\s*#\s+#')  # the wrapped second half of an inline comment under its key line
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
    """Read defaults from the example file and the settings reference."""
    out = {}
    for line in INI.read_text(encoding='utf-8').splitlines():
        m = INI_ENTRY.match(line)
        if m:
            out.setdefault(m.group(1), m.group(2).partition('#')[0].strip())
    # Advanced options can have their only documented default in the settings reference.
    for line in SETTINGS.read_text(encoding='utf-8').splitlines():
        m = re.match(r'^\| `([a-z0-9_]+)` \(default `([^`]+)`\)', line)
        if m:
            out.setdefault(m.group(1), m.group(2))
    return out


def ini_entries():
    """key -> (line number of its `# key =` line, first sentence of its description).

    The description is the comment block directly above the key, back to the previous blank line or key line, with its
    wrapped lines joined. A key that documents itself with an inline comment after its value uses that when the block
    above is empty or is only a group heading, and a key with no comment of its own inherits the shared comment of the
    run of keys it sits in. `|` is left for the table renderer to escape.
    """
    out = {}
    if not INI.exists():
        return out
    lines = INI.read_text(encoding='utf-8').splitlines()
    last = ''
    for i, line in enumerate(lines):
        if not line.strip():
            last = ''
            continue
        m = INI_ENTRY.match(line)
        if not m:
            continue
        block = []
        glued = ''
        for above in reversed(lines[:i]):
            stripped = above.strip()
            if not stripped:
                break
            if INI_ENTRY.match(above):
                # A comment glued straight after a value (an ini line that lost its newline) opens the block below.
                tail = re.search(r'=\s*\S*#\s*(.*)$', above)
                if tail:
                    glued = tail.group(1)
                break
            if INI_CONTINUATION.match(above) or not stripped.startswith('#'):
                break
            block.append(re.sub(r'^#\s*', '', stripped))
        if glued:
            block.append(glued)
        text = ' '.join(reversed(block)).strip()
        inline = m.group(2).split('#', 1)[1].strip() if '#' in m.group(2) else ''
        if not text:
            text = inline
        elif text.endswith(':') and '. ' not in text:
            # A heading over a group of keys ("Hardware ray tracing:") names the group; the key's own line has its detail.
            text = inline or text
        if not text:
            # A key under a shared comment ("Optimisations, ...") is described by the key before it.
            text = last
        cut = text.find('. ')
        while cut >= 0 and text[:cut].lower().endswith(('e.g', 'i.e', 'etc', 'vs')):
            cut = text.find('. ', cut + 2)  # the period is part of an abbreviation, not the sentence's end
        if cut >= 0:
            text = text[:cut + 1]
        if text:
            last = text
        out.setdefault(m.group(1), (i + 1, text))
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


def slug(text):
    """GitHub's anchor for a heading, by the same rule as slugs() in tools/check_links.py."""
    s = text.strip().lower()
    return re.sub(r'[^\w\- ]', '', s).replace(' ', '-')


def menu_label(labels, tid):
    return labels.get(tid, tid.replace('UI_MENU_', '').replace('_', ' ').title())


def settings_anchors():
    """Menu key -> the anchor of its explanation in settings.md.

    A key with a `####` block of its own links there; the rest link to the `##`/`###` section their table row sits
    under. The `bind_<button>` row and block stand for each `bind_*` key its text names.
    """
    text = SETTINGS.read_text(encoding='utf-8')
    valid = markdown_anchors(SETTINGS)
    rows, details, row_text = {}, {}, {}
    heading = None
    fenced = False
    for line in text.splitlines():
        if line.startswith('```'):
            fenced = not fenced
            continue
        if fenced:
            continue
        h = re.match(r'^(#{2,3}) +(.+?) *#*$', line)
        if h:
            heading = slug(h.group(2))
            continue
        d = re.match(r'^#### +`([^`]+)` *$', line)
        if d:
            details[d.group(1)] = slug(d.group(1))
            continue
        r = re.match(r'^\| `([a-z0-9_<>]+)`(?: \(default [^)]*\))? \|(.*)$', line)
        if r and heading:
            name, rest = r.groups()
            row_text[name] = rest
            concrete = [name] if '<' not in name else re.findall(r'`(bind_[a-z_]+)`', rest)
            for key in concrete:
                rows.setdefault(key, heading)
    for name, anchor in list(details.items()):
        if '<' in name:
            for key in re.findall(r'`(bind_[a-z_]+)`', row_text.get(name, '')):
                details.setdefault(key, anchor)
    anchors = dict(rows)
    anchors.update(details)
    return {key: anchor for key, anchor in anchors.items() if anchor in valid}


def render_overview(labels, tab_rows, tab_dir_name):
    total = sum(1 for _, items in tab_rows for it in items if it[0] == 'row')
    L = []
    a = L.append
    a('# The settings menu, as text')
    a('')
    a('The port\'s settings live in an in-game menu (**F1**). This page is that menu written out: the same tabs, the same')
    a('rows in the same order, and the ini key each row writes. It is generated from the source that builds the menu —')
    a('`runtime/ui/menu.cpp` for the order, `runtime/ui_text.c` for the labels, `totk.ini.example` and `settings.md` for the recorded')
    a('defaults — by `tools/menu_map.py`. Each tab page below carries a menu-only screenshot (`images/tabs/<tab>.png`)')
    a('shot with `menu_test` on black before the first game frame.')
    a('')
    a('A row changes nothing until the menu closes; some rows only take effect after a restart, which the row itself says.')
    a('Every key is documented, in `totk.ini.example` for player settings and in [`settings.md`](settings.md) for the')
    a('rest, including the ones this menu does not show.')
    a('')
    a('See the [settings gallery](settings-gallery.md) for examples of exact values, camera paths and presets.')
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
    a('|  |  Keybinds          |                                                              |')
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
        names = [menu_label(labels, 'UI_MENU_TAB_' + t) for t in members if 'UI_MENU_TAB_' + t in known]
        if names:
            a('| %s | %s |' % (group, ' · '.join(
                '[%s](%s/%s.md)' % (name, tab_dir_name, slug(name)) for name in names)))
    rest = [menu_label(labels, t) for t, _ in tab_rows if not any('UI_MENU_TAB_' + m == t for _, ms in RAIL for m in ms)]
    if rest:
        a('| Other | %s |' % ' · '.join('[%s](%s/%s.md)' % (name, tab_dir_name, slug(name)) for name in rest))
    a('')
    a('%d tabs, %d setting rows. The Cheats tab shows the cheats of the installed cheat file and the Mods tab the installed'
      % (len(tab_rows), total))
    a('mods, so both depend on what is installed rather than on the source.')
    a('')
    a('Each tab has a page of its own, with its rows in menu order and the first sentence of each key\'s comment in')
    a('`totk.ini.example`; there each ini key links to its full explanation in [`settings.md`](settings.md) where one is')
    a('written, or else to its line in `totk.ini.example`.')
    a('')
    a('---')
    a('')
    a('Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.')
    return '\n'.join(L).rstrip() + '\n'


def render_tab(tab_id, tab_slug, items, labels, defs, anchors, ini, prev_slug, next_slug, overview_name):
    name = menu_label(labels, tab_id)
    short = tab_id.replace('UI_MENU_TAB_', '').lower()
    group = next((g for g, members in RAIL if short.upper() in members), 'Other')
    nav = []
    if prev_slug:
        nav.append('[← previous tab](%s.md)' % prev_slug)
    nav.append('[All tabs](../%s)' % overview_name)
    if next_slug:
        nav.append('[next tab →](%s.md)' % next_slug)
    L = []
    a = L.append
    a('# %s tab' % name)
    a('')
    a('This tab sits in the **%s** group of the left rail; **F1** opens the menu.' % group)
    a('')
    a(' · '.join(nav))
    a('')
    shot = DOCS / 'images' / 'tabs' / (tab_slug + '.png')
    if shot.is_file():
        a('![%s tab](../images/tabs/%s.png)' % (name, tab_slug))
        a('')
    if not items:
        a('_This tab\'s rows are built at run time (a list of mods or cheats), so there are none in the source._')
    else:
        a('| Row | ini key | Control | Default | What it does |')
        a('|---|---|---|---|---|')
        for it in items:
            if it[0] == 'group':
                a('| **%s** | | | | |' % menu_label(labels, it[1]))
                continue
            _, key, lbl, ctl = it
            short_key = key.replace('TOTK_', '').lower()
            anchor = anchors.get(short_key)
            if anchor:
                cell = '[`%s`](../settings.md#%s)' % (short_key, anchor)
            elif short_key in ini:
                cell = '[`%s`](../../totk.ini.example#L%d)' % (short_key, ini[short_key][0])
            else:
                cell = '`%s`' % short_key
            what = ini[short_key][1].replace('|', '\\|') if short_key in ini else 'See the linked settings reference.'
            a('| %s | %s | %s | %s | %s |'
              % (menu_label(labels, lbl), cell, ctl, defs.get(short_key, ''), what))
    a('')
    a('---')
    a('')
    a('Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.')
    return '\n'.join(L).rstrip() + '\n'


def build_pages(overview=OVERVIEW):
    """{path: page text} for the overview and every tab, and the menu keys settings.md does not describe."""
    src = MENU.read_text(encoding='utf-8')
    labels = english_labels()
    defs = defaults()
    tab_rows = tabs(src)
    anchors = settings_anchors()
    ini = ini_entries()
    tab_dir = overview.parent / overview.stem
    slugs = [slug(menu_label(labels, tab_id)) for tab_id, _ in tab_rows]
    if len(set(slugs)) != len(slugs):
        raise SystemExit('two tabs share a page name: %s' % ', '.join(slugs))
    pages = {overview: render_overview(labels, tab_rows, tab_dir.name)}
    unlinked = set()
    for i, (tab_id, items) in enumerate(tab_rows):
        page = tab_dir / (slugs[i] + '.md')
        pages[page] = render_tab(tab_id, slugs[i], items, labels, defs, anchors, ini,
                                 slugs[i - 1] if i else None,
                                 slugs[i + 1] if i + 1 < len(slugs) else None,
                                 overview.name)
        for it in items:
            if it[0] == 'row':
                key = it[1].replace('TOTK_', '').lower()
                if key not in anchors and key not in ini:
                    unlinked.add(key)
    return pages, unlinked


def main():
    if '--write' in sys.argv:
        overview = Path(sys.argv[sys.argv.index('--write') + 1])
        pages, unlinked = build_pages(overview)
    else:
        pages, unlinked = build_pages()
    if unlinked:
        print('warning: %d menu keys are in neither docs/settings.md nor totk.ini.example, so their rows stay unlinked: %s'
              % (len(unlinked), ', '.join(sorted(unlinked))))
    if '--check' in sys.argv:
        stale = []
        for path, text in sorted(pages.items(), key=lambda item: str(item[0])):
            current = path.read_text(encoding='utf-8') if path.exists() else ''
            if current.strip() != text.strip():
                stale.append(path)
        tab_dir = OVERVIEW.parent / OVERVIEW.stem
        expected = {path for path in pages if path.parent == tab_dir}
        if tab_dir.exists():
            for path in sorted(tab_dir.iterdir()):
                if path.is_file() and path not in expected:
                    stale.append(path)
        for path in stale:
            print('%s is out of date or not generated: run python tools/menu_map.py --write docs/settings-menu.md'
                  % path.relative_to(ROOT).as_posix())
        if stale:
            return 1
        print('the settings menu pages match the sources')
        return 0
    if '--write' in sys.argv:
        for path, text in sorted(pages.items(), key=lambda item: str(item[0])):
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(text.encode('utf-8'))
            print('wrote %s (%d lines)' % (path, text.count('\n')))
        return 0
    sys.stdout.write(pages[OVERVIEW])
    return 0


if __name__ == '__main__':
    sys.exit(main())
