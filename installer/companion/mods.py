"""The companion's Mods page: the installed mods in the game's order, their switches, and installing a mod from a
file or a download.

The game reads the mods folder once at start (runtime/mods.c): one folder per mod (<mod>/romfs, exefs, cheats, the
Atmosphere layout) or a TKMM .tkcl archive, ordered by totk.ini [mods] mods_order (names top first, '|' separated;
unnamed folders below them, by name) and switched off by mods_disabled. This module reads and writes those two keys
the way the game and installer/merge.py read them, and only while it holds the game's profile lock, so the game
neither runs nor starts while they change (the game writes totk.ini too).

An install unpacks the archive into a staging folder beside the mods folder (same volume, so the finished mod moves
in by one rename), checks it with the recogniser below and only then moves the mod folder in. A removed mod is moved
to mods-removed beside the mods folder, never deleted, so a mistake can be put back.

The recogniser decides whether the companion installs a package: "ok" for a known layout whose version-bound files
fit this install's game; "untested" (the page offers the mods folder and a link instead) for a package that needs
the player's judgement; "refused" for what cannot work in the port.
"""
import hashlib
import os
import re
import shutil
import subprocess
import sys
import time
import zipfile
from pathlib import Path, PurePosixPath

from . import paths
from .. import ini, romfslite

TITLE = '0100F2C0115B6000'
FORMS = ('{}', 'atmosphere/contents/' + TITLE + '/{}', 'contents/' + TITLE + '/{}', TITLE + '/{}')
ROMFS_NAMES = ('romfs', 'RomFS', 'romfslite')
ARCHIVES = ('.zip', '.7z', '.rar')
STAGING = '.companion-mods-staging'
REMOVED = 'mods-removed'
# Switch plugins the port replaces with its own settings and cannot run (installer/merge.py strips them from merges).
BAD = {'ultracam': 'UltraCam is a Switch plugin; the port has its own camera, resolution and frame rate settings',
       'wiixlaunch': 'WiiXLaunch is a Switch plugin the port cannot run'}
# Top folders of a bare RomFS (an archive whose files go straight into romfs/).
ROMFS_TOPS = {'Actor', 'AI', 'AS', 'Banc', 'Effect', 'Event', 'Font', 'GameData', 'Layout', 'LevelSensor', 'Logic',
              'Mals', 'Model', 'Movie', 'Pack', 'Phive', 'RSDB', 'Sequence', 'Shader', 'Sound', 'System', 'TexToGo',
              'UI', 'Material', 'Game'}
MAX_UNPACK = 40 << 30   # the biggest texture packs unpack to about 8 GB


class Refused(Exception):
    pass


# ---- where the mods are, and the two keys

def ini_path(install):
    return Path(install) / 'totk.ini'


def _mods_keys(install):
    """The [mods] keys of totk.ini, the last line of each winning (as installer/merge.py read_ini_mods)."""
    out = {}
    try:
        text = ini_path(install).read_text(encoding='utf-8', errors='replace')
    except OSError:
        return out
    section = ''
    for raw in text.splitlines():
        line = raw.strip()
        if not line or line.startswith(('#', ';')):
            continue
        if line.startswith('[') and line.endswith(']'):
            section = line[1:-1].strip().lower()
            continue
        if '=' in line:
            k, v = (x.strip() for x in line.split('=', 1))
            k = k.lower()
            if k.startswith('totk_'):
                k = k[5:]
            if len(v) >= 2 and v[0] == v[-1] == '"':
                v = v[1:-1]
            if k.startswith('mods_') and (section in ('', 'mods')):
                out[k] = v
    return out


def mods_dir(install):
    v = os.environ.get('TOTK_MODS_DIR') or _mods_keys(install).get('mods_dir')
    if v:
        p = Path(v)
        return p if p.is_absolute() else Path(install) / p
    return Path(install) / 'mods'


def _split(v):
    return [x for x in (v or '').split('|') if x]


def order_and_disabled(install):
    keys = _mods_keys(install)
    return _split(keys.get('mods_order')), set(_split(keys.get('mods_disabled')))


