"""Play profiles: a save folder, a mod list and start settings each, and the start of the game with one of them.

totk.ini alone says which profile is played. Its profile_dir key names the save folder (runtime/cmdline.c cmdline_folders;
absent or empty: <install>/profile) and its mods_* keys the mod list, so the Play button, the game's own shortcut, a
restart from the F1 menu and a rebuild all start the same profile. The start settings (startset.py KEYS) are kept per
profile in the same way; every other setting stays shared by all profiles.

<install>/profiles/profiles.json keeps what totk.ini does not: each profile's name, folder and last start, and the mod
list of the profiles that are not in use. The list of the profile in use is always the one in totk.ini, which F1 and
the Mods page edit; select() stores it in profiles.json before it writes the next profile's. A profile made before
start settings were kept per profile has none stored: it takes over the ones in use at its first switch. The one replace of
totk.ini is the switch itself: a crash before it leaves the old profile in use, whole.

"Main" is the save folder the install had before the first extra profile. It is never moved, and cannot be removed.
A new profile lives in <install>/profiles/<id>/. Removing one moves its folder to <install>/profiles-removed/.

A mod installed after a profile's list was stored is switched off in that profile, so a profile without mods stays so.

safe_start() starts the game once with every mod off and plain picture settings, on a copy of the save in
<install>/safe-start. It passes all of that in the environment, which wins over totk.ini, and writes nothing there.

Every change holds the profile lock of all profiles of the install: they share one totk.ini and one mods folder.
"""
import contextlib
import os
import re
import secrets
import shutil
import subprocess
import time
from pathlib import Path

from .. import ini
from . import manager, mods, paths, profiles, saves, startset
from .manager import Refused

FOLDER = 'profiles'
REMOVED = 'profiles-removed'
MAIN = 'main'
SAFE = 'safe-start'
# What a safe start overrides, beside the save folder and the mods.
SAFE_SETTINGS = {'MODS_REBUILD': 'off', 'FULLSCREEN': '0', 'OUTPUT_RES': '1920x1080', 'RENDER_SCALE': 'game',
                 'SCENE_UPSCALER': 'off', 'DLAA': '0', 'FRAME_GEN': 'off', 'HWRT': 'off', 'HDR': '0', 'MSAA': 'off',
                 'DRAW_DISTANCE': 'off', 'REFLEX': 'off'}
MOD_KEYS = ('mods_order', 'mods_disabled', 'mods_options', 'mods_no_code')
MAX_NAME = 40
REBUILD_STARTS = 15   # seconds from the game's rebuild.skip until the setup holds its lock


def exe_of(install):
    return Path(install) / ('totk.exe' if os.name == 'nt' else 'totk')


# ---- profiles.json

def _file(install):
    return Path(install) / FOLDER / 'profiles.json'


def load(install):
    """The profiles, Main first. A missing file is an install with only Main; an unreadable one refuses, because
    writing over it would lose the other profiles' names and mod lists."""
    path = _file(install)
    if not path.exists():
        return [{'id': MAIN, 'name': 'Main', 'dir': profiles.ini_profile_dir(install) or ''}]
    data = paths.read_json(path)
    entries = data.get('profiles') if data else None
    if not isinstance(entries, list) or not entries or not all(
            isinstance(e, dict) and all(isinstance(e.get(k), str) for k in ('id', 'name', 'dir')) for e in entries) \
            or entries[0]['id'] != MAIN:
        raise Refused(f'The profile list {path} cannot be read. Repair it or move it away.')
    return entries


def _store(install, entries):
    paths.write_json(_file(install), {'format': 1, 'profiles': entries})


def folder_of(install, entry):
    p = Path(entry['dir'] or 'profile')
    return p if p.is_absolute() else Path(install) / p


def _same(a, b):
    return os.path.normcase(os.path.realpath(a)) == os.path.normcase(os.path.realpath(b))


def current(install, entries):
    """The entry whose save folder the game uses now, None when it is another folder."""
    now = profiles.profile_of(install)
    return next((e for e in entries if _same(folder_of(install, e), now)), None)


def _find(entries, pid):
    entry = next((e for e in entries if e['id'] == pid), None)
    if not entry:
        raise Refused('No such profile. Reload the page.')
    return entry


