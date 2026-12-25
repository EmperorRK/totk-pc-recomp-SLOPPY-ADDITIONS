"""Write and check community translation files for the in-game menu (docs/translating.md).

    python tools/lang_file.py new <code> [--from <catalog language>] [-o FILE]
        A template for a new language: every menu text with its English as a comment. --from fills the values from a
        built-in language (a correction file starts from the German text with --from de).
    python tools/lang_file.py update FILE [-o FILE]
        The file brought up to the current menu: new texts added with empty values, removed ones dropped, and the
        texts whose English changed since the file was written marked "# CHANGED" with the old English beside the new.
    python tools/lang_file.py check FILE [--json]
        What the game will make of the file: its language, credits, how many texts it covers, and every line the game
        leaves out (an unknown id, %-placeholders unlike the English, a value over the length limit). Exit 1 on a
        file the game cannot use at all, 0 otherwise. The Discord #translations bot runs this.

Reads the catalog from runtime/ui_text.h and runtime/ui_text*.c; needs no game files. The rules match
runtime/ui_text_user.c parse and same_convs.
"""
import argparse
import ast
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
RT = ROOT / 'runtime'
sys.path.insert(0, str(Path(__file__).resolve().parent))
import ui_text_ids  # noqa: E402

MAX_VALUE = 2048 - 257    # ui_text_user.c MAX_VALUE (UI_DESC_BYTES - 257), in UTF-8 bytes
CATALOG = {'en': 'text_en', 'ru': 'text_ru', 'pt-BR': 'text_pt_br', 'zh-Hans': 'text_zh_hans',
           'zh-Hant': 'text_zh_hant', 'de': 'text_de', 'fr': 'text_fr', 'es': 'text_es', 'it': 'text_it',
           'nl': 'text_nl', 'ja': 'text_ja', 'ko': 'text_ko', 'vi': 'text_vi'}
SOURCES = ('ui_text.c', *sorted(p.name for p in RT.glob('ui_text_langs*.c')))

_TOKEN = re.compile(r'\s+|//[^\n]*|/\*.*?\*/|"(?:[^"\\\n]|\\.)*"|[A-Za-z_][A-Za-z0-9_]*|.', re.S)


def _c_string(lit):
    return ast.literal_eval(lit) if '\\x' not in lit else bytes(lit[1:-1], 'utf-8').decode('unicode_escape')


def _macros():
    """The string macros catalog values use (ui_text_langs.h), with their Windows values."""
    text = (RT / 'ui_text_langs.h').read_text(encoding='utf-8')
    text = re.sub(r'#else.*?#endif', '', text, flags=re.S)
    return {m.group(1): _c_string(m.group(2)) for m in re.finditer(r'#define\s+(\w+)\s+("(?:[^"\\]|\\.)*")\s*$', text, re.M)}


def _entries(body, macros):
    """{id name: text} for every [UI_X] = "..." "..." of an array body."""
    out = {}
    for m in re.finditer(r'\[(UI_[A-Z0-9_]+)\]\s*=\s*', body):
        parts, pos = [], m.end()
        for t in _TOKEN.finditer(body, pos):
            tok = t.group(0)
            if tok.isspace() or tok.startswith('//') or tok.startswith('/*'):
                continue
            if tok.startswith('"'):
                parts.append(_c_string(tok))
            elif tok in macros:
                parts.append(macros[tok])
            else:
                break
        if parts:
            out[m.group(1)] = ''.join(parts)
    return out


def catalog(lang):
    """{id name: text} of a built-in language's menu texts."""
    macros = _macros()
    name = CATALOG[lang]
    head = (RT / 'ui_text_langs.h').read_text(encoding='utf-8')
    names = _entries(re.search(r'#define LANG_NAMES(.*?)\n\n', head, re.S).group(1).replace('\\\n', '\n'), macros)
    for src in SOURCES:
        text = (RT / src).read_text(encoding='utf-8')
        m = re.search(rf'\b{name}\[UI_TEXT_COUNT\]\s*=\s*\{{(.*?)\n\}};', text, re.S)
        if m:
            got = _entries(m.group(1), macros)
            if 'LANG_NAMES' in m.group(1) or 'SWKBD(' in m.group(1):
                got = {**names, **got}
            return got
    raise SystemExit(f'lang_file: no catalog array {name}')


def menu_ids():
    """The menu ids in order (UI_MENU_FIRST..UI_MENU_LAST_ID of ui_text.h), the ones a template lists."""
    names = ui_text_ids.id_names()
    text = (RT / 'ui_text.h').read_text(encoding='utf-8')
    first = re.search(r'UI_MENU_FIRST,\s*(UI_\w+)\s*=\s*UI_MENU_FIRST', text).group(1)
    last = re.search(r'UI_MENU_LAST_ID\s*=\s*(UI_\w+)', text).group(1)
    return names[names.index(first):names.index(last) + 1]


_CONV = re.compile(r'%%|%[-+#0]*\d*(?:\.\d*)?[hlLzjtqI]*[diouxXeEfFgGaAcsp]')


def convs(s):
    """The printf conversions of s in order, as ui_text_user.c next_conv reads them ("%%" is text)."""
    return [m.group(0) for m in _CONV.finditer(s) if m.group(0) != '%%']


def unescape(v):
    return re.sub(r'\\([nts\\])', lambda m: {'n': '\n', 't': '\t', 's': ' ', '\\': '\\'}[m.group(1)], v)


def escape(v):
    """As ui_text_user.c put_value: \\, line breaks and tabs escaped, a space at either end as \\s."""
    v = v.replace('\\', '\\\\').replace('\n', '\\n').replace('\t', '\\t')
    if v.startswith(' '):
        v = '\\s' + v[1:]
    if len(v) > 1 and v.endswith(' '):
        v = v[:-1] + '\\s'
    return v


