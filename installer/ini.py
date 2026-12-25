"""Read and update totk.ini settings without disturbing unrelated lines or comments."""
from __future__ import annotations

import os
import re
import uuid
from pathlib import Path

LANGUAGES = (
    'ja', 'en-US', 'en-GB', 'fr', 'fr-CA', 'de', 'it', 'es', 'es-419',
    'nl', 'pt', 'pt-BR', 'ru', 'ko', 'zh-Hans', 'zh-Hant',
)
LANGUAGE_CHOICES = (*LANGUAGES, 'auto')
ALIASES = {'zh-CN': 'zh-Hans', 'zh-TW': 'zh-Hant'}
NEED_SHARED_FONTS = ('ko', 'zh-Hans', 'zh-Hant')
ZGW_SKIN_OFF = ('0', 'off', 'no', 'false')

_SECTION_RE = re.compile(r'^\s*\[([^\]]*)\]\s*$')
_LANG_ACTIVE_RE = re.compile(r'^([ \t]*)(?:totk_)?lang([ \t]*=[ \t]*)(.*?)([ \t]*)$', re.IGNORECASE)
_LANG_COMMENT_RE = re.compile(r'^\s*[#;]\s*(?:totk_)?lang\s*=', re.IGNORECASE)


def _split_lines(text: str) -> list[tuple[str, str]]:
    """Split text into (body, line_ending) pairs preserving CR, LF and CRLF."""
    out: list[tuple[str, str]] = []
    pos, n = 0, len(text)
    while pos < n:
        end = pos
        while end < n and text[end] not in '\r\n':
            end += 1
        nl = end
        if nl < n:
            if text[nl] == '\r' and nl + 1 < n and text[nl + 1] == '\n':
                nl += 2
            else:
                nl += 1
        out.append((text[pos:end], text[end:nl]))
        pos = nl
    return out


def _unquote(raw: str) -> str:
    if len(raw) >= 2 and raw[0] == '"' and raw[-1] == '"':
        return raw[1:-1]
    return raw


def canonical_language(code):
    """Map legacy Chinese codes to the canonical game language tags."""
    return ALIASES.get(code, code)


def get_language(text: str) -> str | None:
    """Return the last non-empty active lang value in totk.ini text, or None."""
    for body, _ in reversed(_split_lines(text)):
        match = _LANG_ACTIVE_RE.match(body)
        if match:
            val = _unquote(match.group(3))
            if val:
                return val
    return None


def set_language(text: str, lang: str) -> str:
    """Set lang in totk.ini text, or remove active lang overrides when lang == 'auto'."""
    lang = canonical_language(lang)
    rows = _split_lines(text)
    if lang == 'auto':
        return ''.join(body + eol for body, eol in rows if not _LANG_ACTIVE_RE.match(body))

    default_eol = (rows[0][1] if rows else '') or '\n'

    for idx in range(len(rows) - 1, -1, -1):
        body, eol = rows[idx]
        match = _LANG_ACTIVE_RE.match(body)
        if match:
            rows[idx] = (f'{match.group(1)}lang{match.group(2)}{lang}', eol)
            return ''.join(b + e for b, e in rows)

    for idx, (body, eol) in enumerate(rows):
        if _LANG_COMMENT_RE.match(body):
            rows[idx] = (f'lang = {lang}', eol)
            return ''.join(b + e for b, e in rows)

    for idx, (body, eol) in enumerate(rows):
        match = _SECTION_RE.match(body)
        if match and match.group(1).strip().lower() == 'language':
            use_eol = eol or default_eol
            rows[idx] = (body, use_eol)
            rows.insert(idx + 1, (f'lang = {lang}', use_eol))
            return ''.join(b + e for b, e in rows)

    if rows and not rows[-1][1]:
        rows[-1] = (rows[-1][0], default_eol)
    if rows and rows[-1][0].strip():
        rows.append(('', default_eol))
    rows.append(('[language]', default_eol))
    rows.append((f'lang = {lang}', default_eol))
    return ''.join(b + e for b, e in rows)


