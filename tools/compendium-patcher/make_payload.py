"""Make the Compendium Patcher's payload: the map edition's changes to the stock ZGW companion app, without the app.

    python tools/compendium-patcher/make_payload.py --stock-asar STOCK\\resources\\app.asar --edition-asar EDITION.asar
    python tools/compendium-patcher/make_payload.py --stock-asar ... --edition-asar ... --edition-dir DIR --copy-own
    python tools/compendium-patcher/make_payload.py --stock-asar ... --edition-asar ... --edition-dir DIR --check

The stock app.asar comes from the player's own Zelda-Gone-Wild-1.0.8-portable-x64.exe (7-Zip: $PLUGINSDIR\\app-64.7z,
then resources\\app.asar); the edition app.asar is the map edition's build. The payload holds only:

- payload/base.json: for each stock file the edition changes, the edits as (start, end, new text) on the stock text,
  with the SHA256 of the stock file and of the result, so the patcher refuses any other stock version; the stock files
  the edition drops; and the list of the edition's own files.
- payload/files/: the edition's own files (OWN_FILES), copied in when --copy-own is given.

--edition-dir names a folder outside the repository that holds edition files being worked on (the changed stock files
and the own files, at their archive paths); they take the place of the archive's copies. The full changed files hold
ZGW's code, so they stay out of the repository: only the edits are committed.

Content the fork may not publish stays out by construction: the Zelda Dungeon tiles, icons and marker data and the
data built from game files (EXCLUDED) are neither diffed nor copied. Stock map tiles (dist/map-app/terrain) are kept,
the base edition draws on them. --check rebuilds every patched file from the stock archive and compares it with the
edition, then exits 1 on a difference.
"""
import argparse
import difflib
import hashlib
import json
import shutil
import struct
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
PAYLOAD = HERE / 'payload'
STOCK_VERSION = '1.0.8'
STOCK_HEADER_SHA256 = 'd1eebdbb05415ffec6cb3ae0cc7a75a0e5128ab874af2ce0cf7f5f9baeccb7b2'

# The map edition's own files, shipped whole.
OWN_FILES = [
    '/electron/live-tracker.cjs',
    '/dist/map-app/assets/complete-map.js',
    '/dist/map-app/assets/complete-map.css',
    '/dist/map-app/vendor/leaflet.js',       # Leaflet, BSD-2-Clause (THIRD_PARTY_NOTICES.md)
    '/dist/map-app/vendor/leaflet.css',
    '/dist/map-app/icons/zd/bubbulfrog.svg', # original geometric marker icons not in Zelda Dungeon's icon set
    '/dist/map-app/icons/zd/locationpin.svg',
    '/dist/map-app/icons/zd/schemastone.svg',
]
# Never shipped: Zelda Dungeon's tiles, icons and markers (no licence), and data built from them and from game files.
EXCLUDED = ('/dist/map-app/tiles/', '/dist/map-app/icons/zd/', '/dist/map-app/data/map-markers.json',
            '/dist/map-app/data/labels.json', '/dist/map-app/data/objects.json', '/dist/map-app/data/quests.json',
            '/dist/map-app/data/outfits.json', '/dist/map-app/data/save-index.json',
            '/dist/map-app/data/armor-renames.json')
# Stock files the base edition keeps although the full edition drops them.
KEPT = ('/dist/map-app/terrain/',)


def read_asar(path):
    """(header JSON bytes, {"/dir/name": entry}, data offset) of an asar archive."""
    with open(path, 'rb') as f:
        head = f.read(16)
        header_size = struct.unpack('<I', head[4:8])[0]
        json_bytes = f.read(struct.unpack('<I', head[12:16])[0])
    files = {}

    def walk(node, prefix):
        for name, entry in node.get('files', {}).items():
            p = f'{prefix}/{name}'
            if 'files' in entry:
                walk(entry, p)
            else:
                files[p] = entry
    walk(json.loads(json_bytes), '')
    return json_bytes, files, 8 + header_size


def file_bytes(asar_path, index, path):
    _, files, base = index
    entry = files[path]
    with open(asar_path, 'rb') as f:
        f.seek(base + int(entry['offset']))
        return f.read(entry['size'])