def folders(install):
    """The save folders the game may run on in this install: the one in use first, then the others that exist."""
    out = [profiles.profile_of(install)]
    for e in load(install):
        p = folder_of(install, e)
        if p.is_dir() and not any(_same(p, q) for q in out):
            out.append(p)
    if (Path(install) / SAFE).is_dir():
        out.append(Path(install) / SAFE)
    return out


def building(install):
    """Whether the setup works on this install. It holds the lock of build-cache while its steps run (installer/core/window.py);
    its window needs a few seconds to get there after the game started it, and the game wrote rebuild.skip just before
    (runtime/mods_rebuild.c mods_rebuild_start)."""
    cache = Path(install) / 'build-cache'
    if saves.in_use(cache):
        return True
    try:
        return 0 <= time.time() - (cache / 'rebuild.skip').stat().st_mtime < REBUILD_STARTS
    except OSError:
        return False


def refuse_while_building(install):
    if building(install):
        raise Refused('The setup is building the game. Wait until it has finished.')


@contextlib.contextmanager
def locked(install):
    """The lock of every profile whose folder exists; Refused while the game runs on any of them or is being built."""
    refuse_while_building(install)
    with contextlib.ExitStack() as stack:
        for p in folders(install):
            if p.is_dir():
                stack.enter_context(manager._locked(p))
        yield


def running(install):
    return any(saves.in_use(p) for p in folders(install))


# ---- totk.ini

def _read_ini(install):
    """(text, had a byte order mark)."""
    try:
        raw = mods.ini_path(install).read_bytes()
    except FileNotFoundError:
        return '', False
    try:
        return raw.decode('utf-8-sig'), raw.startswith(b'\xef\xbb\xbf')
    except UnicodeDecodeError:
        raise Refused('totk.ini is not UTF-8 text. Save it as UTF-8 first.') from None


def _put(text, key, value, section):
    """text with exactly one active line for key, or none when value is empty. The game skips an empty value and then
    uses an earlier line of the same key, so no second line may stay."""
    active = re.compile(rf'^\s*(?:totk_)?{re.escape(key)}\s*=', re.IGNORECASE)
    lines = text.splitlines()
    at = [i for i, line in enumerate(lines) if active.match(line)]
    drop = set(at if not value else at[:-1])
    text = ''.join(line + '\n' for i, line in enumerate(lines) if i not in drop)
    return ini.set_key(text, key, value, section=section) if value else text


def _write_ini(install, text, bom):
    path = mods.ini_path(install)
    tmp = path.with_name(path.name + '.companion-tmp')
    tmp.write_bytes((b'\xef\xbb\xbf' if bom else b'') + text.encode('utf-8'))
    os.replace(tmp, path)


# ---- mod lists

def mod_list(install):
    """The mod list totk.ini holds, with mods_order naming every mod in the folder: a name missing from a stored order
    is then a mod installed later."""
    keys = mods._mods_keys(install)
    out = {k: keys.get(k, '') for k in MOD_KEYS}
    out['mods_order'] = '|'.join(mods.sort_like_game(mods._entries(mods.mods_dir(install)),
                                                     mods._split(out['mods_order'])))
    return out


def without_mods(install):
    out = mod_list(install)
    out['mods_disabled'] = out['mods_order']
    return out


def _mods_now(install, stored):
    """stored for the mods that are in the folder today; the ones it does not name go last and off."""
    have = mods._entries(mods.mods_dir(install))
    known = [n for n in mods._split(stored.get('mods_order')) if n in have]
    new = sorted(set(have) - set(known))
    off = set(mods._split(stored.get('mods_disabled'))) & set(known) | set(new)
    out = {k: str(stored.get(k) or '') for k in MOD_KEYS}
    out['mods_order'] = '|'.join(known + new)
    out['mods_disabled'] = '|'.join(n for n in known + new if n in off)
    return out


def _counts(install, stored):
    order = mods._split(stored['mods_order'])
    return {'on': len(set(order) - set(mods._split(stored['mods_disabled']))), 'all': len(order)}


# ---- changes

