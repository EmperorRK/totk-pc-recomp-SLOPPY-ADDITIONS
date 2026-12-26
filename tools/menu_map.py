"""Writes the in-game settings menu down as pages: docs/settings-menu.md, and one below it for each tab.

    python tools/menu_map.py --write docs/settings-menu.md
    python tools/menu_map.py --check      the exit code is 1 when the pages in the repository are old

Nobody keeps these pages by hand, and no picture of the menu is needed. They come from what the menu is built from:

    runtime/ui/menu_dock.inc     the tabs, their pages, and the headings and rows of a page in order (kDock)
    runtime/ui/menu.cpp, ui/*_tab.inc   the functions that draw the rows: label and kind of control
    runtime/ui_text.c            the English labels, its first table
    totk.ini.example             what a key does, in a sentence, and its default
    docs/settings.md             the full explanation a key links to

A key links to its `####` block in settings.md, else to the section its table row is in (GitHub gives a table row no
anchor), else to its line in totk.ini.example.
"""
import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DOCS = ROOT / 'docs'
MENU = ROOT / 'runtime/ui/menu.cpp'
DOCK = ROOT / 'runtime/ui/menu_dock.inc'
TEXT = ROOT / 'runtime/ui_text.c'
INI = ROOT / 'totk.ini.example'
SETTINGS = DOCS / 'settings.md'
OVERVIEW = DOCS / 'settings-menu.md'

sys.path.insert(0, str(Path(__file__).resolve().parent))
from check_links import slugs as markdown_anchors  # the anchor rule the link checker uses

# Online co-op, which players are not offered yet (runtime/cfg.c cfg_online)
HIDDEN_TABS = {'UI_MENU_TAB_ONLINE', 'UI_MENU_COOP_PAGE_PLAYERS', 'UI_MENU_COOP_PAGE_TRADING', 'UI_MENU_COOP_PAGE_CONNECTION'}
# Tabs whose function is not called after the label id
TAB_FUNC = {'online': 'coop_menu_tab', 'color_hdr': 'tab_color', 'camera_photo': 'tab_camera'}
# A block of rows a page draws through a function of its own (rows_upscaling); its rows count as the page's.
ROWS_CALL = re.compile(r'\b(rows_[a-z0-9_]+)\s*\([^;]*\);')

# What the menu calls to draw a row, and what the player gets there. binds_key_row takes a key from the keyboard or mouse.
CONTROL = dict(opt_toggle='on/off', opt_slider='slider', opt_input='text', opt_color='colour', opt_text_row='action',
               opt_choice='choice', opt_choice_list='choice', opt_combo='choice', binds_key_row='key')

INI_ENTRY = re.compile(r'^\s*#?\s*([a-z][a-z0-9_]*)\s*=\s*(.*)$')
INI_CONTINUATION = re.compile(r'^\s*#\s+#')  # the wrapped second half of an inline comment under its key line
ROWS = r'(opt_[a-z_]+|binds_key_row)\s*\(\s*"(TOTK_[A-Z0-9_]+)"\s*,\s*(UI_MENU_[A-Z0-9_]+)'
# The other things a page function calls: a heading, and a function that draws one row by hand
HEADING = r'opt_group\(\s*(UI_MENU_[A-Z0-9_]+)\s*\)'
HAND_MADE = r'\b(row_[a-z0-9_]+)\(\)'
HAND_MADE_START = r'static (?:void|const char \*)\s*(row_[a-z0-9_]+)\s*\('
# Hand-made rows that are not called after their setting
HAND_MADE_NAMES = {
    'row_window_size': 'Window size', 'row_output_res': 'Output resolution', 'row_gpu': 'Graphics card',
    'row_render_scale': 'Render scale', 'row_hud_width': 'HUD width', 'row_present_mode': 'Presentation',
    'row_resolution': 'Resolution', 'row_shadow_res': 'Shadow resolution', 'row_monitor': 'Monitor',
    'row_scene_upscaler': '3D scene upscaler',
}
GFX_COSTS = ROOT / 'runtime/ui/gfx_costs.h'


def gfx_costs():
    """{key: note} read from runtime/ui/gfx_costs.h (the single source of truth for Graphics-tab cost notes)."""
    if not GFX_COSTS.is_file():
        return {}
    src = GFX_COSTS.read_text(encoding='utf-8')
    consts = {
        m.group(1): m.group(2)
        for m in re.finditer(r'static const char (kGfxCost[A-Za-z0-9_]+)\[\]\s*=\s*"([^"]*)";', src)
    }
    return {
        m.group(1): consts[m.group(2)]
        for m in re.finditer(r'\{"([^"]+)",\s*(kGfxCost[A-Za-z0-9_]+)\}', src)
        if m.group(2) in consts
    }