def _entries(folder):
    """Mod names in the folder, as runtime/mods.c read_entry takes them: folders and .tkcl files."""
    out = []
    try:
        it = list(os.scandir(folder))
    except OSError:
        return out
    for e in it:
        if e.name.startswith('.texpack-import-') or e.is_symlink() or (os.name == 'nt' and _is_reparse(e.path)):
            continue
        if e.is_dir() or (e.is_file() and e.name.lower().endswith('.tkcl')):
            out.append(e.name)
    return out


def sort_like_game(names, order):
    pos = {n: i for i, n in enumerate(order)}
    return sorted(names, key=lambda n: (0, pos[n], '') if n in pos else (1, 0, n))


# ---- what a mod holds

def find_part(root, part):
    for form in FORMS:
        p = Path(root) / form.format(part)
        if p.is_dir():
            return p
    return None


def _has_file(d):
    for _, _, files in os.walk(d):
        if files:
            return True
    return False


def describe(path):
    """Parts of one mod folder (or .tkcl file): romfs, exefs, cheats, code modules, ExeFS patch files."""
    path = Path(path)
    if path.is_file():
        return {'parts': ['tkcl'], 'code': [], 'patches': [], 'romfs': None}
    romfs = next((r for r in (find_part(path, n) for n in ROMFS_NAMES) if r), None)
    exefs, cheats = find_part(path, 'exefs'), find_part(path, 'cheats')
    parts, code, patches = [], [], []
    split = romfslite.parts_root(path)   # TKMM's RomfsLiteEX parts: the setup joins them into romfs
    if split:
        romfs = next((split / n for n in romfslite.PARTS_NAMES if (split / n).is_dir()), split / romfslite.JOINING)
    if romfs and _has_file(romfs):
        parts.append('romfs')
    if exefs:
        for e in sorted(exefs.iterdir()):
            n = e.name.lower()
            if e.is_file() and (n.startswith('subsdk') or n == 'main') and '.' not in n:
                if split and n != 'main' and romfslite.plugin_kind(e):
                    continue   # UltraCam or WiiXLaunch, which the join takes out
                code.append(e.name)
            elif e.is_file() and n.endswith(('.ips', '.pchtxt')):
                patches.append(e)
    atmo = path / 'atmosphere' / 'exefs_patches'
    if atmo.is_dir():
        patches += [f for d in atmo.iterdir() if d.is_dir() for f in d.iterdir()
                    if f.is_file() and f.name.lower().endswith(('.ips', '.pchtxt'))]
    if patches:
        parts.append('exefs')
    if code:
        parts.append('code')
    if cheats and _has_file(cheats):
        parts.append('cheats')
    return {'parts': parts, 'code': code, 'patches': patches, 'romfs': romfs}


def main_build_id(install):
    """The game's main build id (NSO header 0x40, 32 bytes) as hex, '' when unknown."""
    try:
        with open(Path(install) / 'exefs' / 'main', 'rb') as f:
            head = f.read(0x60)
    except OSError:
        return ''
    return head[0x40:0x60].hex() if head[:4] == b'NSO0' else ''


def _patch_build(p):
    """The build id an ExeFS patch file is for: an .ips file's name, a .pchtxt file's @nsobid line."""
    if p.suffix.lower() == '.ips':
        return p.stem.lower()
    try:
        for line in p.read_text(encoding='utf-8', errors='replace').splitlines()[:40]:
            m = re.match(r'\s*@nsobid-([0-9a-fA-F]+)', line)
            if m:
                return m.group(1).lower()
    except OSError:
        pass
    return ''


def same_build(hexid, bid):
    """As runtime/mods_exefs.c names_this_build: hex names bid, trailing zeros left out or not."""
    if not bid:
        return True
    if not hexid or len(hexid) > 64 or any(c not in '0123456789abcdef' for c in hexid):
        return False
    return hexid.ljust(64, '0') == bid


def product_number(game_version):
    m = re.match(r'(\d+)\.(\d+)\.(\d+)', game_version or '')
    return int(''.join(m.groups())) if m else None


def _products(romfs):
    """Game versions RomFS files are named for: *.Product.<n>.* (the resource size table, mostly)."""
    found = set()
    if romfs:
        for _, _, files in os.walk(romfs):
            for f in files:
                m = re.search(r'\.Product\.(\d{3})\.', f)
                if m:
                    found.add(int(m.group(1)))
    return found


