"""Read and atomically write totk-install.json in an install folder."""
from __future__ import annotations

import json
import os
from pathlib import Path

NAME = 'totk-install.json'
FORMAT = 1


class StateError(Exception):
    def __init__(self, error_id: str, path: Path):
        super().__init__(error_id)
        self.id = error_id
        self.path = path


def empty(release: str) -> dict:
    return {'format': FORMAT, 'release': release, 'inputs': {}, 'steps': {}}


def load(dest: Path | str) -> dict | None:
    """Return the parsed totk-install.json for dest, or None if absent. Raises StateError if invalid."""
    target = Path(dest) / NAME
    if not target.is_file():
        return None
    try:
        record = json.loads(target.read_text(encoding='utf-8'))
    except (OSError, ValueError):
        raise StateError('state.unreadable', target) from None
    if not isinstance(record, dict):
        raise StateError('state.unreadable', target)

    fmt = record.get('format', 0)
    if type(fmt) is not int or fmt < 0:
        raise StateError('state.unreadable', target)
    if fmt > FORMAT:
        raise StateError('state.newer_format', target)

    for key in ('release', 'lang', 'version'):
        if key in record and not isinstance(record[key], str):
            raise StateError('state.unreadable', target)

    steps = record.get('steps')
    inputs = record.get('inputs', {})
    if not isinstance(steps, dict) or not isinstance(inputs, dict):
        raise StateError('state.unreadable', target)
    if any(not isinstance(v, dict) for v in steps.values()) or any(not isinstance(v, dict) for v in inputs.values()):
        raise StateError('state.unreadable', target)

    record.setdefault('inputs', {})
    return record


def save(dest: Path | str, data: dict) -> None:
    """Write totk-install.json atomically with fsync."""
    target = Path(dest) / NAME
    staging = target.with_name(NAME + '.tmp')
    with open(staging, 'w', encoding='utf-8', newline='\n') as handle:
        json.dump(data, handle, indent=1, ensure_ascii=False)
        handle.write('\n')
        handle.flush()
        os.fsync(handle.fileno())
    os.replace(staging, target)
