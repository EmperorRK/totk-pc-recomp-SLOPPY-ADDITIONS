"""Every setting the runtime knows is described: in totk.ini.example for players or in docs/settings.md for the rest.

    python tests/settings_doc_check.py

Fails when a name of runtime/cfg_table.c is in neither file, when docs/settings.md lists a name the runtime does not
know, or when a default written in docs/settings.md differs from the one the code holds: a row of cfg_rows[] or an
rt_knob(name, default) call. Also fails when the two tables do not hold one setting per line, each once, with a default
that its values allow, and cfg_names[] in strcmp order, so that branches that add different settings do not touch the same
lines. No game files, no build.
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


TABLE = 'runtime/cfg_table.c'
NAME, TEXT = r'"([A-Z0-9_]+)"', r'(NULL|"[^"]*")'
ROW = re.compile(rf'\{{{NAME}, "([^"]*)", {TEXT}, (?:RESTART|LIVE|LOOK|LOOK_WX), {TEXT}\}},\s*(?://.*)?')
NAME_ROW = re.compile(rf'\{{{NAME}, {TEXT}\}},\s*(?://.*)?')


def table_rows(source, table, pattern):
    """(line number, match or None, text) of each row of a table; blank and // lines are left out."""
    lines = source.splitlines()
    first = next(i for i, line in enumerate(lines) if line.endswith(f' {table}[] = {{'))
    for number, line in enumerate(lines[first + 1:], first + 2):
        text = line.strip()
        if text == '};':
            return
        if text and not text.startswith('//'):
            yield number, pattern.fullmatch(text), text


def allows(values, default):
    """Whether a row's values allow its default. An empty one means that the reader decides."""
    if values == 'NULL' or not default:
        return True
    values = values.strip('"')
    low, dots, high = values.partition('..')
    return float(low) <= float(default) <= float(high) if dots else default in values.split('|')


def read_table(source):
    """({name: default}, or None for one without a row in the menu, and what is wrong with the table)."""
    found, problems, before = {}, [], ''
    for table, pattern in (('cfg_rows', ROW), ('cfg_names', NAME_ROW)):
        for number, row, text in table_rows(source, table, pattern):
            at = f'{TABLE}:{number}:'
            if not row:
                problems.append(f'{at} not one whole row of {table}[]: {text}')
                continue
            name = row[1]
            if name in found:
                problems.append(f'{at} {name} has a row already')
            if table == 'cfg_rows':
                if not allows(row[3], row[2]):
                    problems.append(f'{at} the default of {name}, {row[2]}, is not one of its values {row[3]}')
                found.setdefault(name, row[2])
                continue
            if name < before:
                problems.append(f'{at} {name} belongs before {before}')
            before = name
            found.setdefault(name, None)
    return found, problems


def code_defaults(table):
    """{name: default} of the rt_knob calls and of the table, which wins, as it is where a default lives."""
    found = {}
    for path in (ROOT / 'runtime').rglob('*'):
        if path.suffix in ('.c', '.cpp', '.h'):
            text = path.read_text(encoding='utf-8', errors='replace')
            found.update(re.findall(r'rt_knob\("(?:TOTK_)?([A-Z0-9_]+)", *"([^"]*)"\)', text))
    found.update({name: default for name, default in table.items() if default is not None})
    return found