def recognise(root, install, game_version):
    """(verdict, reasons): 'ok', 'untested' or 'refused' for one mod root (a folder or a .tkcl file)."""
    root = Path(root)
    names = [root.name.lower()]
    if root.is_dir() and not romfslite.parts_root(root):   # TKMM adds UltraCam to that export; the join takes it out
        names += [p.relative_to(root).as_posix().lower() for p in root.rglob('*')]
    for key, why in BAD.items():
        if any(key in n for n in names):
            return 'refused', [why]
    if root.is_file():
        return 'ok', ['a TKMM mod archive (.tkcl): the setup merges it at the next start, which takes a minute or two; '
                      'choose its options on the Mods page or in F1 › Mods']
    if is_project(root):
        return 'ok', ['a TKMM project with options: the companion packs it into a .tkcl archive when it installs it, '
                      'so its options can be chosen and the setup merges it']
    d = describe(root)
    if not d['parts']:
        return 'refused', ['no romfs, exefs or cheats folder in it; not a TotK mod in a layout the game reads']
    reasons = []
    if d['code']:
        reasons.append(f'has code modules ({", ".join(d["code"])}): the port runs only the plugins the setup can '
                       'build in, and keeps the rest of such a mod off until you switch "use without its code" on')
    bid = main_build_id(install)
    if d['patches']:
        builds = {_patch_build(p) for p in d['patches']} - {''}   # a .pchtxt without @nsobid is not judged
        if not bid or not builds:
            reasons.append('cannot verify the ExeFS patch against this game build')
        elif not any(same_build(b, bid) for b in builds):
            reasons.append('its ExeFS patches are for another game version than this install\'s')
    want = product_number(game_version)
    have = _products(d['romfs'])
    if have and not want:
        reasons.append('the game version is unknown for this install')
    elif have and want not in have:
        reasons.append('made for game ' + ', '.join('.'.join(str(n)) for n in sorted(have)) +
                       f', not this install\'s {game_version}')
    return ('untested' if reasons else 'ok'), reasons


# ---- the game's verdict from the last start

LOG_LINE = re.compile(r'\[host\] mods: (.+?): (on|off),((?: [a-z]+| no files)*), (.*)$')


def last_start(install):
    """{name: {'on', 'parts', 'verdict'}} from the newest logs/totk.log (runtime/mods.c logs one line per mod)."""
    out = {}
    try:
        text = (Path(install) / 'logs' / 'totk.log').read_text(encoding='utf-8', errors='replace')
    except OSError:
        return out
    for line in text.splitlines():
        m = LOG_LINE.search(line)
        if m:
            out[m.group(1)] = {'on': m.group(2) == 'on', 'parts': m.group(3).split(), 'verdict': m.group(4)}
    return out


def listing(install):
    folder = mods_dir(install)
    order, disabled = order_and_disabled(install)
    seen = last_start(install)
    mods = []
    for name in sort_like_game(_entries(folder), order):
        d = describe(folder / name)
        mods.append({'name': name, 'enabled': name not in disabled, 'parts': d['parts'], 'code': d['code'],
                     'last': seen.get(name), 'bad_name': '|' in name, 'archive': name.lower().endswith('.tkcl'),
                     'project': is_project(folder / name)})
    removed = sorted((e.name for e in os.scandir(_removed_dir(folder)) if e.is_dir() or e.is_file()), reverse=True) \
        if _removed_dir(folder).is_dir() else []
    return {'dir': str(folder), 'exists': folder.is_dir(), 'mods': mods, 'removed': removed}


# ---- changes (the caller holds the profile lock)

def set_state(install, order, disabled):
    """Write mods_order and mods_disabled. Names must be mods in the folder; the full order is written."""
    have = set(_entries(mods_dir(install)))
    order, disabled = list(order), list(disabled)
    for n in order + disabled:
        if n not in have:
            raise Refused(f'no mod named {n}')
        if any(ch in n for ch in '|\r\n'):
            raise Refused(f'{n} contains an order separator. Rename it first')
    if set(order) != have:
        raise Refused('The mods folder changed. Reload the page before saving.')
    if len(set(order)) != len(order):
        raise Refused('a mod is listed twice')
    path = ini_path(install)
    try:
        text = path.read_text(encoding='utf-8')
    except FileNotFoundError:
        text = ''
    text = ini.set_key(text, 'mods_order', '|'.join(order), section='mods')
    text = ini.set_key(text, 'mods_disabled', '|'.join(n for n in order if n in disabled) or '', section='mods')
    tmp = path.with_name(path.name + '.companion-tmp')
    tmp.write_text(text, encoding='utf-8', newline='')
    os.replace(tmp, path)