def body(src, start):
    """The function that begins at `start`, from its first brace up to the last."""
    first = src.find('{', start)
    deep = 0
    for brace in re.finditer('[{}]', src[first:]) if first >= 0 else ():
        deep += 1 if brace[0] == '{' else -1
        if not deep:
            return src[first:first + brace.start()]
    return src[first:] if first >= 0 else ''


def english_labels():
    """{label id: English text}. The first table of ui_text.c is the English one, so the first text of an id counts."""
    found = re.findall(r'\[(UI_MENU_[A-Z0-9_]+)\]\s*=\s*"((?:[^"\\]|\\.)*)"', TEXT.read_text(encoding='utf-8'))
    return {name: text.replace('\\"', '"') for name, text in reversed(found)}


def defaults():
    """Read defaults from the example file and the settings reference."""
    out = {}
    for line in INI.read_text(encoding='utf-8').splitlines():
        m = INI_ENTRY.match(line)
        if m:
            quoted = re.match(r'"([^"]*)"', m.group(2).strip())   # "#FFE5BF": the # opens no comment there
            out.setdefault(m.group(1), quoted.group(1) if quoted else m.group(2).partition('#')[0].strip())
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
                tail = re.search(r'=\s*[^\s"]*#\s*(.*)$', above)
                if tail:
                    glued = tail.group(1)
                break
            if INI_CONTINUATION.match(above) or not stripped.startswith('#'):
                break
            block.append(re.sub(r'^#\s*', '', stripped))
        if glued:
            block.append(glued)
        text = ' '.join(reversed(block)).strip()
        value = re.sub(r'^"[^"]*"', '', m.group(2))   # the # of a quoted "#FFE5BF" opens no comment
        inline = value.split('#', 1)[1].strip() if '#' in value else ''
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


def key_of(name, keys):
    """The setting a hand-made row is for. Its function may look at others first (row_window_size asks for
    TOTK_FULLSCREEN), so it is the first that shares a word with the function's name, else the one named most."""
    words = set(name.split('_')[1:])
    related = [key for key in keys if words & set(key.lower().split('_')[1:])]
    return related[0] if related else max(keys, key=keys.count, default=None)


def hand_made_rows(src):
    """{row_* function: (key, label id or name, control)}"""
    out = {}
    for start in re.finditer(HAND_MADE_START, src):
        function, code = start[1], body(src, start.end())
        key = key_of(function, re.findall(r'"(TOTK_[A-Z0-9_]+)"', code))
        if not key:
            continue
        # Where one plain call draws the key, the call has the menu's own label and control.
        call = next((c for c in re.finditer(ROWS, code) if c[2] == key), None)
        if call and function not in HAND_MADE_NAMES:
            out[function] = key, call[3], CONTROL.get(call[1], 'row')
            continue
        name = HAND_MADE_NAMES.get(function) or function.removeprefix('row_').replace('_', ' ').capitalize()
        out[function] = key, name, 'slider' if 'opt_slider' in code else 'choice' if 'opt_choice' in code else 'row'
    return out


def expand_rows(src, b, depth=0):
    """A page's body with each rows_* call replaced by that function's body, where the call stands."""
    def one(m):
        d = re.search(r'static void ' + m.group(1) + r'\s*\([^)]*\)\s*\{', src)
        return expand_rows(src, body(src, d.start()), depth + 1) if d and depth < 4 else ''
    return ROWS_CALL.sub(one, b)


def tabs(src):
    """[(tab label id, items)] as the source has them; an item is ('group', label id) or ('row', key, label id, control)."""
    names = re.search(r'kTabNames\[TAB_COUNT\]\s*=\s*\{(.*?)\};', src, re.S)
    by_hand = hand_made_rows(src)
    anything = re.compile(f'(?P<row>{ROWS})|(?P<group>{HEADING})|(?P<hand>{HAND_MADE})')

    def items(tab):
        short = tab.removeprefix('UI_MENU_TAB_').lower()
        start = re.search(rf'(?:static|extern "C") void {TAB_FUNC.get(short, "tab_" + short)}\s*\(', src)
        for call in anything.finditer(expand_rows(src, body(src, start.end()))) if start else ():
            if call['row']:
                yield 'row', call[3], call[4], CONTROL.get(call[2], 'row')
            elif call['group']:
                yield 'group', call[6]
            elif call[8] in by_hand:
                yield 'row', *by_hand[call[8]]

    return [(tab, list(items(tab))) for tab in re.findall(r'UI_MENU_[A-Z0-9_]+', names[1] if names else '')]


