"""totk.ini: set the game language and keep everything else (keys and syntax as runtime/cfg.c reads them).

A new file starts from totk.ini.example, whose lines are all commented defaults. The language goes into `lang`
(a Switch language code, runtime/ov_system.c): the last active `lang = ...` line is rewritten in place, else the commented
`# lang = ...` line of the example is activated, else the line is added to [language] (created at the end if
missing). Choosing auto removes every active language override and keeps the locale setting.
Other lines, comments and line order stay as they are.
"""
import os
import re
from io import StringIO
from pathlib import Path
from uuid import uuid4

# runtime/ov_system.c: the codes TOTK_LANG offers. Each language appears once, under the code the game accepts.
LANGUAGES = ('ja', 'en-US', 'en-GB', 'fr', 'fr-CA', 'de', 'it', 'es', 'es-419', 'nl', 'pt', 'pt-BR', 'ru', 'ko',
             'zh-Hans', 'zh-Hant')
LANGUAGE_CHOICES = LANGUAGES + ('auto',)   # installer-only; omit LANG in the runtime INI
# Older installer builds wrote these two codes; they are read as the canonical ones and rewritten on the next install.
ALIASES = {'zh-CN': 'zh-Hans', 'zh-TW': 'zh-Hant'}
# Their text falls back to the Switch shared fonts (runtime/ov_system.c), which the fonts step extracts from the
# firmware folder when the player gives one.
NEED_SHARED_FONTS = ('ko', 'zh-Hans', 'zh-Hant')

ACTIVE = re.compile(r'^(\s*)(?:totk_)?lang(\s*=\s*)(.*?)(\s*)$', re.IGNORECASE)
COMMENTED = re.compile(r'^\s*[#;]\s*(?:totk_)?lang\s*=.*$', re.IGNORECASE)
SECTION = re.compile(r'^\s*\[(.*)\]\s*$')


def canonical_language(lang):
    """The code LANGUAGES lists for lang: an alias of an older installer build is mapped, anything else is kept."""
    return ALIASES.get(lang, lang)


def set_language(text, lang):
    """text with `lang = <lang>` (an alias written as its canonical code); see the module docstring."""
    lang = canonical_language(lang)
    # Keep the terminator on each line, including a missing final one. StringIO with newline='' recognizes
    # the same CR, LF and CRLF boundaries as the game without translating them on Windows.
    lines = list(StringIO(text, newline=''))
    if lang == 'auto':
        return ''.join(line for line in lines if not ACTIVE.match(line))

    def ending(line):
        return line[len(line.rstrip('\r\n')):]

    eol = (ending(lines[0]) if lines else '') or '\n'
    for i in range(len(lines) - 1, -1, -1):
        m = ACTIVE.match(lines[i].rstrip('\r\n'))
        if m:
            lines[i] = f'{m.group(1)}lang{m.group(2)}{lang}{ending(lines[i])}'
            return ''.join(lines)
    for i, line in enumerate(lines):
        if COMMENTED.match(line.rstrip('\r\n')):
            lines[i] = f'lang = {lang}{ending(lines[i])}'
            return ''.join(lines)
    for i, line in enumerate(lines):
        m = SECTION.match(line.rstrip('\r\n'))
        if m and m.group(1).strip().lower() == 'language':
            if not ending(line):
                lines[i] += eol
            lines.insert(i + 1, f'lang = {lang}{ending(line) or eol}')
            return ''.join(lines)
    if lines and not ending(lines[-1]):
        lines[-1] += eol
    if lines and lines[-1].strip():
        lines.append(eol)
    return ''.join(lines) + f'[language]{eol}lang = {lang}{eol}'


def get_language(text):
    for line in reversed(text.splitlines()):
        m = ACTIVE.match(line)
        if m:
            value = m.group(3)
            if len(value) >= 2 and value[0] == value[-1] == '"':
                value = value[1:-1]
            if value:   # cfg.c cfg_load ignores empty values, including an empty quoted string
                return value
    return None


