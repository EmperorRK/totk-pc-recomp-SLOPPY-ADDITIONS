"""Per-user record of the last install folder and source paths (setup.json)."""
from __future__ import annotations

import json
import os
import sys
from pathlib import Path

from . import state

FORMAT = 1
ENV = 'TOTK_SETUP_RECENT'
FILES = ('base', 'update', 'keys')
SOURCES = (*FILES, 'firmware')
FIELDS = ('dest', *SOURCES)


def _base_dir() -> Path:
    if sys.platform == 'win32':
        root = os.environ.get('LOCALAPPDATA') or str(Path.home() / 'AppData' / 'Local')
        return Path(root) / 'TotK Recomp'
    root = os.environ.get('XDG_STATE_HOME') or str(Path.home() / '.local' / 'state')
    return Path(root) / 'totk-recomp'


def path() -> Path:
    override = os.environ.get(ENV)
    return Path(override) if override else _base_dir() / 'setup.json'


def usable(name: str, value) -> str | None:
    """Return value when it is an existing absolute path of the expected kind, else None."""
    if not isinstance(value, str) or not value or not os.path.isabs(value):
        return None
    try:
        candidate = Path(value)
        if name == 'dest':
            ok = (candidate / state.NAME).is_file()
        elif name == 'firmware':
            ok = candidate.is_dir()
        else:
            ok = candidate.is_file()
    except (OSError, ValueError):
        return None
    return value if ok else None


def _read_json(file_path: Path) -> dict:
    try:
        data = json.loads(file_path.read_text(encoding='utf-8'))
    except (OSError, ValueError):
        return {}
    return data if isinstance(data, dict) else {}


def read() -> dict:
    """Read the saved setup record, falling back to the new Setup window's state when absent."""
    data = _read_json(path())
    if data or os.environ.get(ENV):
        return data
    alt = _read_json(_base_dir() / 'setup-window' / 'setup.json')
    if not alt:
        return {}
    merged: dict = {}
    if isinstance(alt.get('dest'), str):
        merged['dest'] = alt['dest']
    if isinstance(alt.get('firmware'), str):
        merged['firmware'] = alt['firmware']
    for place in alt.get('places') or ():
        if isinstance(place, str) and place.lower().endswith('.keys') and 'keys' not in merged:
            merged['keys'] = place
    return merged


def load() -> dict[str, str]:
    """Return only recorded entries that currently exist on disk."""
    data = read()
    return {field: data[field] for field in FIELDS if usable(field, data.get(field))}


def save(dest: Path | str, sources: dict | None = None) -> None:
    """Atomically store dest and any valid source paths; silently ignore write errors."""
    target = path()
    staging = target.with_name(target.name + '.tmp')
    current = {k: v for k, v in _read_json(target).items() if k in FIELDS and isinstance(v, str)}
    current['dest'] = os.path.abspath(dest)
    for key, raw in (sources or {}).items():
        if key in SOURCES and isinstance(raw, str) and raw.strip():
            resolved = os.path.abspath(raw.strip())
            if usable(key, resolved):
                current[key] = resolved
    try:
        target.parent.mkdir(parents=True, exist_ok=True)
        staging.write_text(json.dumps({'format': FORMAT, **current}), encoding='utf-8')
        os.replace(staging, target)
    except OSError:
        pass
