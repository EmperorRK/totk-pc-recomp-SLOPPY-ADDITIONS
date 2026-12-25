"""Every setting is described once and truly: what the runtime knows (runtime/cfg.c), what it uses, and what the two
documents say of it (totk.ini.example for players, docs/settings.md for the rest).

    python tests/settings_doc_check.py

- known[] in runtime/cfg.c holds one name a line, in strcmp order, none twice: changes that add names then stay off each
  other's lines
- each of these names is in one of the documents, and docs/settings.md has no others
- a default that a document gives is the one in the code: the row in metas[], or an rt_knob(name, default) call
- nothing reads a name through cfg_value, cfg_int, cfg_double or cfg_bool that has no row in metas[]: they stop the game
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


def table(parts, name):
    """What stands between the braces of the array of this name."""
    words = [p.text for p in parts]
    start = next(i for i in range(len(words)) if words[i:i + 5] == [name, '[', ']', '=', '{']) + 5
    depth = 1
    for end in range(start, len(words)):
        depth += {'{': 1, '}': -1}.get(words[end], 0)
        if not depth:
            return parts[start:end]
    raise ValueError(f'{name}[] has no end')


def inner(part):
    return part.text[1:-1]


def is_string(part):
    return part.text.startswith('"')


def names_in_order(rows):
    """What is wrong with the order of known[]."""
    names = [p for p in rows if is_string(p)]
    for one, two in zip(names, names[1:]):
        where = f'runtime/cfg.c:{two.line}: {inner(two)}'
        if one.line == two.line:
            yield f'{where}: known[] has one name a line'
        if inner(one) == inner(two):
            yield f'{where} is in known[] twice'
        elif inner(one).encode() > inner(two).encode():
            yield f'{where} belongs before {inner(one)} in known[]'
    for p in rows:
        if not is_string(p) and p.text != ',':
            yield f'runtime/cfg.c:{p.line}: {p.text} in known[], which holds names only'
    for p, after in zip(rows, rows[1:]):
        if is_string(p) and is_string(after):
            yield f'runtime/cfg.c:{p.line}: no comma after {inner(p)}: C joins it with the next name'
    yield from (f'runtime/cfg.c:{p.line}: {inner(p)} is no name' for p in names if not re.fullmatch('[A-Z0-9_]+', inner(p)))


def fixed_defaults(rows):
    """{name: default} of metas[]"""
    return {inner(rows[i + 1]): inner(rows[i + 3]) for i, p in enumerate(rows)
            if p.text == '{' and is_string(rows[i + 1]) and is_string(rows[i + 3])}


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
    menu_src = (ROOT / 'runtime' / 'ui' / 'menu.cpp').read_text(encoding='utf-8')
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
    parts = c_parts((RUNTIME / 'cfg.c').read_text(encoding='utf-8'))
    rows = table(parts, 'known')
    known, defaults = {inner(p) for p in rows if is_string(p)}, fixed_defaults(table(parts, 'metas'))
    problems = [*names_in_order(rows), *gfx_cost_problems()]
    problems += [f'runtime/cfg.c: {name} has a row in metas[] and is not in known[]' for name in sorted(defaults.keys() - known)]

    of_code = dict(defaults)
    for path in sorted(p for p in RUNTIME.rglob('*') if p.suffix in ('.c', '.cpp', '.h')):
        source = path.read_text(encoding='utf-8', errors='replace')
        if not re.search(r'\b(?:cfg_(?:value|int|double|bool)|rt_knob)\("', source):
            continue
        for reader, name, default, line, asked in uses(c_parts(source)):
            if reader == 'rt_knob':
                of_code.setdefault(name, default)
            elif name not in defaults and name not in asked:
                problems.append(f'{path.relative_to(ROOT).as_posix()}:{line}: {reader} of {name}, which has no row in metas[]: '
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