def dock_plan():
    """[(tab id, page id, groups, own TAB_ name or '')] of kDock; a group is (heading id or '', [keys], fold, span), where
    span is (TAB_ name, first key, end key) for a group that shows a row function's rows as they stand."""
    src = DOCK.read_text(encoding='utf-8')
    plan = src[src.index('kDock = {'):src.index('// Shorter names')]
    out = []
    for m in re.finditer(r'^    \{(UI_\w+), (UI_\w+), (.*?)(?=^    \{UI_|^\};)', plan, re.M | re.S):
        groups = []
        for g in re.finditer(r'\{(UI_\w+|kNoText), "([^"]*)", (true|false)(?:, (TAB_\w+)(?:, (nullptr|"\w+"))?(?:, "(\w+)")?)?\}', m[3]):
            span = (g[4], '' if g[5] in (None, 'nullptr') else g[5].strip('"'), g[6] or '') if g[4] else None
            groups.append(('' if g[1] == 'kNoText' else g[1], ['TOTK_' + k for k in g[2].split() if k[0] != '#'], g[3] == 'true', span))
        own = re.search(r'\{\}, \d+, (TAB_\w+)\}', m[3])
        if m[1] not in HIDDEN_TABS:
            out.append((m[1], m[2], groups, own.group(1) if own else ''))
    names = {'TOTK_' + k: i for k, i in re.findall(r'\{"(\w+)", (UI_\w+)', src[src.index('kDockNames[] = {'):src.index('kDockNeeds[] = {')])}
    needs = {'TOTK_' + k for k in re.findall(r'\{"(\w+)", "\w+"\}', src[src.index('kDockNeeds[] = {'):src.index('kDockStart[]')])}
    start = ['TOTK_' + k for k in re.search(r'kDockStart\[\] = "([^"]*)"', src).group(1).split()]
    return out, names, needs, start


def pages_of(src):
    """The plan with its rows filled in: [(tab id, [(page id, items, own)])], items as tabs() gives them, a row with a
    True behind it when it stands under another setting, a group with whether it is closed until opened."""
    plan, names, needs, start = dock_plan()
    order = re.findall(r'TAB_[A-Z]+', re.search(r'enum \{ (TAB_DISPLAY.*?)TAB_COUNT', src, re.S).group(1))
    by_tab = dict(zip(order, (items for _, items in tabs(src))))
    rows = {}
    for items in by_tab.values():
        for it in items:
            if it[0] == 'row':
                rows.setdefault(it[1], it)
    for r in re.finditer(ROWS, src):   # rows of a function that tabs() does not follow
        rows.setdefault(r.group(2), ('row', r.group(2), r.group(3), CONTROL.get(r.group(1), 'row')))

    def row(key):
        _, _, label, control = rows.get(key, ('row', key, '', 'row'))
        return ('row', key, names.get(key) or label or key.replace('TOTK_', '').replace('_', ' ').capitalize(), control, key in needs)

    out = []
    for tab, page, groups, own in plan:
        items = []
        if not out:
            items = [('group', 'UI_MENU_DOCK_COMMON_SETTINGS', False)] + [row(k)[:4] + (False,) for k in start]
        for title, keys, fold, span in groups:
            if span:
                inside, got = not span[1], []
                for it in by_tab[span[0]]:
                    inside = (inside or it[1] == span[1]) and not (span[2] and it[1] == span[2])
                    if inside:
                        got.append(it + (False,) if it[0] == 'group' else row(it[1]))
                    elif span[2] and it[1] == span[2]:
                        break
            else:
                got = [row(k) for k in keys]
            if title and (got or not span):
                items.append(('group', title, fold))
            items += [it for it in got if it[0] == 'group' or not it[1].startswith('TOTK_COOP_')]   # HIDDEN_TABS' chat keys
        # a heading with nothing under it holds actions only, which have no key
        items = [it for i, it in enumerate(items) if it[0] == 'row' or (i + 1 < len(items) and items[i + 1][0] == 'row')]
        if not out or out[-1][0] != tab:
            out.append((tab, []))
        out[-1][1].append((page, items, own))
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


