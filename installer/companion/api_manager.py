"""The save manager's calls (manager.py does the work). Every write answers 409 with the reason when it is refused, so
the page can say "close the game first" and change nothing."""
import os
import shutil
import subprocess
import sys
from pathlib import Path

from ..core import pickers
from . import editor, manager, report, saves
from .api_saves import current_profile
from .server import route


def _profile_user(app, body):
    profile = current_profile(app)[0]
    if not profile:
        raise manager.Refused('no profile chosen')
    from . import profiles
    users = profiles.users_in(profile)
    user = (body or {}).get('user') or profiles.active_user(profile) or (users[0] if users else None)
    if not user or len(user) != 32 or any(c not in '0123456789abcdef' for c in user):
        raise manager.Refused('no user to work on')
    return profile, user


def _guard(fn):
    def call(app, query, body):
        try:
            return fn(app, query, body)
        except manager.Refused as e:
            return 409, {'error': str(e)}
        except saves.Unavailable as e:
            return 409, {'error': str(e)}
    return call


@route('POST', '/api/pick')
def _pick(app, query, body):
    kind = (body or {}).get('kind') if (body or {}).get('kind') in PICK_KINDS else 'zip'
    native = native_pick(kind)
    if native is not None:
        return 200, native
    title, is_folder, _ = NATIVE_KINDS[kind]
    if sys.platform == 'win32':
        try:
            chosen = pickers.folder(title) if is_folder else pickers.files(title, multiple=False)
        except pickers.NoPicker as e:
            return 200, {'path': None, 'error': picker_error(str(e))}
        return 200, {'path': chosen[0] if chosen else None}
    return 200, {'path': None, 'error': picker_error('neither zenity nor kdialog is available')}


PICK_KINDS = ('folder', 'mod', 'romfs', 'zgw', 'zgwtkcl', 'mapstate', 'zgwapp')

# The Linux desktop's own file dialogs, tried before Tk: they open on Wayland without XWayland, follow the desktop's
# theme and bookmarks, and need nothing from the AppImage. Per kind: title, a folder or not, the file filter.
NATIVE_KINDS = {
    'folder': ('Pick the save folder (Ryujinx, yuzu, Eden, JKSV or Checkpoint)', True, None),
    'romfs': ('Choose the vanilla romfs folder with index.json and romfs.bin', True, None),
    'zgw': ('Choose the romfs folder inside the ZGW mod', True, None),
    'zgwtkcl': ('Choose the ZGW .tkcl file (as TKMM packs it)', False, ('TKMM mod', '*.tkcl *.TKCL')),
    'mapstate': ("Choose the old map's map-progress.json", False, ('Old map state', '*.json')),
    'zgwapp': ('Choose the ZGW app (its .exe, or app.asar from an installed copy)', False,
               ('ZGW app', '*.exe *.asar *.7z')),
    'mod': ('Pick a mod archive', False, ('Mod archive', '*.zip *.7z *.rar *.tkcl')),
    'zip': ('Pick a save .zip', False, ('Zip archive', '*.zip')),
}


def native_dialogs(kind):
    """The command lines of the desktop's file dialogs for kind, in the order to try them: kdialog first on KDE,
    zenity first elsewhere. Empty off Linux or when neither is installed."""
    if not sys.platform.startswith('linux'):
        return []
    title, folder, flt = NATIVE_KINDS[kind]
    home = str(Path.home())
    found = []
    zenity = shutil.which('zenity')
    if zenity:
        cmd = [zenity, '--file-selection', '--title', title]
        cmd += ['--directory'] if folder else ['--file-filter', f'{flt[0]} | {flt[1]}', '--file-filter', 'All files | *']
        found.append(cmd)
    kdialog = shutil.which('kdialog')
    if kdialog:
        cmd = [kdialog, '--title', title]
        cmd += ['--getexistingdirectory', home] if folder else ['--getopenfilename', home, f'{flt[1]}|{flt[0]}']
        found.insert(0, cmd) if 'KDE' in os.environ.get('XDG_CURRENT_DESKTOP', '').upper() else found.append(cmd)
    return found


def native_pick(kind):
    """The reply from the first desktop dialog that opens: the path, or None when the player cancelled (both
    dialogs exit 1 then; zenity also prints GTK warnings on a normal cancel, so only a display error on stderr marks
    a dialog that never opened). None when no dialog could open, so Tk is tried next."""
    for cmd in native_dialogs(kind):
        try:
            r = subprocess.run(cmd, capture_output=True, text=True, timeout=600)
        except (OSError, subprocess.TimeoutExpired):
            continue
        if r.returncode == 0:
            return {'path': r.stdout.strip() or None}
        if r.returncode == 1 and 'display' not in r.stderr.lower():
            return {'path': None}
    return None


def picker_error(stderr):
    """The picker's failure in one line: the last line of its error output, which names the cause."""
    lines = [line.strip() for line in (stderr or '').splitlines() if line.strip()]
    return 'The file picker could not open' + (f' ({lines[-1][:200]})' if lines else '') + '.'


