"""Every setting is described once and truly: what the runtime knows (runtime/cfg_table.c), what it uses, and what the two
documents say of it (totk.ini.example for players, docs/settings.md for the rest).

    python tests/settings_doc_check.py

- the two tables in runtime/cfg_table.c hold one setting a line, each once, with a default that its values allow, and
  cfg_names[] stands in strcmp order: branches that add settings then stay off each other's lines
- each of these names is in one of the documents, and docs/settings.md has no others
- a default that a document gives is the one in the code: its row in cfg_rows[], or an rt_knob(name, default) call
- nothing reads a name through cfg_value, cfg_int, cfg_double or cfg_bool that has no row in cfg_rows[]: they stop the game
  when it is unset. A statement that asks cfg_get for the same name may
- every row on a Graphics page of the menu has its note on cost (runtime/ui/gfx_costs.h)

No game files, no build.
"""
import re
import sys
from pathlib import Path
from typing import NamedTuple

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'runtime'
TABLE = 'runtime/cfg_table.c'
NAME, TEXT = r'"([A-Z0-9_]+)"', r'(NULL|"[^"]*")'
ROW = re.compile(rf'\{{{NAME}, "([^"]*)", {TEXT}, (?:RESTART|LIVE|LOOK|LOOK_WX), {TEXT}\}},\s*(?://.*)?')
NAME_ROW = re.compile(rf'\{{{NAME}, {TEXT}\}},\s*(?://.*)?')
READERS = {'cfg_value', 'cfg_int', 'cfg_double', 'cfg_bool'}
# A comment, a string, a character, a word, or one other sign
C_PART = re.compile(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|\w+|[^\w\s]', re.S)


class Part(NamedTuple):
    text: str
    line: int


def c_parts(source):
    """A C source without its comments."""
    parts, line, at = [], 1, 0
    for found in C_PART.finditer(source):
        line += source.count('\n', at, found.start())
        at = found.start()
        if not found[0].startswith(('//', '/*')):
            parts.append(Part(found[0], line))
    return parts


def inner(part):
    return part.text[1:-1]


def is_string(part):
    return part.text.startswith('"')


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


def uses(parts):
    """(reader, name, default or None, line, names that the same statement asks cfg_get for) of every read of a setting"""
    asked = set()
    for i, p in enumerate(parts):
        if p.text in ';{}':
            asked = set()
        elif p.text in READERS | {'rt_knob', 'cfg_get'} and i + 2 < len(parts) and parts[i + 1].text == '(' and is_string(parts[i + 2]):
            name = inner(parts[i + 2]).removeprefix('TOTK_')
            if p.text == 'cfg_get':
                asked.add(name)
                continue
            default = inner(parts[i + 4]) if p.text == 'rt_knob' and is_string(parts[i + 4]) else None
            yield p.text, name, default, p.line, asked


def same(written, real):
    """Two ways to write one value: 1.50 and 1.5, off and 0."""
    def plain(text):
        text = {'off': '0', 'on': '1'}.get(text, text)
        try:
            return float(text)
        except ValueError:
            return text
    return plain(written) == plain(real)


def of_example(text):
    """[(name, value)] of totk.ini.example. A line of prose may look like one: its value has blanks and no quotes."""
    for name, value in re.findall(r'^(?:# ?)?([a-z][a-z0-9_]*) = (.*)$', text, re.M):
        value = re.sub(r'\s+#.*', '', value).strip()
        if value.startswith('"') and value.endswith('"'):
            yield name.upper(), value[1:-1]
        else:
            yield name.upper(), None if ' ' in value else value


def of_reference(text):
    """[(name, default or None)] of the tables in docs/settings.md. A row whose name has a <part> names its keys in
    its text."""
    for line in text.splitlines():
        if not line.startswith('| `'):
            continue
        cell, _, rest = line[2:].partition(' | ')
        names = re.findall(r'`([^`]+)`(?: \(default (.*?)\))?(?:, |$)', cell)
        for i, (name, default) in enumerate(names):
            default = default or next((d for _, d in names[i:] if d), None)   # `a`, `b` (default `0`): of both
            if '<' in name:
                stem = name.split('<')[0]
                yield from ((key.upper(), None) for key in re.findall(r'`([a-z0-9_]+)`', rest) if key.startswith(stem) and key != stem)
            elif re.fullmatch('[a-z0-9_]+', name):
                yield name.upper(), default


def gfx_cost_problems():
    """Every row on the five Graphics pages has one cost note in runtime/ui/gfx_costs.h, with no duplicate keys or
    duplicated note strings."""
    costs_src = (ROOT / 'runtime' / 'ui' / 'gfx_costs.h').read_text(encoding='utf-8')
    ui = RUNTIME / 'ui'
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
            r'\bopt_(?:toggle|toggle_text|choice_list|choice|slider|button|text_row|typed_row|number_entry|pick_text|color_row|slider_text)\s*\(\s*"([^"]+)"',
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
    found, problems = read_table((ROOT / TABLE).read_text(encoding='utf-8'))
    known, defaults = set(found), {name: default for name, default in found.items() if default is not None}
    problems += gfx_cost_problems()

    of_code = dict(defaults)
    for path in sorted(p for p in RUNTIME.rglob('*') if p.suffix in ('.c', '.cpp', '.h')):
        source = path.read_text(encoding='utf-8', errors='replace')
        if not re.search(r'\b(?:cfg_(?:value|int|double|bool)|rt_knob)\("', source):
            continue
        for reader, name, default, line, asked in uses(c_parts(source)):
            if reader == 'rt_knob':
                of_code.setdefault(name, default)
            elif name not in defaults and name not in asked:
                problems.append(f'{path.relative_to(ROOT).as_posix()}:{line}: {reader} of {name}, which has no row in cfg_rows[]: '
                                'the game stops when it is unset')

    example = list(of_example((ROOT / 'totk.ini.example').read_text(encoding='utf-8')))
    reference = list(of_reference((ROOT / 'docs/settings.md').read_text(encoding='utf-8')))
    in_example, in_reference = {name for name, _ in example}, {name for name, _ in reference}
    problems += [f'{name}: in neither totk.ini.example nor docs/settings.md' for name in sorted(known - in_example - in_reference)]
    problems += [f'{name}: docs/settings.md has it, the runtime does not know it' for name in sorted(in_reference - known)]
    for name, written in example:
        real = of_code.get(name)
        if real and written is not None and not same(written, real):
            problems.append(f'{name}: totk.ini.example shows {written}, the default is {real}')
    for name, written in reference:
        real = of_code.get(name)
        if real and written != f'`{real}`':
            problems.append(f'{name}: docs/settings.md gives {written or "no default"}, the default is {real}')

    print('\n'.join(problems))
    print(f'{len(known)} settings, {len(known & in_example)} in totk.ini.example, {len(known & in_reference)} in docs/settings.md: '
          f'{len(problems)} problems')
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main())