def gfx_cost_problems():
    """Every row on the five Graphics pages has one cost note in runtime/ui/gfx_costs.h, with no duplicate keys or
    duplicated note strings."""
    costs_src = (ROOT / 'runtime' / 'ui' / 'gfx_costs.h').read_text(encoding='utf-8')
    ui = ROOT / 'runtime' / 'ui'
    menu_src = ''.join(p.read_text(encoding='utf-8') for p in [ui / 'menu.cpp', *sorted(ui.glob('*_tab.inc'))])
    problems = []

    consts = {}
    seen_notes = {}
    for m in re.finditer(r'static const char (kGfxCost[A-Za-z0-9_]+)\[\]\s*=\s*"([^"]*)";', costs_src):
        name, text = m.group(1), m.group(2)
        if not text.strip():
            problems.append(f'runtime/ui/gfx_costs.h: {name} is empty')
        if text in seen_notes:
            problems.append(f'runtime/ui/gfx_costs.h: {name} duplicates note text of {seen_notes[text]}')
        seen_notes[text] = name
        consts[name] = text

    table_keys = []
    seen_keys = set()
    for m in re.finditer(r'\{"([^"]+)",\s*(kGfxCost[A-Za-z0-9_]+)\}', costs_src):
        key, cname = m.group(1), m.group(2)
        if cname not in consts:
            problems.append(f'runtime/ui/gfx_costs.h: {key} references unknown constant {cname}')
        if key in seen_keys:
            problems.append(f'runtime/ui/gfx_costs.h: {key} appears twice in kGfxCosts[]')
        seen_keys.add(key)
        table_keys.append(key)

    def fn_body(name):
        m = re.search(r'static [^;]*\b' + name + r'\s*\([^)]*\)\s*\{', menu_src)
        if not m:
            return ''
        i = menu_src.find('{', m.start())
        depth = 0
        for j in range(i, len(menu_src)):
            if menu_src[j] == '{':
                depth += 1
            elif menu_src[j] == '}':
                depth -= 1
                if depth == 0:
                    return menu_src[i:j]
        return menu_src[i:]

    def tab_keys(fn_name):
        b = fn_body(fn_name)
        keys = set(re.findall(
            r'\bopt_(?:toggle|toggle_text|choice_list|choice|slider|button|text_row|typed_row|number_entry|pick_text)\s*\(\s*"([^"]+)"',
            b,
        ))
        for hm in re.finditer(r'\b(rows?_[a-z0-9_]+|folders_retry)\s*\(([^)]*)\)', b):
            if hm.group(1) == 'folders_retry':
                id_m = re.search(r'"([^"]+)"', hm.group(2))
                if id_m:
                    keys.add(id_m.group(1))
            else:
                keys |= tab_keys(hm.group(1))
        return keys

    gfx_keys = set()
    for tab in ('tab_display', 'tab_performance', 'tab_image', 'tab_lighting', 'tab_color'):
        gfx_keys |= tab_keys(tab)

    for key in sorted(gfx_keys - seen_keys):
        problems.append(f'runtime/ui/gfx_costs.h: missing cost note for Graphics-tab row {key}')
    for key in sorted(seen_keys - gfx_keys):
        problems.append(f'runtime/ui/gfx_costs.h: orphan cost note for {key} (not on any Graphics tab)')
    return problems


def main():
    table, problems = read_table((ROOT / TABLE).read_text(encoding='utf-8'))
    example = (ROOT / 'totk.ini.example').read_text(encoding='utf-8')
    doc = (ROOT / 'docs' / 'settings.md').read_text(encoding='utf-8')
    known = set(table)
    in_example = {name.upper() for name in re.findall(r'^#? ?([a-z][a-z0-9_]*) = ', example, re.M)}
    rows = re.findall(r'^\| `([a-z0-9_<>]+)`(?: \(default ([^)]*)\))? \|(.*)$', doc, re.M)
    in_doc = {name.upper() for name, _, _ in rows if '<' not in name}
    # The row of the button bindings names each key in its text.
    for name, _, text in rows:
        if '<' in name:
            in_doc |= {key.upper() for key in re.findall(r'`(bind_[a-z_]+)`', text)}

    problems += gfx_cost_problems()
    problems += [f'{name}: in {TABLE}, described in neither totk.ini.example nor docs/settings.md'
                 for name in sorted(known - in_example - in_doc)]
    problems += [f'{name}: in docs/settings.md, not in {TABLE}' for name in sorted(in_doc - known)]
    # cfg_value and the cfg_int/cfg_double/cfg_bool over it stop the game when the key is unset and cfg_rows[] has no row;
    # a line that tests cfg_get of the same key first reads it only when it is set
    unsafe = set()
    for path in sorted((ROOT / 'runtime').rglob('*')):
        if path.suffix in ('.c', '.cpp', '.h'):
            for line in path.read_text(encoding='utf-8', errors='replace').splitlines():
                for name in re.findall(r'\bcfg_(?:value|int|double|bool)\("TOTK_([A-Z0-9_]+)"\)', line):
                    if table.get(name) is None and f'cfg_get("TOTK_{name}")' not in line:
                        unsafe.add((name, path.relative_to(ROOT).as_posix()))
    problems += [f'{name}: {where} reads it through cfg_value, {TABLE} has no row for the menu: the game stops '
                 f'when it is unset' for name, where in sorted(unsafe)]
    defaults = code_defaults(table)
    for name, written, _ in rows:
        code = defaults.get(name.upper())
        if code and written != f'`{code}`':
            problems.append(f'{name}: docs/settings.md says default {written or "none"}, the code says {code}')

    for problem in problems:
        print(problem)
    print(f'settings_doc_check: {len(known)} names, {len(known & in_example)} in totk.ini.example, '
          f'{len(known & in_doc)} in docs/settings.md, {len(problems)} problems')
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main())
