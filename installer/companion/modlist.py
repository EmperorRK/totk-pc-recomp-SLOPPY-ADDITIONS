"""Share a profile's mods as a small .totkmods file, and make a profile from one.

The file names the mods that are on, top first, with their chosen options, a fingerprint of their files and, for a mod
the companion downloaded, its GameBanana page and file. It holds no mod files, no folder paths and no saves. It is JSON:

  {"format": "totk-recomp-mod-list", "version": 1, "name": ..., "game": "1.4.3",
   "mods": [{"name", "fingerprint", "no_code"?, "options"?: [ids], "source"?: {"mod", "file"}}]}

A loaded file comes from someone else: read() takes only the fields above, checked. A name in it is compared with the
folders in the mods folder and never opened as a path, and the page's web addresses are made from the numbers.

Where a mod was downloaded from is kept in mod-sources.json beside the mods folder, with the fingerprint it had then:
once the folder holds something else, its source is not given out any more.
"""
import hashlib
import os
import re
from pathlib import Path

from . import mods, paths, play
from .mods import Refused

FORMAT, VERSION = 'totk-recomp-mod-list', 1
SOURCES = 'mod-sources.json'
MAX_MODS, MAX_TEXT, MAX_OPTIONS = 500, 200, 2000
PART = 64 << 10   # bytes read at each end of a big file
SMALL = 1000      # files of a mod whose content is read
JUNK = {'thumbs.db', 'desktop.ini', '.ds_store'}


def _files(folder, rel):
    """(path in the mod, size, file) of every file. The sizes come with the folder listing: on Windows asking for each of
    ZGW's files apart takes ten times as long."""
    with os.scandir(folder) as entries:
        for e in entries:
            if e.is_dir(follow_symlinks=False):
                yield from _files(e.path, f'{rel}{e.name.lower()}/')
            elif e.is_file() and e.name.lower() not in JUNK:
                yield rel + e.name.lower(), e.stat().st_size, e.path


def fingerprint(path):
    """What tells two versions of a mod apart without reading gigabytes: every file's path, size and content, of a big file
    in romfs only its first and last part. A mod of more than SMALL files counts by paths and sizes: opening ZGW's 37000
    files takes minutes, and a new version of such a mod changes some size. What the game runs or the setup merges
    (exefs, cheats, a .tkcl archive) is always read whole."""
    path, out = Path(path), hashlib.sha256()

    def content(f, size=0):
        with open(f, 'rb') as src:
            if size > 2 * PART:
                out.update(src.read(PART))
                src.seek(-PART, os.SEEK_END)
            while chunk := src.read(1 << 20):
                out.update(chunk)
    if path.is_file():
        content(path)
        return out.hexdigest()[:32]
    found = sorted(_files(path, ''))
    for rel, size, f in found:
        out.update(f'{rel}\0{size}\0'.encode())
        if {'exefs', 'cheats', 'exefs_patches'} & set(rel.split('/')[:-1]):
            content(f)
        elif len(found) <= SMALL:
            content(f, size)
    return out.hexdigest()[:32]


# ---- where a mod came from

def _sources_file(install):
    return mods._real(mods.mods_dir(install)).parent / SOURCES


def _sources(install):
    data = paths.read_json(_sources_file(install))
    return data if isinstance(data, dict) else {}


def remember_source(install, name, source):
    """After an install: source is {'mod', 'file'} of GameBanana, or None for a mod from somewhere else."""
    have = _sources(install)
    if source:
        have[name] = {'mod': int(source['mod']), 'file': int(source['file']),
                      'fingerprint': fingerprint(mods.mods_dir(install) / name)}
    elif name not in have:
        return
    else:
        del have[name]
    paths.write_json(_sources_file(install), have)


# ---- a profile to a file

def share(install, pid):
    """The file's content for one profile."""
    entries = play.load(install)
    entry = play._find(entries, pid)
    stored = play.mod_list(install) if entry is play.current(install, entries) \
        else play._mods_now(install, entry.get('mods') or play.without_mods(install))
    off, no_code = (set(mods._split(stored[k])) for k in ('mods_disabled', 'mods_no_code'))
    options, sources, out = mods.parse_options(stored['mods_options']), _sources(install), []
    for name in mods._split(stored['mods_order']):
        if name in off:
            continue
        mod = {'name': name, 'fingerprint': fingerprint(mods.mods_dir(install) / name)}
        if name in no_code:
            mod['no_code'] = True
        if name in options:
            mod['options'] = options[name]
        source = sources.get(name)
        if source and source.get('fingerprint') == mod['fingerprint']:
            mod['source'] = {'mod': source['mod'], 'file': source['file']}
        out.append(mod)
    if not out:
        raise Refused(f'{entry["name"]} has no mods switched on to share.')
    return {'format': FORMAT, 'version': VERSION, 'name': entry['name'], 'game': _game(install), 'mods': out}


