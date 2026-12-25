"""Find the player's three files in a folder (or among chosen files) and say what they are, by content and not by name."""
import hashlib
import json
import os
from pathlib import Path

from .gamefiles import Keys, Package, Trouble, code_files, title_info

ROOT = Path(__file__).resolve().parents[2]
GAME = 0x0100F2C0115B6000
UPDATES = ('1.4.3', '1.2.1', '1.1.0')       # the ones the game can be built from, best first
PACKAGES = ('.xci', '.nsp', '.xcz', '.nsz')


def expected(version):
    return json.loads((ROOT / 'tools' / 'data' / f'expected-v{version}.json').read_text(encoding='utf-8'))


def candidates(places):
    """The files in places (folders, one level of folders in them, or files) that could be one of the three."""
    packages, keys = [], []

    def listed(folder):
        try:
            with os.scandir(folder) as entries:     # tells files from folders without asking for each one's details
                return sorted(((Path(e.path), e.is_file()) for e in entries), key=lambda e: e[0])
        except OSError:
            return []       # a folder that may not be read

    for place in map(Path, places):
        files = [place] if place.is_file() else []
        for path, is_file in [] if files else listed(place):
            files += [path] if is_file else [p for p, inner_file in listed(path) if inner_file]
        packages += [f for f in files if f.suffix.lower() in PACKAGES]
        keys += [f for f in files if f.suffix.lower() == '.keys' or (place == f and f.suffix.lower() == '.txt')]
    # prod.keys before others: a title.keys beside it holds no header key
    return list(dict.fromkeys(packages)), sorted(dict.fromkeys(keys), key=lambda f: f.name.lower() != 'prod.keys')


def look(path, keys):
    """{'kind': 'base', 'update' or 'other', 'version', 'supported'} of a package. Raises Trouble."""
    with Package(path, keys) as package:
        titles = {archive.title for archive in package.archives(compressed=True)}
        if not titles & {GAME, GAME + 0x800}:
            return {'kind': 'other'}
        program = package.program()
        if not program.data_is_patch():
            return {'kind': 'base', 'version': title_info(package, GAME)['version'], 'supported': True}
        main = {name: hashlib.sha256(data).hexdigest() for name, data in code_files(program)}
        for version in UPDATES:
            if main.get('main') == expected(version)['exefs_sha256']['main']:
                return {'kind': 'update', 'version': version, 'supported': True}
        return {'kind': 'update', 'version': title_info(package, GAME)['version'], 'supported': False}


def find(places):
    """{'base', 'update', 'keys': path or None, 'version', 'updates': {version: path}, 'problems': [{'file', 'reason', 'detail'}]}.

    Of several updates the newest supported one is taken; updates holds them all, for the player to choose. problems is what stands in the way, empty when all is well."""
    packages, key_files = candidates(places)
    out = {'base': None, 'update': None, 'keys': None, 'version': None, 'updates': {}, 'problems': []}
    keys, trouble = None, None
    for path in key_files:
        try:
            keys, out['keys'] = Keys(path), str(path)
            break
        except Trouble as error:
            trouble = trouble or {'file': str(path), 'reason': error.reason, 'detail': ''}
    if not keys:
        out['problems'].append(trouble or {'file': None, 'reason': 'keys_missing', 'detail': ''})
        return out
    updates, bad = [], []
    for path in packages:
        try:
            found = look(path, keys)
        except Trouble as error:
            bad.append({'file': str(path), 'reason': error.reason, 'detail': error.detail})
            continue
        except OSError as error:
            bad.append({'file': str(path), 'reason': 'unreadable', 'detail': error.strerror or ''})
            continue
        if found['kind'] == 'base' and not out['base']:
            out['base'] = str(path)
        elif found['kind'] == 'update':
            updates.append((found['supported'], found['version'], str(path)))
    good = sorted((UPDATES.index(version), path) for supported, version, path in updates if supported)
    out['updates'] = {UPDATES[i]: path for i, path in reversed(good)}
    if good:
        out['version'], out['update'] = UPDATES[good[0][0]], good[0][1]
    if not (out['base'] and out['update']):
        # A file that could not be read is likely the missing one; without one, say which is missing
        out['problems'] = bad or []
        if not out['base'] and not bad:
            out['problems'].append({'file': None, 'reason': 'base_missing', 'detail': ''})
        if not out['update'] and not bad:
            out['problems'].append({'file': updates[0][2], 'reason': 'update_unsupported', 'detail': updates[0][1]}
                                   if updates else {'file': None, 'reason': 'update_missing', 'detail': ''})
    return out


def cover(base, keys_file, language='AmericanEnglish'):
    """The game's own cover, a JPEG, from the player's base game. None when it cannot be read."""
    try:
        with Package(base, Keys(keys_file)) as package:
            return title_info(package, GAME, language)['cover']
    except (Trouble, OSError):
        return None