def parse(path):
    """(header {key: value}, values {id: text}, english {id: the "# English:" comment above it}, problems [(line,
    what)]) with the game's rules."""
    head, values, english, problems = {}, {}, {}, []
    known = set(ui_text_ids.id_names())
    last_en = None
    text = Path(path).read_bytes().decode('utf-8', errors='replace')
    if text.startswith('\ufeff'):
        text = text[1:]
    for no, raw in enumerate(text.split('\n'), 1):
        s = raw.strip(' \t\r')
        if s.startswith('# English:'):
            last_en = unescape(s[len('# English:'):].strip())
            continue
        if not s or s.startswith('#'):
            continue
        if '=' not in s:
            problems.append((no, "no '=' on the line"))
            continue
        key, val = (x.strip(' \t') for x in s.split('=', 1))
        val = unescape(val)
        if key.startswith('@'):
            head[key[1:]] = val
            continue
        en_comment, last_en = last_en, None
        if not val:
            continue
        if key not in known:
            problems.append((no, f'{key}: no menu text has this name (renamed or removed)'))
            continue
        if len(val.encode('utf-8')) > MAX_VALUE:
            problems.append((no, f'{key}: longer than {MAX_VALUE} bytes'))
            continue
        values[key] = val
        if en_comment is not None:
            english[key] = en_comment
    return head, values, english, problems


def check(path):
    head, values, english, problems = parse(path)
    en = catalog('en')
    fatal = []
    code = head.get('language', '')
    if not code:
        fatal.append('no "@language = <code>" line: the game cannot tell which language the file is')
    elif code == 'en':
        fatal.append('English cannot be replaced: it is the text every translation is checked against')
    elif not re.fullmatch(r'[A-Za-z]{2,3}(-[A-Za-z0-9]{2,8})*', code):
        fatal.append(f'@language "{code}" is not a language code such as pl, uk or pt-PT')
    notes = [] if head.get('translators') else ['no "@translators = <your name>" line: the credits would show "?"']
    good, changed = {}, []
    for key, val in values.items():
        if convs(val) != convs(en.get(key, '')):
            problems.append((0, f'{key}: placeholders {convs(val)} differ from the English {convs(en.get(key, ""))}'))
            continue
        good[key] = val
        if key in english and key in en and english[key] != en[key]:
            changed.append(key)
    ids = menu_ids()
    return {
        'file': Path(path).name, 'language': code, 'name': head.get('name') or code,
        'translators': head.get('translators', ''), 'discord': head.get('discord', ''),
        'builtin': code in CATALOG, 'strings': sum(1 for k in good if k in set(ids)), 'total': len(ids),
        'changed_english': changed, 'notes': notes, 'problems': [f'line {n}: {w}' if n else w for n, w in problems],
        'fatal': fatal, 'ok': not fatal,
    }


def write_template(code, name, translators, discord, values, old_english=None, out=None):
    en = catalog('en')
    lines = ['# TotK Recomp menu translation. How to write one and get credited: docs/translating.md',
             '# Keep the %s / %d placeholders as they are. An empty value shows the English text.',
             '', f'@language = {code}', f'@name = {name}', f'@translators = {translators}', f'@discord = {discord}', '']
    for key in menu_ids():
        if key not in en or not en[key]:
            continue
        lines.append('')
        if old_english and key in old_english and key in values and old_english[key] != en[key]:
            lines.append(f'# CHANGED: the English was: {escape(old_english[key])}')
        lines.append(f'# English: {escape(en[key])}')
        lines.append(f'{key} = {escape(values.get(key, ""))}')
    text = '\n'.join(lines) + '\n'
    if out:
        Path(out).write_text(text, encoding='utf-8', newline='\n')
    else:
        sys.stdout.buffer.write(text.encode('utf-8'))


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)
    n = sub.add_parser('new')
    n.add_argument('code')
    n.add_argument('--from', dest='src', choices=sorted(CATALOG))
    n.add_argument('-o', '--out')
    u = sub.add_parser('update')
    u.add_argument('file')
    u.add_argument('-o', '--out')
    c = sub.add_parser('check')
    c.add_argument('file')
    c.add_argument('--json', action='store_true')
    a = ap.parse_args(argv)
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(encoding='utf-8')   # language names in their own script on a cp1252 console
    if a.cmd == 'new':
        values = catalog(a.src) if a.src and a.src != 'en' else {}
        names = catalog('en')
        name = names.get(f'UI_MENU_LANGNAME_{a.code.upper().replace("-", "_")}', a.code)
        write_template(a.code, name, '', '', values, out=a.out)
        return 0
    if a.cmd == 'update':
        head, values, english, _ = parse(a.file)
        write_template(head.get('language', ''), head.get('name', ''), head.get('translators', ''),
                       head.get('discord', ''), values, english, a.out or a.file)
        return 0
    r = check(a.file)
    if a.json:
        print(json.dumps(r, ensure_ascii=False, indent=1))
    else:
        print(f"{r['file']}: {r['name']} ({r['language'] or '?'}) by {r['translators'] or '?'}"
              f"{' - corrects the built-in text' if r['builtin'] else ''}")
        print(f"  {r['strings']} of {r['total']} menu texts")
        for w in r['fatal']:
            print(f'  ERROR {w}')
        for w in r['problems']:
            print(f'  left out: {w}')
        for w in r['notes']:
            print(f'  note: {w}')
        if r['changed_english']:
            print(f"  {len(r['changed_english'])} texts changed in English since: run update to see them")
    return 0 if r['ok'] else 1


if __name__ == '__main__':
    sys.exit(main())
