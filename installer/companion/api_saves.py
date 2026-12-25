"""The Saves page's calls: which profile, whether the game holds it, the users and slots of its committed save (read
from a consistent copy, saves.snapshot) and the backup store. Read-only."""
import re
import shutil
from pathlib import Path

from . import profiles, saves
from .server import Raw, route


def current_profile(app):
    """(profile Path or None, the candidates, whether the player must choose)."""
    cands = profiles.candidates(app.state, app.install, app.data.get('profile') or app.profile)
    chosen, ask = profiles.pick(cands)
    return (chosen.path if chosen else None), cands, ask


def profile_view(profile):
    active = profiles.active_user(profile)
    users = profiles.users_in(profile)
    return {'path': str(profile), 'in_use': saves.in_use(profile), 'active_user': active, 'users': users,
            'backups': saves.backups(profile)}


def read_slots(app, profile, user):
    tmp = saves.temp_dir(app.state)
    try:
        copy = saves.snapshot(profile, user, tmp / 'save', only=saves.progress_only)
        return {'slots': saves.save_summary(copy), 'consistent': True}
    except saves.Unavailable as e:
        return {'slots': [], 'consistent': False, 'error': str(e)}
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


@route('GET', '/api/saves/profiles')
def _profiles(app, query, body):
    profile, cands, ask = current_profile(app)
    return 200, {'current': str(profile) if profile else None, 'must_choose': ask,
                 'candidates': [c.as_json() for c in cands]}


@route('POST', '/api/saves/choose')
def _choose(app, query, body):
    p = Path(str((body or {}).get('profile', '')))
    if not p.is_absolute() or not p.is_dir() or not (p / 'save').is_dir():
        return 400, {'error': 'not a profile folder (it has no save folder)'}
    profiles.choose(app.state, p)
    app.data['profile'] = p
    app.profile = p
    return 200, {'current': str(p)}


@route('GET', '/api/saves')
def _saves(app, query, body):
    profile, cands, ask = current_profile(app)
    if not profile:
        return 200, {'profile': None, 'must_choose': ask, 'candidates': [c.as_json() for c in cands]}
    view = profile_view(profile)
    user = (query.get('user') or [None])[0] or view['active_user']
    if user not in view['users']:
        user = view['users'][0] if view['users'] else None
    view['user'] = user
    if user:
        view.update(read_slots(app, profile, user))
    return 200, {'profile': view, 'must_choose': False}


@route('GET', '/api/saves/picture')
def _picture(app, query, body):
    """The picture of one slot of the profile's committed save."""
    profile = current_profile(app)[0]
    user, slot = ((query.get(k) or [''])[0] for k in ('user', 'slot'))
    if not profile or user not in profiles.users_in(profile) or not re.fullmatch(r'slot_\d\d', slot):
        return 404, {'error': 'no such slot'}
    jpeg = saves.picture(saves.save_dir(profile, user) / slot)
    return Raw(jpeg, ctype='image/jpeg') if jpeg else (404, {'error': 'this slot has no picture'})
