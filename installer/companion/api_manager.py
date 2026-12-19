"""The save manager's calls (manager.py does the work). Every write answers 409 with the reason when it is refused, so
the page can say "close the game first" and change nothing."""
import subprocess
import sys
from pathlib import Path

from . import editor, manager, report, saves
from .api_saves import current_profile
from .server import route

# A file or folder picker: a browser page cannot hand over a path, so the setup's own Tk asks, in a process of its
# own (Tk wants its own main thread); it prints the chosen path, or nothing when cancelled.
PICK = r'''
import sys, tkinter
from tkinter import filedialog
root = tkinter.Tk(); root.withdraw(); root.attributes('-topmost', True)
kind = sys.argv[1]
if kind == 'folder':
    p = filedialog.askdirectory(title='Pick the save folder (Ryujinx, yuzu, Eden, JKSV or Checkpoint)')
elif kind == 'romfs':
    p = filedialog.askdirectory(title='Choose the vanilla romfs folder with index.json and romfs.bin')
elif kind == 'zgw':
    p = filedialog.askdirectory(title='Choose the romfs folder inside the ZGW mod')
elif kind == 'zgwtkcl':
    p = filedialog.askopenfilename(title='Choose the ZGW .tkcl file (as TKMM packs it)',
                                   filetypes=[('TKMM mod', '*.tkcl *.TKCL'), ('All files', '*')])
elif kind == 'mapstate':
    p = filedialog.askopenfilename(title="Choose the old map's map-progress.json",
                                   filetypes=[('Old map state', '*.json'), ('All files', '*.*')])
elif kind == 'zgwapp':
    p = filedialog.askopenfilename(title='Choose the ZGW app (its .exe, or app.asar from an installed copy)',
                                   filetypes=[('ZGW app', '*.exe *.asar *.7z'), ('All files', '*.*')])
elif kind == 'mod':
    p = filedialog.askopenfilename(title='Pick a mod archive', filetypes=[('Mod archive', '*.zip *.7z *.rar *.tkcl'),
                                                                          ('All files', '*.*')])
else:
    p = filedialog.askopenfilename(title='Pick a save .zip', filetypes=[('Zip archive', '*.zip'), ('All files', '*.*')])
sys.stdout.write(p or '')
'''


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
    py = Path(sys.executable)
    if py.name.lower() == 'pythonw.exe':
        py = py.with_name('python.exe') if py.with_name('python.exe').is_file() else py
    try:
        r = subprocess.run([str(py), '-c', PICK, kind], capture_output=True, text=True, timeout=600,
                           creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
    except (OSError, subprocess.TimeoutExpired) as e:
        return 200, {'path': None, 'error': picker_error(str(e))}
    if r.returncode != 0:
        # No window could open (no Tk, no display: a Linux desktop without X11 or XWayland). Saying so lets the page
        # ask for the path as text instead of doing nothing.
        return 200, {'path': None, 'error': picker_error(r.stderr)}
    return 200, {'path': r.stdout.strip() or None}


PICK_KINDS = ('folder', 'mod', 'romfs', 'zgw', 'zgwtkcl', 'mapstate', 'zgwapp')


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