OVERVIEW_TEXT = '''# The settings menu, as text

The port's settings live in an in-game menu (**F1**). This page is that menu written out: the same tabs and pages, the
same rows in the same order, and the ini key each row writes. `tools/menu_map.py` generates it from the source that
builds the menu: `runtime/ui/menu_dock.inc` for the pages, `runtime/ui/menu.cpp` for the rows, `runtime/ui_text.c` for
the labels, `totk.ini.example` and `settings.md` for the recorded defaults.

A change applies at once; some rows only take effect after a restart, which the row's description says. Every key is
documented, in `totk.ini.example` for player settings and in [`settings.md`](settings.md) for the rest, including the
ones this menu does not show.

See the [settings gallery](settings-gallery.md) for examples of exact values, camera paths and presets.

## The window

```
+--------------------------------------------------------------------------------------+
| Q  Start  Graphics  Game  Controls  Camera  Mods  Companion  System  E   [ search ]  |
+------------------------------------------+-------------------------------------------+
| Screen           | Shadows               |                                           |
| Frame rate       |   Shadow map size   < |                                           |
| Image quality    |   Shadow resolution < |                                           |
| Cel shading      |   Soft shadows    Off |                                           |
| > Lighting       | Depth and bounce      |        the game, in view while            |
| Ray tracing      |   Ambient occlusion   |        a setting changes                  |
| Sky and weather  |     Strength          |                                           |
| Effects          |-----------------------|                                           |
| Color            | What the row under    |                                           |
|                  | the cursor does.      |                                           |
+------------------------------------------+-------------------------------------------+
| PgUp PgDn page   X default   Y more   [ Back to the game ] [ Restart ] [ Quit game ] |
+--------------------------------------------------------------------------------------+
```

The tabs are along the top, the tab's pages down the left, and the page's rows beside them with the description of the
row under the cursor below. `Q`/`E` or `LB`/`RB` change tab, `PgUp`/`PgDn` or `LT`/`RT` change page, the arrows and the
stick move between rows, left and right step a value (hold to speed up), and `Esc` or `F1` closes.

## Tabs

| Tab | Pages |
|---|---|
{tabs}

{count} Cheats shows the cheats of the installed cheat file and Installed mods the installed
mods, so both depend on what is installed rather than on the source. Rows that only do something (a button, a list to
load from) have no ini key and are not listed here.

Each tab has a page of its own here, with its rows in menu order and the first sentence of each key's comment in
`totk.ini.example`; there each ini key links to its full explanation in [`settings.md`](settings.md) where one is
written, or else to its line in `totk.ini.example`.

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
'''


def render_overview(labels, tab_pages, folder):
    rows = []
    for tab, pages in tab_pages:
        name = menu_label(labels, tab)
        file = f'{folder}/{slug(name)}.md'
        titles = [menu_label(labels, page) for page, _, _ in pages]
        rows.append(f'| [{name}]({file}) | ' + ' · '.join(f'[{t}]({file}#{slug(t)})' for t in titles) + ' |')
    pages = [page for _, of_tab in tab_pages for page in of_tab]
    keys = {item[1] for _, items, _ in pages for item in items if item[0] == 'row'}
    count = f'{len(tab_pages)} tabs, {len(pages)} pages, {len(keys)} settings.'
    return OVERVIEW_TEXT.format(tabs='\n'.join(rows), count=count)