def _name(entries, name, but=None):
    name = ' '.join(str(name or '').split())
    if not name or len(name) > MAX_NAME:
        raise Refused(f'Give the profile a name of 1 to {MAX_NAME} characters.')
    if any(e['name'].casefold() == name.casefold() for e in entries if e is not but):
        raise Refused(f'There already is a profile named {name}.')
    return name


def _no_override():
    if os.environ.get('TOTK_PROFILE_DIR'):
        raise Refused('TOTK_PROFILE_DIR is set in the environment and decides the save folder. Unset it to use profiles.')


def _copy_saves(src, dest):
    """The committed saves and the user they belong to. Backups, play time and caches stay with the source."""
    manager.recover(src)
    journal = src / 'save-tx'
    if journal.exists() and any(p.name.startswith('ready-') for p in journal.iterdir()):
        raise Refused('A game save is waiting to be committed. Start and close the game first.')
    users = profiles.users_in(src)
    if not users:
        raise Refused('This profile holds no save to copy yet.')
    for user in users:
        manager._copy_save(src / 'save' / user, dest / 'save' / user)
        if saves.tree_hash(src / 'save' / user) != saves.tree_hash(dest / 'save' / user):
            raise Refused('The copied save differs from the original. No profile was made.')
    if (src / 'account.uid').is_file():
        shutil.copy2(src / 'account.uid', dest / 'account.uid')


def create(install, name, copy_saves=False, with_mods=True, stored=None):
    """A new profile beside the one in use, with its saves or none and its mod list, every mod off, or the MOD_KEYS of
    stored. Not selected."""
    install = Path(install)
    _no_override()
    with locked(install):
        entries = load(install)
        name = _name(entries, name)
        here = current(install, entries)
        if not here:
            raise Refused('totk.ini names a save folder that is not one of these profiles (profile_dir).')
        root = install / FOLDER
        root.mkdir(exist_ok=True)
        pid = secrets.token_hex(4)
        while (root / pid).exists():
            pid = secrets.token_hex(4)
        stage = root / f'.new-{pid}'
        stage.mkdir()
        try:
            if copy_saves:
                _copy_saves(folder_of(install, here), stage)
            os.rename(stage, root / pid)
        finally:
            if stage.exists():
                shutil.rmtree(stage, ignore_errors=True)
        entry = {'id': pid, 'name': name, 'dir': f'{FOLDER}/{pid}',
                 'mods': stored or (mod_list(install) if with_mods else without_mods(install)),
                 'start': startset.values(_read_ini(install)[0])}
        _store(install, entries + [entry])
        return pid


def rename(install, pid, name):
    with locked(install):
        entries = load(install)
        entry = _find(entries, pid)
        entry['name'] = _name(entries, name, but=entry)
        _store(install, entries)


def select(install, pid):
    """Make pid the profile the game starts with."""
    _no_override()
    with locked(install):
        entries = load(install)
        entry, here = _find(entries, pid), current(install, entries)
        if entry is here:
            return
        if not here:
            raise Refused('totk.ini names a save folder that is not one of these profiles (profile_dir).')
        if not folder_of(install, entry).is_dir():
            raise Refused(f'The folder of {entry["name"]} is gone: {folder_of(install, entry)}')
        text, bom = _read_ini(install)
        here['mods'], here['start'] = mod_list(install), startset.values(text)
        wanted = _mods_now(install, entry.get('mods') or without_mods(install))
        _store(install, entries)
        for key in MOD_KEYS:
            text = _put(text, key, wanted[key], 'mods')
        start = entry.get('start') or {}
        for key in startset.KEYS:
            if isinstance(start.get(key), str) and start[key] != here['start'][key]:
                text = _put(text, key, start[key], startset.section(key))
        _write_ini(install, _put(text, 'profile_dir', entry['dir'], 'profile'), bom)


def remove(install, pid):
    """Move a profile's folder to profiles-removed and take it off the list. The new place."""
    install = Path(install)
    with locked(install):
        entries = load(install)
        entry = _find(entries, pid)
        if entry['id'] == MAIN:
            raise Refused('Main cannot be removed.')
        if entry is current(install, entries):
            raise Refused('Choose another profile first, then remove this one.')
    # Windows does not rename a folder with an open file in it, and the lock is one: only this profile's is let go.
    with contextlib.ExitStack() as stack:
        src = folder_of(install, entry)
        for p in folders(install):
            if p.is_dir() and not _same(p, src):
                stack.enter_context(manager._locked(p))
        dest = None
        if src.is_dir():
            (install / REMOVED).mkdir(exist_ok=True)
            safe = re.sub(r'[^\w -]', '_', entry['name']).strip() or 'profile'
            dest = install / REMOVED / f'{safe} ({time.strftime("%Y-%m-%d %H%M%S")} {pid})'
            os.rename(src, dest)
        _store(install, [e for e in entries if e['id'] != pid])
        return str(dest) if dest else None