def set_key(text, key, value, section=None):
    """Set key = value in totk.ini text: rewrite the last active line, else uncomment the example line, else append."""
    active = re.compile(rf'^(\s*)(?:totk_)?{re.escape(key)}(\s*=\s*)(.*?)(\s*)$', re.IGNORECASE)
    commented = re.compile(rf'^\s*[#;]\s*(?:totk_)?{re.escape(key)}\s*=.*$', re.IGNORECASE)
    lines = text.splitlines()
    for i in range(len(lines) - 1, -1, -1):
        m = active.match(lines[i])
        if m:
            lines[i] = f'{m.group(1)}{key}{m.group(2)}{value}'
            return '\n'.join(lines) + '\n'
    for i, line in enumerate(lines):
        if commented.match(line):
            lines[i] = f'{key} = {value}'
            return '\n'.join(lines) + '\n'
    if section:
        for i, line in enumerate(lines):
            m = SECTION.match(line)
            if m and m.group(1).strip().lower() == section.lower():
                lines.insert(i + 1, f'{key} = {value}')
                return '\n'.join(lines) + '\n'
        if lines and lines[-1].strip():
            lines.append('')
        lines += [f'[{section}]', f'{key} = {value}']
    else:
        lines.append(f'{key} = {value}')
    return '\n'.join(lines) + '\n'


def apply_preset(text, settings):
    """Write every key/value of a device preset dict into totk.ini text without touching unrelated lines."""
    for key, value in (settings or {}).items():
        text = set_key(text, key, value, section='display')
    return text


def read_language(dest, *, automatic=False):
    """Read an override, or auto when requested and a readable INI has no active override."""
    try:
        text = (Path(dest) / 'totk.ini').read_text(encoding='utf-8-sig')
    except (OSError, UnicodeDecodeError):
        return None
    value = get_language(text)
    return "auto" if automatic and value is None else canonical_language(value)


def installed_language(dest, state):
    """For updates, prefer the player's current supported language to the install record."""
    current = read_language(dest, automatic=True)
    return current if current in LANGUAGE_CHOICES else canonical_language(state.get('lang'))


def write(dest, lang, example=None, preset=None, force_preset=False):
    """Write dest/totk.ini with lang; an existing file keeps its other lines.

    preset: optional {key: value} mapping applied when creating a new totk.ini, or also on an existing file when
    force_preset is True (one-click "Reset to recommended"). Returns the path.
    """
    path = Path(dest) / 'totk.ini'
    existed = path.is_file()
    if existed:
        raw = path.read_bytes()
    elif example and Path(example).is_file():
        raw = Path(example).read_bytes()
    else:
        raw = b''
    bom = b'\xef\xbb\xbf' if raw.startswith(b'\xef\xbb\xbf') else b''
    text = raw.decode('utf-8-sig')
    with_preset = bool(preset) and (not existed or force_preset)
    if existed and not with_preset and lang != 'auto' and get_language(text) == canonical_language(lang):
        return path
    new_text = set_language(text, lang)
    if with_preset:
        new_text = apply_preset(new_text, preset)
    new = bom + new_text.encode('utf-8')
    if existed and new == raw:
        return path
    # Stage beside the destination without claiming another writer's totk.ini.tmp.
    tmp = path.with_name(f'totk.ini.{uuid4().hex}.tmp')
    staged = tmp.open('xb')
    try:
        with staged:
            if existed and os.name == 'posix':
                os.fchmod(staged.fileno(), path.stat().st_mode & 0o777)
            staged.write(new)
        os.replace(tmp, path)
    except OSError:
        tmp.unlink(missing_ok=True)
        raise
    return path


# The zgw_clean_skin values that switch off the recomp no-cel-shading changes for ZGW's Zelda (steps.py, ZgwSkin).
ZGW_SKIN_OFF = ('0', 'off', 'no', 'false')


def zgw_skin_value(dest):
    """<dest>/totk.ini's last zgw_clean_skin value, lower case, or None without the key or the file. The key is read in
    any section, as the game reads totk.ini."""
    try:
        text = (dest / 'totk.ini').read_text(encoding='utf-8', errors='replace')
    except OSError:
        return None
    value = None
    for line in text.splitlines():
        m = re.match(r'^\s*(?:totk_)?zgw_clean_skin\s*=\s*(\S*)', line, re.IGNORECASE)
        if m:
            value = m.group(1).lower()
    return value