@route('POST', '/api/saves/snapshot')
@_guard
def _snapshot(app, query, body):
    profile, user = _profile_user(app, body)
    return 200, {'name': manager.snapshot(profile, user, str((body or {}).get('label', '')))}


@route('POST', '/api/saves/label')
@_guard
def _label(app, query, body):
    profile, _ = _profile_user(app, body)
    manager.set_label(profile, str(body.get('name', '')), str(body.get('label', '')))
    return 200, {'ok': True}


@route('POST', '/api/saves/delete')
@_guard
def _delete(app, query, body):
    profile, _ = _profile_user(app, body)
    manager.delete(profile, str(body.get('name', '')))
    return 200, {'ok': True}


@route('POST', '/api/saves/restore')
@_guard
def _restore(app, query, body):
    profile, user = _profile_user(app, body)
    before = manager.restore(profile, user, str(body.get('name', '')))
    return 200, {'backup': before}


@route('POST', '/api/saves/import/preview')
@_guard
def _import_preview(app, query, body):
    src = manager.Source(str((body or {}).get('path', '')), saves.temp_dir(app.state))
    try:
        return 200, {'slots': src.slots, 'layout': src.layout, 'problem': manager.import_problem(src, app.install),
                     'game': manager.install_game_version(app.install)}
    finally:
        src.close()


@route('POST', '/api/saves/import')
@_guard
def _import(app, query, body):
    profile, user = _profile_user(app, body)
    before = manager.import_save(profile, user, str(body.get('path', '')), app.install, saves.temp_dir(app.state))
    return 200, {'backup': before}


@route('POST', '/api/saves/export')
@_guard
def _export(app, query, body):
    profile, user = _profile_user(app, body)
    out = manager.export_zip(profile, user, report.destination() or app.state, saves.temp_dir(app.state))
    report.reveal(out)
    return 200, {'path': str(out)}


@route('POST', '/api/saves/rupees')
@_guard
def save_rupees(app, query, body):
    if not isinstance(body, dict):
        return 400, {'error': 'Choose a save slot.'}
    profile, user = _profile_user(app, body)
    if body.get('profile') != str(profile) or body.get('user') != user:
        raise manager.Refused('The profile changed. Reload the Saves page.')
    try:
        return 200, editor.edit(profile, user, body.get('slot'), body.get('digest'), body.get('amount'))
    except (OSError, ValueError) as e:
        raise manager.Refused(f'Could not edit this slot. {e}') from None


def item_names(app):
    """{actor: English display name} from ActorMsg/PouchContent.msbt of the player's own romfs: the folder the map
    uses, else the install's romfs. {} when there is none or it cannot be read; the page then shows actor names."""
    from . import paths
    from . import map_formats as formats
    folder = (paths.read_json(app.state / 'map-source.json') or {}).get('folder')
    if not folder and app.install:
        folder = app.install / 'romfs'
    if not folder or not (Path(folder) / 'index.json').is_file():
        return {}
    cache = app.data.setdefault('item_names', {})
    if str(folder) not in cache:
        names = {}
        try:
            with formats.Romfs(Path(folder)) as rf:
                packs = rf.find('Mals/USen.Product.', '.sarc.zs')
                if packs:
                    msbt = formats.sarc(rf.read(packs[-1])).get('ActorMsg/PouchContent.msbt')
                    if msbt:
                        names = {k[:-5]: v.strip() for k, v in formats.msbt(msbt).items() if k.endswith('_Name') and v.strip()}
        except Exception:                       # names are a nicety; the editor works with actor names
            names = {}
        cache[str(folder)] = names
    return cache[str(folder)]


@route('GET', '/api/saves/slot')
@_guard
def save_slot(app, query, body):
    """What the editor can change in one slot, read from a consistent copy of the committed save."""
    import hashlib
    import shutil
    profile, user = _profile_user(app, {'user': (query.get('user') or [None])[0]})
    slot = (query.get('slot') or [''])[0]
    editor._target(profile, user, slot)
    tmp = saves.temp_dir(app.state)
    try:
        copy = saves.snapshot(profile, user, tmp / 'save', only=lambda rel: rel == f'{slot}/progress.sav')
        data = (copy / slot / 'progress.sav').read_bytes()
    except OSError:
        raise manager.Refused('This slot has no progress.sav.') from None
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    try:
        view = editor.describe(data, item_names(app))
    except ValueError as e:
        raise manager.Refused(f'Cannot read this slot. {e}') from None
    return 200, dict(view, slot=slot, user=user, profile=str(profile), digest=hashlib.sha256(data).hexdigest(),
                     editable=saves.in_use(profile) is False)


@route('POST', '/api/saves/edit')
@_guard
def save_edit(app, query, body):
    if not isinstance(body, dict):
        return 400, {'error': 'Choose a save slot.'}
    profile, user = _profile_user(app, body)
    if body.get('profile') != str(profile) or body.get('user') != user:
        raise manager.Refused('The profile changed. Reload the Saves page.')
    try:
        return 200, editor.edit_fields(profile, user, body.get('slot'), body.get('digest'), body.get('changes'))
    except (OSError, ValueError) as e:
        raise manager.Refused(f'Could not edit this slot. {e}') from None
