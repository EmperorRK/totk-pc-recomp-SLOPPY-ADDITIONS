"""The Mods page's calls (mods.py and gamebanana.py do the work).

Changes to the mods folder and the mod order hold the game's profile lock, so they answer 409 "close the game first"
while it runs. An archive's options can be saved then too: the game reads them at its next start. Unpacking and downloading run as jobs in a thread of their own; the page asks /api/jobs for their
progress and gets the staged result, which it installs with a second call.
"""
from contextlib import ExitStack, contextmanager
import itertools
import subprocess
import sys
import tempfile
import threading
import time
import webbrowser
from pathlib import Path

from . import gamebanana, manager, mods, profiles, saves
from .manager import install_game_version
from .server import route

NEXUS = 'https://www.nexusmods.com/games/zeldatearsofthekingdom/mods'
OPEN_HOSTS = ('https://gamebanana.com/', 'https://www.nexusmods.com/')

_jobs = {}
_jobs_lock = threading.Lock()
_ids = itertools.count(1)


def _q(query, key, default=''):
    return (query.get(key) or [default])[0]


def _install(app):
    if not app.install or not Path(app.install).is_dir():
        raise mods.Refused('the companion was started without a game folder; start it from the game or the Start menu')
    return Path(app.install)


def _profiles(app):
    # Every profile of the install shares its totk.ini and mods folder, and so does one --profile names elsewhere.
    from . import play
    seen = [p.resolve() for p in play.folders(app.install)]
    if app.profile and app.profile.resolve() not in seen:
        seen.append(app.profile.resolve())
    yield from seen


def _guard(fn):
    def call(app, query, body):
        try:
            return fn(app, query, body or {})
        except (mods.Refused, manager.Refused) as e:
            return 409, {'error': str(e)}
        except (gamebanana.Unavailable, saves.Unavailable) as e:
            return 502, {'error': str(e)}
    return call


@contextmanager
def _locked(app):
    from . import play
    play.refuse_while_building(app.install)
    with ExitStack() as stack:
        for profile in _profiles(app):
            profile.mkdir(parents=True, exist_ok=True)
            stack.enter_context(manager._locked(profile))
        yield


@contextmanager
def _locked_unless_playing(app):
    """For a change that may be made while the game runs: take every profile lock that is free, so the game cannot start
    halfway, and go on without those the game holds. Still refused while the setup builds: it is reading the options."""
    from . import play
    play.refuse_while_building(app.install)
    with ExitStack() as stack:
        for profile in _profiles(app):
            try:
                stack.enter_context(saves.lock(profile))
            except (saves.Busy, OSError):
                pass
        yield


# ---- jobs

def _job(work, label):
    jid = str(next(_ids))
    job = {'id': jid, 'label': label, 'state': 'running', 'done': 0, 'total': 0, 'started': time.time()}

    def progress(done, total):
        job['done'], job['total'] = done, total

    def run():
        try:
            job['result'] = work(progress)
            job['state'] = 'done'
        except (mods.Refused, manager.Refused, gamebanana.Unavailable) as e:
            job['state'], job['error'] = 'failed', str(e)
        except Exception as e:   # shown to the player; the server keeps running
            job['state'], job['error'] = 'failed', f'{type(e).__name__}: {e}'
    with _jobs_lock:
        for k in [k for k, v in _jobs.items() if v['state'] != 'running' and time.time() - v['started'] > 3600]:
            del _jobs[k]
        _jobs[jid] = job
    threading.Thread(target=run, daemon=True, name=f'companion job {jid}').start()
    return 200, {'job': jid}


@route('GET', '/api/jobs')
def _job_status(app, query, body):
    job = _jobs.get(_q(query, 'id'))
    if not job:
        return 404, {'error': 'no such job'}
    return 200, {k: v for k, v in job.items()}


# ---- installed

@route('GET', '/api/mods')
@_guard
def _list(app, query, body):
    install = _install(app)
    out = mods.listing(install)
    out.update(game=install_game_version(install), running=any(saves.in_use(p) for p in _profiles(app)),
               unpack_7z=bool(mods.system_tar()), nexus=NEXUS)
    return 200, out