def _game(install):
    from .manager import install_game_version
    return install_game_version(install) or ''


# ---- a file to a profile

def _text(v, what, limit=MAX_TEXT):
    if not isinstance(v, str) or not v.strip() or len(v) > limit or re.search(r'[\x00-\x1f\x7f]', v):
        raise Refused(f'This mod list is damaged ({what}).')
    return v


def read(data):
    """data as share() writes it, with everything unknown left out; Refused when it is something else."""
    if not isinstance(data, dict) or data.get('format') != FORMAT:
        raise Refused('This file is not a mod list of TotK Recomp.')
    if type(data.get('version')) is not int or data['version'] > VERSION:
        raise Refused('This mod list was made by a newer version. Update the game first.')
    listed = data.get('mods')
    if not isinstance(listed, list) or not 0 < len(listed) <= MAX_MODS:
        raise Refused('This mod list is damaged (mods).')
    out, seen = [], set()
    for m in listed:
        if not isinstance(m, dict):
            raise Refused('This mod list is damaged (mods).')
        name = _text(m.get('name'), 'a mod name')
        if name in seen or '|' in name:
            raise Refused('This mod list is damaged (a mod name).')
        seen.add(name)
        mod = {'name': name, 'fingerprint': _text(m.get('fingerprint'), 'a fingerprint', 64),
               'no_code': m.get('no_code') is True}
        if 'options' in m:
            ids = m['options']
            if not isinstance(ids, list) or len(ids) > MAX_OPTIONS or not all(
                    isinstance(i, str) and re.fullmatch(r'[^|=,\x00-\x1f]{1,200}', i) for i in ids):
                raise Refused('This mod list is damaged (options).')
            mod['options'] = ids
        source = m.get('source')
        if isinstance(source, dict) and all(type(source.get(k)) is int and 0 < source[k] < 1 << 40 for k in ('mod', 'file')):
            mod['source'] = {'mod': source['mod'], 'file': source['file']}
        out.append(mod)
    game = data.get('game')
    return {'name': _text(data.get('name'), 'its name')[:play.MAX_NAME], 'mods': out,
            'game': game if isinstance(game, str) and re.fullmatch(r'\d+(\.\d+){1,3}', game) else ''}


def compare(install, data):
    """The list with what this install has for each mod: state 'same' (have: the name it goes by here), 'different' (a
    mod by that name with other files) or 'missing'."""
    wanted, folder = read(data), mods.mods_dir(install)
    have = {n: fingerprint(folder / n) for n in mods._entries(folder) if '|' not in n}
    names = {m['name'] for m in wanted['mods']}
    spare = {}
    for n in sorted(have):   # a mod under another name stands in only when the list does not name it itself
        if n not in names:
            spare.setdefault(have[n], []).append(n)
    for m in wanted['mods']:
        if m['name'] in have:
            m['have'], m['state'] = m['name'], 'same' if have[m['name']] == m['fingerprint'] else 'different'
        elif spare.get(m['fingerprint']):
            m['have'], m['state'] = spare[m['fingerprint']].pop(0), 'same'
        else:
            m['have'], m['state'] = None, 'missing'
        if 'source' in m:
            m['url'] = f'https://gamebanana.com/mods/{m["source"]["mod"]}'
    here = _game(install)
    taken, name = {e['name'].casefold() for e in play.load(install)}, wanted['name']   # most lists come from a "Main"
    n = 2
    while wanted['name'].casefold() in taken:
        wanted['name'], n = f'{name[:play.MAX_NAME - 5]} {n}', n + 1
    wanted.update(here=here, other_game=bool(wanted['game'] and here and wanted['game'] != here),
                  others=len(set(have) - {m['have'] for m in wanted['mods']}))
    return wanted


def create(install, data, name, copy_saves=False):
    """A new profile with the list's mods on, in its order; this install's other mods are in it, switched off."""
    found = [m for m in compare(install, data)['mods'] if m['have']]
    if not found:
        raise Refused('None of these mods is installed here yet. Install them first.')
    on = [m['have'] for m in found]
    rest = [n for n in mods._split(play.mod_list(install)['mods_order']) if n not in on]
    options = {m['have']: m['options'] for m in found if 'options' in m}
    if any(ch in n for n in options for ch in '=,'):
        raise Refused('A mod name holds a separator of mods_options (= or ,). Rename it first.')
    return play.create(install, name, copy_saves=copy_saves, stored={
        'mods_order': '|'.join(on + rest), 'mods_disabled': '|'.join(rest), 'mods_options': mods.join_options(options),
        'mods_no_code': '|'.join(m['have'] for m in found if m['no_code'])})