def render_tab(tab, pages, labels, defs, anchors, ini, prev_slug, next_slug, overview_name, costs):
    name = menu_label(labels, tab)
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
    a('**F1** opens the menu. A row marked ↳ belongs to the setting above it and shows only while that one is on.')
    a('')
    a(' · '.join(nav))
    a('')
    for page, items, own in pages:
        title = menu_label(labels, page)
        a('## %s' % title)
        a('')
        shot = '%s-%s.png' % (slug(name), slug(title))
        if (DOCS / 'images' / 'tabs' / shot).is_file():
            a('![%s, %s](../images/tabs/%s)' % (name, title, shot))
            a('')
        if own:
            a('_This page is a browser of its own, not a list of settings._')
            a('')
            continue
        if not items:
            a('_This page\'s rows are actions or are built at run time, so there are no ini keys to list._')
            a('')
            continue
        show_cost = any(it[0] == 'row' and costs.get(it[1]) for it in items)
        a('| Row | ini key | Control | Default | What it does |' + (' GPU cost |' if show_cost else ''))
        a('|---|---|---|---|---|' + ('---|' if show_cost else ''))
        for it in items:
            if it[0] == 'group':
                a('| **%s**%s | | | | |%s' % (menu_label(labels, it[1]), ' (closed until opened)' if it[2] else '', ' |' if show_cost else ''))
                continue
            _, key, lbl, ctl, under = it
            short_key = key.replace('TOTK_', '').lower()
            anchor = anchors.get(short_key)
            if anchor:
                cell = '[`%s`](../settings.md#%s)' % (short_key, anchor)
            elif short_key in ini:
                cell = '[`%s`](../../totk.ini.example#L%d)' % (short_key, ini[short_key][0])
            else:
                cell = '`%s`' % short_key
            what = ini[short_key][1].replace('|', '\\|') if short_key in ini else 'See the linked settings reference.'
            line = '| %s%s | %s | %s | %s | %s |' % ('↳ ' if under else '', menu_label(labels, lbl) if lbl.startswith('UI_') else lbl,
                                                    cell, ctl, defs.get(short_key, ''), what)
            a(line + (' %s |' % costs.get(key, '').replace('|', '\\|') if show_cost else ''))
        a('')
    a('---')
    a('')
    a('Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.')
    return '\n'.join(L).rstrip() + '\n'


def build_pages(overview=OVERVIEW):
    """{path: page text} for the overview and every tab, and the menu keys settings.md does not describe."""
    src = ''.join(p.read_text(encoding='utf-8') for p in [MENU, MENU.with_name('coop_menu.cpp'), MENU.with_name('outfits_page.cpp'),
                                                         *sorted(MENU.parent.glob('*_tab.inc'))])
    labels = english_labels()
    defs = defaults()
    tab_pages = pages_of(src)
    anchors = settings_anchors()
    ini = ini_entries()
    costs = gfx_costs()
    tab_dir = overview.parent / overview.stem
    slugs = [slug(menu_label(labels, tab)) for tab, _ in tab_pages]
    if len(set(slugs)) != len(slugs):
        raise SystemExit('two tabs share a page name: %s' % ', '.join(slugs))
    pages = {overview: render_overview(labels, tab_pages, tab_dir.name)}
    unlinked = set()
    for i, (tab, tab_page_list) in enumerate(tab_pages):
        pages[tab_dir / (slugs[i] + '.md')] = render_tab(tab, tab_page_list, labels, defs, anchors, ini,
                                                         slugs[i - 1] if i else None,
                                                         slugs[i + 1] if i + 1 < len(slugs) else None,
                                                         overview.name, costs)
        for _, items, _ in tab_page_list:
            for it in items:
                if it[0] == 'row':
                    key = it[1].replace('TOTK_', '').lower()
                    if key not in anchors and key not in ini:
                        unlinked.add(key)
    return pages, unlinked


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--write', type=Path, metavar='PAGE', help='write the overview here and the tabs in a folder of its name')
    ap.add_argument('--check', nargs='?', const=OVERVIEW, type=Path, metavar='PAGE', help='compare the pages with the sources')
    a = ap.parse_args()
    overview = a.write or OVERVIEW
    pages, unlinked = build_pages(overview)
    if unlinked:
        print(f'warning: {len(unlinked)} menu keys are in neither docs/settings.md nor totk.ini.example, so their rows stay '
              f'unlinked: {", ".join(sorted(unlinked))}')
    if a.check:
        have = {OVERVIEW, *(OVERVIEW.parent / OVERVIEW.stem).glob('*')}
        old = [path for path in sorted(have | set(pages), key=str)
               if path not in pages or not path.is_file() or path.read_text(encoding='utf-8').strip() != pages[path].strip()]
        for path in old:
            print(f'{path.relative_to(ROOT).as_posix()} is out of date or not generated: run python tools/menu_map.py '
                  '--write docs/settings-menu.md')
        if not old:
            print('the settings menu pages match the sources')
        return bool(old)
    if not a.write:
        sys.stdout.write(pages[overview])
    for path, text in sorted(pages.items(), key=lambda page: str(page[0])) if a.write else ():
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding='utf-8', newline='\n')
        print(f'wrote {path} ({len(text.splitlines())} lines)')
    return 0


if __name__ == '__main__':
    sys.exit(main())