@route('POST', '/api/mods/state')
@_guard
def _state(app, query, body):
    install = _install(app)
    order, disabled = body.get('order'), body.get('disabled')
    if not isinstance(order, list) or not isinstance(disabled, list) or \
            not all(isinstance(n, str) for n in order + disabled):
        return 400, {'error': 'order and disabled are lists of names'}
    with _locked(app):
        mods.set_state(install, order, disabled)
    return 200, {'ok': True}


@route('POST', '/api/mods/remove')
@_guard
def _remove(app, query, body):
    install = _install(app)
    with _locked(app):
        return 200, {'moved_to': mods.remove(install, str(body.get('name', '')))}


@route('POST', '/api/mods/putback')
@_guard
def _put_back(app, query, body):
    install = _install(app)
    with _locked(app):
        return 200, {'name': mods.put_back(install, str(body.get('name', '')))}


@route('POST', '/api/mods/open-folder')
@_guard
def _open_folder(app, query, body):
    folder = mods.mods_dir(_install(app))
    target = folder if folder.is_dir() else folder.parent
    try:
        if sys.platform == 'win32':
            subprocess.Popen(['explorer', str(target)])
        else:
            subprocess.Popen(['xdg-open', str(target)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    except OSError:
        pass
    return 200, {'ok': True}


@route('POST', '/api/open-url')
def _open_url(app, query, body):
    url = str((body or {}).get('url', ''))
    if not url.startswith(OPEN_HOSTS):
        return 400, {'error': 'only GameBanana and Nexus Mods pages open from here'}
    webbrowser.open(url)
    return 200, {'ok': True}


# ---- installing

@route('POST', '/api/mods/stage')
@_guard
def _stage(app, query, body):
    install = _install(app)
    path = Path(str(body.get('path', '')))
    return _job(lambda progress: mods.stage(install, path, install_game_version(install)), f'Unpacking {path.name}')


@route('POST', '/api/mods/install')
@_guard
def _install_staged(app, query, body):
    """Install one candidate of a stage; keep leaves the stage for another (a package with several variants). A TKMM
    project is packed into a .tkcl first, which takes a while: that install runs as a job."""
    install = _install(app)
    sid, index = str(body.get('stage', '')), int(body.get('index', -1))
    args = (install, sid, index, body.get('name') or None, bool(body.get('replace')), bool(body.get('keep')),
            not body.get('off'))

    def work(progress=None):
        with _locked(app):
            return mods.install_staged(*args)
    if mods.staged_is_project(install, sid, index):
        return _job(work, 'Packing the TKMM project')
    return 200, work()


@route('GET', '/api/mods/options')
@_guard
def _options(app, query, body):
    return 200, mods.options(_install(app), _q(query, 'name'))


@route('POST', '/api/mods/options')
@_guard
def _set_options(app, query, body):
    install = _install(app)
    chosen = body.get('chosen')
    with _locked_unless_playing(app):
        return 200, mods.set_options(install, str(body.get('name', '')), chosen)


@route('POST', '/api/mods/pack')
@_guard
def _pack(app, query, body):
    install = _install(app)
    name = str(body.get('name', ''))

    def work(progress):
        with _locked(app):
            return mods.pack_installed(install, name)
    return _job(work, f'Packing {name}')


@route('POST', '/api/mods/discard')
@_guard
def _discard(app, query, body):
    mods.discard(_install(app), str(body.get('stage', '')))
    return 200, {'ok': True}


# ---- GameBanana

@route('GET', '/api/gb/feed')
@_guard
def _gb_feed(app, query, body):
    return 200, gamebanana.feed(int(_q(query, 'page') or 1), _q(query, 'sort', 'default'), _q(query, 'q'))


@route('GET', '/api/gb/mod')
@_guard
def _gb_mod(app, query, body):
    return 200, gamebanana.mod(int(_q(query, 'id') or 0))


@route('POST', '/api/gb/fetch')
@_guard
def _gb_fetch(app, query, body):
    install = _install(app)
    info = gamebanana.mod(int(body.get('mod') or 0))
    file_id = int(body.get('file') or 0)

    def work(progress):
        folder = mods.mods_dir(install)
        parent = mods._staging_dir(folder)
        parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=parent, prefix='download-') as tmp:
            path = gamebanana.download(info, file_id, tmp, progress)
            return mods.stage(install, path, install_game_version(install), title=info['name'],
                              source={'mod': int(body['mod']), 'file': file_id})
    return _job(work, f'Downloading {info["name"]}')
