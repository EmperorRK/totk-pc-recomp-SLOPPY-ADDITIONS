"""The release folder's file list, release-files.json: every file of the build kit with its size and SHA-256.

A release builder writes it last, when the folder is complete. The kit step reads it to keep the files an update did not
change in place, with their old timestamps (installer/core/finishparts.py KitCopy): an unchanged file is reused through a hard link,
so Ninja never sees a fresh mtime and recompiles lifted C that did not change. An install made before this file existed
has none, and the kit step compares contents instead.

tools/make_release.py also copies the entries of the files an update download does not carry into its
update-manifest.json, so the setup can refuse an update unpacked over a folder whose tools do not match.

Standard library only.
"""
import hashlib
import json
from pathlib import Path

NAME = 'release-files.json'
FORMAT = 1
BLOCK = 1 << 20


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(BLOCK), b''):
            h.update(block)
    return h.hexdigest()


def kit_files(folder, items):
    """The files of the named release folder items (installer/layout.py KIT_ITEMS), sorted by path."""
    folder = Path(folder)
    files = []
    for name in items:
        p = folder / name
        if p.is_dir():
            files += [f for f in p.rglob('*') if f.is_file() and '__pycache__' not in f.parts]
        elif p.is_file():
            files.append(p)
    return sorted(files)


def write_manifest(folder, items, version):
    """Write release-files.json into folder for the files of items; returns the record it wrote."""
    folder = Path(folder)
    table = {}
    for f in kit_files(folder, items):
        rel = f.relative_to(folder).as_posix()
        if rel == NAME:
            continue
        table[rel] = {'size': f.stat().st_size, 'sha256': sha256_file(f)}
    record = {'format': FORMAT, 'version': version, 'files': table}
    (folder / NAME).write_text(json.dumps(record, indent=1, sort_keys=True) + '\n', encoding='utf-8',
                               newline='\n')
    return record


def load(folder):
    """The record of folder/release-files.json, or None when it is absent, unreadable or of another format."""
    try:
        record = json.loads((Path(folder) / NAME).read_text(encoding='utf-8'))
    except (OSError, ValueError):
        return None
    if not isinstance(record, dict) or record.get('format') != FORMAT or not isinstance(record.get('files'), dict):
        return None
    return record