def _real(folder):
    return Path(os.path.realpath(folder))


def _removed_dir(folder):
    return _real(folder).parent / REMOVED


def _staging_dir(folder):
    return _real(folder).parent / STAGING


def remove(install, name):
    folder = mods_dir(install)
    src = folder / name
    if name not in _entries(folder):
        raise Refused(f'no mod named {name}')
    dest_dir = _removed_dir(folder)
    dest_dir.mkdir(exist_ok=True)
    stamp = time.strftime("%Y-%m-%d %H%M%S")
    dest = next(d for d in (dest_dir / f'{name} ({stamp}{"" if k == 1 else f" {k}"})' for k in range(1, 1000))
                if not d.exists())
    os.replace(src, dest)
    order, disabled = order_and_disabled(install)
    remaining = _entries(folder)
    set_state(install, sort_like_game(remaining, order), disabled.intersection(remaining))
    return dest.name


def put_back(install, removed_name):
    folder = mods_dir(install)
    src = _removed_dir(folder) / removed_name
    if not removed_name or Path(removed_name).name != removed_name or not src.exists() or \
            not re.search(r' \(\d{4}-\d\d-\d\d \d{6}(?: \d+)?\)$', removed_name):
        raise Refused('no such removed mod')
    name = re.sub(r' \(\d{4}-\d\d-\d\d \d{6}(?: \d+)?\)$', '', removed_name)
    dest = _free_name(folder, name)
    os.replace(src, dest)
    return dest.name


def _free_name(folder, name):
    for k in range(1, 100):
        p = folder / (name if k == 1 else f'{name} ({k})')
        if not p.exists():
            return p
    raise Refused('pick another name: too many mods by that name')


# ---- unpacking

def system_tar():
    if os.name == 'nt':
        p = Path(os.environ.get('SystemRoot', r'C:\Windows')) / 'System32' / 'tar.exe'
        return str(p) if p.is_file() else None
    return shutil.which('bsdtar')


def _check_tree(base):
    """Only plain files and folders, all inside base (no links, junctions or device files)."""
    base = _real(base)
    total = 0
    for dirpath, dirnames, filenames in os.walk(base):
        for n in dirnames + filenames:
            p = Path(dirpath) / n
            if p.is_symlink() or (os.name == 'nt' and _is_reparse(p)):
                raise Refused(f'the archive holds a link ({p.relative_to(base)}); not installed')
            if not (p.is_dir() or p.is_file()):
                raise Refused(f'the archive holds a special file ({p.relative_to(base)}); not installed')
        for n in filenames:
            total += (Path(dirpath) / n).stat().st_size
        if total > MAX_UNPACK:
            raise Refused('the archive unpacks to more than 40 GB; not installed')
    return total


def _is_reparse(p):
    try:
        return bool(os.lstat(p).st_file_attributes & 0x400)
    except (OSError, AttributeError):
        return False