def edits(old, new):
    """Edits that turn the text old into new: [start, end, text] with byte offsets into old's UTF-8 encoding."""
    sm = difflib.SequenceMatcher(None, old, new, autojunk=False)
    out = []
    for tag, i1, i2, j1, j2 in sm.get_opcodes():
        if tag == 'equal':
            continue
        start = len(old[:i1].encode('utf-8'))
        end = start + len(old[i1:i2].encode('utf-8'))
        out.append([start, end, new[j1:j2]])
    return out


def apply_edits(old_bytes, ops):
    out, at = bytearray(), 0
    for start, end, text in ops:
        out += old_bytes[at:start] + text.encode('utf-8')
        at = end
    return bytes(out + old_bytes[at:])


def sha256(b):
    return hashlib.sha256(b).hexdigest()


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--stock-asar', required=True)
    ap.add_argument('--edition-asar', required=True)
    ap.add_argument('--edition-dir', help='folder of edition files (same paths as in the archive) that take the place '
                                         'of the copies in the archive: the map edition being worked on')
    ap.add_argument('--copy-own', action='store_true', help='copy OWN_FILES from the edition into payload/files')
    ap.add_argument('--check', action='store_true', help='verify the committed payload against the two archives')
    a = ap.parse_args(argv)

    stock, edition = read_asar(a.stock_asar), read_asar(a.edition_asar)
    if sha256(stock[0]) != STOCK_HEADER_SHA256:
        sys.exit(f'make_payload: {a.stock_asar} is not the stock ZGW {STOCK_VERSION} app.asar')
    sfiles, efiles = stock[1], edition[1]

    def edition_bytes(path):
        if a.edition_dir:
            local = Path(a.edition_dir) / path.lstrip('/')
            if local.is_file():
                return local.read_bytes()
        return file_bytes(a.edition_asar, edition, path)

    patch, problems = {}, []
    for path in sfiles:
        if path not in efiles or path.startswith(KEPT):
            continue
        old, new = file_bytes(a.stock_asar, stock, path), edition_bytes(path)
        if old == new:
            continue
        ops = edits(old.decode('utf-8'), new.decode('utf-8'))
        if apply_edits(old, ops) != new:
            problems.append(f'{path}: the edits do not rebuild the edition file')
        patch[path] = {'stock': sha256(old), 'result': sha256(new), 'edits': ops}
    remove = sorted(p for p in sfiles if p not in efiles and not p.startswith(KEPT))
    added = sorted(p for p in efiles if p not in sfiles)
    unknown = [p for p in added if p not in OWN_FILES and not p.startswith(EXCLUDED)]
    if unknown:
        problems.append('edition files that are neither own nor excluded (classify them in make_payload.py): '
                        + ', '.join(unknown[:10]))

    base = {
        'comment': 'Generated by tools/compendium-patcher/make_payload.py; the map edition\'s edits to the stock '
                   'ZGW companion app. Holds no ZGW, Zelda Dungeon or game content beyond the edited text.',
        'stockVersion': STOCK_VERSION,
        'stockHeaderSha256': STOCK_HEADER_SHA256,
        'remove': remove,
        'patch': patch,
        'own': OWN_FILES,
    }
    text = json.dumps(base, indent=1, ensure_ascii=False) + '\n'
    target = PAYLOAD / 'base.json'
    if a.check:
        if not target.exists() or target.read_text(encoding='utf-8') != text:
            problems.append('payload/base.json is out of date: run make_payload.py without --check')
        for p in OWN_FILES:
            shipped = PAYLOAD / 'files' / p.lstrip('/')
            if not shipped.exists():
                problems.append(f'payload/files{p} is missing')
            elif shipped.read_bytes() != edition_bytes(p):
                problems.append(f'payload/files{p} differs from the edition: run with --copy-own')
    else:
        PAYLOAD.mkdir(exist_ok=True)
        target.write_text(text, encoding='utf-8', newline='\n')
        if a.copy_own:
            for p in OWN_FILES:
                dest = PAYLOAD / 'files' / p.lstrip('/')
                dest.parent.mkdir(parents=True, exist_ok=True)
                dest.write_bytes(edition_bytes(p))
    inserted = sum(len(t) for v in patch.values() for _, _, t in v['edits'])
    print(f'make_payload: {len(patch)} patched files ({inserted} chars inserted), {len(remove)} removed, '
          f'{len(OWN_FILES)} own files, {len(added) - len(OWN_FILES)} edition files left out')
    for p in problems:
        print('make_payload:', p, file=sys.stderr)
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