def set_key(text: str, key: str, value: str, section: str | None = None) -> str:
    """Update the last active occurrence of key, uncomment a commented one, or add it."""
    esc = re.escape(key)
    active_re = re.compile(rf'^([ \t]*)(?:totk_)?{esc}([ \t]*=[ \t]*)(.*?)([ \t]*)$', re.IGNORECASE)
    comment_re = re.compile(rf'^\s*[#;]\s*(?:totk_)?{esc}\s*=', re.IGNORECASE)
    lines = text.splitlines()

    for idx in range(len(lines) - 1, -1, -1):
        match = active_re.match(lines[idx])
        if match:
            lines[idx] = f'{match.group(1)}{key}{match.group(2)}{value}'
            return '\n'.join(lines) + '\n'

    for idx, line in enumerate(lines):
        if comment_re.match(line):
            lines[idx] = f'{key} = {value}'
            return '\n'.join(lines) + '\n'

    if section:
        wanted = section.lower()
        for idx, line in enumerate(lines):
            match = _SECTION_RE.match(line)
            if match and match.group(1).strip().lower() == wanted:
                lines.insert(idx + 1, f'{key} = {value}')
                return '\n'.join(lines) + '\n'
        if lines and lines[-1].strip():
            lines.append('')
        lines.extend([f'[{section}]', f'{key} = {value}'])
    else:
        lines.append(f'{key} = {value}')
    return '\n'.join(lines) + '\n'


def apply_preset(text: str, settings: dict | None) -> str:
    """Apply every key/value in settings under [display] while keeping other keys intact."""
    for key, value in (settings or {}).items():
        text = set_key(text, key, value, section='display')
    return text


def read_language(dest: Path | str, *, automatic: bool = False) -> str | None:
    """Read the language override in <dest>/totk.ini, or 'auto' when automatic=True and unset."""
    try:
        content = (Path(dest) / 'totk.ini').read_text(encoding='utf-8-sig')
    except (OSError, UnicodeDecodeError):
        return None
    found = get_language(content)
    if found is None and automatic:
        return 'auto'
    return canonical_language(found)


def installed_language(dest: Path | str, state: dict) -> str | None:
    """Prefer the player's current totk.ini language over the stored install record."""
    current = read_language(dest, automatic=True)
    if current in LANGUAGE_CHOICES:
        return current
    return canonical_language(state.get('lang'))


def write(dest: Path | str, lang: str, example: Path | str | None = None,
          preset: dict | None = None, force_preset: bool = False) -> Path:
    """Atomically write <dest>/totk.ini with lang and optional device preset."""
    target = Path(dest) / 'totk.ini'
    exists = target.is_file()
    if exists:
        original = target.read_bytes()
    elif example and Path(example).is_file():
        original = Path(example).read_bytes()
    else:
        original = b''

    bom = b'\xef\xbb\xbf' if original.startswith(b'\xef\xbb\xbf') else b''
    body = original.decode('utf-8-sig')
    use_preset = bool(preset) and (not exists or force_preset)

    if exists and not use_preset and lang != 'auto' and get_language(body) == canonical_language(lang):
        return target

    updated = set_language(body, lang)
    if use_preset:
        updated = apply_preset(updated, preset)
    payload = bom + updated.encode('utf-8')
    if exists and payload == original:
        return target

    staging = target.with_name(f'totk.ini.{uuid.uuid4().hex}.tmp')
    try:
        with staging.open('xb') as handle:
            if exists and os.name == 'posix':
                os.fchmod(handle.fileno(), target.stat().st_mode & 0o777)
            handle.write(payload)
        os.replace(staging, target)
    except OSError:
        staging.unlink(missing_ok=True)
        raise
    return target


def zgw_skin_value(dest: Path | str) -> str | None:
    """Return the last active zgw_clean_skin value in <dest>/totk.ini (lower case), or None."""
    try:
        content = (Path(dest) / 'totk.ini').read_text(encoding='utf-8', errors='replace')
    except OSError:
        return None
    result = None
    for line in content.splitlines():
        match = re.match(r'^\s*(?:totk_)?zgw_clean_skin\s*=\s*(\S*)', line, re.IGNORECASE)
        if match:
            result = match.group(1).lower()
    return result