def set_start(install, wanted):
    """Write the Start settings page's {setting: value} for the profile in use."""
    with locked(install):
        text, bom = _read_ini(install)
        new = startset.changes(text, wanted)
        for key, value in new.items():
            text = _put(text, key, value, startset.section(key))
        if new:
            _write_ini(install, text, bom)


def _launch(install, popen, env=None):
    install, exe = Path(install), exe_of(install)
    if not exe.is_file():
        raise Refused(f'{exe.name} is not in the install folder. Run the setup first.')
    refuse_while_building(install)
    if running(install):
        raise Refused('The game is already running, or the companion is still changing its files.')
    flags = subprocess.DETACHED_PROCESS if os.name == 'nt' else 0
    try:
        return popen([str(exe)], cwd=str(install), creationflags=flags, close_fds=True, stdin=subprocess.DEVNULL,
                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=os.name != 'nt', env=env)
    except OSError as e:
        raise Refused(f'The game did not start: {e}') from None


def safe_start(install, popen=subprocess.Popen):
    """Start the game once on a fresh copy of the profile's save, with every mod off and plain picture settings. The
    copy an earlier safe start left is replaced."""
    install = Path(install)
    with locked(install):
        src, dest = profiles.profile_of(install), install / SAFE
        stage = install / (SAFE + '.new')
        shutil.rmtree(stage, ignore_errors=True)
        stage.mkdir()
        if profiles.users_in(src):
            _copy_saves(src, stage)
    # Outside the locks: Windows does not remove a folder whose lock file is open.
    if dest.exists():
        shutil.rmtree(dest)
    os.rename(stage, dest)
    env = dict(os.environ, TOTK_SAFE_START='1', TOTK_PROFILE_DIR=str(dest),
               TOTK_MODS_DISABLED='|'.join(mods._entries(mods.mods_dir(install))),
               **{'TOTK_' + k: v for k, v in SAFE_SETTINGS.items()})
    return _launch(install, popen, env)


def start(install, popen=subprocess.Popen):
    """Start the game with the profile in use."""
    proc = _launch(install, popen)
    try:
        entries = load(install)
        entry = current(install, entries)
        if entry:
            entry['last_played'] = int(time.time())
            _store(install, entries)
    except (Refused, OSError):
        pass   # only the date is lost; the game runs
    return proc


# ---- the page

def play_seconds(folder):
    """<profile>/playtime.txt (runtime/playtime.c), None without one."""
    try:
        m = re.fullmatch(r'total_seconds[ \t]+(\d{1,12})\s*', (folder / 'playtime.txt').read_text(encoding='utf-8-sig'))
    except (OSError, UnicodeDecodeError):
        return None
    return int(m.group(1)) if m else None


def view(install):
    entries = load(install)
    here = current(install, entries)
    out = []
    for e in entries:
        folder = folder_of(install, e)
        stored = mod_list(install) if e is here else _mods_now(install, e.get('mods') or without_mods(install))
        slot, saved = saves.last_slot(folder)
        out.append({'id': e['id'], 'name': e['name'], 'path': str(folder), 'current': e is here,
                    'main': e['id'] == MAIN, 'exists': folder.is_dir(), 'saves': bool(profiles.users_in(folder)),
                    'saved': saved, 'picture': bool(slot and saves.picture(slot)),
                    'play_seconds': play_seconds(folder), 'last_played': e.get('last_played'),
                    'mods': _counts(install, stored)})
    return {'profiles': out, 'running': running(install), 'building': building(install),
            'ready': exe_of(install).is_file(),
            'folder': None if here else str(profiles.profile_of(install)),
            'override': bool(os.environ.get('TOTK_PROFILE_DIR'))}