def unpack(archive, dest):
    """Unpack a .zip (Python) or .7z/.rar (the system's libarchive tar: Windows 10 1803+ tar.exe, Linux bsdtar)."""
    archive, dest = Path(archive), Path(dest)
    ext = archive.suffix.lower()
    if ext == '.zip':
        try:
            with zipfile.ZipFile(archive) as z:
                total = 0
                for info in z.infolist():
                    p = PurePosixPath(info.filename.replace('\\', '/'))
                    if p.is_absolute() or '..' in p.parts or ':' in p.as_posix():
                        raise Refused(f'unsafe path in the archive: {info.filename}')
                    if (info.external_attr >> 16) & 0o170000 == 0o120000:
                        raise Refused(f'the archive holds a link ({info.filename}); not installed')
                    total += info.file_size
                    if total > MAX_UNPACK:
                        raise Refused('the archive unpacks to more than 40 GB; not installed')
                z.extractall(dest)
        except zipfile.BadZipFile:
            raise Refused('this .zip is damaged or not a zip') from None
    elif ext in ('.7z', '.rar'):
        tar = system_tar()
        if not tar:
            raise Refused('unpacking .7z and .rar needs tar.exe (Windows 10 1803 or later) or bsdtar '
                          '(libarchive) on Linux')
        # Listing first: libarchive keeps entries inside -C, but a name that leaves it is still refused here.
        r = subprocess.run([tar, '-tf', str(archive)], capture_output=True, text=True, encoding='utf-8',
                           errors='replace', creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
        if r.returncode:
            raise Refused(f'{archive.name} could not be read ({(r.stderr or "").strip()[:200]})')
        for n in r.stdout.splitlines():
            p = PurePosixPath(n.replace('\\', '/'))
            if p.is_absolute() or '..' in p.parts or ':' in p.as_posix():
                raise Refused(f'unsafe path in the archive: {n}')
        r = subprocess.run([tar, '-xf', str(archive), '-C', str(dest)], capture_output=True, text=True,
                           encoding='utf-8', errors='replace',
                           creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
        if r.returncode:
            raise Refused(f'{archive.name} could not be unpacked ({(r.stderr or "").strip()[:200]})')
    else:
        raise Refused('pick a .zip, .7z, .rar or .tkcl file')
    _check_tree(dest)


def find_roots(base):
    """Mod roots in an unpacked tree: folders that hold a romfs/exefs/cheats part in a layout the game reads (not
    looked into further), .tkcl files, and a bare RomFS (game folders at the top) as one root."""
    base = Path(base)
    roots = []
    for dirpath, dirnames, filenames in os.walk(base):
        d = Path(dirpath)
        depth = len(d.relative_to(base).parts)
        roots += [d / f for f in filenames if f.lower().endswith('.tkcl')]
        if is_project(d):
            roots.append(d)          # one mod with options: its option folders are not mods of their own
            dirnames[:] = []
            continue
        if any(find_part(d, n) for n in ROMFS_NAMES + romfslite.PARTS_NAMES + ('exefs', 'cheats')) or \
                (d / 'atmosphere' / 'exefs_patches').is_dir():
            if d.name.lower() not in ROMFS_NAMES + ('exefs', 'cheats'):
                roots.append(d)
                dirnames[:] = []
                continue
        if depth >= 5:
            dirnames[:] = []
    if not roots:
        for dirpath, dirnames, _ in os.walk(base):
            if ROMFS_TOPS & set(dirnames):
                roots.append(('bare', Path(dirpath)))
                break
            if len(Path(dirpath).relative_to(base).parts) >= 3:
                dirnames[:] = []
    return roots


# ---- a staged install: unpack, recognise, then move in

def _clean_name(name):
    name = re.sub(r'[<>:"/\\|?*\x00-\x1f]', ' ', name).strip(' .')
    return re.sub(r'\s+', ' ', name)[:120] or 'Mod'


def stage(install, archive, game_version, title=None, source=None):
    """Unpack archive into a staging folder and describe what it holds. Returns the stage id and the candidates;
    nothing is in the mods folder yet. source: the GameBanana mod and file it is, for modlist.py."""
    archive = Path(archive)
    folder = mods_dir(install)
    if not archive.is_file():
        raise Refused('no such file')
    sdir = _staging_dir(folder)
    sdir.mkdir(parents=True, exist_ok=True)
    clean_stages(folder, keep_hours=6)
    sid = time.strftime('%Y%m%d-%H%M%S-') + hashlib.sha1(str(archive).encode() + os.urandom(8)).hexdigest()[:8]
    work = sdir / sid
    (work / 'tree').mkdir(parents=True)
    try:
        free = shutil.disk_usage(work).free
        if free < archive.stat().st_size * 2:
            raise Refused(f'{free >> 20} MB free on the mods folder\'s drive, about '
                          f'{(archive.stat().st_size * 2) >> 20} MB needed')
        if archive.suffix.lower() == '.tkcl':
            shutil.copy2(archive, work / 'tree' / archive.name)
        else:
            unpack(archive, work / 'tree')
        base_name = _clean_name(title or archive.stem)
        cands = []
        for r in find_roots(work / 'tree'):
            if isinstance(r, tuple):
                bare = r[1]
                wrap = work / 'bare'
                wrap.mkdir()
                name = base_name if bare == work / 'tree' else _clean_name(bare.name)
                rel = str(bare.relative_to(work / 'tree')) if bare != work / 'tree' else '.'
                os.replace(bare, wrap / 'romfs')
                r = wrap
            else:
                rel = str(r.relative_to(work / 'tree')) or '.'
                name = r.name if r.is_file() else (_clean_name(r.name) if r != work / 'tree' else base_name)
            verdict, reasons = recognise(r, install, game_version)
            cands.append({'root': str(r.relative_to(work)), 'inside': rel, 'name': name, 'verdict': verdict,
                          'reasons': reasons, 'parts': describe(r)['parts']})
        paths.write_json(work / 'stage.json', {'archive': str(archive), 'candidates': cands, 'source': source})
        return {'stage': sid, 'candidates': cands, 'installed': sorted(_entries(folder))}
    except BaseException:
        shutil.rmtree(work, ignore_errors=True)
        _drop_if_empty(sdir)
        raise


def install_staged(install, sid, index, name=None, replace=False, keep=False, on=True):
    """Move candidate index of a stage into the mods folder (only an 'ok' one). replace moves an installed mod of the
    same name to mods-removed first. The new mod goes to the top of the order, switched on unless on is False (a mod
    fetched for another profile's list). keep leaves the rest of the stage for another candidate (a package with several
    variants). A TKMM project is packed into a .tkcl."""
    folder = mods_dir(install)
    if not re.fullmatch(r'\d{8}-\d{6}-[0-9a-f]{8}', sid or ''):
        raise Refused('no such stage')
    work = _staging_dir(folder) / sid
    st = paths.read_json(work / 'stage.json')
    if not st or not (0 <= index < len(st['candidates'])):
        raise Refused('this install was prepared too long ago; pick the file again')
    c = st['candidates'][index]
    if c['verdict'] != 'ok':
        raise Refused('the companion installs only mods it recognises; put this one in the mods folder yourself')
    src = work / c['root']
    name = _clean_name(name or c['name'])
    if not src.is_dir() and not src.is_file():
        raise Refused('The staged mod has gone away. Pick the file again.')
    project = src.is_dir() and is_project(src)
    if (src.is_file() or project) and not name.lower().endswith('.tkcl'):
        name += '.tkcl'
    folder.mkdir(parents=True, exist_ok=True)
    removed = None
    if (folder / name).exists():
        if not replace:
            raise Refused(f'a mod named {name} is installed; choose Replace or another name')
        removed = remove(install, name)
    dest = folder / name
    if project:
        pack_project(install, src, dest)
    else:
        os.replace(src, dest)
    if not keep:
        shutil.rmtree(work, ignore_errors=True)
        _drop_if_empty(work.parent)
    order, disabled = order_and_disabled(install)
    names = set(_entries(folder))
    order = [name] + [n for n in sort_like_game(names, order) if n != name]
    set_state(install, order, [n for n in disabled if n in names and n != name] + ([] if on else [name]))
    from . import modlist
    modlist.remember_source(install, name, st.get('source'))
    return {'name': name, 'replaced': removed}


# ---- TKMM options

def is_project(path):
    """A TKMM project folder: the mod's files at the top with a .tkproj, or an options folder holding option groups
    whose options hold mod files (options/<group>/<option>/romfs, exefs or cheats)."""
    path = Path(path)
    if not path.is_dir():
        return False
    if (path / '.tkproj').is_file():
        return True
    options = path / 'options'
    if not options.is_dir():
        return False
    return any(any(find_part(o, n) for n in ROMFS_NAMES + ('exefs', 'cheats'))
               for g in options.iterdir() if g.is_dir() for o in g.iterdir() if o.is_dir())


def helper():
    """The setup kit's merge helper (bin/totk_tkmerge), which reads and packs TKMM archives."""
    from .. import layout
    exe = layout.find().tkmerge
    if not exe or not Path(exe).is_file():
        raise Refused('the merge helper (totk_tkmerge) is missing from the setup kit; run the setup again')
    return Path(exe)


def _run_helper(args, timeout):
    r = subprocess.run([str(helper()), *args], capture_output=True, text=True, timeout=timeout,
                       creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
    if r.returncode != 0:
        tail = (r.stderr or r.stdout).strip().splitlines()
        raise Refused('the merge helper failed: ' + (tail[0] if tail else f'exit {r.returncode}'))
    import json
    return json.loads(r.stdout)


def pack_project(install, src, dest):
    """Pack the TKMM project folder src into the archive dest with the helper (TkSharp's packager), via a temporary
    name beside dest. The vanilla files come from the install's romfs.bin."""
    tmp = Path(dest).with_name(Path(dest).name + '.packing')
    try:
        _run_helper(['pack', '--romfs', str(install), '--project', str(src), '--out', str(tmp),
                     '--cache', str(Path(install) / 'build-cache' / 'tkmerge-pack-cache')], timeout=1800)
        os.replace(tmp, dest)
    finally:
        tmp.unlink(missing_ok=True)


def parse_options(value):
    """{archive name: [option ids]} of a mods_options value (A.tkcl=id1,id2|B.tkcl=), as installer/merge.py
    read_ini_mod_options; an archive not named uses its author's defaults."""
    out = {}
    for item in (value or '').split('|'):
        name, sep, values = item.partition('=')
        if sep and name.strip():
            out[name.strip()] = [x.strip() for x in values.split(',') if x.strip()]
    return out


def join_options(options):
    return '|'.join(f'{name}={",".join(ids)}' for name, ids in options.items())


def _mod_options(install):
    return parse_options(_mods_keys(install).get('mods_options'))


def options(install, name):
    """The option groups of one installed .tkcl (the helper's inspect) and which options are chosen:
    {'groups': [{name, description, type, options: [{id, name, description, default}]}], 'custom': bool,
     'chosen': [ids]}. chosen is what the merge uses: the stored choice, or the defaults."""
    folder = mods_dir(install)
    if name not in _entries(folder) or not name.lower().endswith('.tkcl'):
        raise Refused(f'no TKMM archive named {name}')
    info = _run_helper(['inspect', '--mod', str(folder / name)], timeout=120)
    mod = (info.get('mods') or [{}])[0]
    groups = [{'name': g.get('name') or '', 'description': g.get('description') or '', 'type': g.get('type') or 'Multi',
               'options': [{'id': o['id'], 'name': o.get('name') or '', 'description': o.get('description') or '',
                            'default': bool(o.get('default_selected'))} for o in g.get('options') or []]}
              for g in mod.get('option_groups') or []]
    stored = _mod_options(install).get(name)
    chosen = effective(groups, stored)
    return {'name': name, 'title': mod.get('name') or name, 'version': mod.get('version') or '',
            'groups': groups, 'custom': stored is not None, 'chosen': chosen,
            'rebuild': (_mods_keys(install).get('mods_rebuild') or '').lower() != 'off'}


def effective(groups, stored):
    """The options the merge applies, as the game's F1 › Mods computes them (runtime/mod_options.inc load_options):
    without a stored choice the defaults; a single-choice group keeps its first chosen option; a required group with
    none takes its defaults, else its first option."""
    out = []
    for g in groups:
        ids = [o['id'] for o in g['options']]
        picked = [i for i in ids if (i in stored if stored is not None else
                                      next(o['default'] for o in g['options'] if o['id'] == i))]
        if g['type'].startswith('Single'):
            picked = picked[:1]
        if not picked and g['type'].endswith('Required') and ids:
            picked = [o['id'] for o in g['options'] if o['default']][:1 if g['type'].startswith('Single') else None] \
                or ids[:1]
        out += picked
    return out


def set_options(install, name, chosen):
    """Store the chosen options of one archive in mods_options; chosen None restores the author's defaults. Refuses
    ids the archive does not have, two in a single-choice group and none in a required group. Works while the game
    runs: it reads the key only at its start."""
    info = options(install, name)
    if any(ch in name for ch in '|=,\r\n'):
        raise Refused(f'{name} contains a separator of mods_options. Rename it first')
    stored = _mod_options(install)
    if chosen is None:
        stored.pop(name, None)
    else:
        if not isinstance(chosen, list) or not all(isinstance(i, str) for i in chosen):
            raise Refused('choose options by their ids')
        known = {o['id']: g for g in info['groups'] for o in g['options']}
        for i in chosen:
            if i not in known:
                raise Refused('the archive has no such option; reload the page')
        for g in info['groups']:
            n = sum(1 for o in g['options'] if o['id'] in chosen)
            if g['type'].startswith('Single') and n > 1:
                raise Refused(f'"{g["name"]}" takes one option')
            if g['type'].endswith('Required') and n == 0:
                raise Refused(f'"{g["name"]}" needs an option')
        stored[name] = [i for i in dict.fromkeys(chosen)]
    have = set(_entries(mods_dir(install)))
    value = join_options({n: ids for n, ids in stored.items() if n in have})
    _store_shared(install, 'mods_options', value)
    # The game does not start the same rebuild twice after a failed or cancelled one (runtime/mods_rebuild.c
    # mods_rebuild_start). Saving options asks for the merge, so let the next start try it.
    (Path(install) / 'build-cache' / 'rebuild.skip').unlink(missing_ok=True)
    return options(install, name)


def _store_shared(install, key, value, tries=5, settle=0.1):
    """Write one [mods] key while the game may be running. The game writes only the keys changed in its own menu, each
    time into the file as it is then (runtime/cfg.c cfg_save_to), so both can write it. Only two writes at the same
    moment could undo each other: start again when the file changed before ours, and look again after it."""
    path = ini_path(install)
    tmp = path.with_name(path.name + '.companion-tmp')

    def read():
        try:
            return path.read_bytes()
        except FileNotFoundError:
            return b''
    for _ in range(tries):
        try:
            before = read()
            text = ini.set_key(before.decode('utf-8'), key, value, section='mods')
            tmp.write_text(text, encoding='utf-8', newline='')
            if read() != before:
                continue
            os.replace(tmp, path)
            time.sleep(settle)
            if (_mods_keys(install).get(key) or '') == value:
                return
        except PermissionError:   # Windows: the game has the file open at this moment
            time.sleep(settle)
    tmp.unlink(missing_ok=True)
    raise Refused('totk.ini could not be written. Try again')


def pack_installed(install, name):
    """Pack an installed TKMM project folder into <name>.tkcl in its place in the order, with its switch; the folder
    goes to mods-removed (it can be put back)."""
    folder = mods_dir(install)
    if name not in _entries(folder) or not is_project(folder / name):
        raise Refused(f'{name} is not a TKMM project folder')
    stem = name[:-5] if name.lower().endswith('.tkcl') else name
    target = next((p for p in (folder / (stem + ('' if k == 1 else f' ({k})') + '.tkcl') for k in range(1, 100))
                   if not p.exists()), None)
    if target is None:
        raise Refused('pick another name: too many mods by that name')
    order, disabled = order_and_disabled(install)
    names = sort_like_game(_entries(folder), order)
    pack_project(install, folder / name, target)
    removed = remove(install, name)
    order = [target.name if n == name else n for n in names]
    off = {target.name if n == name else n for n in disabled}
    set_state(install, order, [n for n in order if n in off])
    return {'name': target.name, 'removed': removed}


def staged_is_project(install, sid, index):
    """Whether candidate index of a stage is a TKMM project (installed by packing it)."""
    if not re.fullmatch(r'\d{8}-\d{6}-[0-9a-f]{8}', sid or ''):
        return False
    work = _staging_dir(mods_dir(install)) / sid
    st = paths.read_json(work / 'stage.json') or {}
    cands = st.get('candidates') or []
    return 0 <= index < len(cands) and is_project(work / cands[index]['root'])


def discard(install, sid):
    if re.fullmatch(r'\d{8}-\d{6}-[0-9a-f]{8}', sid or ''):
        shutil.rmtree(_staging_dir(mods_dir(install)) / sid, ignore_errors=True)
        _drop_if_empty(_staging_dir(mods_dir(install)))


def _drop_if_empty(d):
    try:
        d.rmdir()
    except OSError:
        pass


def clean_stages(folder, keep_hours=6):
    sdir = _staging_dir(folder)
    if not sdir.is_dir():
        return
    now = time.time()
    for e in sdir.iterdir():
        try:
            if now - e.stat().st_mtime > keep_hours * 3600:
                shutil.rmtree(e, ignore_errors=True)
        except OSError:
            pass
    _drop_if_empty(sdir)
