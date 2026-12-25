"""The Play page's calls (play.py does the work)."""
import threading

from . import api_map, modlist, play, profiles, quickstart, ready, saves, startset
from .api_mods import _guard, _install
from .server import Raw, route

_starting = threading.Lock()


def _forget_choice(app):
    """The other pages follow totk.ini again after a switch, not a profile picked on the Saves page before it."""
    app.data.pop('profile', None)
    app.profile = None


@route('GET', '/api/play')
@_guard
def _view(app, query, body):
    proc = app.data.get('game')
    ended = proc.poll() if proc else None
    out = play.view(_install(app))
    out['running'] = out['running'] or bool(proc and ended is None)   # started, its lock not taken yet
    setup = app.data.get('setup')
    out['building'] = out['building'] or bool(setup and setup.poll() is None)   # its window opens before it locks
    return 200, dict(out, exit_code=ended, safe=bool(app.data.get('safe')))


@route('GET', '/api/play/picture')
@_guard
def _picture(app, query, body):
    """Where the player left a profile: the picture of its newest slot."""
    install, wanted = _install(app), (query.get('id') or [''])[0]
    entry = next((e for e in play.load(install) if e['id'] == wanted), None)
    slot = saves.last_slot(play.folder_of(install, entry))[0] if entry else None
    jpeg = saves.picture(slot) if slot else None
    return Raw(jpeg, ctype='image/jpeg') if jpeg else (404, {'error': 'no picture'})


@route('POST', '/api/play/start')
@_guard
def _start(app, query, body):
    install, safe = _install(app), bool(body.get('safe'))
    with _starting:   # the game takes its lock a moment after it starts: a second click in between starts nothing
        proc = app.data.get('game')
        if proc and proc.poll() is None:
            raise play.Refused('The game is already running.')
        _no_setup(app)
        app.data['game'] = play.safe_start(install) if safe else play.start(install)
        app.data['safe'] = safe
    return 200, {'ok': True}


@route('GET', '/api/play/problem')
def _problem(app, query, body):
    return 200, {'problem': quickstart.problem(app.state)}


@route('POST', '/api/play/shortcut')
@_guard
def _shortcut(app, query, body):
    return 200, {'name': quickstart.shortcut(_install(app), str(body.get('id', '')))}


def _no_setup(app):
    proc = app.data.get('setup')
    if proc and proc.poll() is None:
        raise play.Refused('The setup is building the game. Wait until it has finished.')


# ---- before the start

@route('GET', '/api/play/ready')
@_guard
def _ready(app, query, body):
    """Read apart from /api/play, which the page asks every two seconds: looking through the mods takes a moment."""
    install = _install(app)
    profile = profiles.profile_of(install)
    kept = saves.backups(profile)
    try:
        rebuild, problem = ready.rebuild_due(install), None
    except (OSError, ValueError, ImportError) as e:   # a mod file that cannot be read: the game itself decides
        rebuild, problem = None, f'{type(e).__name__}: {e}'
    return 200, {'rebuild': rebuild, 'problem': problem, 'saves': bool(profiles.users_in(profile)),
                 'backup': kept[0]['created'] if kept else None}


@route('POST', '/api/play/backup')
@_guard
def _backup(app, query, body):
    profile = profiles.profile_of(_install(app))
    users = profiles.users_in(profile)
    if not users:
        raise play.Refused('This profile holds no save yet.')
    user = profiles.active_user(profile)
    return 200, {'name': play.manager.snapshot(profile, user if user in users else users[0])}


@route('POST', '/api/play/rebuild')
@_guard
def _rebuild(app, query, body):
    install = _install(app)
    with _starting:
        _no_setup(app)
        play.refuse_while_building(install)
        if play.running(install):
            raise play.Refused('Close the game first.')
        app.data['setup'] = ready.rebuild(install)
    return 200, {'ok': True}


@route('GET', '/api/play/update')
@_guard
def _update(app, query, body):
    out = ready.update_view(_install(app))
    proc = app.data.get('update')
    return 200, dict(out, busy=bool(proc and proc.poll() is None))


@route('POST', '/api/play/update')
@_guard
def _run_update(app, query, body):
    install, command = _install(app), body.get('do')
    if command not in ('check', 'prepare', 'apply'):
        raise play.Refused('No such step.')
    with _starting:
        proc = app.data.get('update')
        if proc and proc.poll() is None:
            raise play.Refused('The update is already being worked on.')
        if command == 'apply':
            _no_setup(app)
            play.refuse_while_building(install)
            if play.running(install):
                raise play.Refused('Close the game first.')
        app.data['update'] = ready.update_run(install, command)
        if command == 'apply':
            app.closing = True   # the update replaces the folder this program runs from
    return 200, {'ok': True}


# ---- the Start settings page

@route('GET', '/api/start')
@_guard
def _settings(app, query, body):
    install = _install(app)
    here = play.current(install, play.load(install))
    return 200, {'settings': startset.view(play._read_ini(install)[0]), 'profile': here['name'] if here else None,
                 'running': play.running(install), 'building': play.building(install),
                 'ready': play.exe_of(install).is_file()}


@route('POST', '/api/start')
@_guard
def _set_settings(app, query, body):
    wanted = body.get('settings')
    if not isinstance(wanted, dict) or not all(isinstance(v, str) for v in wanted.values()):
        return 400, {'error': 'settings is {name: value}'}
    play.set_start(_install(app), wanted)
    return 200, {'ok': True}


@route('GET', '/api/start/recommended')
@_guard
def _recommended(app, query, body):
    name, found = startset.recommended()
    return 200, {'name': name, 'settings': found}


@route('POST', '/api/play/select')
@_guard
def _select(app, query, body):
    play.select(_install(app), str(body.get('id', '')))
    _forget_choice(app)
    return 200, {'ok': True}


@route('POST', '/api/play/create')
@_guard
def _create(app, query, body):
    install, copy = _install(app), body.get('saves') == 'copy'
    pid = play.create(install, body.get('name'), copy_saves=copy, with_mods=body.get('mods') != 'none')
    _keep_marks(app, install, copy, pid)
    return 200, {'id': pid}


def _keep_marks(app, install, copy, pid):
    if copy:   # the copied playthrough keeps its map marks; a new game starts without any
        with app.lock:
            api_map.copy_marks(app.state, profiles.profile_of(install), install / play.FOLDER / pid)


# ---- mod lists to share

@route('GET', '/api/play/share')
@_guard
def _share(app, query, body):
    return 200, modlist.share(_install(app), (query.get('id') or [''])[0])


@route('POST', '/api/play/load/check')
@_guard
def _check_list(app, query, body):
    return 200, modlist.compare(_install(app), body.get('list'))


@route('POST', '/api/play/load')
@_guard
def _load_list(app, query, body):
    install, copy = _install(app), body.get('saves') == 'copy'
    pid = modlist.create(install, body.get('list'), body.get('name'), copy_saves=copy)
    _keep_marks(app, install, copy, pid)
    return 200, {'id': pid}


@route('POST', '/api/play/rename')
@_guard
def _rename(app, query, body):
    play.rename(_install(app), str(body.get('id', '')), body.get('name'))
    return 200, {'ok': True}


@route('POST', '/api/play/remove')
@_guard
def _remove(app, query, body):
    return 200, {'moved_to': play.remove(_install(app), str(body.get('id', '')))}
